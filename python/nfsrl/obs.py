"""Observation vector (OBS_DIM=20) built from a GameState and the Track model.

Layout:
  0 speed/100            1 heading error (rad, wrapped to [-pi,pi], state - track tangent)
  2 steer                3 lateral offset (m, left +)
  4-6 curvature ahead at 10/30/60 m (1/m, left +)
  7 left edge distance   8 right edge distance (m)
  9-17 three nearest rivals x (relative progress, lateral offset, relative speed)
       relative progress = signed distance along the track in metres / 100, wrapped
       over the lap seam to the shortest signed arc (+ = rival ahead);
       lateral offset = rival's own offset from the centreline (m, left +);
       relative speed = (rival - player) speed / 100.
       Rivals are ordered by absolute relative progress; missing slots are zero.
  18 position/num_racers  19 lap/laps
"""
from __future__ import annotations

import math

import numpy as np

from .protocol import GameState
from .track import Track

OBS_DIM = 20
N_RIVALS = 3


def wrap_angle(a: float) -> float:
    return (a + math.pi) % (2 * math.pi) - math.pi


def wrap_progress(d: float) -> float:
    """Wrap a progress difference to [-0.5, 0.5) (shortest way round the lap)."""
    return (d + 0.5) % 1.0 - 0.5


def _check_finite(state: GameState) -> None:
    vals = [state.t, state.heading, state.steer]
    cars = [state.player, *state.rivals]
    for c in cars:
        vals += [c.x, c.y, c.z, c.speed, c.progress]
    for v in vals:
        if not math.isfinite(v):
            raise ValueError(f"non-finite value in game state: {v!r}")


def build_obs(state: GameState, track: Track) -> np.ndarray:
    _check_finite(state)
    p = state.player
    progress, lateral, tan_heading = track.project(p.x, p.y)
    curv = track.curvature_ahead(progress)
    left, right = track.edge_distances(progress, lateral)
    own = [p.speed / 100.0, wrap_angle(state.heading - tan_heading), state.steer,
           lateral, *curv, left, right]

    found = []
    for r in state.rivals:
        rp, rlat, _ = track.project(r.x, r.y)
        rel = wrap_progress(rp - progress) * track.length
        found.append((abs(rel), rel, rlat, r.speed - p.speed))
    found.sort(key=lambda t: t[0])
    riv = []
    for _, rel, rlat, rsp in found[:N_RIVALS]:
        riv += [rel / 100.0, rlat, rsp / 100.0]
    riv += [0.0] * (3 * N_RIVALS - len(riv))

    tail = [state.position / max(state.num_racers, 1), state.lap / max(state.laps, 1)]
    out = np.array(own + riv + tail, dtype=np.float32)
    if out.shape != (OBS_DIM,) or not np.all(np.isfinite(out)):
        raise ValueError("observation is malformed or non-finite")
    return out
