"""Train the agent against the live game: scripted demos -> behaviour cloning -> PPO curriculum.

  python tools/train.py --laps laps.npz --out runs/run1 --timescale 4

Each curriculum stage prints the race to set up in the game menus (rivals, laps,
difficulty); start that race, then press Enter. Checkpoints go to --out every
50k steps; a stage that is not passed within its budget stops the run.
"""
from __future__ import annotations

import argparse
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))

from nfsrl.bc import behaviour_clone, collect_demos  # noqa: E402
from nfsrl.env import NfsEnvError  # noqa: E402
from nfsrl.factory import make_env  # noqa: E402
from nfsrl.scripted import pure_pursuit  # noqa: E402
from nfsrl.train import CURRICULUM, build_model, run_curriculum  # noqa: E402


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--laps", default="laps.npz")
    ap.add_argument("--out", default="runs/run1")
    ap.add_argument("--timescale", type=float, default=1.0, help="1..4 (the plugin clamps it)")
    ap.add_argument("--frame-skip", type=int, default=2)
    ap.add_argument("--bc-steps", type=int, default=6000, help="scripted-driver demo steps (0 = skip BC)")
    ap.add_argument("--bc-epochs", type=int, default=40)
    ap.add_argument("--max-steps-per-stage", type=int, default=300_000)
    ap.add_argument("--window", type=int, default=20)
    ap.add_argument("--stages", type=int, default=len(CURRICULUM), help="number of curriculum stages to run")
    ap.add_argument("--port", type=int, default=5555)
    args = ap.parse_args()
    os.makedirs(args.out, exist_ok=True)

    def factory(stage):
        return make_env(args.laps, port=args.port, scaled=True, timescale=args.timescale,
                        frame_skip=args.frame_skip)

    race_ready = [False]  # the BC step already had the user start the first stage's race

    def on_stage(stage):
        print(f"\n=== stage {stage.name}: {stage.rivals} rival(s), {stage.laps} lap(s), "
              f"{stage.difficulty} difficulty; pass at {stage.promote_win_rate:.0%} wins ===")
        if race_ready[0]:
            race_ready[0] = False
            return
        input("Set up that race in the game, start it, then press Enter... ")

    try:
        model = None
        if args.bc_steps > 0:
            print("collecting scripted demonstrations (start a race first)...")
            input("Start the first stage's race in the game, then press Enter... ")
            race_ready[0] = True
            raw = make_env(args.laps, port=args.port, scaled=False, timescale=args.timescale,
                           frame_skip=args.frame_skip)
            try:
                obs, acts = collect_demos(raw, pure_pursuit, args.bc_steps)
            finally:
                raw.close()
            env = factory(None)
            model = build_model(env)
            loss = behaviour_clone(model, obs, acts, args.bc_epochs)
            env.close()
            print(f"behaviour cloning done: final MSE {loss:.4f} on {len(obs)} samples")
        results = run_curriculum(factory, args.out, stages=CURRICULUM[:args.stages],
                                 max_steps_per_stage=args.max_steps_per_stage, window=args.window,
                                 on_stage=on_stage, model=model)
    except NfsEnvError as e:
        print(f"environment error: {e}")
        return 1
    except KeyboardInterrupt:
        print("stopped; checkpoints are in", args.out)
        return 1
    for r in results:
        print(f"{r.name}: {r.steps} steps, win rate {r.win_rate:.0%}, {'PASSED' if r.promoted else 'NOT passed'}")
    return 0 if results and results[-1].promoted else 2


if __name__ == "__main__":
    sys.exit(main())
