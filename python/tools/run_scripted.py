"""Drive with the scripted baseline to check the whole pipeline against the live game.

  python tools/run_scripted.py --laps laps.npz [--episodes 1] [--timescale 1]

Start a race first (it must be at or past GO; the env resets the race itself).
Prints progress every few seconds and a summary per episode.
"""
from __future__ import annotations

import argparse
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))

from nfsrl.env import NfsEnvError  # noqa: E402
from nfsrl.evaluate import evaluate  # noqa: E402
from nfsrl.factory import make_env  # noqa: E402
from nfsrl.focus import keep_game_focused  # noqa: E402
from nfsrl.scripted import pure_pursuit  # noqa: E402


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--laps", default="laps.npz")
    ap.add_argument("--episodes", type=int, default=1)
    ap.add_argument("--timescale", type=float, default=1.0)
    ap.add_argument("--port", type=int, default=5555)
    ap.add_argument("--max-steps", type=int, default=20000)
    ap.add_argument("--no-restart", action="store_true",
                    help="drive the race that is already running; send no restart command")
    args = ap.parse_args()
    try:
        env = make_env(args.laps, port=args.port, scaled=False, timescale=args.timescale,
                       max_steps=args.max_steps)
    except Exception as e:  # noqa: BLE001 - tell the user what to fix, no traceback
        print(f"cannot start: {e}")
        return 1
    try:
        result = evaluate(pure_pursuit, env, args.episodes, restart=not args.no_restart)
    except NfsEnvError as e:
        print(f"environment error: {e}")
        return 1
    except KeyboardInterrupt:
        print("stopped")
        return 1
    finally:
        env.close()
    print(result)
    return 0


if __name__ == "__main__":
    with keep_game_focused():  # the game idles (no frames) unless its window has focus
        sys.exit(main())
