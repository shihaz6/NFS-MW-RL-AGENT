import math

import numpy as np

from nfsrl.evaluate import EvalResult, evaluate


class ScriptedEnv:
    """Each episode: (finished?, position, finish_time). Steps 3 times then ends."""

    def __init__(self, episodes):
        self.episodes = list(episodes)
        self.i = -1
        self.k = 0
        self.t0 = 100.0

    def reset(self):
        self.i += 1
        self.k = 0
        return np.zeros(20, dtype=np.float32), {"race_state": "running", "t": self.t0}

    def step(self, action):
        finished, pos, dur = self.episodes[self.i]
        self.k += 1
        last = self.k >= 3
        if last and finished:
            info = {"race_state": "finished", "position": pos, "t": self.t0 + dur}
            return np.zeros(20, dtype=np.float32), 0.0, True, False, info
        info = {"race_state": "running", "position": pos, "t": self.t0 + self.k}
        return np.zeros(20, dtype=np.float32), 0.0, False, last, info


def policy(obs):
    return np.zeros(3, dtype=np.float32)


def test_win_rate_counts_first_place_finishes():
    eps = [(True, 1, 60.0)] * 8 + [(True, 2, 70.0)] + [(False, 3, 0.0)]
    r = evaluate(policy, ScriptedEnv(eps), 10)
    assert isinstance(r, EvalResult)
    assert r.win_rate == 0.8
    assert r.finish_rate == 0.9
    assert math.isclose(r.mean_finish_time, (8 * 60.0 + 70.0) / 9)
    assert math.isclose(r.mean_position, (8 * 1 + 2 + 3) / 10)


def test_no_finished_episode_gives_nan_time_and_no_exception():
    r = evaluate(policy, ScriptedEnv([(False, 4, 0.0)] * 3), 3)
    assert r.win_rate == 0.0 and r.finish_rate == 0.0
    assert math.isnan(r.mean_finish_time)


def test_zero_episodes_is_an_error():
    import pytest
    with pytest.raises(ValueError):
        evaluate(policy, ScriptedEnv([]), 0)
