# Recon: hook points, time scale, reset, input injection, track data

Date: 2026-12-07. Build: NFS MW PC v1.3, `speed.exe` SHA-256 `80774c2e...` (see `version.md`).
Sources S1 to S6 and SD are defined in `addresses.md`.

**Status: every item here is `UNVERIFIED (static analysis only)`.** Addresses and instruction bytes were confirmed in our `speed.exe` by static disassembly (SD). Runtime behaviour (call frequency, effect of the tweaks) has not been observed. The live checks at the end are **PENDING-USER**. Some of them can only run once the Task 3 plugin skeleton exists, and are marked that way.

## 1. Per-frame and per-sim-step hook points

Frame structure, from SD with S1 names:

```
main
  0x66667D  call MainLoop(int ticks)            ; e8 ae d6 ff ff  -> 0x663D30
MainLoop 0x663D30
  PrepareRealTimestep 0x661280
  IOModule::Update 0x645EC0
  Scheduler::Run(fgScheduler, fullSpeed=Tweak_FullSpeedMode)   0x663DCD -> 0x642E60
      -> Scheduler::RunNormalSpeed(n) 0x642DB0   ; n fixed-period ticks
          -> SimSystem::UpdateFrame 0x6F6CF0     ; one sim tick: _mTime += timestep, _mTick++
              -> SimSystem::RunAllTasks 0x6ED070
                  -> SimSystem::OnTask 0x6F0EB0
                       physics task: RigidBody::Update(dt)   call at 0x6F0EDC (e8 df 84 fc ff)
                       input task:   ForEach(IInputPlayer, DoFetchInput)  push at 0x6F0F0F (68 c0 8a 6e 00)
                                       DoFetchInput 0x6E8AC0 -> IInputPlayer vt[0x10] = InputPlayer::FetchInput 0x6A8870
  Main_AnimateFrame 0x64A680
  GameFlowManager::Service (ecx=0x925E70) 0x6596A0
  emProcessAllEvents 0x72E0C0                 ; queued events (e.g. ERestartRace) are handled here
  World_Service, FEManager::Update, ...
  if (!Tweak_FullSpeedMode) Main_DisplayFrame 0x64A7C0   ; rendering
  AdvanceWorldTime, AdvanceRealTime, ...
```

The scheduler-to-SimSystem link (whether `RunNormalSpeed` ticks drive `UpdateFrame`) is inferred and has not been traced end to end. Check L3 confirms it.

| Hook | Address | Technique | Use | Confidence |
|---|---|---|---|---|
| **Per frame (recommended)** | Call site 0x66667D in `main` (rel32 call to `MainLoop` 0x663D30) | Rewrite the rel32 to point at our wrapper, which runs our code and then calls 0x663D30 with the same int argument. Our code runs on the game thread, between frames. | Socket polling, episode control (reset, pause), posting events | HIGH (S1 names, SD bytes) |
| Per frame (alternative) | Entry of `MainLoop` 0x663D30 (`e8 0b 91 df ff` = call bGetTicker, a 5-byte relocatable call) | 5-byte detour | Same | HIGH |
| **Per sim step: input (recommended)** | `push 0x6E8AC0` at 0x6F0F0F inside `SimSystem::OnTask` (5 bytes `68 c0 8a 6e 00`), or vtable slot 0x8AC668 (`InputPlayer::FetchInput` 0x6A8870; drag races use `InputPlayerDrag` slot 0x8AC700 → 0x6A8E70) | Replace the pushed function pointer with our `DoFetchInput` wrapper: call the original 0x6E8AC0, then write the agent's controls (section 4). Patching the push catches both InputPlayer and InputPlayerDrag. | Apply the action once per sim tick, after the game has read the keyboard | HIGH (S1 names, SD bytes) |
| **Per sim step: observation** | Call site 0x6F0EDC (`call RigidBody::Update` in `SimSystem::OnTask`) | Rewrite the rel32 to our wrapper: call 0x6B93C0, then snapshot state (post-physics) | One observation per physics tick, so obs/act lockstep is possible | HIGH (S1 names, SD bytes) |
| Per sim step (reference) | `SimSystem::UpdateFrame` 0x6F6CF0 | detour | Sim tick boundary; `_mTick` (u32 at 0x9885D4) counts ticks | HIGH |

S6 (`notes/project_perframe_call_chain.md`) names 0x663D30 "GameFrameTick" and agrees with S1 on the main-loop address. Its other labels are not used.

## 2. Time-scale / fixed-step mechanisms

