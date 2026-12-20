import os

from dummy_envs import DummyRaceEnv
from nfsrl.train import CURRICULUM, Stage, WinWindow, run_curriculum

SMALL = dict(n_steps=32, batch_size=32, seed=0, policy_kwargs=dict(net_arch=[16, 16]))


def test_curriculum_definition():
    assert [s.name for s in CURRICULUM][:2] == ["solo-1lap", "one-rival"]
    assert CURRICULUM[0].rivals == 0
    assert all(0 < s.promote_win_rate <= 1 for s in CURRICULUM)


def test_win_window_needs_a_full_window():
    w = WinWindow(size=4)
    for _ in range(3):
        w.add(True)
    assert not w.ready(0.8)  # only 3 of 4 episodes seen
    w.add(True)
    assert w.ready(0.8) and w.rate() == 1.0
    w.add(False)  # oldest result falls out of the window
    assert w.rate() == 0.75 and not w.ready(0.8)


def test_promotes_only_after_the_threshold_and_writes_checkpoints(tmp_path):
    stages = [Stage("a", 0, 1, "easy", 0.8), Stage("b", 1, 2, "easy", 0.8)]
    seen = []
    results = run_curriculum(lambda st: DummyRaceEnv(length=30, position=1), str(tmp_path), stages=stages,
                             max_steps_per_stage=2000, checkpoint_every=64, window=3,
                             on_stage=seen.append, ppo_kwargs=SMALL)
    assert [r.name for r in results] == ["a", "b"]
    assert all(r.promoted for r in results)
    assert seen == stages  # the caller is told which race to set up, in order
    names = os.listdir(tmp_path)
    assert any(n.startswith("ckpt_") for n in names)
    assert "final.zip" in names


def test_stops_and_reports_when_a_stage_is_not_passed(tmp_path):
    stages = [Stage("a", 0, 1, "easy", 0.8), Stage("b", 1, 2, "easy", 0.8)]
    results = run_curriculum(lambda st: DummyRaceEnv(length=5, position=3), str(tmp_path), stages=stages,
                             max_steps_per_stage=200, checkpoint_every=10_000, window=3, ppo_kwargs=SMALL)
    assert len(results) == 1 and not results[0].promoted  # never widens the budget or skips ahead
    assert results[0].win_rate == 0.0
    assert "final.zip" in os.listdir(tmp_path)
