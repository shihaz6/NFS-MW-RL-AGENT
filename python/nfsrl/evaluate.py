"""Evaluation: win rate, finish rate and times over a number of races."""
from __future__ import annotations

import math
from dataclasses import dataclass


@dataclass
class EvalResult:
    win_rate: float          # fraction of episodes finished in 1st place
    mean_finish_time: float  # sim seconds from start to finish, finished episodes only (nan if none)
    finish_rate: float       # fraction of episodes that reached the finish
    mean_position: float     # last seen race position, averaged over all episodes
    episodes: int = 0


def evaluate(policy, env, episodes: int, restart: bool = True) -> EvalResult:
    """`policy(obs) -> action`; `env` is a NfsEnv (or anything with its reset/step API)."""
    if episodes < 1:
        raise ValueError("episodes must be >= 1")
    wins = finished = 0
    times: list[float] = []
    positions: list[float] = []
    for _ in range(episodes):
        obs, info = env.reset() if restart else env.reset(options={"restart": False})
        t0 = info.get("t", 0.0)
        last = info
        done = False
        while not done:
            obs, _, terminated, truncated, last = env.step(policy(obs))
            done = terminated or truncated
        positions.append(float(last.get("position", 0)))
        if last.get("race_state") == "finished":
            finished += 1
            times.append(float(last.get("t", t0)) - float(t0))
            wins += last.get("position") == 1
    return EvalResult(win_rate=wins / episodes, finish_rate=finished / episodes,
                      mean_finish_time=sum(times) / len(times) if times else math.nan,
                      mean_position=sum(positions) / len(positions), episodes=episodes)
