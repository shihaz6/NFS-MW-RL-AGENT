# NFS Most Wanted RL Agent: Design

Date: 2026-12-07. Status: **awaiting approval** (nothing has been built).

## Intent
Train a reinforcement-learning agent that drives the player car in NFS Most Wanted (2005, Black Edition) and **wins races against the game's AI opponents**, using only normal driving inputs.

## Goals
- Agent drives with no human input, from race start to finish.
- Agent wins circuit/sprint races against built-in AI rivals.
- Scope kept as the user set it: not restricted to one track/car up front. Generalisation across tracks and cars is a goal, reached through a curriculum (see below).

## Non-goals
- Online/multiplayer play (`server.dll`, `server.cfg` untouched).
- Pursuit, drag, tollbooth modes (later work on the same plumbing).
- Camera/pixel-based observation.

## Anti-goals (failure even if it "works")
- Winning by cheating: teleporting, editing the race timer/position, or altering rival cars. The agent must win by driving.
- Modifying the user's original install. All work happens on a copy.

## Constraints
- Target machine: Ryzen 3 7320U (4C/8T), 7.2 GB RAM, integrated Radeon (0.5 GB VRAM), no CUDA, 44 GB free on D:.
- Only one game instance fits in memory next to the trainer: no parallel environments.
- `speed.exe` is closed source; addresses are version-specific (pin to one patch level, check whether it is 1.3).
- Training runs on CPU. Observations are numeric state only.

## Approaches considered
1. **External** (read memory/screen, send keyboard/gamepad input). Fastest to build; limited to real-time speed; fragile input path.
2. **Injected ASI plugin + local socket to Python (chosen by user).** Clean state, direct control writes, possible reset and speed-up. More upfront work.
3. **Replace the game's AI.** Deepest, hardest, least reusable.

Chosen: 2, because the weak hardware makes sample efficiency and game-clock control the bottleneck.

## Architecture
```
Python trainer (PPO, Gymnasium env)
   | local TCP socket: observations / actions / reset
ASI plugin DLL (C++, loaded via dinput8.dll proxy)
   | hooks the per-frame update
speed.exe
```

## Design
- **Observations:** speed, heading error, steering state, look-ahead track curvature, distances to track edges, race position, lap, and for nearby rivals their relative position (ahead/behind along track), lateral offset and speed.
- **Actions:** continuous steering, throttle, brake (nitrous later). Written directly to the game's input structure.
- **Reward:** per-step track progress + bonus for gaining positions + large bonus for 1st place; penalties for collisions that cost time, wrong-way driving, and stalling. Weights tuned so the agent is not timid.
- **Algorithm:** PPO (stable-baselines3) on CPU, small MLP policy.
- **Training aids (my call):** optional imitation pre-training from recorded human laps to cut sample cost on this hardware.
- **Curriculum:** 1 lap solo, then 1 rival, then the full field, then higher difficulty, then more tracks/cars.

## Phases
1. **Recon (no game changes, on a copy):** identify version/patch; find addresses for player state, track progress, collision/wrong-way flags, rival cars, race state/finish; find a per-frame hook point and whether a fixed-step or speed-up mode is feasible.
2. **Plugin skeleton:** ASI loader + plugin that logs state each frame.
3. **Control and bridge:** write inputs, socket protocol, race reset.
4. **Gym environment** with the observation/reward design above; sanity-check with scripted and random drivers.
5. **Training** following the curriculum; checkpoint regularly.
6. **Evaluation:** win rate, lap/finish times vs. a human baseline, replay/demo script.

## Success criteria (proposed)
- Finishes races unattended.
- Wins at least 80% of circuit races on training tracks vs. low-difficulty rivals.
- Stretch: wins on tracks not seen in training.

## Risks
- Address discovery and the hook point may be harder than expected (phase 1 decides feasibility).
- No safe way to speed the game up, which would stretch training to days or weeks on this machine.
- Track geometry may be hard to read from memory; fallback is deriving the racing line from recorded laps.
- Thermal throttling on a low-power laptop during long runs.
- Because scope is not narrowed, generalisation to many tracks/cars may not be reached within a practical training budget on this hardware. The curriculum order means a useful single-track result comes first.

## Left to the builder
Exact memory layout and hook technique, socket message format, reward weights, network size, checkpoint and logging setup, Python environment setup.
