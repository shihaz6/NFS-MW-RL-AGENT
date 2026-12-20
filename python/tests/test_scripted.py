import numpy as np

from nfsrl.obs import OBS_DIM
from nfsrl.scripted import pure_pursuit


def obs(speed=20.0, herr=0.0, steer=0.0, lat=0.0, curv=(0.0, 0.0, 0.0)):
    o = np.zeros(OBS_DIM, dtype=np.float32)
    o[0], o[1], o[2], o[3] = speed / 100.0, herr, steer, lat
    o[4:7] = curv
    o[7] = o[8] = 6.0
    return o


def test_output_shape_and_bounds():
    for herr in (-3.0, 0.0, 3.0):
        for lat in (-30.0, 0.0, 30.0):
            for speed in (0.0, 30.0, 90.0):
                a = pure_pursuit(obs(speed, herr, 0.0, lat, (0.1, 0.1, 0.1)))
                assert a.shape == (3,) and a.dtype == np.float32 and np.all(np.isfinite(a))
                assert -1 <= a[0] <= 1 and 0 <= a[1] <= 1 and 0 <= a[2] <= 1


def test_steers_back_towards_the_centreline():
    # Positive steer is a right turn (it DECREASES the protocol heading, plugin.md).
    # Pointing left of the track (heading error > 0) needs a right turn.
    assert pure_pursuit(obs(herr=0.2))[0] > 0
    assert pure_pursuit(obs(herr=-0.2))[0] < 0
    # Left of the centreline (lateral > 0) needs a right turn too.
    assert pure_pursuit(obs(lat=3.0))[0] > 0
    assert pure_pursuit(obs(lat=-3.0))[0] < 0


def test_steers_into_a_left_curve_ahead():
    assert pure_pursuit(obs(curv=(0.03, 0.03, 0.03)))[0] < 0  # left curve -> left (negative) steer
    assert pure_pursuit(obs(curv=(-0.03, -0.03, -0.03)))[0] > 0


def test_throttle_lower_before_a_tight_curve():
    straight = pure_pursuit(obs(speed=30.0))
    tight = pure_pursuit(obs(speed=30.0, curv=(0.0, 0.0, 0.08)))
    assert tight[1] < straight[1]


def test_brakes_when_far_too_fast_for_the_curve():
    a = pure_pursuit(obs(speed=60.0, curv=(0.05, 0.05, 0.05)))
    assert a[2] > 0 and a[1] == 0


def test_accelerates_on_a_straight_from_a_standstill():
    a = pure_pursuit(obs(speed=0.0))
    assert a[1] > 0.5 and a[2] == 0


def test_non_finite_observation_is_neutral_not_a_crash():
    o = obs()
    o[1] = np.nan
    a = pure_pursuit(o)
    assert np.all(np.isfinite(a)) and a[1] == 0
