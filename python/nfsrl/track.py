"""Track model built from recorded laps: centerline, projection, curvature, edges.

Conventions: lateral offset is positive to the LEFT of the direction of travel.
Laps are assumed to start at (roughly) the same place (the start/finish line)
and to be driven in the same direction.
"""
from __future__ import annotations

import math

import numpy as np

_MIN_HALF_WIDTH = 1.0  # metres; floor so near-identical laps don't give zero width
_CURV_H = 10.0  # metres; half-baseline for the three-point curvature estimate
_SMOOTH_HALF = 14  # centreline samples (about 1 m each) averaged on each side to remove driver wobble


def _smooth_closed(pts: np.ndarray, half: int) -> np.ndarray:
    """Circular Savitzky-Golay (local quadratic) smoothing: removes driver wobble so the
    curvature is not noisy, without pulling corners inward the way a plain average does."""
    if half <= 0 or len(pts) < 4 * half + 1:
        return pts
    x = np.arange(-half, half + 1, dtype=float)
    kern = np.linalg.pinv(np.vander(x, 3, increasing=True))[0]
    ext = np.vstack([pts[-half:], pts, pts[:half]])
    return np.stack([np.convolve(ext[:, 0], kern, mode="valid"),
                     np.convolve(ext[:, 1], kern, mode="valid")], axis=1)


def _finite(v, name: str) -> float:
    f = float(v)
    if not math.isfinite(f):
        raise ValueError(f"{name} must be finite, got {v!r}")
    return f


def _closed_arclen(pts: np.ndarray) -> tuple[np.ndarray, float]:
    """Cumulative arc length at each vertex of the closed polyline, and total length."""
    seg = np.linalg.norm(np.roll(pts, -1, axis=0) - pts, axis=1)
    cum = np.concatenate([[0.0], np.cumsum(seg)])
    return cum[:-1], float(cum[-1])


def _resample_closed(pts: np.ndarray, fracs: np.ndarray) -> np.ndarray:
    """Points at arc-length fractions `fracs` in [0,1) along the closed polyline."""
    cum, total = _closed_arclen(pts)
    s = np.concatenate([cum, [total]])
    closed = np.vstack([pts, pts[:1]])
    q = fracs * total
    return np.stack([np.interp(q, s, closed[:, 0]), np.interp(q, s, closed[:, 1])], axis=1)


class Track:
    def __init__(self, center: np.ndarray, half_width: np.ndarray):
        self._c = center
        self._n = len(center)
        self._cum, self.length = _closed_arclen(center)
        nxt = np.roll(center, -1, axis=0)
        self._seg = nxt - center
        self._seglen = np.linalg.norm(self._seg, axis=1)
        self._tan = self._seg / self._seglen[:, None]
        self._hw = half_width

    @classmethod
    def from_laps(cls, laps: list[np.ndarray]) -> "Track":
        if len(laps) == 0:
            raise ValueError("need at least one lap")
        arrs = []
        for i, lap in enumerate(laps):
            a = np.asarray(lap, dtype=float)
            if a.ndim != 2 or a.shape[1] != 2:
                raise ValueError(f"lap {i} must have shape (N,2), got {a.shape}")
            if len(a) < 3:
                raise ValueError(f"lap {i} needs at least 3 points")
            if not np.all(np.isfinite(a)):
                raise ValueError(f"lap {i} contains non-finite values")
            if _closed_arclen(a)[1] <= 0.0:
                raise ValueError(f"lap {i} has zero length")
            arrs.append(a)
        mean_len = float(np.mean([_closed_arclen(a)[1] for a in arrs]))
        m = max(int(mean_len), 50)  # ~1 m spacing
        fracs = np.arange(m) / m
        center = _smooth_closed(np.mean([_resample_closed(a, fracs) for a in arrs], axis=0),
                                _SMOOTH_HALF)
        if _closed_arclen(center)[1] <= 0.0:
            raise ValueError("degenerate centerline")
        track = cls(center, np.full(m, _MIN_HALF_WIDTH))
        # Half-width: largest lateral excursion seen across laps, per centerline bin
        # (a lower bound on the real road width, floored at _MIN_HALF_WIDTH).
        hw = np.zeros(m)
        for a in arrs:
            dense = _resample_closed(a, np.arange(max(len(a), 2 * m)) / max(len(a), 2 * m))
            for x, y in dense:
                p, lat, _ = track.project(x, y)
                b = int(p * m) % m
                hw[b] = max(hw[b], abs(lat))
        overall = float(hw.max())
        hw[hw == 0.0] = overall
        track._hw = np.maximum(hw, _MIN_HALF_WIDTH)
        return track

    def project(self, x: float, y: float) -> tuple[float, float, float]:
        """Returns (progress in [0,1), lateral offset (left +), tangent heading)."""
        px, py = _finite(x, "x"), _finite(y, "y")
        rel = np.array([px, py]) - self._c
        t = np.clip(np.einsum("ij,ij->i", rel, self._seg) / (self._seglen ** 2), 0.0, 1.0)
        foot = self._c + self._seg * t[:, None]
        d2 = np.sum((np.array([px, py]) - foot) ** 2, axis=1)
        i = int(np.argmin(d2))
        tan = self._tan[i]
        off = np.array([px, py]) - foot[i]
        lateral = float(tan[0] * off[1] - tan[1] * off[0])  # cross(tan, off): left +
        s = self._cum[i] + t[i] * self._seglen[i]
        progress = (s / self.length) % 1.0
        if progress >= 1.0 or progress < 0.0:  # float rounding guard at the seam
            progress = 0.0
        return float(progress), lateral, float(math.atan2(tan[1], tan[0]))

    def _pos(self, s: float) -> np.ndarray:
        s = s % self.length
        i = min(int(np.searchsorted(self._cum, s, side="right")) - 1, self._n - 1)
        i = max(i, 0)
        u = (s - self._cum[i]) / self._seglen[i]
        return self._c[i] + self._seg[i] * u

    def _curv_at(self, s: float) -> float:
        a, b, c = self._pos(s - _CURV_H), self._pos(s), self._pos(s + _CURV_H)
        ab, bc, ca = b - a, c - b, a - c
        denom = np.linalg.norm(ab) * np.linalg.norm(bc) * np.linalg.norm(ca)
        if denom == 0.0:
            return 0.0
        cross = ab[0] * bc[1] - ab[1] * bc[0]
        return float(2.0 * cross / denom)

    def curvature_ahead(self, progress: float, distances=(10, 30, 60)) -> np.ndarray:
        """Signed curvature (1/m, left turn +) at each distance ahead of `progress`."""
        p = _finite(progress, "progress")
        ds = [_finite(d, "distance") for d in distances]
        s0 = (p % 1.0) * self.length
        return np.array([self._curv_at(s0 + d) for d in ds])

    def edge_distances(self, progress: float, lateral: float) -> tuple[float, float]:
        """(left, right) distance to the road edges in metres, clamped at 0."""
        p = _finite(progress, "progress")
        lat = _finite(lateral, "lateral")
        hw = float(self._hw[int((p % 1.0) * len(self._hw)) % len(self._hw)])
        return max(hw - lat, 0.0), max(hw + lat, 0.0)