| Mechanism | Address | What SD shows | Recommendation |
|---|---|---|---|
| **`Tweak_FullSpeedMode`** (byte, BSS, default 0) | 0x925854 | In `MainLoop` it is passed as `fullSpeed` to `Scheduler::Run` and **skips `Main_DisplayFrame`** (no rendering) when set. In `Scheduler::Run` 0x642E60, `fullSpeed` skips the `bThreadYield` real-time throttle, zeroes the tick accumulator and forces **exactly 4 fixed-period scheduler ticks per main-loop pass**, whatever the wall-clock time. Also read by `NISActivity::OnTask` 0x6F58D0. | **Primary speed-up for training**: a fixed step, decoupled from real time, runs as fast as the CPU allows, and skips rendering. The physics dt is unchanged, so the dynamics stay the same as in normal play. Toggle it from the per-frame hook. Turn it off for evaluation and demos. |
| `Tweak_GameSpeed` (float, default 1.0) | 0x901B1C | `QuickGame::OnManageTime` 0x6F4D10 returns `Tweak_GameSpeed` when it is != 1.0 (used through the vtables at 0x8B09A4 / 0x8B0A14). `SimSystem::UpdateFrame` sets `timestep = speed * baseStep` (`_mSystem+0x24` speed, `+0x18` base, `+0x1C` result), so **each tick's dt is multiplied**; the number of ticks does not change. Also written by ExOpts' "GameSpeed" option (S4, `ExtraOptionsStuff.h` line 324). | **Not for training**: a larger dt changes the physics (stability, handling). Usable as slow motion (< 1.0) for debugging. Quick Race only (QuickGame override). |
| Sim speed / timestep (read-only) | `[0x9885E0]+0x24` speed, `+0x1C` timestep, `+0x18` base step | See above | Observe only; for logging and for checking the two tweaks |
| Scheduler | `[0x9203B0]` (`Scheduler::fgScheduler`): `+0x20` tick period (s), `+0x1C` fractional accumulator, `+0x14` last timer, `+0x18` total | `Scheduler::Run` | Read `+0x20` to learn the fixed tick period |
| SpeedBreaker slow motion | `QuickGame::OnManageTime` also returns a reduced speed while the player is in SpeedBreaker (`IPlayer` vt[0x40]) | | The agent must not be given SpeedBreaker (no action for it) |

Fairness: both tweaks act on the whole simulation (player, rivals and race timers together). They do not edit timers, positions or rivals, so they are compatible with the design's anti-goals.

## 3. Reset mechanisms

| Mechanism | Address | How | Notes | Confidence |
|---|---|---|---|---|
| **Restart race (recommended episode reset)** | `Event::operator new(8)` 0x627400, `ERestartRace::ERestartRace()` 0x6307F0, then `EUnPause::EUnPause()` 0x625870 | From the per-frame hook (game thread): `p = Event_new(8); ERestartRace_ctor(p);` then `q = Event_new(8); EUnPause_ctor(q);`. The events are queued and run in `emProcessAllEvents` the same frame. This is exactly what the pause menu "Restart Race" confirm does (`PauseMenu::NotificationMessage`, code at 0x550400 to 0x550449). | It is the game's own restart: rivals, timers and positions are reset by the game, not by us. The ctor checks `RS->mActivelyRacing` and the race type (`!= 8` challenge). Pass `ecx` = the allocated block (thiscall). | HIGH (S1, SD) |
| Boot straight into a race (SkipFE) | `SkipFE` i32 0x926064, `SkipFERaceID` char* 0x926068, `SkipFENumAICars` 0x926080, `SkipFENumLaps` 0x8F86BC, `SkipFEPlayerCar` const char* 0x8F86A8, `SkipFEDifficulty` 0x8F86CC, `SkipFEDisableCops` 0x8F86C0, `SkipFEDisableTraffic` 0x926094, `SkipFETrafficDensity` 0x926090, `SkipFETrackDirection` 0x926084; `RaceStarter::StartSkipFERace` 0x57ECD0 | Set before the frontend loads (at plugin init), and the game skips the menus and starts the configured race | Gives a reproducible episode setup and saves menu time. The race-ID format still needs a live check | MEDIUM (S1, S2) |
| Quit to frontend | `EQuitToFE` ctor 0x62FE40 | Same event pattern | For switching track or car between curriculum stages | MEDIUM |
| Car reset to road (the R key) | `ResetCar::ResetVehicle(bool)` 0x6B08C0; vtable `??_7ResetCar@@6B@` 0x8ABA10 | | **Not to be used by the agent**: it is a teleport. If ever used, only as a training watchdog that also ends the episode, never during evaluation | HIGH (address) |
| Abandon race | `AbandonRace` 0x60DEB0 (S2) | cdecl, no args | Alternative episode end | MEDIUM |

## 4. Input injection

Fields (from `addresses.md` section 3): `INP = [V+0x3C]`, steering `f32@INP+0x0C` (-1..1), gas `+0x1C` (0..1), brake `+0x20` (0..1), handbrake `+0x24`, NOS `u8@+0x29`.

Recommended: in the `DoFetchInput` wrapper (per sim step, section 1), call the original first and then overwrite the five fields for the player's `INP`. You can also call the game's own setters through the IInput vtable (`SetControlSteering` 0x69CB80, `SetControlGas` 0x69CB90, `SetControlBrake` 0x69CBA0, `SetControlHandBrake` 0x69CBC0, `SetControlNOS` 0x69CC40; each is thiscall with ecx=INP and one argument). This replaces keyboard input for that tick only. The rest of the game logic (auto-shift `InputPlayer::DoShifting` 0x69CE20, auto-brake 0x69CD70, auto-reverse 0x69CEF0) still runs as for a human player.

