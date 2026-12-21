import numpy as np
import pytest

from nfsrl.autorecord import TrackBook, run_forever
from nfsrl.client import ConnectionLost
from nfsrl.protocol import Car, GameState


def circle(r, n=200, start=0.0, cx=0.0, cy=0.0, sign=1):
    a = start + sign * np.linspace(0, 2 * np.pi, n, endpoint=False)
    return np.stack([cx + r * np.cos(a), cy + r * np.sin(a)], axis=1)


def test_same_track_grouped_and_other_split(tmp_path):
    b = TrackBook(str(tmp_path))
    f1 = b.add(circle(100))
    f2 = b.add(circle(100.5, start=0.4))      # same loop, different start point
    f3 = b.add(circle(180, cx=2000))          # another track
    assert f1 == f2 != f3
    rows = b.summary()
    assert [r[1] for r in rows] == [2, 1]


def test_reverse_direction_is_a_different_track(tmp_path):
    b = TrackBook(str(tmp_path))
    assert b.add(circle(100)) != b.add(circle(100, sign=-1))


def test_tiny_lap_rejected(tmp_path):
    assert TrackBook(str(tmp_path)).add(circle(5, n=60)) is None


def st(lap, x, y, rs="running"):
    return GameState(frame=0, t=0.0, player=Car(x, y, 0.0, 30.0, 0.0), heading=0.0, steer=0.0,
                     collided=False, wrong_way=False, lap=lap, laps=3, race_state=rs)


class FakeClient:
    def __init__(self, states):
        self.states, self.closed = list(states), False

    def recv_latest(self, min_frame=0):
        if not self.states:
            raise ConnectionLost("eof")
        return self.states.pop(0)

    def close(self):
        self.closed = True


def lap_states(lap):
    return [st(lap, 100 * np.cos(a), 100 * np.sin(a))
            for a in np.linspace(0, 2 * np.pi, 300, endpoint=False)]


def test_run_forever_records_waits_and_reconnects(tmp_path):
    book = TrackBook(str(tmp_path))
    clients = [None, FakeClient(lap_states(0) + lap_states(1) + [st(2, 100, 0)])]
    busy_seq = iter([True, False, False, False])
    stop = {"n": 0}

    def connect(port, timeout):
        c = clients.pop(0)
        if c is None:
            raise ConnectionLost("down")
        return c

    def should_stop():
        stop["n"] += 1
        return stop["n"] > 4 or not clients and stop["n"] > 3

    logs = []
    run_forever(book, log=logs.append, connect=connect, busy=lambda p: next(busy_seq),
                sleep=lambda s: None, should_stop=should_stop)
    assert len(book.files()) == 1
    assert any("waiting" in m for m in logs) and any("lap saved" in m for m in logs)
