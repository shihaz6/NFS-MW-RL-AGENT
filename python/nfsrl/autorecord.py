"""Always-on lap recorder: watches the game, files every clean-looking lap by track.

TrackBook keeps one laps file per track (track_01.npz, track_02.npz, ...) in a
folder, so several tracks never get mixed into one file (which would break the
length filter in Track.from_laps). run_forever() reconnects whenever the game
(re)starts and steps aside while another tool (train, evaluate, ...) is using
the plugin, which only serves one client at a time.
"""
from __future__ import annotations

import os
import re
import subprocess
import time
from typing import Callable

import numpy as np

from .client import ConnectionLost, GameClient
from .record import LapSegmenter, _length, load_laps, save_laps

SAMPLES = 40
MAX_MEDIAN_DIST = 25.0   # metres: a lap on the same track hugs the reference line
LENGTH_TOL = 0.15        # relative length difference allowed within a track
MIN_LAP_LEN = 300.0      # shorter than this is not a lap (teleports, aborted starts)


def _same_track(lap: np.ndarray, ref: np.ndarray) -> bool:
    ln, lr = _length(lap), _length(ref)
    if lr <= 0 or abs(ln - lr) > LENGTH_TOL * lr:
        return False
    idx = np.linspace(0, len(lap) - 1, SAMPLES).astype(int)
    pts = lap[idx]
    d = np.linalg.norm(pts[:, None, :] - ref[None, :, :], axis=2)
    if float(np.median(d.min(axis=1))) > MAX_MEDIAN_DIST:
        return False
    near = d.argmin(axis=1)
    step = np.diff(near) % len(ref)  # forward motion along the reference, with wrap
    forward = np.mean(step < len(ref) / 2)
    return bool(forward >= 0.8)      # same road driven the other way is a different track


class TrackBook:
    def __init__(self, folder: str):
        self.folder = folder
        os.makedirs(folder, exist_ok=True)

    def files(self) -> list[str]:
        names = [n for n in os.listdir(self.folder) if re.fullmatch(r"track_\d+\.npz", n)]
        return [os.path.join(self.folder, n) for n in sorted(names)]

    def add(self, lap: np.ndarray) -> str | None:
        """Stores the lap with its track's laps; returns the file, or None if rejected."""
        if len(lap) < 2 or _length(lap) < MIN_LAP_LEN:
            return None
        for path in self.files():
            laps = load_laps(path)
            if _same_track(lap, laps[0]):
                laps.append(lap)
                save_laps(path, laps)
                return path
        path = os.path.join(self.folder, f"track_{len(self.files()) + 1:02d}.npz")
        save_laps(path, [lap])
        return path

    def summary(self) -> list[tuple[str, int, float]]:
        out = []
        for p in self.files():
            laps = load_laps(p)
            out.append((p, len(laps), float(np.median([_length(l) for l in laps]))))
        return out


def other_client_connected(port: int) -> bool:
    """True if some process holds an established connection to the plugin's port."""
    try:
        txt = subprocess.run(["netstat", "-ano", "-p", "TCP"], capture_output=True, text=True,
                             timeout=10, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0)).stdout
    except (OSError, subprocess.SubprocessError):
        return False
    pat = re.compile(rf"127\.0\.0\.1:{port}\s+127\.0\.0\.1:\d+\s+ESTABLISHED")
    return any(pat.search(line) for line in txt.splitlines())


def record_session(client, book: TrackBook, log: Callable[[str], None]) -> None:
    """Records until the connection drops (raises ConnectionLost)."""
    seg = LapSegmenter()
    while True:
        lap = seg.feed(client.recv_latest())
        if lap is not None:
            path = book.add(lap)
            if path:
                log(f"lap saved ({len(lap)} points, {_length(lap):.0f} m) -> {os.path.basename(path)}")
            else:
                log(f"lap ignored (too short: {_length(lap):.0f} m)")


def run_forever(book: TrackBook, port: int = 5555, log: Callable[[str], None] = print,
                connect: Callable[..., object] = GameClient,
                busy: Callable[[int], bool] = other_client_connected,
                sleep: Callable[[float], None] = time.sleep,
                should_stop: Callable[[], bool] = lambda: False) -> None:
    announced = None
    while not should_stop():
        if busy(port):
            if announced != "busy":
                log("another tool is connected to the game; waiting")
                announced = "busy"
            sleep(5)
            continue
        try:
            client = connect(port=port, timeout=30.0)
        except ConnectionLost:
            if announced != "down":
                log("game not reachable; waiting for it")
                announced = "down"
            sleep(5)
            continue
        announced = None
        log("connected to game; recording")
        try:
            record_session(client, book, log)
        except ConnectionLost as e:
            log(f"connection ended: {e}")
        finally:
            client.close()
        sleep(3)