Notes:
- Writing from outside the process (pymem) is overwritten every tick by `FetchInput`. Use it only for a quick test, never for training.
- `InputPlayer::BlockInput` 0x68D050 / `IsBlocked` 0x6B6880 exist. The game blocks input during the countdown and in menus, so the agent's actions are ignored there too. That is correct behaviour.
- AI driving the player car (`ForceAIControl` 0x6123B0 / `ClearAIControl` 0x612420, S2; flag `u8@(AI+0x788)`) can produce demonstration laps for the optional imitation pre-training without a human. It is not a training-time action.

## 5. Collision and wrong-way signals (plugin side)

- Collision: hook `LocalPlayer::OnCollision(const Sim::Collision::Info&)` 0x6F2370 (prologue `53 8b 5c 24 08 8b 43 3c`), or register a `Sim::Collision::IListener` with `Sim::Collision::AddListener` 0x6FBEA0 (vtable base `??_7IListener@Collision@Sim@@6B@` 0x890D38). The `Info` layout is in S2 `Types/Sim.h` (type, closingVel, force, objB, impulses). Accumulate `impulse` and `force` per sim step and reset them after each observation.
- Wrong way: read `u8@(AI+0x79C)` (computed by the game in `AIVehicleHuman::UpdateWrongWay` 0x407E10).

## 6. Track-data strategy (step 6)

Findings:
- **Progress along the race route is readable**: per-racer `mPctRaceComplete` (`RI+0x18`), `mPctLapComplete` (`RI+0x24`), `mDistToNextCheckpoint` (`RI+0xF8`) and race lengths (`RS+0x4484..0x448C`). This gives the progress reward and the "ahead/behind" relation to rivals without any geometry.
- **Road-network geometry exists in memory and has helper functions** (`WRoadNetwork::fSegments` `[0x9B38C0]`, stride 0x16; `GetSegmentForwardVector` 0x76DDA0, `GetPointOnSegment` 0x77B720, `BuildSegmentSpline` 0x765770; `WRoadNav` with `InitAtPoint` 0x7862D0 and `SetPathType` 0x7658A0, which the AI and the wrong-way logic use). The segment and node field layouts are **UNRESOLVED**, and segment width/edges have not been identified.

Decision:
1. **Use the recorded-laps route (Task 7) as the primary source** of centreline, curvature and edge distances. Record positions from `VOL+0x10` while a human drives, or while the game's AI drives the player car through `ForceAIControl`, which needs no human and follows the game's racing line. Edge distances: record several laps on the left and right limits, or derive the half-width from the spread of laps.
2. **Use the game's own data for progress**: the reward can use `mPctRaceComplete` deltas directly.
3. Optional later improvement (not on the critical path): in the plugin, call `WRoadNav::InitAtPoint` on the car position to get the nearest road segment and lane direction for exact curvature. Only worth doing once the segment layout is confirmed.

## 7. Live verification checklist for hooks and time (step 5), PENDING-USER

Checks L1 and L2 can be done with `probe.py` alone. L3 to L8 need the Task 3 plugin skeleton (a logging ASI) and are therefore **PENDING-USER / PENDING-TASK3**.

| # | Check | How | PASS when |
|---|---|---|---|
| L1 | Sim tick rate | In a race, run probe and read `simTick/s` and `simTime/s` | The tick rate is constant (record it, e.g. 60), simTime advances about 1.0 s per real second, and both stop in the pause menu. Record the scheduler period `sched.period` |
| L2 | Slow motion via Tweak_GameSpeed | Quick Race, then `probe.py --set-game-speed 0.5` (the probe restores 1.0 on exit) | `simTime/s` ≈ 0.5, `simTick/s` unchanged, `timestep` halved; the game visibly runs in slow motion. Restore and confirm 1.0 |
| L3 | Full-speed mode | Plugin sets `u8@0x925854 = 1` for 10 s during a race, then clears it | The screen freezes (no render); `simTick/s` rises well above the normal rate (record the factor); `timestep` unchanged; the race continues correctly once cleared. Also check that `probe.py --set-full-speed` does the same |
| L4 | Per-frame hook frequency | Plugin counts calls through 0x66667D per second | Equals the rendered FPS in normal mode |
| L5 | Per-sim-step hooks | Plugin counts calls of the DoFetchInput wrapper and the RigidBody::Update wrapper | Both equal `simTick/s`, once per sim tick |
| L6 | Input injection | Plugin writes steering=+1, gas=1 in the DoFetchInput wrapper for 3 s after GO | The car accelerates and turns, the keyboard is ignored during the override, and the probe's `input` line shows the injected values |
| L7 | Restart race | Plugin posts ERestartRace + EUnPause mid-race | The race restarts from the grid with the countdown, rivals are reset, `laps` = 0 and `pctRace` ≈ 0, and no crash after 20 consecutive restarts |
| L8 | Collision hook | Plugin logs `OnCollision` impulses | Fires on wall and car impacts, not while driving cleanly |
