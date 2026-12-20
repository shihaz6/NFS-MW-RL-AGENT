"""Record laps while YOU drive (the plugin only streams state; no actions are sent).

  python tools/record_laps.py --out laps.npz --laps 3

Drive clean laps on the line you want the agent to learn. Laps from several
races accumulate in the same file (re-run with the same --out). A lap that is
much shorter or longer than the median is dropped when the track is built.
"""
from __future__ import annotations

import argparse
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))

from nfsrl.client import ConnectionLost, GameClient  # noqa: E402
from nfsrl.record import LapSegmenter, load_laps, save_laps  # noqa: E402


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default="laps.npz")
    ap.add_argument("--laps", type=int, default=3, help="stop after this many NEW laps")
    ap.add_argument("--port", type=int, default=5555)
    args = ap.parse_args()

    laps = load_laps(args.out) if os.path.exists(args.out) else []
    print(f"{len(laps)} lap(s) already in {args.out}")
    seg, new = LapSegmenter(), 0
    client = GameClient(port=args.port, timeout=30.0)
    try:
        while new < args.laps:
            lap = seg.feed(client.recv_latest())
            if lap is not None:
                laps.append(lap)
                new += 1
                save_laps(args.out, laps)
                print(f"lap recorded ({len(lap)} points); {new}/{args.laps} new, {len(laps)} total")
    except KeyboardInterrupt:
        print("stopped")
    except ConnectionLost as e:
        print(f"connection lost: {e}")
        return 1
    finally:
        client.close()
        if laps:
            save_laps(args.out, laps)
    print(f"saved {len(laps)} lap(s) to {args.out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
