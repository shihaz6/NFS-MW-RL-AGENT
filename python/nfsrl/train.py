"""PPO training with a curriculum: solo lap -> one rival -> full field -> harder.

The game cannot change its own race setup at run time, so on each new stage the
caller (tools/train.py) is told which race to set up in the menus; env_factory
then builds the env for it. A stage is passed when the rolling win rate over the
last `window` episodes reaches its threshold. A stage that is not passed within
its step budget stops the run (it is reported, never silently skipped).
"""
from __future__ import annotations

import json
import os
from collections import deque
from dataclasses import dataclass, field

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
    track_win_rates: dict = field(default_factory=dict)  # per-track rolling win rate (multi-track runs)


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
        self._bucket = 0
        self.promoted = False

    def _on_training_start(self) -> None:
        self._bucket = self.model.num_timesteps // self.every

    def _on_step(self) -> bool:
        for done, info in zip(self.locals["dones"], self.locals["infos"]):
            if done:  # a win is a finish in 1st place; a truncated episode is not
                self.window.add(info.get("race_state") == "finished" and info.get("position") == 1)
        if self.num_timesteps // self.every > self._bucket:
            self._bucket = self.num_timesteps // self.every
            self.model.save(os.path.join(self.model_dir, f"ckpt_{self.num_timesteps}.zip"))
        if self.window.ready(self.threshold):
            self.promoted = True
            return False  # stop this stage's training
        return True


def build_model(env, **ppo_kwargs) -> PPO:
    kw = dict(n_steps=1024, batch_size=128, learning_rate=3e-4, gamma=0.995, ent_coef=0.005,
              policy_kwargs=dict(net_arch=[64, 64]), device="cpu", verbose=0)
    kw.update(ppo_kwargs)
    return PPO("MlpPolicy", env, **kw)


PROGRESS_FILE = "progress.json"


def load_model(path: str, env=None) -> PPO:
    """Loads a saved model (weights, optimiser state and step count: the agent's experience)."""
    return PPO.load(path, env=env, device="cpu")


def _read_progress(model_dir: str) -> dict:
    try:
        with open(os.path.join(model_dir, PROGRESS_FILE), encoding="utf-8") as f:
            return json.load(f)
    except (OSError, ValueError):
        return {}


def _write_progress(model_dir: str, results: list[StageResult]) -> None:
    data = _read_progress(model_dir)
    for r in results:
        data[r.name] = {"steps": r.steps, "win_rate": r.win_rate, "promoted": r.promoted,
                        "track_win_rates": r.track_win_rates}
    with open(os.path.join(model_dir, PROGRESS_FILE), "w", encoding="utf-8") as f:
        json.dump(data, f, indent=2)


def next_stage_index(model_dir: str, stages: list[Stage] = CURRICULUM) -> int:
    """Index of the first stage not yet passed in `model_dir` (0 if nothing was recorded)."""
    done = _read_progress(model_dir)
    for i, st in enumerate(stages):
        if not done.get(st.name, {}).get("promoted"):
            return i
    return len(stages)


def run_curriculum(env_factory, model_dir: str, stages: list[Stage] = CURRICULUM,
                   max_steps_per_stage: int = 300_000, checkpoint_every: int = 50_000, window: int = 20,
                   on_stage=None, model: PPO | None = None, ppo_kwargs: dict | None = None,
                   tracks: list | None = None, steps_per_visit: int = 50_000,
                   on_track=None) -> list[StageResult]:
    """Trains stage by stage; returns one StageResult per stage attempted.

    Single track: env_factory(stage) -> env.
    Several tracks (`tracks`): env_factory(stage, track) -> env. The run rotates through the
    tracks, `steps_per_visit` steps each (or until that track's win rate is good), calling
    on_track(stage, track) first so the caller can switch the race in the game. A stage is
    passed only when EVERY track's rolling win rate reaches the threshold.
    Progress is written to model_dir/progress.json after each stage (see next_stage_index).
    """
    os.makedirs(model_dir, exist_ok=True)
    results: list[StageResult] = []
    for stage in stages:
        if on_stage is not None:
            on_stage(stage)
        start = model.num_timesteps if model is not None else 0
        windows = {t: WinWindow(window) for t in (tracks if tracks else [None])}
        promoted = False
        visit = 0
        while True:
            track = list(windows)[visit % len(windows)]
            visit += 1
            if tracks and on_track is not None:
                on_track(stage, track)
            env = env_factory(stage, track) if tracks else env_factory(stage)
            if model is None:
                model = build_model(env, **(ppo_kwargs or {}))
                start = model.num_timesteps
            else:
                model.set_env(env)
            cb = _StageCallback(windows[track], stage.promote_win_rate, model_dir, checkpoint_every)
            used = model.num_timesteps - start
            budget = max_steps_per_stage - used
            model.learn(total_timesteps=min(steps_per_visit, budget) if tracks else budget,
                        callback=cb, reset_num_timesteps=False)
            env.close()
            promoted = all(w.ready(stage.promote_win_rate) for w in windows.values())
            if promoted or model.num_timesteps - start >= max_steps_per_stage:
                break
        model.save(os.path.join(model_dir, f"stage_{stage.name}.zip"))
        model.save(os.path.join(model_dir, "final.zip"))
        rates = {str(t): w.rate() for t, w in windows.items() if t is not None}
        mean = sum(w.rate() for w in windows.values()) / len(windows)
        results.append(StageResult(stage.name, model.num_timesteps - start, mean, promoted, rates))
        _write_progress(model_dir, results[-1:])
        if not promoted:
            break
    return results
