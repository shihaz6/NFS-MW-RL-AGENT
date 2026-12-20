"""Tiny gymnasium envs standing in for the game in training tests."""
import gymnasium as gym
import numpy as np
from gymnasium import spaces


class DummyRaceEnv(gym.Env):
    """Episodes of `length` steps; each ends 'finished' in `position` (1 = a win)."""

    def __init__(self, length=5, position=1, scaled=True):
        super().__init__()
        self.observation_space = spaces.Box(-np.inf, np.inf, (20,), dtype=np.float32)
        lo = np.array([-1, -1, -1] if scaled else [-1, 0, 0], dtype=np.float32)
        self.action_space = spaces.Box(lo, np.ones(3, dtype=np.float32), dtype=np.float32)
        self.length, self.position, self.k = length, position, 0
        self.actions = []

    def reset(self, seed=None, options=None):
        super().reset(seed=seed)
        self.k = 0
        return np.zeros(20, dtype=np.float32), {"race_state": "running", "t": 0.0}

    def step(self, action):
        self.actions.append(np.array(action, dtype=np.float32))
        self.k += 1
        done = self.k >= self.length
        obs = self.np_random.normal(size=20).astype(np.float32)
        info = {"race_state": "finished" if done else "running", "position": self.position, "t": float(self.k)}
        return obs, 0.1, done, False, info
