"""TCP client for the game plugin (newline-delimited JSON, plugin is the server)."""
from __future__ import annotations

import dataclasses
import socket

from .protocol import (
    GameState, encode_action, encode_reset, encode_timescale, parse_state,
)


class ConnectionLost(Exception):
    """The link to the game is gone: EOF, timeout, socket error, or garbage."""


class GameClient:
    def __init__(self, host: str = "127.0.0.1", port: int = 5555, timeout: float = 5.0):
        self._timeout = timeout
        self._buf = b""
        self._sock: socket.socket | None = None
        try:
            s = socket.create_connection((host, port), timeout=timeout)
        except OSError as e:  # includes socket.timeout, refused
            raise ConnectionLost(f"cannot connect to {host}:{port}: {e!r}") from e
        s.settimeout(timeout)
        s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self._sock = s

    def _require(self) -> socket.socket:
        if self._sock is None:
            raise ConnectionLost("client is closed")
        return self._sock

    def _send(self, line: str) -> None:
        sock = self._require()
        try:
            sock.sendall(line.encode("utf-8"))
        except OSError as e:
            raise ConnectionLost(f"send failed: {e!r}") from e

    def recv_state(self) -> GameState:
        sock = self._require()
        while b"\n" not in self._buf:
            try:
                chunk = sock.recv(65536)
            except OSError as e:  # socket.timeout is an OSError
                raise ConnectionLost(f"recv failed or timed out: {e!r}") from e
            if not chunk:
                raise ConnectionLost("connection closed by game (EOF)")
            self._buf += chunk
        line, _, self._buf = self._buf.partition(b"\n")
        try:
            return parse_state(line.decode("utf-8"))
        except ValueError as e:  # includes UnicodeDecodeError
            raise ConnectionLost(f"unparseable state line: {e}") from e

    def _consume_lines(self, newest, collided):
        """Parses every complete buffered line; returns (newest state, OR of `collided`)."""
        while b"\n" in self._buf:
            line, _, self._buf = self._buf.partition(b"\n")
            try:
                st = parse_state(line.decode("utf-8"))
            except ValueError as e:
                raise ConnectionLost(f"unparseable state line: {e}") from e
            collided = collided or st.collided
            newest = st
        return newest, collided

    def recv_latest(self, min_frame: int = 0) -> GameState:
        """Newest available state with frame >= min_frame (blocks until one arrives).

        Everything older that is already queued is discarded, so the agent never
        acts on a stale frame. `collided` is OR-ed over every discarded line, so a
        collision seen only in a skipped frame is still reported once.
        """
        sock = self._require()
        newest, collided = self._consume_lines(None, False)
        while newest is None or newest.frame < min_frame:
            try:
                chunk = sock.recv(65536)
            except OSError as e:
                raise ConnectionLost(f"recv failed or timed out: {e!r}") from e
            if not chunk:
                raise ConnectionLost("connection closed by game (EOF)")
            self._buf += chunk
            newest, collided = self._consume_lines(newest, collided)
        try:  # take whatever else is already queued, without waiting
            sock.setblocking(False)
            while True:
                try:
                    chunk = sock.recv(65536)
                except (BlockingIOError, InterruptedError):
                    break
                if not chunk:
                    break
                self._buf += chunk
        except OSError as e:
            raise ConnectionLost(f"recv failed: {e!r}") from e
        finally:
            try:
                sock.settimeout(self._timeout)
            except OSError:
                pass
        newest, collided = self._consume_lines(newest, collided)
        if collided and not newest.collided:
            newest = dataclasses.replace(newest, collided=True)
        return newest

    def drain(self) -> None:
        """Discard buffered and already-received frames (non-blocking).

        Call before sending a reset so pre-reset frames are never read as the
        post-reset state.
        """
        sock = self._require()
        self._buf = b""
        try:
            sock.setblocking(False)
            while True:
                try:
                    chunk = sock.recv(65536)
                except (BlockingIOError, InterruptedError):
                    break
                if not chunk:  # EOF; surfaces on the next recv_state
                    break
        except OSError as e:
            raise ConnectionLost(f"drain failed: {e!r}") from e
        finally:
            try:
                sock.settimeout(self._timeout)
            except OSError:
                pass
        self._buf = b""

    def send_action(self, steer: float, throttle: float, brake: float) -> None:
        self._send(encode_action(steer, throttle, brake))

    def reset(self) -> None:
        self._send(encode_reset())

    def set_timescale(self, v: float) -> None:
        self._send(encode_timescale(v))

    def close(self) -> None:
        s, self._sock = self._sock, None
        if s is not None:
            try:
                s.close()
            except OSError:
                pass
