import math
from dataclasses import replace

import numpy as np
import pytest

from nfsrl.protocol import Car, GameState
from nfsrl.reward import RewardConfig, compute_reward
from nfsrl.track import Track

R = 100.0


def circle(n=360, r=R):
    th = np.linspace(0, 2 * np.pi, n, endpoint=False)
    return np.stack([r * np.cos(th), r * np.sin(th)], axis=1)


@pytest.fixture
def track():
    return Track.from_laps([circle(), circle(n=500)])


def st(track, s_m, **kw):
    th = (s_m % track.length) / track.length * 2 * math.pi
    d = dict(frame=0, t=0.0,
             player=Car(R * math.cos(th), R * math.sin(th), 0.0, 20.0, 0.0),
             heading=0.0, steer=0.0, collided=False, wrong_way=False, rivals=[],
             position=3, num_racers=4, lap=0, laps=1, race_state="running")
    d.update(kw)
    return GameState(**d)


CFG = RewardConfig()


def test_reward_defaults():
    c = RewardConfig()
    assert (c.progress_w, c.position_gain, c.win_bonus) == (10.0, 0.5, 20.0)
    assert (c.collision_pen, c.wrong_way_pen, c.stall_pen) == (0.5, 0.1, 0.05)


def test_reward_forward_progress_positive(track):
    assert compute_reward(st(track, 10), st(track, 12), track, CFG) > 0


def test_reward_reverse_negative(track):
    assert compute_reward(st(track, 12), st(track, 10), track, CFG) < 0


def test_reward_forward_across_seam_positive(track):
    r = compute_reward(st(track, track.length - 1), st(track, 1), track, CFG)
    assert 0 < r < 1.0


def test_reward_gaining_position_adds_position_gain(track):
    a, b = st(track, 10), st(track, 10)
    base = compute_reward(a, b, track, CFG)
    up = compute_reward(a, replace(b, position=2), track, CFG)
    assert up - base == pytest.approx(CFG.position_gain)
    down = compute_reward(a, replace(b, position=4), track, CFG)
    assert down - base == pytest.approx(-CFG.position_gain)


def test_reward_win_bonus_once(track):
    run = st(track, 10, position=1)
    fin = st(track, 10, position=1, race_state="finished")
    assert compute_reward(run, fin, track, CFG) - compute_reward(run, run, track, CFG) \
        == pytest.approx(CFG.win_bonus)
    # already finished: no second bonus
    assert compute_reward(fin, fin, track, CFG) == pytest.approx(compute_reward(run, run, track, CFG))
    # finishing in 2nd: no bonus
    fin2 = st(track, 10, position=2, race_state="finished")
    assert compute_reward(run, fin2, track, CFG) < CFG.win_bonus


def test_reward_collision_penalised(track):
    a = st(track, 10)
    clean = compute_reward(a, st(track, 10), track, CFG)
    hit = compute_reward(a, st(track, 10, collided=True), track, CFG)
    assert clean - hit == pytest.approx(CFG.collision_pen)


def test_reward_wrong_way_and_stall(track):
    a = st(track, 10)
    clean = compute_reward(a, st(track, 10), track, CFG)
    ww = compute_reward(a, st(track, 10, wrong_way=True), track, CFG)
    assert clean - ww == pytest.approx(CFG.wrong_way_pen)
    slow = st(track, 10)
    slow.player.speed = 0.0
    assert clean - compute_reward(a, slow, track, CFG) == pytest.approx(CFG.stall_pen)
