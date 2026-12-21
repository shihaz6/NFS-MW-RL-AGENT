"""Recording laps for the track model (Track.from_laps).

A human drives (or the scripted driver does) while the game streams state; the
LapSegmenter cuts the position stream into laps at each lap-counter increment.
Laps are saved as .npz and later turned into a Track.
"""
from __future__ import annotations

import math
import os

import numpy as np

from .protocol import GameState


class LapSegmenter:
    """Feed it every state; it returns a finished lap, (N,2) float array, or None."""

    def __init__(self, min_spacing: float = 1.0, min_points: int = 50):
        self.min_spacing = min_spacing
        self.min_points = min_points
        self._pts: list[tuple[float, float]] = []
        self._lap: int | None = None

    def _close(self):
        pts, self._pts = self._pts, []
        return np.array(pts, dtype=float) if len(pts) >= self.min_points else None

    def feed(self, st: GameState):
        if st.race_state == "finished":
            lap, self._lap = self._close(), None
            return lap
        if st.race_state != "running":  # countdown / loading: a restart or abandoned race
            self._pts, self._lap = [], None
            return None
        if self._lap is None:
            self._lap = st.lap
        result = None
        if st.lap != self._lap:
            if st.lap == self._lap + 1:
                result = self._close()
            else:  # a jump (restart mid-race): the partial lap is not usable
                self._pts = []
            self._lap = st.lap
        x, y = st.player.x, st.player.y
        if not (math.isfinite(x) and math.isfinite(y)):
            return result
        if not self._pts or math.hypot(x - self._pts[-1][0], y - self._pts[-1][1]) >= self.min_spacing:
            self._pts.append((x, y))
        return result


def _length(lap: np.ndarray) -> float:
    return float(np.linalg.norm(np.roll(lap, -1, axis=0) - lap, axis=1).sum())


def align_laps(laps: list[np.ndarray]) -> list[np.ndarray]:
    """Rotates every lap to start at the point nearest the first lap's start."""
    if not laps:
        return []
    ref = laps[0][0]
    out = []
    for lap in laps:
        i = int(np.argmin(np.linalg.norm(lap - ref, axis=1)))
        out.append(np.roll(lap, -i, axis=0))
    return out


def filter_laps(laps: list[np.ndarray], tolerance: float = 0.1) -> list[np.ndarray]:
    """Keeps laps whose length is within `tolerance` of the median (drops partial laps)."""
    if not laps:
        return []
    lens = [_length(l) for l in laps]
    med = float(np.median(lens))
    return [l for l, n in zip(laps, lens) if abs(n - med) <= tolerance * med]


def drop_unclosed(laps: list[np.ndarray], max_gap: float = 8.0) -> list[np.ndarray]:
    """Keeps laps whose end meets their start (within `max_gap` m).

    A lap that began on the starting grid ends far from where it began, and its
    last stretch differs from the laps that start on the line, which skews the
    averaged centreline. If no lap closes, all are kept (better than nothing).
    """
    closed = [l for l in laps if float(np.linalg.norm(l[0] - l[-1])) <= max_gap]
    return closed if closed else list(laps)


def save_laps(path: str, laps: list[np.ndarray]) -> None:
    np.savez(path, **{f"lap{i}": np.asarray(l, dtype=float) for i, l in enumerate(laps)})


def load_laps(path: str) -> list[np.ndarray]:
    if not os.path.exists(path):
        raise FileNotFoundError(path)
    with np.load(path) as z:
        keys = sorted(z.files, key=lambda k: int(k[3:]))
        return [np.array(z[k]) for k in keys]
