import os

from dummy_envs import DummyRaceEnv
from nfsrl.train import CURRICULUM, Stage, WinWindow, load_model, next_stage_index, run_curriculum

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


def test_rotates_tracks_and_needs_every_track_passed(tmp_path):
    stages = [Stage("a", 0, 1, "easy", 0.8)]
    visits, told = [], []
    results = run_curriculum(lambda st, tr: (visits.append(tr), DummyRaceEnv(length=30, position=1))[1],
                             str(tmp_path), stages=stages, tracks=["t1", "t2"], steps_per_visit=200,
                             max_steps_per_stage=2000, checkpoint_every=10_000, window=3,
                             on_track=lambda st, tr: told.append(tr), ppo_kwargs=SMALL)
    assert visits[:2] == ["t1", "t2"]  # rotates in order
    assert told == visits              # the caller is told before each switch
    assert results[0].promoted
    assert set(results[0].track_win_rates) == {"t1", "t2"}
    assert all(r >= 0.8 for r in results[0].track_win_rates.values())


def test_one_failing_track_blocks_promotion(tmp_path):
    stages = [Stage("a", 0, 1, "easy", 0.8), Stage("b", 1, 2, "easy", 0.8)]
    visits = []

    def factory(st, tr):
        visits.append(tr)
        return DummyRaceEnv(length=30, position=1 if tr == "t1" else 3)

    results = run_curriculum(factory, str(tmp_path), stages=stages, tracks=["t1", "t2"],
                             steps_per_visit=100, max_steps_per_stage=700, checkpoint_every=10_000,
                             window=3, ppo_kwargs=SMALL)
    assert len(results) == 1 and not results[0].promoted
    assert visits.count("t2") >= 2 and visits.count("t1") >= 2  # kept rotating, never skipped ahead
    assert results[0].track_win_rates["t1"] == 1.0 and results[0].track_win_rates["t2"] == 0.0


def test_progress_file_and_next_stage_index(tmp_path):
    stages = [Stage("a", 0, 1, "easy", 0.8), Stage("b", 1, 2, "easy", 0.8)]
    assert next_stage_index(str(tmp_path), stages) == 0  # nothing recorded yet
    run_curriculum(lambda st: DummyRaceEnv(length=30, position=1), str(tmp_path), stages=stages[:1],
                   max_steps_per_stage=2000, checkpoint_every=10_000, window=3, ppo_kwargs=SMALL)
    assert next_stage_index(str(tmp_path), stages) == 1  # stage a passed, continue at b
    run_curriculum(lambda st: DummyRaceEnv(length=30, position=3), str(tmp_path), stages=stages[1:],
                   max_steps_per_stage=100, checkpoint_every=10_000, window=3, ppo_kwargs=SMALL)
    assert next_stage_index(str(tmp_path), stages) == 1  # b not passed: retry b


def test_resume_continues_from_a_saved_model(tmp_path):
    stages = [Stage("a", 0, 1, "easy", 0.8)]
    run_curriculum(lambda st: DummyRaceEnv(length=30, position=1), str(tmp_path), stages=stages,
                   max_steps_per_stage=2000, checkpoint_every=10_000, window=3, ppo_kwargs=SMALL)
    model = load_model(str(tmp_path / "final.zip"))
    before = model.num_timesteps
    assert before > 0  # the experience (steps) came back with the weights
    run_curriculum(lambda st: DummyRaceEnv(length=30, position=1), str(tmp_path / "again"), stages=stages,
                   max_steps_per_stage=2000, checkpoint_every=10_000, window=3, model=model)
    assert model.num_timesteps > before
