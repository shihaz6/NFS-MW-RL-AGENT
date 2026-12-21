"""Evaluate a trained checkpoint (or the scripted driver) against the live game; one episode is a demo.

  python tools/evaluate.py --laps laps.npz --model runs/run1/final.zip --episodes 20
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


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--laps", default="laps.npz")
    ap.add_argument("--model", required=True)
    ap.add_argument("--episodes", type=int, default=1)
    ap.add_argument("--timescale", type=float, default=1.0)
    ap.add_argument("--frame-skip", type=int, default=2)
    ap.add_argument("--port", type=int, default=5555)
    args = ap.parse_args()
    from stable_baselines3 import PPO
    model = PPO.load(args.model, device="cpu")
    env = make_env(args.laps, port=args.port, scaled=True, timescale=args.timescale,
                   frame_skip=args.frame_skip)
    try:
        result = evaluate(lambda o: model.predict(o, deterministic=True)[0], env, args.episodes)
    except NfsEnvError as e:
        print(f"environment error: {e}")
        return 1
    finally:
        env.close()
    print(result)
    return 0


if __name__ == "__main__":
    with keep_game_focused():  # the game idles (no frames) unless its window has focus
        sys.exit(main())
