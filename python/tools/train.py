"""Train the agent against the live game: scripted demos -> behaviour cloning -> PPO curriculum.

  one track:    python tools/train.py --laps laps_a.npz --out runs/run1 --timescale 4
  several:      python tools/train.py --laps laps_a.npz laps_b.npz laps_c.npz --out runs/run1
  continue:     python tools/train.py --laps laps_a.npz laps_b.npz --out runs/run1 --resume

With several tracks the run rotates through them; each switch pauses and asks you to set
up that track in the game menus (rivals, laps and difficulty come from the stage). A stage is
passed only when every track reaches the win-rate threshold. --resume loads
<out>/final.zip (weights, optimiser and step count) and continues at the first stage not yet
passed, so what the agent learned carries over between sessions.
"""
from __future__ import annotations

import argparse
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))

from nfsrl.bc import behaviour_clone, collect_demos  # noqa: E402
from nfsrl.env import NfsEnvError  # noqa: E402
from nfsrl.factory import make_env  # noqa: E402
from nfsrl.focus import keep_game_focused  # noqa: E402
from nfsrl.scripted import pure_pursuit  # noqa: E402
from nfsrl.train import (CURRICULUM, build_model, load_model, next_stage_index,  # noqa: E402
                         run_curriculum)

import numpy as np  # noqa: E402


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--laps", nargs="+", default=["laps.npz"], help="one recorded-laps file per track")
    ap.add_argument("--out", default="runs/run1")
    ap.add_argument("--resume", action="store_true", help="continue from <out>/final.zip")
    ap.add_argument("--timescale", type=float, default=1.0, help="1..4 (the plugin clamps it)")
    ap.add_argument("--frame-skip", type=int, default=2)
    ap.add_argument("--bc-steps", type=int, default=6000, help="scripted-driver demo steps in total (0 = skip BC)")
    ap.add_argument("--bc-epochs", type=int, default=40)
    ap.add_argument("--max-steps-per-stage", type=int, default=300_000)
    ap.add_argument("--steps-per-visit", type=int, default=50_000, help="steps on a track before rotating")
    ap.add_argument("--window", type=int, default=20)
    ap.add_argument("--stages", type=int, default=len(CURRICULUM), help="run the curriculum up to this stage")
    ap.add_argument("--port", type=int, default=5555)
    args = ap.parse_args()
    os.makedirs(args.out, exist_ok=True)
    tracks = args.laps if len(args.laps) > 1 else None

    def env_for(laps, scaled=True):
        return make_env(laps, port=args.port, scaled=scaled, timescale=args.timescale,
                        frame_skip=args.frame_skip)

    def name(laps):
        return os.path.splitext(os.path.basename(laps))[0]

    def describe(stage):
        print(f"\n=== stage {stage.name}: {stage.rivals} rival(s), {stage.laps} lap(s), "
              f"{stage.difficulty} difficulty; pass at {stage.promote_win_rate:.0%} wins"
              f"{' on every track' if tracks else ''} ===")

    race_ready = [False]  # the BC step already had the user start the first race

    def wait_for_race(what):
        if race_ready[0]:
            race_ready[0] = False
            return
        input(f"Set up {what} in the game, start the race, then press Enter... ")

    def on_stage(stage):
        describe(stage)
        if not tracks:
            wait_for_race("that race")

    def on_track(stage, laps):
        wait_for_race(f"track '{name(laps)}' with those settings")

    try:
        model, first = None, 0
        if args.resume:
            path = os.path.join(args.out, "final.zip")
            if not os.path.exists(path):
                print(f"nothing to resume: {path} does not exist")
                return 1
            model = load_model(path)
            first = next_stage_index(args.out, CURRICULUM)
            if first >= len(CURRICULUM):
                print("every curriculum stage is already passed in", args.out)
                return 0
            print(f"resuming from {path} ({model.num_timesteps} steps) at stage {CURRICULUM[first].name}")
        elif args.bc_steps > 0:
            per = max(args.bc_steps // len(args.laps), 1)
            obs_all, acts_all = [], []
            for laps in args.laps:
                input(f"Start a race on track '{name(laps)}' (stage 1 settings), then press Enter to "
                      f"collect scripted demonstrations... ")
                raw = env_for(laps, scaled=False)
                try:
                    o, a = collect_demos(raw, pure_pursuit, per)
                finally:
                    raw.close()
                obs_all.append(o)
                acts_all.append(a)
            race_ready[0] = True  # the last demo race is still running
            env = env_for(args.laps[0])
            model = build_model(env)
            loss = behaviour_clone(model, np.concatenate(obs_all), np.concatenate(acts_all), args.bc_epochs)
            env.close()
            print(f"behaviour cloning done: final MSE {loss:.4f}")

        def factory(stage, laps=None):
            return env_for(laps if laps is not None else args.laps[0])

        results = run_curriculum(factory, args.out, stages=CURRICULUM[first:args.stages],
                                 max_steps_per_stage=args.max_steps_per_stage, window=args.window,
                                 on_stage=on_stage, model=model, tracks=tracks,
                                 steps_per_visit=args.steps_per_visit, on_track=on_track)
    except NfsEnvError as e:
        print(f"environment error: {e}")
        return 1
    except KeyboardInterrupt:
        print("stopped; checkpoints are in", args.out, "(continue with --resume)")
        return 1
    for r in results:
        per_track = ", ".join(f"{name(k)} {v:.0%}" for k, v in r.track_win_rates.items())
        print(f"{r.name}: {r.steps} steps, win rate {r.win_rate:.0%}"
              f"{' (' + per_track + ')' if per_track else ''}, {'PASSED' if r.promoted else 'NOT passed'}")
    return 0 if results and results[-1].promoted else 2


if __name__ == "__main__":
    with keep_game_focused():  # the game idles (no frames) unless its window has focus
        sys.exit(main())
