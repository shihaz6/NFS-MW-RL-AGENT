# NFS Most Wanted RL Agent Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Train an agent that drives the player car in NFS Most Wanted (2005) and wins circuit/sprint races against the built-in AI rivals.

**Architecture:** A 32-bit ASI plugin injected into `speed.exe` hooks the per-frame update, exposes game state and accepts controls over a local TCP socket. A Python package wraps that socket as a Gymnasium env and trains PPO on CPU. Track geometry is derived from recorded laps unless recon finds it in memory.

**Tech Stack:** C++ (32-bit, MSVC or MinGW-w64 i686), Ultimate ASI Loader (`dinput8.dll`), Python 3.11+, gymnasium, stable-baselines3 (CPU torch), numpy, pytest, pymem (recon only).

**Spec:** `D:\nfsmw-rl\docs\2026-12-07-nfsmw-rl-design.md`

## Global Constraints

- All game work happens on a **copy** at `D:\nfsmw-rl\game\`. Never modify `D:\Need For Speed Most Wanted Black Edition`.
- No cheating: the plugin must not edit race timers, positions, or rival cars. Only player inputs and the allowed reset/time-scale controls.
- Online play, `server.dll`, `server.cfg` are untouched and out of scope.
- Observations are numeric state only (no pixels).
- Training on CPU only; exactly one game instance at a time (7.2 GB RAM).
- Game binary is 32-bit; the plugin must be built as 32-bit (x86).
- Pin to one patch level of `speed.exe`; Task 2 records its SHA-256 and the plugin refuses to load on a mismatch.
- Protocol: newline-delimited JSON over TCP `127.0.0.1:5555`, plugin is the server.
- Observation vector length `OBS_DIM = 20`; action is `[steer, throttle, brake]`, each float, steer in [-1,1], throttle/brake in [0,1].

## Review Focus

- Socket drops mid-episode (game crash or trainer killed): env must raise a clear error and the plugin must go idle, not freeze the game.
- Agent sits at the finish line or race ends: env must terminate the episode on finish, not keep stepping.
- Fewer than 3 rivals (or none): rival observation slots are zero-padded, not an error.
- Driving in reverse or wrong way: gives a negative progress reward and flags `wrong_way`, never a positive one.
- NaN or inf in game state (e.g. during loading): `build_obs` returns finite values or the step is flagged invalid.
- Reset during countdown/loading screens: `reset()` waits for a "race running" state before returning.
- Time-scale set too high: plugin clamps it to a configured maximum.

## File Structure

```
D:\nfsmw-rl\
  game\                       copy of the install (plus dinput8.dll, scripts\nfsrl.asi)
  plugin\
    CMakeLists.txt
    src\protocol.h/.cpp       JSON line encode/decode of state/action messages
    src\game_state.h/.cpp     reads game memory into a GameState struct (addresses from recon)
    src\controls.h/.cpp       writes player inputs, reset, time scale
    src\server.h/.cpp         TCP server thread, mailbox between game thread and socket
    src\dllmain.cpp           hook install, version check, per-frame callback
    tests\protocol_test.cpp
  python\
    pyproject.toml
    nfsrl\protocol.py         message dataclasses + parse/serialize
    nfsrl\client.py           GameClient (socket)
    nfsrl\track.py            Track from recorded laps: projection, curvature, edges
    nfsrl\obs.py              build_obs
    nfsrl\reward.py           RewardConfig, compute_reward
    nfsrl\env.py              NfsEnv (gymnasium.Env)
    nfsrl\scripted.py         pure-pursuit baseline driver
    nfsrl\record.py           human-lap recorder
    nfsrl\bc.py               behaviour-cloning pretraining
    nfsrl\train.py            PPO + curriculum
    nfsrl\evaluate.py         win rate / times
    tests\...                 pytest files named per module
  docs\recon\               version.md, addresses.md, hooks.md
