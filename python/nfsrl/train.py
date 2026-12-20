"""PPO training with a curriculum: solo lap -> one rival -> full field -> harder.

The game cannot change its own race setup at run time, so on each new stage the
caller (tools/train.py) is told which race to set up in the menus; env_factory
then builds the env for it. A stage is passed when the rolling win rate over the
last `window` episodes reaches its threshold. A stage that is not passed within
its step budget stops the run (it is reported, never silently skipped).
"""
from __future__ import annotations

import os
from collections import deque
from dataclasses import dataclass

from stable_baselines3 import PPO
from stable_baselines3.common.callbacks import BaseCallback


@dataclass(frozen=True)
class Stage:
    name: str
    rivals: int
    laps: int
    difficulty: str
    promote_win_rate: float


CURRICULUM: list[Stage] = [
    Stage("solo-1lap", 0, 1, "easy", 0.9),
    Stage("one-rival", 1, 2, "easy", 0.8),
    Stage("full-field", 3, 2, "easy", 0.8),
    Stage("harder", 3, 2, "medium", 0.8),
]  # later stages add tracks and cars


@dataclass
class StageResult:
    name: str
    steps: int
    win_rate: float
    promoted: bool


class WinWindow:
    def __init__(self, size: int = 20):
        self.size = size
        self._d: deque[bool] = deque(maxlen=size)

    def add(self, win: bool) -> None:
        self._d.append(bool(win))

    def rate(self) -> float:
        return sum(self._d) / len(self._d) if self._d else 0.0

    def ready(self, threshold: float) -> bool:
        return len(self._d) == self.size and self.rate() >= threshold


class _StageCallback(BaseCallback):
    def __init__(self, window: WinWindow, threshold: float, model_dir: str, every: int):
        super().__init__()
        self.window, self.threshold, self.model_dir, self.every = window, threshold, model_dir, every
        self._next_ckpt = every
        self.promoted = False

    def _on_step(self) -> bool:
        for done, info in zip(self.locals["dones"], self.locals["infos"]):
            if done:  # a win is a finish in 1st place; a truncated episode is not
                self.window.add(info.get("race_state") == "finished" and info.get("position") == 1)
        if self.num_timesteps >= self._next_ckpt:
            self.model.save(os.path.join(self.model_dir, f"ckpt_{self.num_timesteps}.zip"))
            self._next_ckpt += self.every
        if self.window.ready(self.threshold):
            self.promoted = True
            return False  # stop this stage's training
        return True


def build_model(env, **ppo_kwargs) -> PPO:
    kw = dict(n_steps=1024, batch_size=128, learning_rate=3e-4, gamma=0.995, ent_coef=0.005,
              policy_kwargs=dict(net_arch=[64, 64]), device="cpu", verbose=0)
    kw.update(ppo_kwargs)
    return PPO("MlpPolicy", env, **kw)


def run_curriculum(env_factory, model_dir: str, stages: list[Stage] = CURRICULUM,
                   max_steps_per_stage: int = 300_000, checkpoint_every: int = 50_000, window: int = 20,
                   on_stage=None, model: PPO | None = None, ppo_kwargs: dict | None = None) -> list[StageResult]:
    """Trains stage by stage; returns one StageResult per stage attempted."""
    os.makedirs(model_dir, exist_ok=True)
    results: list[StageResult] = []
    for stage in stages:
        if on_stage is not None:
            on_stage(stage)
        env = env_factory(stage)
        if model is None:
            model = build_model(env, **(ppo_kwargs or {}))
        else:
            model.set_env(env)
        win = WinWindow(window)
        cb = _StageCallback(win, stage.promote_win_rate, model_dir, checkpoint_every)
        start = model.num_timesteps
        model.learn(total_timesteps=max_steps_per_stage, callback=cb, reset_num_timesteps=False)
        model.save(os.path.join(model_dir, f"stage_{stage.name}.zip"))
        model.save(os.path.join(model_dir, "final.zip"))
        results.append(StageResult(stage.name, model.num_timesteps - start, win.rate(), cb.promoted))
        env.close()
        if not cb.promoted:
            break
    return results
