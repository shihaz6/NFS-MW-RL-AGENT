# Running the RL setup

All commands run from `D:\nfsmw-rl\python` (`cd D:\nfsmw-rl\python` first) and use the project's Python, `.venv\Scripts\python`, NOT the system `py`, which lacks the dependencies. Laps files such as `laps.npz` are created in that same folder. The game must be running with `nfsrl.asi` loaded (check `game\nfsrl.log` for `hook installed` and `input hook installed`).

## 0. Automatic recording (always on)
A logon task, `NFSRL-AutoRecord`, runs `tools\auto_record.py` hidden in the background. Start the game, drive, and every lap is filed by track in `python\recordings\track_01.npz`, `track_02.npz`, ... (log: `recordings\auto_record.log`). It steps aside while train/evaluate/run_scripted are connected and resumes afterwards. Check it with `.venv\Scripts\python tools\auto_record.py --status`, and train with e.g. `--laps recordings\track_01.npz`. Install or remove it with `tools\install_autorecord.ps1` (`-Remove`). Tracks with only 1 or 2 laps are usually aborted starts; use files with 3+ laps.

## 1. Record laps by hand (only if the auto recorder is off)
Start a circuit race and drive clean laps. Nothing is sent to the game, so the keyboard works as usual.

    .venv\Scripts\python tools\record_laps.py --out laps.npz --laps 3

Laps accumulate in the same file across races. Partial laps and outliers are dropped when the track is built. The first lap of a race often starts at the grid and is dropped by the length filter, so drive 4 laps or record two races.

## 2. Check the pipeline with the scripted driver
Start a race on the same track, then:

    .venv\Scripts\python tools\run_scripted.py --laps laps.npz --episodes 1

Expected: the car follows the road for part of a lap or more. Read the printed `EvalResult` (finish rate, position). If it drives the wrong way or wobbles, tune the constants at the top of `nfsrl\scripted.py` (the first thing to check is `MAX_STEER_RAD` and the steer sign).

## 3. Train
    .venv\Scripts\python tools\train.py --laps laps.npz --out runs\run1 --timescale 4

It collects scripted demonstrations, behaviour-clones the policy, then runs the PPO curriculum (solo lap, one rival, full field, harder). Each stage tells you which race to set up in the menus. Checkpoints go to `runs\run1`. Add `--bc-steps 0` to train from scratch.

### Several tracks, and continuing later
Record one laps file per track (`--out laps_a.npz`, `--out laps_b.npz`), then:

    .venv\Scripts\python tools\train.py --laps laps_a.npz laps_b.npz laps_c.npz --out runs\run1

The run rotates through the tracks (50k steps each by default, `--steps-per-visit`), and before each switch it asks you to set up that track in the game. A stage is passed only when every track reaches the win-rate threshold, which pushes the policy to learn the road-relative skills that carry over to new tracks.

What the agent learned is kept. Stop with Ctrl+C at any time, then continue in a later session with the same command plus `--resume`. That loads `runs\run1\final.zip` (weights, optimiser state and step count) and starts at the first stage not yet passed (`runs\run1\progress.json`). Checkpoints every 50k steps are in the same folder.

## 4. Evaluate / demo
    .venv\Scripts\python tools\evaluate.py --laps laps.npz --model runs\run1\final.zip --episodes 20
    .venv\Scripts\python tools\evaluate.py --laps laps.npz --model runs\run1\final.zip --episodes 1   # a demo, normal speed

## Notes
- Actions go out as `[steer, throttle, brake]`. The policy acts in `[-1,1]^3` and `nfsrl\actions.py` maps it to the game's ranges.
- `--timescale` 1 to 4 turns on the game's no-rendering fast mode (the screen freezes while it is on). Use 1 for demos.
- Closing the client or killing the trainer is safe: the plugin releases the inputs after 0.5 s and turns fast mode off.
- Reward weights are in `nfsrl\reward.py` (`RewardConfig`). Tune them if the agent is timid or ignores rivals.
