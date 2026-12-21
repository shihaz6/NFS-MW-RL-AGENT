import math

import numpy as np
import pytest

from nfsrl.protocol import Car, GameState
from nfsrl.record import LapSegmenter, align_laps, drop_unclosed, filter_laps, load_laps, save_laps

R = 100.0


def state(s_m, lap, race_state="running", frame=0):
    th = s_m / R
    return GameState(frame=frame, t=frame / 60, player=Car(R * math.cos(th), R * math.sin(th), 0.0, 30.0, 0.0),
                     heading=0.0, steer=0.0, collided=False, wrong_way=False, rivals=[], position=1,
                     num_racers=1, lap=lap, laps=3, race_state=race_state)


def drive(seg, laps, start=0.0, per_lap=2 * math.pi * R, step=2.0):
    done = []
    s = start
    for lap in range(laps):
        end = s + per_lap
        while s < end:
            r = seg.feed(state(s, lap))
            done += [r] if r is not None else []
            s += step
    return done


def test_segments_by_lap_counter():
    seg = LapSegmenter()
    done = []
    s = 0.0
    for lap in range(3):  # lap counter 0,1,2 ...
        for i in range(320):
            r = seg.feed(state(s, lap))
            if r is not None:
                done.append(r)
            s += 2.0
    r = seg.feed(state(s, 3))  # crossing into lap 3 closes lap 2
    if r is not None:
        done.append(r)
    assert len(done) == 3
    for lap in done:
        assert lap.ndim == 2 and lap.shape[1] == 2 and len(lap) > 50


def test_ignores_non_running_and_drops_partial_laps():
    seg = LapSegmenter()
    for i in range(100):
        seg.feed(state(i * 2.0, 0, race_state="countdown"))  # not driving yet
    for i in range(100):
        seg.feed(state(i * 2.0, 0))
    seg.feed(state(0.0, 0, race_state="loading"))  # race abandoned: partial lap discarded
    assert seg.feed(state(10.0, 1)) is None  # no lap to close


def test_finished_closes_the_last_lap():
    seg = LapSegmenter()
    for i in range(320):
        seg.feed(state(i * 2.0, 0))
    last = seg.feed(state(640.0, 0, race_state="finished"))
    assert last is not None and len(last) > 50


def test_points_are_thinned_to_about_one_metre():
    seg = LapSegmenter(min_spacing=1.0)
    for i in range(1000):
        seg.feed(state(i * 0.05, 0))  # 5 cm moves
    seg.feed(state(60.0, 1))
    lap = seg.feed(state(61.0, 1)) or seg.feed(state(0.0, 2))
    # at most one point per metre over ~50 m
    assert lap is None or len(lap) < 80


def test_align_rotates_laps_to_a_common_start():
    th = np.linspace(0, 2 * np.pi, 200, endpoint=False)
    base = np.stack([R * np.cos(th), R * np.sin(th)], axis=1)
    shifted = np.roll(base, 57, axis=0)
    out = align_laps([base, shifted])
    assert np.linalg.norm(out[1][0] - out[0][0]) < 2 * math.pi * R / 200 + 1e-6


def test_filter_laps_drops_outliers_by_length():
    th = np.linspace(0, 2 * np.pi, 200, endpoint=False)
    good = np.stack([R * np.cos(th), R * np.sin(th)], axis=1)
    short = good[:60]
    kept = filter_laps([good, good * 1.02, short])
    assert len(kept) == 2


def test_filter_laps_of_nothing():
    assert filter_laps([]) == []


def test_save_and_load_roundtrip(tmp_path):
    laps = [np.random.rand(10, 2), np.random.rand(12, 2)]
    p = tmp_path / "laps.npz"
    save_laps(str(p), laps)
    back = load_laps(str(p))
    assert len(back) == 2 and np.allclose(back[0], laps[0]) and np.allclose(back[1], laps[1])


def test_load_missing_file_is_a_clear_error(tmp_path):
    with pytest.raises(FileNotFoundError):
        load_laps(str(tmp_path / "nope.npz"))


def test_drop_unclosed_removes_grid_start_lap():
    th = np.linspace(0, 2 * np.pi, 300, endpoint=False)
    closed = np.stack([R * np.cos(th), R * np.sin(th)], axis=1)
    grid = closed[:-22]  # ends well short of where it began
    kept = drop_unclosed([grid, closed])
    assert len(kept) == 1 and kept[0] is closed


def test_drop_unclosed_keeps_all_when_none_close():
    th = np.linspace(0, 2 * np.pi, 300, endpoint=False)
    a = np.stack([R * np.cos(th), R * np.sin(th)], axis=1)[:-30]
    assert len(drop_unclosed([a, a.copy()])) == 2
    assert drop_unclosed([]) == []