```

---

### Task 1: Workspace, game copy and Python environment

**Files:**
- Create: `D:\nfsmw-rl\game\` (copy), `python\pyproject.toml`, `python\tests\test_smoke.py`, `.gitignore`

**Interfaces:**
- Produces: a git repo at `D:\nfsmw-rl`, a venv at `python\.venv`, an editable-installed `nfsrl` package.

- [ ] **Step 1:** `git init` in `D:\nfsmw-rl`; `.gitignore` excludes `game\`, `.venv`, `*.zip`, checkpoints, `runs\`.
- [ ] **Step 2:** Copy the install: `robocopy "D:\Need For Speed Most Wanted Black Edition" D:\nfsmw-rl\game /E`. Expected: file count 1369, size about 2.8 GB.
- [ ] **Step 3:** Install a real Python 3.11+ (the current `python.exe` is the Store stub), create `python\.venv`, install `numpy gymnasium stable-baselines3 pytest pymem` and CPU-only `torch`.
- [ ] **Step 4:** Write `test_smoke.py::test_imports` asserting `import nfsrl, gymnasium, stable_baselines3` works; run `pytest python/tests/test_smoke.py -v`, expect PASS.
- [ ] **Step 5:** Commit `chore: workspace and python env`.

### Task 2: Recon — version and memory map

Exploratory; its deliverables are documents plus a verification script, since addresses cannot be known in advance.

**Files:**
- Create: `docs\recon\version.md`, `docs\recon\addresses.md`, `docs\recon\hooks.md`, `python\tools\probe.py`

**Interfaces:**
- Produces: `addresses.md` with, for each item, the address/pointer chain, type, and how it was verified: player position (x,y,z), heading, speed, steering/throttle/brake input fields, collision flag, wrong-way flag, race state (countdown/running/finished), player race position, lap/total laps, rival car list (count and per-car position/speed), track progress if available. `hooks.md` states the per-frame hook address and any time-scale/reset mechanism found. `version.md` holds the SHA-256 of `speed.exe` and whether it is patch 1.3 (expected size 6,029,312 bytes).

- [ ] **Step 1:** Hash `game\speed.exe`, record in `version.md`. If it is not 1.3, note it and pick known-address sources for that build.
- [ ] **Step 2:** Research existing community knowledge (NFSMW mod/ASI projects, Cheat Engine tables) for addresses of the items above, and record sources.
- [ ] **Step 3:** With the game running from `game\`, write `probe.py` (pymem) that prints each candidate value once per second.
- [ ] **Step 4:** Verify each item by driving manually: values must respond as expected (speed matches the speedometer, position changes along the track, rival count matches the grid, finish flips race state). Record only items that pass; mark unresolved ones.
- [ ] **Step 5:** Locate a per-frame hook point and whether a time-scale or fixed-step mechanism exists. Record in `hooks.md`.
- [ ] **Step 6:** Decide track-data strategy: if track centreline/edges are readable, note it; otherwise confirm the recorded-laps route (Task 7). Commit `docs: recon results`.

**Gate:** if player state or the frame hook cannot be found, stop and report to the user before continuing.

### Task 3: Protocol (shared contract) with tests

**Files:**
- Create: `python\nfsrl\protocol.py`, `python\tests\test_protocol.py`, `plugin\src\protocol.h/.cpp`, `plugin\tests\protocol_test.cpp`

**Interfaces:**
- Produces (Python):
  - `@dataclass Car: x:float; y:float; z:float; speed:float; progress:float`
  - `@dataclass GameState: frame:int; t:float; player:Car; heading:float; steer:float; collided:bool; wrong_way:bool; rivals:list[Car]; position:int; num_racers:int; lap:int; laps:int; race_state:str  # "loading"|"countdown"|"running"|"finished"`
  - `parse_state(line:str)->GameState`, `encode_action(steer:float, throttle:float, brake:float)->str`, `encode_reset()->str`, `encode_timescale(v:float)->str`. All encoded strings end with `\n`.
