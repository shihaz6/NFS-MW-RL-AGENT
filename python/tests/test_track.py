import math

import numpy as np
import pytest

from nfsrl.track import Track

R = 100.0


def circle(n=360, r=R, phase=0.0, noise=0.0, seed=0):
    th = phase + np.linspace(0, 2 * np.pi, n, endpoint=False)
    pts = np.stack([r * np.cos(th), r * np.sin(th)], axis=1)
    if noise:
        pts = pts + np.random.default_rng(seed).normal(0, noise, pts.shape)
    return pts


@pytest.fixture
def track():
    return Track.from_laps([circle(), circle(n=500)])


def test_curvature_circle(track):
    for p in (0.0, 0.3, 0.77, 0.99):
        k = track.curvature_ahead(p)
        assert k.shape == (3,)
        np.testing.assert_allclose(k, 0.01, rtol=0.05)


def test_project_on_circle(track):
    prev = -1.0
    for deg in range(5, 355, 10):
        th = math.radians(deg)
        p, lat, hd = track.project(R * math.cos(th), R * math.sin(th))
        assert abs(lat) < 0.1
        assert p > prev
        prev = p
        assert p == pytest.approx(deg / 360.0, abs=0.01)
        # CCW tangent heading = theta + 90deg
        d = (hd - (th + math.pi / 2) + math.pi) % (2 * math.pi) - math.pi
        assert abs(d) < 0.05


def test_project_lateral_offset(track):
    th = math.radians(100)
    _, lat, _ = track.project((R + 3) * math.cos(th), (R + 3) * math.sin(th))
    assert abs(lat) == pytest.approx(3.0, abs=0.1)
    _, lat_in, _ = track.project((R - 3) * math.cos(th), (R - 3) * math.sin(th))
    assert lat_in == pytest.approx(-lat, abs=0.2)


def test_progress_wraps_at_seam(track):
    # point just after the start (angle 0, slightly forward) -> ~0, never 1.0
    th = math.radians(0.05)
    p, _, _ = track.project(R * math.cos(th), R * math.sin(th))
    assert 0.0 <= p < 0.01
    # point just before the start -> ~1 but strictly < 1
    th = math.radians(-0.05)
    p, _, _ = track.project(R * math.cos(th), R * math.sin(th))
    assert 0.99 < p < 1.0
    # exactly at start
    p, _, _ = track.project(R, 0.0)
    assert 0.0 <= p < 1.0
    assert p < 0.01 or p > 0.99


def test_progress_always_below_one(track):
    for deg in np.linspace(-1, 1, 201):
        th = math.radians(deg)
        p, _, _ = track.project(R * math.cos(th), R * math.sin(th))
        assert 0.0 <= p < 1.0


def test_edge_distances():
    t = Track.from_laps([circle(noise=0.0), circle(r=R + 2), circle(r=R - 2)])
    left, right = t.edge_distances(0.25, 0.0)
    assert left >= 0 and right >= 0
    assert left + right == pytest.approx(2 * (left + right) / 2)
    assert left == pytest.approx(right, abs=0.5)
    assert 1.0 < left < 4.0
    # moving toward one side shrinks that side, grows the other
    l2, r2 = t.edge_distances(0.25, 1.0)
    assert l2 < left and r2 > right
    assert l2 + r2 == pytest.approx(left + right, abs=1e-6)


def test_nonfinite_inputs_rejected(track):
    for bad in (float("nan"), float("inf"), -float("inf")):
        with pytest.raises(ValueError):
            track.project(bad, 0.0)
        with pytest.raises(ValueError):
            track.project(0.0, bad)
        with pytest.raises(ValueError):
            track.curvature_ahead(bad)
        with pytest.raises(ValueError):
            track.edge_distances(bad, 0.0)
        with pytest.raises(ValueError):
            track.edge_distances(0.5, bad)
    with pytest.raises(ValueError):
        track.curvature_ahead(0.5, distances=(10, float("nan")))


def test_from_laps_rejects_bad_data():
    with pytest.raises(ValueError):
        Track.from_laps([])
    bad = circle()
    bad[3, 0] = float("nan")
    with pytest.raises(ValueError):
        Track.from_laps([bad])
    with pytest.raises(ValueError):
        Track.from_laps([np.zeros((2, 2))])
    with pytest.raises(ValueError):
        Track.from_laps([np.zeros((10, 3))])
    with pytest.raises(ValueError):
        Track.from_laps([np.zeros((10, 2))])  # zero length


def test_curvature_is_stable_with_driver_wobble():
    rng = np.random.default_rng(0)
    th = np.linspace(0, 2 * np.pi, 600, endpoint=False)
    r = 100.0 + rng.normal(0.0, 0.2, th.shape)       # 0.2 m wobble around a 100 m circle
    lap = np.stack([r * np.cos(th), r * np.sin(th)], axis=1)
    t = Track.from_laps([lap])
    c = np.array([t.curvature_ahead(p)[0] for p in np.linspace(0, 1, 300, endpoint=False)])
    assert np.all(np.abs(c - 0.01) < 0.006)          # no spikes or sign flips from the wobble
