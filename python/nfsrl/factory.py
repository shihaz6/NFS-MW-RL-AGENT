"""Builds the live training objects: Track from recorded laps, and the wrapped env."""
from __future__ import annotations

from .actions import ScaledActions
from .client import GameClient
from .env import NfsEnv
from .record import align_laps, drop_unclosed, filter_laps, load_laps
from .reward import RewardConfig
from .track import Track


def track_from_file(path: str) -> Track:
    laps = drop_unclosed(filter_laps(load_laps(path)))
    if not laps:
        raise ValueError(f"no usable laps in {path}; record laps with tools/record_laps.py")
    return Track.from_laps(align_laps(laps))


def make_env(laps_path: str, port: int = 5555, scaled: bool = True, timescale: float = 1.0,
             reward_cfg: RewardConfig | None = None, frame_skip: int = 1, max_steps: int = 20000,
             timeout: float = 30.0):
    """Connects to the game plugin and returns a NfsEnv (agent-space actions when scaled=True)."""
    track = track_from_file(laps_path)
    client = GameClient(port=port, timeout=timeout)
    if timescale != 1.0:
        client.set_timescale(timescale)
    env = NfsEnv(client, track, reward_cfg=reward_cfg, frame_skip=frame_skip, max_steps=max_steps)
    return ScaledActions(env) if scaled else env
