"""Reward shaping. Starting values; tuned in Task 9."""
from __future__ import annotations

from dataclasses import dataclass

from .obs import wrap_progress
from .protocol import GameState
from .track import Track

STALL_SPEED = 1.0  # m/s below which the car counts as stalled


@dataclass
class RewardConfig:
    progress_w: float = 10.0  # reward per 100 m of signed progress along the track
    position_gain: float = 0.5  # per place gained (negative if lost)
    win_bonus: float = 20.0
    collision_pen: float = 0.5
    wrong_way_pen: float = 0.1
    stall_pen: float = 0.05


def compute_reward(prev: GameState, cur: GameState, track: Track, cfg: RewardConfig) -> float:
    p0, _, _ = track.project(prev.player.x, prev.player.y)
    p1, _, _ = track.project(cur.player.x, cur.player.y)
    metres = wrap_progress(p1 - p0) * track.length  # negative when driving backwards
    r = cfg.progress_w * metres / 100.0
    r += cfg.position_gain * (prev.position - cur.position)
    if cur.race_state == "finished" and prev.race_state != "finished" and cur.position == 1:
        r += cfg.win_bonus
    if cur.collided:
        r -= cfg.collision_pen
    if cur.wrong_way:
        r -= cfg.wrong_way_pen
    if cur.race_state == "running" and cur.player.speed < STALL_SPEED:
        r -= cfg.stall_pen
    return float(r)
