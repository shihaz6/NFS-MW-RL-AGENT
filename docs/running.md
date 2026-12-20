# Running the RL setup

All commands from `D:\nfsmw-rl\python`, using `.venv\Scripts\python.exe` (below: `py`). The game must be running with `nfsrl.asi` loaded (check `game\nfsrl.log` for `hook installed` and `input hook installed`).

## 1. Record laps (you drive)
Start a circuit race and drive clean laps. Nothing is sent to the game, so the keyboard works as usual.

    py tools\record_laps.py --out laps.npz --laps 3

Laps accumulate in the same file across races. Partial laps and outliers are dropped when the track is built. The first lap of a race often starts at the grid and is dropped by the length filter, so drive 4 laps or record two races.

## 2. Check the pipeline with the scripted driver
Start a race on the same track, then:

    py tools\run_scripted.py --laps laps.npz --episodes 1

Expected: the car follows the road for part of a lap or more. Read the printed `EvalResult` (finish rate, position). If it drives the wrong way or wobbles, tune the constants at the top of `nfsrl\scripted.py` (the first thing to check is `MAX_STEER_RAD` and the steer sign).

## 3. Train
    py tools\train.py --laps laps.npz --out runs\run1 --timescale 4

It collects scripted demonstrations, behaviour-clones the policy, then runs the PPO curriculum (solo lap, one rival, full field, harder). Each stage tells you which race to set up in the menus. Checkpoints go to `runs\run1`. Add `--bc-steps 0` to train from scratch.

## 4. Evaluate / demo
    py tools\evaluate.py --laps laps.npz --model runs\run1\final.zip --episodes 20
    py tools\evaluate.py --laps laps.npz --model runs\run1\final.zip --episodes 1   # a demo, normal speed

## Notes
- Actions go out as `[steer, throttle, brake]`. The policy acts in `[-1,1]^3` and `nfsrl\actions.py` maps it to the game's ranges.
- `--timescale` 1 to 4 turns on the game's no-rendering fast mode (the screen freezes while it is on). Use 1 for demos.
- Closing the client or killing the trainer is safe: the plugin releases the inputs after 0.5 s and turns fast mode off.
- Reward weights are in `nfsrl\reward.py` (`RewardConfig`). Tune them if the agent is timid or ignores rivals.
