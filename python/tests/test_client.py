import json
import socket
import threading

import pytest

from nfsrl.client import ConnectionLost, GameClient
from nfsrl.protocol import Car, GameState, encode_state


def make_state(frame=1):
    return GameState(
        frame=frame, t=0.5, player=Car(1.0, 2.0, 3.0, 40.0, 0.25), heading=0.1,
        steer=0.0, collided=False, wrong_way=False, rivals=[Car(5, 6, 7, 30, 0.2)],
        position=1, num_racers=2, lap=0, laps=1, race_state="running",
    )


class FakeServer:
    """One-shot TCP server; `script(conn)` runs in a thread after accept."""

    def __init__(self, script):
        self.sock = socket.socket()
        self.sock.bind(("127.0.0.1", 0))
        self.sock.listen(1)
        self.port = self.sock.getsockname()[1]
        self.received = b""
        self.script = script
        self.done = threading.Event()
        self.thread = threading.Thread(target=self._run, daemon=True)
        self.thread.start()

    def _run(self):
        conn, _ = self.sock.accept()
        try:
            self.script(self, conn)
        finally:
            conn.close()
            self.done.set()

    def close(self):
        self.sock.close()


@pytest.fixture
def servers():
    made = []

    def make(script):
        s = FakeServer(script)
        made.append(s)
        return s

    yield make
    for s in made:
        s.close()


def test_recv_state(servers):
    def script(srv, conn):
        conn.sendall(encode_state(make_state(7)).encode())
        srv.done_wait = conn.recv(1)  # hold open until client closes

    srv = servers(script)
    c = GameClient(port=srv.port, timeout=2.0)
    try:
        s = c.recv_state()
        assert s.frame == 7 and s.player.speed == 40.0
    finally:
        c.close()


def test_recv_state_partial_and_multiple_lines(servers):
    a = encode_state(make_state(1)).encode()
    b = encode_state(make_state(2)).encode()
    data = a + b

    def script(srv, conn):
        conn.sendall(data[:10])
        import time
        time.sleep(0.05)
        conn.sendall(data[10:len(a) + 5])  # rest of a + partial b
        time.sleep(0.05)
        conn.sendall(data[len(a) + 5:])
        conn.recv(1)

    srv = servers(script)
    c = GameClient(port=srv.port, timeout=2.0)
    try:
        assert c.recv_state().frame == 1
        assert c.recv_state().frame == 2
    finally:
        c.close()


def test_send_action_format(servers):
    def script(srv, conn):
        buf = b""
        while buf.count(b"\n") < 3:
            chunk = conn.recv(4096)
            if not chunk:
                break
            buf += chunk
        srv.received = buf

    srv = servers(script)
    c = GameClient(port=srv.port, timeout=2.0)
    c.send_action(0.5, 1.0, 0.0)
    c.reset()
    c.set_timescale(2.0)
    assert srv.done.wait(2.0)
    c.close()
    lines = srv.received.decode().split("\n")
    assert lines[-1] == ""
    assert json.loads(lines[0]) == {"type": "action", "steer": 0.5, "throttle": 1.0, "brake": 0.0}
    assert json.loads(lines[1]) == {"type": "reset"}
    assert json.loads(lines[2]) == {"type": "timescale", "value": 2.0}


def test_connection_lost_raises_ConnectionLost(servers):
    srv = servers(lambda s, conn: None)  # closes immediately -> EOF
    c = GameClient(port=srv.port, timeout=2.0)
    try:
        with pytest.raises(ConnectionLost):
            c.recv_state()
    finally:
        c.close()


def test_eof_mid_line_raises_ConnectionLost(servers):
    def script(srv, conn):
        conn.sendall(b'{"type":"state","fra')

    srv = servers(script)
    c = GameClient(port=srv.port, timeout=2.0)
    try:
        with pytest.raises(ConnectionLost):
            c.recv_state()
    finally:
        c.close()


def test_timeout_raises_ConnectionLost(servers):
    def script(srv, conn):
        conn.recv(1)  # send nothing, hold open

    srv = servers(script)
    c = GameClient(port=srv.port, timeout=0.2)
    try:
        with pytest.raises(ConnectionLost):
            c.recv_state()
    finally:
        c.close()


def test_garbage_line_raises_ConnectionLost(servers):
    def script(srv, conn):
        conn.sendall(b"not json\n")
        conn.recv(1)

    srv = servers(script)
    c = GameClient(port=srv.port, timeout=2.0)
    try:
        with pytest.raises(ConnectionLost):
            c.recv_state()
    finally:
        c.close()


def test_send_after_peer_closed_raises_ConnectionLost(servers):
    srv = servers(lambda s, conn: None)
    c = GameClient(port=srv.port, timeout=2.0)
    assert srv.done.wait(2.0)
    try:
        with pytest.raises(ConnectionLost):
            for _ in range(200):  # first sends may be buffered; RST arrives later
                c.send_action(0, 1, 0)
                import time
                time.sleep(0.01)
    finally:
        c.close()


def test_connect_refused_raises_ConnectionLost():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    with pytest.raises(ConnectionLost):
        GameClient(port=port, timeout=0.5)


def test_drain_discards_buffered_and_pending_frames(servers):
    import time
    go = threading.Event()

    def script(srv, conn):
        conn.sendall((encode_state(make_state(1)) + encode_state(make_state(2))).encode())
        go.wait(5)
        conn.sendall(encode_state(make_state(3)).encode())
        srv.done_wait = srv.done.wait  # keep conn open until client done
        time.sleep(0.5)

    srv = servers(script)
    c = GameClient(port=srv.port, timeout=2.0)
    assert c.recv_state().frame == 1  # frame 2 now sits in the client buffer
    time.sleep(0.2)
    c.drain()
    go.set()
    assert c.recv_state().frame == 3  # frame 2 was discarded
    c.close()


def _frames(*specs):
    """specs: (frame, collided) -> encoded lines."""
    out = b""
    for frame, collided in specs:
        s = make_state(frame)
        s.collided = collided
        out += encode_state(s).encode()
    return out


def test_recv_latest_drains_to_newest_and_ors_collided(servers):
    def script(srv, conn):
        conn.sendall(_frames(*[(i, i == 4) for i in range(1, 11)]))
        conn.recv(1)

    srv = servers(script)
    c = GameClient(port=srv.port, timeout=2.0)
    try:
        import time
        time.sleep(0.2)  # let all ten lines arrive and queue up
        s = c.recv_latest()
        assert s.frame == 10
        assert s.collided is True  # frame 4's collision survives the skipped lines
    finally:
        c.close()


def test_recv_latest_waits_for_min_frame(servers):
    def script(srv, conn):
        conn.sendall(_frames((3, True)))
        import time
        time.sleep(0.2)
        conn.sendall(_frames((6, False)))
        conn.recv(1)

    srv = servers(script)
    c = GameClient(port=srv.port, timeout=2.0)
    try:
        s = c.recv_latest(min_frame=5)
        assert s.frame == 6
        assert s.collided is True  # taken from the skipped frame 3
        # collision was delivered once; it does not repeat on the next frame
    finally:
        c.close()


def test_recv_latest_times_out_as_connection_lost(servers):
    def script(srv, conn):
        conn.sendall(_frames((1, False)))
        conn.recv(1)

    srv = servers(script)
    c = GameClient(port=srv.port, timeout=0.3)
    try:
        with pytest.raises(ConnectionLost):
            c.recv_latest(min_frame=99)
    finally:
        c.close()
