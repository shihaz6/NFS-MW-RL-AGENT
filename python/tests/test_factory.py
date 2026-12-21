import math

import numpy as np
import pytest

from nfsrl.factory import track_from_file
from nfsrl.record import save_laps

R = 100.0


def circle(n, phase=0.0):
    th = np.linspace(0, 2 * np.pi, n, endpoint=False) + phase
    return np.stack([R * np.cos(th), R * np.sin(th)], axis=1)


def test_track_from_laps_file_aligns_and_drops_partial_laps(tmp_path):
    p = tmp_path / "laps.npz"
    laps = [circle(300), circle(280, phase=0.7), circle(300, phase=2.0), circle(300)[:80]]
    save_laps(str(p), laps)
    track = track_from_file(str(p))
    assert abs(track.length - 2 * math.pi * R) < 10.0
    progress, lateral, _ = track.project(R, 0.0)
    assert abs(lateral) < 1.0


def test_no_usable_laps_is_a_clear_error(tmp_path):
    p = tmp_path / "laps.npz"
    save_laps(str(p), [])
    with pytest.raises(ValueError, match="no usable laps"):
        track_from_file(str(p))


def test_missing_file(tmp_path):
    with pytest.raises(FileNotFoundError):
        track_from_file(str(tmp_path / "nope.npz"))


def test_grid_start_lap_does_not_skew_the_track(tmp_path):
    p = tmp_path / "laps.npz"
    good = circle(300)
    grid = circle(300)[:-8]          # starts on the grid: ends well short of its start
    wrong = good * 1.0 + np.array([9.0, 0.0])   # the grid lap's last stretch sits off the line
    wrong = wrong[:-8]
    save_laps(str(p), [wrong, good])
    track = track_from_file(str(p))
    _, lateral, _ = track.project(R, 0.0)
    assert abs(lateral) < 1.0        # centreline is the closed lap only, not an average with the off-line lap
