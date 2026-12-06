import math

import numpy as np
import pytest

from nfsrl.obs import OBS_DIM, build_obs
from nfsrl.protocol import Car, GameState
from nfsrl.track import Track

R = 100.0


def circle(n=360, r=R):
    th = np.linspace(0, 2 * np.pi, n, endpoint=False)
    return np.stack([r * np.cos(th), r * np.sin(th)], axis=1)


@pytest.fixture
def track():
    return Track.from_laps([circle(), circle(n=500)])


def car_at(track, s_m, lateral=0.0, speed=10.0):
    """Car on the circle at arc length s_m (metres, wraps), offset left by lateral."""
    th = (s_m % track.length) / track.length * 2 * math.pi
    r = R - lateral  # left of CCW travel is toward the centre
    return Car(x=r * math.cos(th), y=r * math.sin(th), z=0.0, speed=speed, progress=0.0)


def make_state(track, rivals=(), **kw):
    d = dict(frame=1, t=0.0, player=car_at(track, 50.0, speed=30.0),
             heading=math.pi / 2, steer=0.2, collided=False, wrong_way=False,
             rivals=list(rivals), position=2, num_racers=4, lap=1, laps=3,
             race_state="running")
    d.update(kw)
    return GameState(**d)


def test_obs_shape_and_dtype(track):
    o = build_obs(make_state(track), track)
    assert OBS_DIM == 20
    assert o.shape == (20,)
    assert o.dtype == np.float32
    assert o[0] == pytest.approx(0.3)  # speed/100
    assert o[2] == pytest.approx(0.2)  # steer
    assert o[18] == pytest.approx(0.5)  # position/num_racers
    assert o[19] == pytest.approx(1 / 3)  # lap/laps


def test_obs_pads_missing_rivals(track):
    o = build_obs(make_state(track, rivals=[]), track)
    assert np.all(o[9:18] == 0.0)


def test_obs_rivals_nearest_first_and_padded(track):
    me = 50.0
    rivals = [car_at(track, me + 80), car_at(track, me + 5), car_at(track, me - 20)]
    o = build_obs(make_state(track, rivals=rivals), track)
    rel = o[[9, 12, 15]] * 100.0
    np.testing.assert_allclose(rel, [5.0, -20.0, 80.0], atol=1.0)
    # one rival -> remaining slots zero
    o1 = build_obs(make_state(track, rivals=[car_at(track, me + 5)]), track)
    assert np.all(o1[12:18] == 0.0)


def test_obs_relative_progress_wraps_across_seam(track):
    me = car_at(track, 3.0)  # just past the start line
    rival = car_at(track, track.length - 4.0)  # just behind it
    o = build_obs(make_state(track, player=me, rivals=[rival]), track)
    assert o[9] * 100.0 == pytest.approx(-7.0, abs=1.0)
    # and the mirror image: rival just ahead across the seam
    o2 = build_obs(make_state(track, player=rival, rivals=[me]), track)
    assert o2[9] * 100.0 == pytest.approx(7.0, abs=1.0)


def test_obs_more_than_three_rivals_keeps_nearest(track):
    rivals = [car_at(track, 50 + d) for d in (200, 10, -30, 90, 3)]
    o = build_obs(make_state(track, rivals=rivals), track)
    np.testing.assert_allclose(o[[9, 12, 15]] * 100.0, [3.0, 10.0, -30.0], atol=1.0)


@pytest.mark.parametrize("field", ["speed", "heading", "steer", "x", "rival_x"])
@pytest.mark.parametrize("bad", [float("nan"), float("inf")])
def test_obs_rejects_nan(track, field, bad):
    s = make_state(track, rivals=[car_at(track, 60)])
    if field in ("speed", "x"):
        setattr(s.player, field, bad)
    elif field == "rival_x":
        s.rivals[0].x = bad
    else:
        setattr(s, field, bad)
    with pytest.raises(ValueError):
        build_obs(s, track)
