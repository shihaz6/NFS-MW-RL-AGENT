"""Gymnasium environment over a GameClient."""
from __future__ import annotations

import time

import gymnasium as gym
import numpy as np
from gymnasium import spaces

from .client import ConnectionLost
from .obs import OBS_DIM, build_obs
from .protocol import GameState
from .reward import RewardConfig, compute_reward
from .track import Track

RESET_TIMEOUT_S = 60.0


class NfsEnvError(RuntimeError):
    """Unrecoverable environment failure (lost connection, timeout, bad state)."""


class NfsEnv(gym.Env):
    metadata = {"render_modes": []}

    def __init__(self, client, track: Track, reward_cfg: RewardConfig | None = None,
                 max_steps: int = 20000, reset_timeout: float = RESET_TIMEOUT_S,
                 clock=time.monotonic, frame_skip: int = 1):
        super().__init__()
        self.client = client
        self.track = track
        self.reward_cfg = reward_cfg if reward_cfg is not None else RewardConfig()
        self.max_steps = max_steps
        self.reset_timeout = reset_timeout
        self._clock = clock
        if frame_skip < 1:
            raise ValueError("frame_skip must be >= 1")
        self.frame_skip = frame_skip  # game frames the action is held for (plugin frames)
        self.observation_space = spaces.Box(-np.inf, np.inf, (OBS_DIM,), dtype=np.float32)
        self.action_space = spaces.Box(
            low=np.array([-1, 0, 0], dtype=np.float32),
            high=np.array([1, 1, 1], dtype=np.float32), dtype=np.float32)
        self._prev: GameState | None = None
        self._steps = 0
        self._last_seen: tuple[int, float] | None = None  # (frame, t) of newest frame
        self._done = True  # must reset() before step()

    def _recv(self) -> GameState:
        try:
            state = self.client.recv_state()
        except ConnectionLost as e:
            raise NfsEnvError(f"connection to game lost: {e}") from e
        self._last_seen = (state.frame, state.t)
        return state

    def _recv_after(self, frame: int) -> GameState:
        """Newest state at least `frame` or later; older queued frames are dropped."""
        try:
            state = self.client.recv_latest(frame)
        except ConnectionLost as e:
            raise NfsEnvError(f"connection to game lost: {e}") from e
        self._last_seen = (state.frame, state.t)
        return state

    def _obs(self, state: GameState) -> np.ndarray:
        try:
            return build_obs(state, self.track)
        except ValueError as e:
            raise NfsEnvError(f"invalid game state (non-finite or malformed): {e}") from e

    def reset(self, seed=None, options=None):
        super().reset(seed=seed)
        self._done = True
        # options={"restart": False} drives the race that is already running: no restart
        # command is sent (the game's restart path has crashed), the first running frame is used.
        restart = True if not options else bool(options.get("restart", True))
        try:
            self.client.drain()  # drop pre-reset frames so none is taken as the start state
            if restart:
                self.client.reset()
        except ConnectionLost as e:
            raise NfsEnvError(f"connection to game lost: {e}") from e
        # Frames already in flight when the reset was sent may still be 'running'.
        # Accept a running frame only with evidence the game restarted: a non-running
        # frame (loading/countdown) was seen after the reset, or frame/t went
        # backwards vs. the last pre-reset frame. No history (first reset): accept.
        ref = self._last_seen
        restarted = ref is None or not restart
        deadline = self._clock() + self.reset_timeout
        while True:
            state = self._recv()
            if state.race_state != "running":
                restarted = True
            elif restarted or state.frame < ref[0] or state.t < ref[1]:
                break
            if self._clock() >= deadline:
                raise NfsEnvError(
                    f"timed out after {self.reset_timeout:.0f}s waiting for "
                    f"race_state 'running' (last: {state.race_state!r})")
        obs = self._obs(state)
        self._prev, self._steps, self._done = state, 0, False
        return obs, {"race_state": state.race_state, "t": state.t}

    def step(self, action):
        if self._done or self._prev is None:
            raise NfsEnvError("episode is over; call reset() before step()")
        a = np.asarray(action, dtype=np.float64).reshape(-1)
        if a.shape != (3,) or not np.all(np.isfinite(a)):
            raise ValueError(f"action must be 3 finite numbers, got {action!r}")
        try:
            self.client.send_action(float(a[0]), float(a[1]), float(a[2]))
        except ConnectionLost as e:
            raise NfsEnvError(f"connection to game lost: {e}") from e
        state = self._recv_after(self._prev.frame + self.frame_skip)
        obs = self._obs(state)
        try:
            reward = compute_reward(self._prev, state, self.track, self.reward_cfg)
        except ValueError as e:
            raise NfsEnvError(f"invalid game state (non-finite or malformed): {e}") from e
        self._prev = state
        self._steps += 1
        terminated = state.race_state == "finished"
        truncated = (not terminated) and self._steps >= self.max_steps
        self._done = terminated or truncated
        info = {"race_state": state.race_state, "position": state.position, "t": state.t,
                "lap": state.lap, "collided": state.collided,
                "wrong_way": state.wrong_way}
        return obs, reward, terminated, truncated, info

    def close(self):
        self.client.close()
