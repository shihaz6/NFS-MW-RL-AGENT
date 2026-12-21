"""Always-on lap recorder (started at logon by tools\\install_autorecord.ps1).

  python tools/auto_record.py                 # run forever, laps -> recordings\\track_NN.npz
  python tools/auto_record.py --status        # list what has been recorded

It waits for the game, records every lap you drive, files laps by track, and
steps aside while train/evaluate/run_scripted use the game. Output of a track
file goes straight into training:  tools\\train.py --laps recordings\\track_01.npz ...
"""
from __future__ import annotations

import argparse
import datetime
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))

from nfsrl.autorecord import TrackBook, run_forever  # noqa: E402

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--dir", default=os.path.join(ROOT, "recordings"))
    ap.add_argument("--port", type=int, default=5555)
    ap.add_argument("--status", action="store_true")
    args = ap.parse_args()
    book = TrackBook(args.dir)

    if args.status:
        rows = book.summary()
        if not rows:
            print("nothing recorded yet")
        for p, n, ln in rows:
            print(f"{p}: {n} lap(s), about {ln:.0f} m")
        return 0

    logf = open(os.path.join(args.dir, "auto_record.log"), "a", buffering=1, encoding="utf-8")

    def log(msg: str) -> None:
        line = f"{datetime.datetime.now():%Y-%m-%d %H:%M:%S} {msg}"
        logf.write(line + "\n")
        if sys.stdout:
            print(line)

    log("auto recorder started")
    try:
        run_forever(book, port=args.port, log=log)
    except KeyboardInterrupt:
        log("stopped")
    return 0


if __name__ == "__main__":
    sys.exit(main())
