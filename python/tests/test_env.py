import math

import numpy as np
import pytest

from nfsrl.client import ConnectionLost
from nfsrl.env import NfsEnv, NfsEnvError
from nfsrl.protocol import Car, GameState
from nfsrl.track import Track

R = 100.0


def circle(n=360, r=R):
    th = np.linspace(0, 2 * np.pi, n, endpoint=False)
    return np.stack([r * np.cos(th), r * np.sin(th)], axis=1)


@pytest.fixture
def track():
    return Track.from_laps([circle(), circle(n=500)])


def st(track, s_m=10.0, race_state="running", **kw):
    th = (s_m % track.length) / track.length * 2 * math.pi
    d = dict(frame=0, t=0.0,
             player=Car(R * math.cos(th), R * math.sin(th), 0.0, 20.0, 0.0),
             heading=math.pi / 2, steer=0.0, collided=False, wrong_way=False,
             rivals=[], position=1, num_racers=2, lap=0, laps=1,
             race_state=race_state)
    d.update(kw)
    return GameState(**d)


class FakeClient:
    def __init__(self, states, then=None):
        self.states = list(states)
        self.then = then  # callable returning a state once script is exhausted
        self.actions = []
        self.min_frames = []
        self.resets = 0

    def drain(self):
        pass

    def recv_state(self):
        if self.states:
            s = self.states.pop(0)
            if isinstance(s, Exception):
                raise s
            return s
        if self.then:
            return self.then()
        raise ConnectionLost("eof")

    def recv_latest(self, min_frame=0):
        self.min_frames.append(min_frame)
        return self.recv_state()

    def send_action(self, steer, throttle, brake):
        self.actions.append((steer, throttle, brake))

    def reset(self):
        self.resets += 1

    def set_timescale(self, v):
        pass

    def close(self):
        pass


A = np.array([0.0, 1.0, 0.0], dtype=np.float32)


def test_spaces(track):
    env = NfsEnv(FakeClient([]), track)
    assert env.observation_space.shape == (20,)
    assert env.action_space.shape == (3,)
    np.testing.assert_array_equal(env.action_space.low, [-1, 0, 0])
    np.testing.assert_array_equal(env.action_space.high, [1, 1, 1])


def test_env_reset_waits_for_running(track):
    c = FakeClient([st(track, race_state="loading"), st(track, race_state="countdown"),
                    st(track, race_state="countdown"), st(track, race_state="running")])
    env = NfsEnv(c, track)
    obs, info = env.reset()
    assert c.resets == 1
    assert c.states == []
    assert obs.shape == (20,)


def test_env_reset_times_out(track):
    t = [0.0]

    def clock():
        t[0] += 10.0
        return t[0]

    c = FakeClient([], then=lambda: st(track, race_state="loading"))
    env = NfsEnv(c, track, clock=clock)
    with pytest.raises(NfsEnvError, match="running"):
        env.reset()


def test_env_reset_connection_lost(track):
    env = NfsEnv(FakeClient([ConnectionLost("boom")]), track)
    with pytest.raises(NfsEnvError, match="connection"):
        env.reset()


def test_env_terminates_on_finish(track):
    c = FakeClient([st(track), st(track, 12), st(track, 14, race_state="finished")])
    env = NfsEnv(c, track)
    env.reset()
    _, _, term, trunc, _ = env.step(A)
    assert not term and not trunc
    _, r, term, trunc, _ = env.step(A)
    assert term and not trunc
    assert c.actions[0] == (0.0, 1.0, 0.0)
    with pytest.raises(NfsEnvError, match="reset"):
        env.step(A)  # must not keep stepping after the episode ended


def test_env_win_bonus_in_step(track):
    c = FakeClient([st(track), st(track, 10, race_state="finished", position=1)])
    env = NfsEnv(c, track)
    env.reset()
    _, r, term, _, _ = env.step(A)
    assert term and r > 15.0


def test_env_truncates_at_max_steps(track):
    c = FakeClient([st(track)], then=lambda: st(track, 11))
    env = NfsEnv(c, track, max_steps=3)
    env.reset()
    flags = [env.step(A)[2:4] for _ in range(3)]
    assert flags[0] == (False, False) and flags[1] == (False, False)
    assert flags[2] == (False, True)


def test_env_nan_state_is_clear_error(track):
    bad = st(track, 12)
    bad.player.speed = float("nan")
    env = NfsEnv(FakeClient([st(track), bad]), track)
    env.reset()
    with pytest.raises(NfsEnvError, match="non-finite|finite"):
        env.step(A)