- Plugin mirrors: `std::string encode_state(const GameState&)`, `bool parse_command(const std::string&, Command&)`.

- [ ] **Step 1:** Tests: `test_roundtrip_state` (serialize a GameState with 2 rivals, parse back, equal); `test_action_clamps` (`encode_action(2,-1,5)` yields steer 1, throttle 0, brake 1); `test_parse_rejects_garbage` (raises `ValueError`); `test_zero_rivals` parses with `rivals == []`.
- [ ] **Step 2:** Run, expect FAIL. Implement `protocol.py`; run, expect PASS.
- [ ] **Step 3:** Mirror in C++ with `protocol_test.cpp` covering the same roundtrip and clamp cases; build and run, expect PASS.
- [ ] **Step 4:** Commit `feat: wire protocol`.

### Task 4: Plugin — loader, state export, logging

**Files:**
- Create: `plugin\CMakeLists.txt`, `plugin\src\game_state.*`, `plugin\src\server.*`, `plugin\src\dllmain.cpp`; add `dinput8.dll` (Ultimate ASI Loader) and `scripts\nfsrl.asi` to `game\`

**Interfaces:**
- Consumes: addresses/hook from Task 2; `encode_state` from Task 3.
- Produces: `GameState read_game_state()` (game thread), `TcpServer::publish(const std::string& line)`, `TcpServer::poll_command(Command&) -> bool`. On load the plugin verifies the `speed.exe` SHA-256 against `version.md` and logs to `nfsrl.log`.

- [ ] **Step 1:** Build x86; confirm the DLL loads (log line "nfsrl loaded") and refuses on a wrong hash (test by temporarily editing the expected hash).
- [ ] **Step 2:** Implement `read_game_state` with null/invalid-pointer guards (returns `race_state="loading"` when pointers are null).
- [ ] **Step 3:** Implement the server thread with a non-blocking mailbox; the game thread must never block on the socket. Publish state once per game frame.
- [ ] **Step 4:** Verify: `python -c` connect to port 5555, read 100 lines, `parse_state` each; values match what `probe.py` shows. Kill the Python client mid-stream: the game must keep running at full frame rate.
- [ ] **Step 5:** Commit `feat: plugin state export`.

### Task 5: Plugin — controls, reset, time scale

**Files:**
- Create: `plugin\src\controls.*`; modify `dllmain.cpp`

**Interfaces:**
- Consumes: `Command` from Task 3, input and reset mechanisms from `hooks.md`.
- Produces: `apply_action(steer, throttle, brake)`, `request_reset()`, `set_time_scale(float)` clamped to `[1.0, MAX_TIMESCALE]` with `MAX_TIMESCALE = 4.0` (constant at top of `controls.cpp`).

- [ ] **Step 1:** Implement `apply_action` writing to the player input fields each frame while a command is active; release inputs to neutral if no command arrives for 0.5 s.
- [ ] **Step 2:** Implement `request_reset` (restart race or return to the start). Verify manually: after reset, `race_state` goes `countdown` → `running` and the player is back at the start.
- [ ] **Step 3:** Implement time scale if Task 2 found a mechanism; otherwise log "unsupported" and ignore. Verify clamp by sending 100 and reading the effective value.
- [ ] **Step 4:** Verify: a Python script sending constant throttle moves the car; steer left/right changes heading.
- [ ] **Step 5:** Commit `feat: plugin controls`.

### Task 6: Python client and track model

**Files:**
- Create: `python\nfsrl\client.py`, `python\nfsrl\track.py`, `python\tests\test_client.py`, `python\tests\test_track.py`

**Interfaces:**
- Produces:
  - `class GameClient: __init__(host="127.0.0.1", port=5555, timeout=5.0)`; `recv_state()->GameState`; `send_action(steer,throttle,brake)->None`; `reset()->None`; `set_timescale(v)->None`; `close()`. Raises `ConnectionLost` on EOF or timeout.
  - `class Track: from_laps(laps: list[np.ndarray]) -> Track` (each lap is an `(N,2)` array of x,y); `project(x,y)->tuple[float,float,float]` returning `(progress in [0,1), lateral_offset, tangent_heading)`; `curvature_ahead(progress, distances=(10,30,60))->np.ndarray` shape (3,); `edge_distances(progress, lateral)->tuple[float,float]` (left, right, from half-width estimated across laps).

- [ ] **Step 1:** Client tests against a fake socket server: `test_recv_state`, `test_send_action_format`, `test_connection_lost_raises_ConnectionLost`, `test_timeout_raises_ConnectionLost`. Run FAIL, implement, run PASS.
- [ ] **Step 2:** Track tests on synthetic data: a circle of radius 100 → `curvature_ahead` ≈ 0.01 each entry (±5%); `project` of a point on the circle returns lateral ≈ 0 and progress monotonic; point 3 m outside returns |lateral| ≈ 3; progress wraps at 1.0 (`project` near the start after the end returns about 0, not 1).
- [ ] **Step 3:** Run FAIL, implement `Track`, run PASS.
- [ ] **Step 4:** Commit `feat: client and track model`.

### Task 7: Observations, reward and Gymnasium env

**Files:**
- Create: `python\nfsrl\obs.py`, `reward.py`, `env.py`, tests `test_obs.py`, `test_reward.py`, `test_env.py`

**Interfaces:**
- Consumes: `GameState`, `Track`, `GameClient`.
- Produces:
  - `OBS_DIM = 20`; `build_obs(state: GameState, track: Track) -> np.ndarray` (float32, shape `(20,)`): speed/100, heading error, steer, lateral offset, 3 curvature values, left/right edge distance (9 own-car values), 3 nearest rivals × (relative progress, lateral offset, relative speed) = 9 values zero-padded, position/num_racers, lap/laps. Non-finite inputs → `ValueError`.
  - `@dataclass RewardConfig: progress_w=10.0, position_gain=0.5, win_bonus=20.0, collision_pen=0.5, wrong_way_pen=0.1, stall_pen=0.05` (starting values, tuned in Task 9).
  - `compute_reward(prev: GameState, cur: GameState, track: Track, cfg: RewardConfig) -> float`.
  - `class NfsEnv(gymnasium.Env)`: `__init__(client, track, reward_cfg=RewardConfig(), max_steps=20000)`; `observation_space` Box(-inf, inf, (20,)); `action_space` Box(low=[-1,0,0], high=[1,1,1]); `reset(seed=None, options=None)` waits for `race_state == "running"` (timeout 60 s); `step(action)` returns `(obs, reward, terminated, truncated, info)`, terminated when `race_state == "finished"`.

- [ ] **Step 1:** Tests: `test_obs_shape_and_dtype`; `test_obs_pads_missing_rivals` (0 rivals → last 9 rival values 0, no error); `test_obs_rejects_nan`; `test_reward_forward_progress_positive`; `test_reward_reverse_negative`; `test_reward_gaining_position_adds_position_gain`; `test_reward_win_bonus_once` (bonus only on the transition to finished in 1st); `test_reward_collision_penalised`; `test_env_terminates_on_finish`; `test_env_reset_waits_for_running` (fake client emits loading → countdown → running); `test_env_truncates_at_max_steps`.
- [ ] **Step 2:** Run FAIL, implement, run PASS.
- [ ] **Step 3:** Commit `feat: obs, reward and env`.

### Task 8: Baseline driver and live end-to-end check

**Files:**
- Create: `python\nfsrl\scripted.py`, `python\nfsrl\record.py`, `python\tests\test_scripted.py`, `python\tools\run_scripted.py`

**Interfaces:**
- Produces: `pure_pursuit(obs: np.ndarray) -> np.ndarray` returning `[steer, throttle, brake]`; `record_lap(client, path)` logs `(x, y, steer, throttle, brake, obs)` rows to `.npz` while a human drives; `Track.from_laps` consumes those files.

- [ ] **Step 1:** Test: with heading_error positive, steer sign opposes it; with high curvature ahead, throttle lower than on a straight; output within action bounds.
- [ ] **Step 2:** Run FAIL, implement, PASS.
- [ ] **Step 3:** Live: record 3 human laps on the chosen training track, build the `Track`, run `run_scripted.py` against the game for one lap. Expected: agent stays on track for at least half a lap and the env terminates on finish or truncation without errors. Record the baseline progress and lap time in `docs\recon\baseline.md`.
- [ ] **Step 4:** Commit `feat: scripted baseline and recorder`.

### Task 9: Imitation pre-training and PPO curriculum

**Files:**
- Create: `python\nfsrl\bc.py`, `train.py`, tests `test_bc.py`, `test_train.py`

**Interfaces:**
- Consumes: recorded `.npz` laps, `NfsEnv`.
- Produces: `behaviour_clone(demos: list[str], policy, epochs: int) -> float` (returns final MSE loss); `CURRICULUM: list[Stage]` where `Stage(name, rivals:int, laps:int, difficulty:str, promote_win_rate:float)`: `solo-1lap` (0 rivals), `one-rival`, `full-field`, `harder`, then additional tracks; `run_curriculum(env_factory, model_dir)` trains PPO (stable-baselines3, `device="cpu"`), checkpoints every 50k steps, promotes a stage when the rolling win rate over the last 20 episodes ≥ `promote_win_rate` (0.8 for the target stage).

- [ ] **Step 1:** Tests: `test_bc_reduces_loss` (synthetic demos where action is a function of obs; loss after training < 0.5× initial); `test_curriculum_promotes_on_win_rate` (fake env stream with wins → stage index increments only after the threshold); `test_checkpoint_written`.
- [ ] **Step 2:** Run FAIL, implement, PASS.
- [ ] **Step 3:** Live: behaviour-clone from the recorded laps, then PPO on stage 1. Log reward, progress and win rate to `runs\`. Expected: mean episode progress is above the BC-only policy within the first 200k steps. If not, tune `RewardConfig` (document each change in `docs\recon\training-log.md`).
- [ ] **Step 4:** Advance through the curriculum as stages are passed. If stuck, report to the user with the logs rather than silently widening the budget.
- [ ] **Step 5:** Commit `feat: bc pretraining and curriculum training`.

### Task 10: Evaluation and demo

**Files:**
- Create: `python\nfsrl\evaluate.py`, `python\tests\test_evaluate.py`, `python\tools\demo.py`

**Interfaces:**
- Produces: `evaluate(model, env, episodes: int) -> EvalResult` where `EvalResult(win_rate: float, mean_finish_time: float, finish_rate: float, mean_position: float)`; `demo.py <checkpoint>` loads a checkpoint and drives one race.

- [ ] **Step 1:** Test with a fake env and policy: 10 episodes with 8 wins → `win_rate == 0.8`; zero finished episodes → `mean_finish_time` is `nan`, no exception.
- [ ] **Step 2:** Run FAIL, implement, PASS.
- [ ] **Step 3:** Live: evaluate the best checkpoint over 50 races on each trained track. Record results and the human baseline lap time in `docs\results.md`. Compare against the success criteria (finishes unattended; ≥80% wins on training tracks vs low-difficulty rivals; stretch: unseen tracks).
- [ ] **Step 4:** Commit `docs: evaluation results`.

---

## Self-review notes

- Spec coverage: architecture (3-5), observations/actions/reward (7), PPO + imitation + curriculum (9), phases 1-6 (2, 4-5, 7, 9, 10), no-cheating and copy-only constraints (Global Constraints, Task 1, Task 5), risks (Task 2 gate, track fallback in Task 6/8, timescale clamp in Task 5).
- Types: `GameState`, `Track`, `GameClient`, `build_obs`, `RewardConfig`, `OBS_DIM` are defined once and reused with the same names.
- Reward weights are starting values, not spec-fixed; Task 9 tunes them.
