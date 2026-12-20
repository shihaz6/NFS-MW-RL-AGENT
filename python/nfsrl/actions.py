"""Action spaces. The game takes [steer -1..1, throttle 0..1, brake 0..1]; PPO works
best with a symmetric [-1,1]^3 box, so the policy acts in "agent space" and
ScaledActions maps it to the game's ranges."""
from __future__ import annotations

import gymnasium as gym
import numpy as np
from gymnasium import spaces


def to_env_space(a) -> np.ndarray:
    """Agent space [-1,1]^3 -> game action [steer, throttle, brake]; out-of-range input is clipped."""
    x = np.clip(np.asarray(a, dtype=np.float32), -1.0, 1.0)
    out = x.copy()
    out[..., 1:] = (x[..., 1:] + 1.0) / 2.0
    return out


def to_agent_space(a) -> np.ndarray:
    """Game action -> agent space (inverse of to_env_space)."""
    x = np.asarray(a, dtype=np.float32)
    out = x.copy()
    out[..., 1:] = np.clip(x[..., 1:], 0.0, 1.0) * 2.0 - 1.0
    return np.clip(out, -1.0, 1.0)


class ScaledActions(gym.ActionWrapper):
    def __init__(self, env: gym.Env):
        super().__init__(env)
        self.action_space = spaces.Box(-1.0, 1.0, (3,), dtype=np.float32)

    def action(self, action):
        return to_env_space(action)