def test_env_step_connection_lost(track):
    env = NfsEnv(FakeClient([st(track)]), track)
    env.reset()
    with pytest.raises(NfsEnvError, match="connection"):
        env.step(A)


class StaleClient(FakeClient):
    """Frames buffered before the reset command are discarded by drain()."""

    def __init__(self, stale, fresh):
        super().__init__(fresh)
        self.stale = list(stale)

    def drain(self):
        self.stale.clear()

    def recv_state(self):
        if self.stale:
            return self.stale.pop(0)
        return super().recv_state()


def test_env_reset_ignores_stale_buffered_frames(track):
    far = track.length / 2  # half a lap away from the post-reset start
    stale = [st(track, far, frame=7, position=2), st(track, far + 1, frame=8, position=2)]
    fresh = [st(track, 0.0, frame=100), st(track, 1.0, frame=101)]
    env = NfsEnv(StaleClient(stale, fresh), track)
    obs, _ = env.reset()
    assert obs[18] == pytest.approx(0.5)  # position 1/2 from the fresh frame, not stale
    _, r, _, _, _ = env.step(A)
    assert abs(r) < 2.0  # ~1 m of progress, not a half-lap jump


def _prime(track):
    """Env that already ran one episode: last seen frame=50, t=5.0."""
    c = FakeClient([st(track, 10, frame=49, t=4.9), st(track, 11, frame=50, t=5.0)])
    env = NfsEnv(c, track)
    env.reset()
    env.step(A)
    return env, c


def test_env_reset_skips_stale_running_frames_delivered_after_reset(track):
    env, c = _prime(track)
    far = track.length / 2
    c.states = [
        st(track, far, frame=51, t=5.1, position=1),          # stale, pre-reset, running
        st(track, far + 1, frame=52, t=5.2, position=1),      # stale, pre-reset, running
        st(track, 0.0, race_state="countdown", frame=1, t=0.0, position=2),
        st(track, 0.0, frame=2, t=0.1, position=2),            # fresh start
        st(track, 1.0, frame=3, t=0.2, position=2),
    ]
    obs, _ = env.reset()
    assert obs[18] == pytest.approx(1.0)  # position 2/2 from the fresh frame
    _, r, _, _, _ = env.step(A)
    assert abs(r) < 2.0  # ~1 m, not a half-lap jump


def test_env_reset_accepts_running_when_time_goes_backwards(track):
    env, c = _prime(track)
    c.states = [st(track, 0.0, frame=2, t=0.1, position=2)]  # no countdown seen
    obs, _ = env.reset()
    assert obs[18] == pytest.approx(1.0)


def test_env_reset_times_out_if_only_stale_running_frames(track):
    env, c = _prime(track)
    t = [0.0]

    def clock():
        t[0] += 10.0
        return t[0]

    env._clock = clock
    n = [51]

    def stale():
        n[0] += 1
        return st(track, 10, frame=n[0], t=n[0] / 10)

    c.then = stale
    with pytest.raises(NfsEnvError, match="running"):
        env.reset()


def test_env_steps_on_newest_frame_with_frame_skip(track):
    first = st(track, 10.0, frame=100)
    nxt = [st(track, 11.0 + i, frame=100 + 3 * (i + 1)) for i in range(2)]
    client = FakeClient([first, *nxt])
    env = NfsEnv(client, track, frame_skip=3)
    env.reset()
    env.step([0.0, 1.0, 0.0])
    env.step([0.0, 1.0, 0.0])
    # each step asks for a frame at least frame_skip newer than the last one it saw
    assert client.min_frames == [103, 106]


def test_env_info_carries_sim_time(track):
    client = FakeClient([st(track, 10.0, t=5.0), st(track, 11.0, t=5.5)])
    env = NfsEnv(client, track)
    _, info = env.reset()
    assert info["t"] == 5.0
    _, _, _, _, info = env.step([0.0, 1.0, 0.0])
    assert info["t"] == 5.5


def test_env_reset_without_restart_sends_no_reset_and_takes_running_frame(track):
    c = FakeClient([st(track, 7, race_state="running")])
    env = NfsEnv(c, track)
    env._last_seen = (100, 5.0)          # a later frame number than the first running frame
    obs, info = env.reset(options={"restart": False})
    assert c.resets == 0
    assert info["race_state"] == "running"
    assert obs.shape == (20,)
