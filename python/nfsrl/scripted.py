"""Scripted baseline driver: Stanley-style steering plus a curvature speed limit.

It only reads the observation vector (nfsrl.obs layout), so it is the same
information the RL policy gets. Used as a sanity check of the whole pipeline
and as a demonstration source for behaviour cloning.

Sign convention (docs/plugin.md): a positive steer is a RIGHT turn; it decreases
the protocol heading. Heading error and lateral offset are positive when the car
points / sits to the LEFT of the track, curvature is positive for a LEFT turn.
"""
from __future__ import annotations

import math

import numpy as np

MAX_STEER_RAD = 0.6    # steering angle at full lock (tune live)
LATERAL_GAIN = 1.5     # Stanley cross-track gain
CURV_FF = 4.5          # curvature feed-forward: wheelbase / MAX_STEER_RAD
A_LAT = 15.0           # m/s^2 lateral acceleration budget for the speed limit (10 was too timid live)
V_MAX = 70.0           # m/s
LOOKAHEAD_WEIGHTS = (1.0, 0.8, 0.6)  # near curvature matters more than far


def pure_pursuit(obs: np.ndarray) -> np.ndarray:
    """Returns [steer, throttle, brake] (float32). Non-finite input -> neutral."""
    o = np.asarray(obs, dtype=np.float64).reshape(-1)
    if o.shape[0] < 7 or not np.all(np.isfinite(o[:7])):
        return np.zeros(3, dtype=np.float32)
    speed = o[0] * 100.0
    herr, lat = o[1], o[3]
    curv = o[4:7]

    steer = (herr + math.atan(LATERAL_GAIN * lat / (abs(speed) + 2.0))) / MAX_STEER_RAD
    steer -= CURV_FF * curv[0]
    steer = float(np.clip(steer, -1.0, 1.0))

    weighted = max(abs(c) * w for c, w in zip(curv, LOOKAHEAD_WEIGHTS))
    v_target = V_MAX if weighted < 1e-4 else min(V_MAX, math.sqrt(A_LAT / weighted))
    if speed > v_target + 2.0:
        throttle, brake = 0.0, float(np.clip(0.08 * (speed - v_target - 2.0), 0.0, 1.0))
    else:
        throttle, brake = float(np.clip(0.3 + 0.15 * (v_target - speed), 0.0, 1.0)), 0.0
    return np.array([steer, throttle, brake], dtype=np.float32)
