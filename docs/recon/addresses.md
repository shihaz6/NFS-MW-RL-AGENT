# Recon: memory map (NFS Most Wanted PC v1.3, speed.exe SHA-256 80774c2e...)

Date: 2026-12-07. Build: see `version.md`. The image base is 0x400000 and ASLR is off, so every address below is absolute.

## Status of this document

**No item below has been checked against a running game yet.** The game was not launched during recon.
Each item is marked `UNVERIFIED (from source X)`. Many items also carry `static-check: pass`, meaning the field offset was confirmed by disassembling the matching game function in our exact `speed.exe`. Live checks (steps 3 to 5 of Task 2) are **PENDING-USER**. Use the checklist at the end with `python/tools/probe.py`.
When an item passes the live check, change its status to `VERIFIED (live, <date>)`. If it fails, change it to `FAILED` with a note.

## Sources

| Id | Source | What it gives | Trust |
|---|---|---|---|
| S1 | NFS:MW decompilation project, PC 1.3 symbol export: https://github.com/dbalatoni13/nfsmw/blob/main/config/SPEED_EXE_1_3/symbols.json (and headers under `src/Speed/Indep/Src/`) | IDA names for about 46k functions and globals of this exact build | High (matching-decomp project; the segment layout matches our file) |
| S2 | NFSPluginSDK, MW05 part (BSD-3, Berkay Yigit): https://github.com/berkayylmao/NFSPluginSDK (copy read from https://github.com/s-b-repo/nfsmw-2005-re/tree/main/docs/nfsplugin_sdk_mw05) | Struct layouts (PVehicle, RigidBody::Volatile, GRaceStatus, GRacerInfo, InputControls) and globals | Medium-high (field order; offsets have to be computed) |
| S3 | NFS_MW_SplitScreenMOD (v1.3 ASI): https://github.com/Abdullah374/NFS_MW_SplitScreenMOD (`src/game.h`, `src/main.cpp`) | Working-mod addresses: GRaceStatus fields, vehicle lists, player list, Sim time | High (shipping mod, pins the same SHA-256) |
| S4 | NFSMW Extra Options (ASI): https://github.com/ExOptsTeam/NFSMWExOpts (`NFSMWExtraOptions/GlobalVariables.h`, `ExtraOptionsStuff.h`) | Game speed tweak, player pointers | High (widely used mod) |
| S5 | muki01 telemetry dashboard (pymem): https://github.com/muki01/NFS_Most_Wanted_Telemetry_Dashboard (`Basic Tests/NFS-Basic2.py`, `Basic Tests/teleporter.py`) | Static speed address, static position address, NOS pointer chain | Low-medium (hobby scripts, found by memory scanning) |
| S6 | s-b-repo RE notes (Ghidra, partly machine-generated): https://github.com/s-b-repo/nfsmw-2005-re (`notes/project_perframe_call_chain.md`, `notes/project_race_rules.md`) | Call-chain and race-rule notes | Low (some labels contradict S1; used only for cross-checks) |
| SD | Static disassembly of `D:\nfsmw-rl\game\speed.exe` (capstone, done during recon) | Confirms offsets by reading the getter and setter code | Strong for offsets; says nothing about runtime meaning |

No public Cheat Engine table for the 2005 PC game was found (searched 2026-12-07). Results on FearlessRevolution and GamePressure were for the 2012 game.

Confidence scale: **HIGH** = named in S1 or S3 **and** confirmed by SD. **MEDIUM** = one source, consistent with SD. **LOW** = one unconfirmed source.

## Notation

- `[a]` = read a 32-bit value at address a. `f32@a` = float at a. `u8@a` = byte.
- `V` = the player's `IVehicle*` (an interface pointer into the PVehicle object, not the object start). Field offsets on PVehicle are given relative to `V`. In MSVC, overriding methods take `this` as a pointer to the interface that introduced them, and SD shows these offsets relative to `V`.
- `S` = `ISimable*` of a vehicle, `RB` = `IRigidBody*`, `VOL` = `RigidBody::Volatile*`, `RS` = `GRaceStatus*`, `RI(i)` = the i-th `GRacerInfo`.

## 1. Root pointers and globals

| Item | Address / chain | Type | Source | Confidence | Status |
|---|---|---|---|---|---|
| GRaceStatus singleton | `RS = [0x91E000]` (`GRaceStatus::fObj`). Null when no race object exists | ptr | S1 name, S2, S3, S4 | HIGH | UNVERIFIED (from S1/S3) |
| Vehicle lists base | `ListableSet<IVehicle,10,eVehicleList,10>::_mLists` at 0x92CD18. List k header = 0x92CD18 + k*0x60: `+4` = begin ptr (IVehicle**), `+0xC` = count (int). k: 0 ALL, 1 PLAYERS, 2 AI, 3 AIRACERS, 4 AICOPS, 5 AITRAFFIC, 6 RACERS, 7 REMOTE, 8 INACTIVE, 9 TRAILERS | struct | S1 (names at 0x92CD18, 0x92CE44 "Count"), decomp `IVehicle.h` enum, S3 (list 3 at 0x92CE3C/0x92CE44, list 4 at 0x92CE9C/0x92CEA4) | HIGH | UNVERIFIED (from S1/S3) |
| Player IVehicle (primary) | `V = [[0x92CD7C]]` if `[0x92CD84] > 0` (PLAYERS list, entry 0) | IVehicle* | derived from the row above | HIGH | UNVERIFIED (from S1/S3) |
| Player IVehicle (alternative) | `V = [0x92CD28]` (ALL list, inline storage entry 0, "PlayerPVehicle") | IVehicle* | S4 `_PlayerPVehicle 0x92CD28`, S1 label | MEDIUM | UNVERIFIED (from S4) |
| Player IPlayer | `[0x92D888]`; IPlayer list begin `[0x92D87C]`, count `[0x92D884]` | IPlayer* | S1, S3 (`LocalPlayers()`), S4 `_PlayerIPlayer` | HIGH | UNVERIFIED (from S1/S3) |
| PVehicle IVehicle vtable (sanity) | `[V] == 0x8AA828` for any PVehicle | const | SD (vtable whose slots 35/36/38 are PVehicle GetSpeedometer/GetSpeed/GetAbsoluteSpeed, named in S1) | HIGH | static-check: pass |
| Game flow state | `i32@0x925E90` (`GameFlowManager::CurrentGameFlowState`, object at 0x925E70). 0 none, 1 loading FE, 2 unloading FE, 3 in frontend, 4 loading region, 5 loading track, **6 racing / in game**, 7 unloading track, 8 unloading region | enum | S1, S2, S3 ("6 = in game"), decomp `Misc/GameFlow.hpp` | HIGH | UNVERIFIED (from S1/S3) |
| Simulation time | `f32@0x9885D8` (`Sim::_mTime`, returned by `Sim::GetTime` 0x6E8DE0). Seconds of sim time; stops while paused | float | S1, SD, S3 (uses it to detect pause) | HIGH | static-check: pass |
| Sim system | `[0x9885E0]` (`Sim::_mSystem`): `+0x1C` timestep (`Sim::GetTimeStep`), `+0x24` sim speed (`Sim::GetSpeed`) | ptr / float | S1, SD | HIGH | static-check: pass |
| Frame time | `f32@0x988DEC` (`_mFrameTime`, `Sim::GetFrameTimeElapsed`) | float | S1, SD | HIGH | static-check: pass |
| Sim user mode | `i32@0x988E04` (1 = split screen) | int | S1, S3 | HIGH | UNVERIFIED (from S3) |

## 2. Player car state (all relative to `V`)

PVehicle field layout from S2, with each offset confirmed by SD on the PVehicle IVehicle vtable at 0x8AA828: `GetSpeed`=`fld [ecx+0x70]`, `GetAbsoluteSpeed`=`fld [ecx+0x74]`, `GetSpeedometer`=`fld [ecx+0x78]`, `GetSlipAngle`=`fld [ecx+0x80]`, `GetLocalVelocity`=`lea [ecx+0x88]`, `IsStaging`=`byte [ecx+0xB1]`, `GetAIVehiclePtr`=`[ecx+0x54]`, `GetCustomizations`=`[ecx+0x38]`, `GetDriverClass`=`[ecx+0x94]`, `GetForceStop`=`byte [ecx+0xA8]`, `IsActive`=`[ecx+0xAC]!=0`, `GetSimable`=`V-0x80`.

| Item | Address / chain | Type | Source | Confidence | Status |
|---|---|---|---|---|---|
| **Speed (signed, forward)** | `f32@(V+0x70)` (`PVehicle::mSpeed`). Assumed m/s, because the game's own km/h helper multiplies rigid-body speed by 3.6 (`Game_GetSimableSpeedKmh` 0x604E10) | float | S2, S1 (`GetSpeed__C8PVehicle` 0x6881B0), SD | HIGH | UNVERIFIED (from S1/S2), static-check: pass |
| Speed (absolute) | `f32@(V+0x74)` (`mAbsSpeed`) | float | S2, S1, SD | HIGH | UNVERIFIED (from S1/S2) |
| Speedometer value | `f32@(V+0x78)` (`mSpeedometer`), what the HUD shows (units to confirm) | float | S2, S1, SD | HIGH | UNVERIFIED (from S1/S2) |
| Time in air | `f32@(V+0x7C)` | float | S2 (field order) | MEDIUM | UNVERIFIED (from S2) |
| Slip angle | `f32@(V+0x80)` | float | S2, S1, SD | HIGH | UNVERIFIED (from S2) |
| Wheels on ground | `u32@(V+0x84)` | int | S2 (field order) | MEDIUM | UNVERIFIED (from S2) |
| Local velocity | `3 x f32@(V+0x88)` (car frame) | vec3 | S2, S1, SD | HIGH | UNVERIFIED (from S2) |
| Staging (pre-race countdown) | `u8@(V+0xB1)` (`mStaging`); expected 1 during the countdown and 0 after launch | bool | S2, S1 (`IsStaging`), SD | HIGH | UNVERIFIED (from S2) |
| ISimable of player | `S = V - 0x80` | ptr | SD (`GetSimable` slot 1: `lea eax,[ecx-0x80]`) | HIGH | static-check: pass |
| Rigid body | `RB = [S + 0x4C]` (`PhysicsObject::GetRigidBody` 0x686AB0 = `mov eax,[ecx+0x4C]`, in vtable `_vt$8PVehicle$8ISimable` slot 21). Sanity: `[RB] == 0x8AC880` (RBVehicle IRigidBody vtable) | ptr | S1, SD | HIGH | static-check: pass |
| Volatile (physics state) | `VOL = [[RB + 0x30]]` (all RigidBody getters do `mov eax,[ecx+0x30]; mov eax,[eax]`) | ptr | S2, S1, SD | HIGH | static-check: pass |
| **Position (x,y,z)** | `3 x f32@(VOL+0x10)` (`RigidBody::GetPosition` = VOL+0x10). Axis convention still to confirm; S5 treats the middle component as height | vec3 | S2, S1, SD | HIGH | UNVERIFIED (from S1/S2), static-check: pass |
| Linear velocity | `3 x f32@(VOL+0x20)` (world frame). Speed = magnitude (`RigidBody::GetSpeed` 0x6711B0) | vec3 | S2, S1, SD | HIGH | static-check: pass |
| Mass | `f32@(VOL+0x2C)` | float | S1, SD | HIGH | static-check: pass |
| Angular velocity | `3 x f32@(VOL+0x30)` | vec3 | S1, SD | HIGH | static-check: pass |
| Orientation quaternion | `4 x f32@(VOL+0x00)` | quat | S1 (`GetOrientation` returns VOL), SD | HIGH | static-check: pass |
| **Heading** | forward vector `3 x f32@(VOL+0x90)`. Right = VOL+0x70, Up = VOL+0x80 (rows of the body matrix at VOL+0x70). Heading = `atan2` of the forward vector's two horizontal components; the axes are fixed once position is verified | vec3 | S1 (`GetForwardVector` = VOL+0x90), SD | HIGH (vector), MEDIUM (axis meaning) | UNVERIFIED (from S1) |
| Rigid-body index | `u8@(VOL+0x5E)`; `RigidBody::mMaps[64]` at 0x9376C8 maps index to RigidBody* (IRigidBody = entry + 0x48) | int | S1, SD (`RigidBody::Get` 0x68BA30) | HIGH | static-check: pass |
| Speed (static, alternative) | `f32@0x914654`, mph per S5 (the script multiplies by 1.609 for km/h). Sits next to the audio CarState tables in S1, so it is probably an audio-side copy | float | S5 | LOW | UNVERIFIED (from S5) |
| Position (static, alternative) | `f32@0x9386D8, 0x9386DC (height per S5), 0x9386E0`. S1 has a label at 0x9386C8, which would make this the position field (+0x10) of a Volatile stored there. **Read-only; S5 writes to it to teleport, which we must never do** | vec3 | S5 | LOW-MEDIUM | UNVERIFIED (from S5) |
| NOS (not needed yet) | `[[[[ [0x90D670] +0x68] +4] +8] +0x10] + 0xF8` (float 0..1). The base sits inside `TheValidTargets` (0x90D660), so the chain is fragile | float | S5 | LOW | UNVERIFIED (from S5) |

## 3. Player inputs (for observation and injection)

`INP = [V + 0x3C]` (`PVehicle::mInput`, an `IInput*`). Offsets from SD of the PInput setters, which take the IInput pointer as `this`: `GetControls` = `lea eax,[ecx+8]`, `SetControlSteering` writes `+0xC`, `SetControlGas` writes `+0x1C`, `SetControlBrake` writes `+0x20`, `SetControlNOS` writes `+0x29`. The full `InputControls` struct (S2) starts at INP+8.

| Item | Address / chain | Type | Source | Confidence | Status |
|---|---|---|---|---|---|
| Input object | `INP = [V+0x3C]`. Expected vtable `[INP]` = 0x8AC670 (`InputPlayer`, PInput part) or 0x8AC708 (`InputPlayerDrag`) | ptr | S2 field order (mCustomization 0x38 confirmed by SD, mInput next) | MEDIUM-HIGH | UNVERIFIED (from S2) |
| Banking | `f32@(INP+0x08)` | float | S2, SD | HIGH | static-check: pass |
| **Steering** | `f32@(INP+0x0C)` (-1..1 expected) | float | S1 (`PInput::SetControlSteering` 0x69CB80), SD | HIGH | UNVERIFIED (from S1), static-check: pass |
| **Throttle (gas)** | `f32@(INP+0x1C)` (0..1) | float | S1 (`SetControlGas` 0x69CB90), SD | HIGH | UNVERIFIED (from S1), static-check: pass |
| **Brake** | `f32@(INP+0x20)` (0..1) | float | S1 (`SetControlBrake` 0x69CBA0), SD | HIGH | UNVERIFIED (from S1), static-check: pass |
| Handbrake | `f32@(INP+0x24)` | float | S1 (`SetControlHandBrake` 0x69CBC0), S2 | HIGH | UNVERIFIED (from S1) |
| Action button | `u8@(INP+0x28)` | bool | S2, SD (`SetControlActionButton`) | MEDIUM | UNVERIFIED (from S2) |
| NOS button | `u8@(INP+0x29)` | bool | S1 (`SetControlNOS` 0x69CC40), SD | HIGH | static-check: pass |

Input-injection method (an ASI decision): see `hooks.md`, section "Input injection". Writing these fields from outside the game process races with `InputPlayer::FetchInput`, which rewrites them every tick. External writes are only good for a quick test.

## 4. Race state, position, laps, progress (GRaceStatus / GRacerInfo)

PC layout of `GRaceStatus` (S2 field order, MSVC packing), checked by SD and S3: `GetRacerInfo(ISimable*)` 0x5E8B20 walks `RS+0x18` with stride 0x194 up to `[RS+0x1958]`. `UpdateWrongWay` tests `[RS+0x1960]==1` and `u8 [RS+0x198A]`. `GetHudPctRaceComplete` reads `[RS+0x1968]` and `[RI+0x18]`. S3 uses `RS+0x1968`, `RS+0x4504`, `RS+0x4508` and `RI+0x78`. The S1 decomp headers list **different** (console) offsets, for example 0x1A9C. Do not use those on PC.

| Item | Address / chain | Type | Source | Confidence | Status |
|---|---|---|---|---|---|
| Racer count | `i32@(RS+0x1958)` | int | S2, SD | HIGH | static-check: pass |
| Is loading | `u8@(RS+0x195C)` | bool | S2 (computed) | MEDIUM | UNVERIFIED (from S2) |
| Play mode | `i32@(RS+0x1960)`: 0 roaming, 1 racing | enum | S2, SD (`UpdateWrongWay`) | HIGH | UNVERIFIED (from S2) |
| Race context | `i32@(RS+0x1964)`: 0 quick race, 1 online, 2 career | enum | S2 | MEDIUM | UNVERIFIED (from S2) |
| Race parameters | `PARMS = [RS+0x1968]` | ptr | S2, S3, SD | HIGH | static-check: pass |
| Race type | function `GRaceParameters::GetRaceType` 0x5FAA20 (thiscall, ecx=PARMS): 0 sprint (p2p), 1 circuit, 2 drag, 3 knockout, 4 tollbooth, 5 speedtrap, ... | call | S1, S3, S6 | HIGH (in-plugin only) | UNVERIFIED (from S1/S3) |
| Master race timer | GTimer at `RS+0x1970` {f32 start, f32 total, u8 running} | struct | S2 (computed) | MEDIUM | UNVERIFIED (from S2) |
| **Actively racing** | `u8@(RS+0x198A)` (`mActivelyRacing`); expected 0 during the countdown, 1 while racing | bool | S2, SD (`UpdateWrongWay`, `ERestartRace` ctor) | HIGH | UNVERIFIED (from S2) |
| Bonus/countdown time | `f32@(RS+0x1980)` (tollbooth modes) | float | S2, S6 | MEDIUM | UNVERIFIED |
| Lap times table | `f32[10][16]` at `RS+0x19BC` | float | S2 (computed), S6 | MEDIUM | UNVERIFIED (from S6) |
| Race length | `f32@(RS+0x4484)` (fRaceLength), `+0x4488` first lap length, `+0x448C` subsequent lap length | float | S2 (computed, consistent with S3's 0x4504) | MEDIUM | UNVERIFIED (from S2) |
| Race has been won | `u8@(RS+0x4554)` | bool | S2 (computed) | MEDIUM | UNVERIFIED (from S2) |
| **Total laps** | `IDX = [PARMS+4]`; if IDX != 0, laps = `u8@(IDX+0x28)`. Otherwise this is an attribute lookup and can only be read in-plugin by calling `GRaceParameters::GetNumLaps` 0x5FBA00 (thiscall, ecx=PARMS). Fallback: 1 + round((fRaceLength - fFirstLapLength) / fSubsequentLapLength) | int | S1, SD | HIGH (function), MEDIUM (external read) | UNVERIFIED (from S1) |
| GRacerInfo i | `RI(i) = RS + 0x18 + i*0x194`, i < racer count | struct | SD | HIGH | static-check: pass |
| Racer handle | `u32@(RI+0x00)` (`mhSimable`) | handle | S2, SD | HIGH | static-check: pass |
| Is human | `[RI+0x04] == 0` (`mGameCharacter`; decomp `GetIsHuman()`) | bool | S1 decomp `GRaceStatus.h`, S2 | HIGH | UNVERIFIED (from S1) |
| Name | `char*` at `[RI+0x08]` | str | S2 | HIGH | UNVERIFIED (from S2) |
| **Race position** | `i32@(RI+0x10)` (`mRanking`; 1 = first expected) | int | S2 | HIGH | UNVERIFIED (from S2) |
| **Track progress** | `f32@(RI+0x18)` (`mPctRaceComplete`, whole race) | float | S2, SD (`GetHudPctRaceComplete`) | HIGH | UNVERIFIED (from S2), static-check: pass |
| Knocked out / totalled / engine blown / busted | `u8` at RI+0x1C / +0x1D / +0x1E / +0x1F | bool | S2 | MEDIUM | UNVERIFIED (from S2) |
| **Finished racing** | `u8@(RI+0x21)` | bool | S2, SD (`GRacerInfo::FinishRace` sets `[esi+0x21]=1`) | HIGH | UNVERIFIED (from S2), static-check: pass |
| Lap progress | `f32@(RI+0x24)` (`mPctLapComplete`) | float | S2 | HIGH | UNVERIFIED (from S2) |
| **Laps completed** | `i32@(RI+0x28)` | int | S2, SD (`GRacerInfo::StartLap` writes `[esi+0x28]`) | HIGH | UNVERIFIED (from S2), static-check: pass |
| Checkpoints hit this lap | `i32@(RI+0x2C)` | int | S2, SD | HIGH | static-check: pass |
| Distance to next checkpoint | `f32@(RI+0xF8)` | float | S2 (computed) | MEDIUM | UNVERIFIED (from S2) |
| Distance driven | `f32@(RI+0xFC)` | float | S2 (computed) | MEDIUM | UNVERIFIED (from S2) |
| Race timer | GTimer at `RI+0x14C` {start, total, running u8 at +0x154}; time = total + (running ? simTime - start : 0) (`GTimer::GetTime` 0x5DDEC0) | struct | S2, SD (`FinishRace`) | HIGH | static-check: pass |
| Lap timer | GTimer at `RI+0x158` | struct | SD (`StartLap`) | HIGH | static-check: pass |

### Derived race state (countdown / running / finished)

- Not in a race: game flow != 6, or `RS == 0`, or play mode `[RS+0x1960] == 0`.
- Countdown: play mode == 1 and (player `u8@(V+0xB1)` staging == 1, or `u8@(RS+0x198A)` == 0).
- Running: `u8@(RS+0x198A)` == 1 and the player's `u8@(RI+0x21)` == 0.
- Finished: the player's `u8@(RI+0x21)` == 1 (also watch `u8@(RS+0x4554)`).

Which flags actually flip at which moment is a live check (checklist item C7).

## 5. Wrong-way and collision

| Item | Address / chain | Type | Source | Confidence | Status |
|---|---|---|---|---|---|
| Player AI object | `AI = [V+0x54]` (`IVehicleAI*` of AIVehicleHuman; sanity `[AI] == 0x8929F0`) | ptr | S1 (vtable name), SD | HIGH | static-check: pass |
| **Wrong-way flag** | `u8@(AI+0x79C)`. AIVehicleHuman+0x7E8: `UpdateWrongWay` 0x407E10 clears it and sets it to 1; `IsFacingWrongWay` 0x4351A0 reads IHumanAI(+0x7CC)+0x1C. Only updated while play mode == 1 and actively racing | bool | S1, SD | HIGH | UNVERIFIED (from S1), static-check: pass |
| AI control of player car | `u8@(AI+0x788)` (IHumanAI+8, `GetAiControl` 0x435120). Global `ForceAIControl` 0x6123B0 / `ClearAIControl` 0x612420 (S2) | bool | S1, S2, SD | HIGH | UNVERIFIED (from S1/S2) |
| Collision flag (candidate) | `u32@(VOL+0x4C)` status bits: bit2 CollisionWorld, bit3 CollisionObject, bit15 CollisionGround. Previous frame's status at `VOL+0x1C` | bitfield | S2 (enum names only) | LOW | UNVERIFIED (from S2) |
| Collision event (plugin) | `LocalPlayer::OnCollision(const Sim::Collision::Info&)` 0x6F2370. Info layout in S2 `Sim.h`: closingVel, force, objB, impulseA/B, ... | hook | S1 | HIGH (address) | UNVERIFIED (from S1) |

**Collision: no persistent per-frame flag was found for external reads.** The status-bit candidate needs a live check. The recommended mechanism is to hook `LocalPlayer::OnCollision` in the plugin (see `hooks.md`). Fallback: detect a sudden drop in `|velocity|`.

## 6. Rivals

| Item | Address / chain | Type | Source | Confidence | Status |
|---|---|---|---|---|---|
| **Rival count** | number of `RI(i)` with `[RI+4] != 0` (i < `[RS+0x1958]`); cross-check against AIRACERS list count `[0x92CE44]` | int | S2, S3 | HIGH | UNVERIFIED (from S2/S3) |
| AI racer vehicles | `[0x92CE3C]` = IVehicle** (begin), count `[0x92CE44]`. Each entry uses the same chains as the player: speed at `+0x70`, `S = entry-0x80`, and so on | list | S3, S1 | HIGH | UNVERIFIED (from S3) |
| **Per-rival position / speed** | Racer handle to ISimable: sorted table of `{u32 handle, ISimable*}` (8 bytes per entry), begin `[0x92FEB4]`, count `[0x92FEBC]` (`Instanceable<HSIMABLE__,ISimable>::_mList` at 0x92FEB0; `GRaceStatus::GetRacerInfo` searches it with `_KeyedNode::Search` 0x5D51F0). Then `RB=[S+0x4C]`, `VOL=[[RB+0x30]]`, position VOL+0x10, velocity VOL+0x20 | chain | S1, SD | HIGH | static-check: pass |
| Per-rival race position / progress | `RI(i)+0x10` / `RI(i)+0x18` as for the player | int/float | S2 | HIGH | UNVERIFIED (from S2) |

Read-only rule: rival entries are observed only. No write to any rival field or to catch-up tweaks (`_Tweak_Catchup*` at 0x890748 to 0x890764) is allowed (design anti-goal).

## 7. Track data (for step 6)

| Item | Address | Source | Confidence | Status |
|---|---|---|---|---|
| Road network segments | `WRoadNetwork::fSegments` `[0x9B38C0]`, stride 0x16 per `WRoadSegment` (`UpdateWrongWay` does `imul eax,eax,0x16`) | S1, SD | MEDIUM | UNVERIFIED |
| Valid race filter | `u8@0x9B3829` (`WRoadNetwork::fValidRaceFilter`) | S1 | MEDIUM | UNVERIFIED |
| Road navigation | `WRoadNav` ctor 0x77B9E0, `InitAtPoint` 0x7862D0, `SetPathType` 0x7658A0; WRoadNetwork helpers `GetSegmentForwardVector` 0x76DDA0, `GetPointOnSegment` 0x77B720, `BuildSegmentSpline` 0x765770 | S1 | HIGH (addresses) | UNVERIFIED |
| Race checkpoints | `RS+0x19A8` vector of `GTrigger*` (begin/end/capacity), next checkpoint `[RS+0x19B8]` | S2 (computed) | MEDIUM | UNVERIFIED |

The node and segment struct layouts are **UNRESOLVED**. See `hooks.md`, section "Track-data strategy".

## 8. Unresolved items

- Collision as a readable flag: only a LOW candidate (status bits). Plan: plugin hook.
- Total laps for non-custom races without calling `GetNumLaps` in-plugin (external read works only when `[PARMS+4] != 0`).
- Axis convention of UMath position and forward vector (which component is up, sign of heading). This is a live check.
- Units of `mSpeed` and `mSpeedometer` (m/s assumed). This is a live check.
- Road-network geometry layout (node and segment fields).

---

## Manual verification checklist (steps 3 and 4), PENDING-USER

Setup (same for all items):
1. Start the game from `D:\nfsmw-rl\game\speed.exe`, windowed if possible. Never start the original install.
2. In a second terminal: `D:\nfsmw-rl\python\.venv\Scripts\python.exe D:\nfsmw-rl\python\tools\probe.py`
   (add `--log probe_log.txt` to keep a record). Run the terminal as administrator if attaching fails.
3. Start a **Quick Race > Circuit**, 2 or more laps, 3 opponents, traffic off. Note the HUD speed unit (km/h or mph).
4. For each item below, record PASS or FAIL in this file with the date, and change its status to `VERIFIED (live, date)`.

| # | Item | What you do | Probe line to watch | PASS when |
|---|---|---|---|---|
| C1 | Attach and build check | Start probe in the main menu | header | `base=0x400000`, the SHA-256 line says MATCH, `flow` shows 3 in menus and 6 in race |
| C2 | Player pointer | Enter the race | `player V=` | Non-zero; `vt=0x8AA828 OK`; the same value from both the PLAYERS-list and ALL-list methods |
| C3 | Speed | Drive at a steady speed of about 100 km/h | `speed` | `mSpeed*3.6` stays within ±3 km/h of the HUD (or `*2.237` for mph); `mSpeed` goes negative when reversing; `|vel|` from VOL matches `mAbsSpeed`. Note which of `mSpeedometer` / `static_mph` equals the HUD number |
| C4 | Position | Drive straight about 200 m, then stop | `pos` | Two components change smoothly and the third (height) stays roughly constant on flat road; distance moved ≈ speed × time; `static_pos` (0x9386D8) equals `pos` (record yes/no) |
| C5 | Heading / axes | Turn 90° left, then 90° right | `fwd`, `heading` | The forward vector rotates in the horizontal plane; one of `heading_yup` / `heading_zup` changes by about ±90° for each turn. Record which one, and the up axis |
| C6 | Inputs | Steer fully left/right, press throttle, press brake, press the NOS key | `input` | steering goes to -1/+1 (record which sign is left), gas 0 to 1, brake 0 to 1, nos 0 to 1; `INP vt` is 0x8AC670 |
| C7 | Race state | Watch the whole countdown and the start | `race` | Note the exact moment each of `staging`, `activelyRacing`, `playMode` and `masterTimer.running` flips. Countdown = staging 1 / active 0; after GO = staging 0 / active 1 |
| C8 | Rival count | Count cars on the grid | `racers` / `airacers` | Number of non-human racers = opponents chosen (3); the AIRACERS list count is the same |
| C9 | Race position | Overtake one car, then let one pass | player `rank` | Matches the HUD position (1..4) after each change |
| C10 | Laps | Cross the start/finish line | `laps`, `totalLaps` | `laps` goes up by 1 per completed lap, matching the HUD; `totalLaps` equals the chosen lap count |
| C11 | Progress | Drive one full lap | `pctRace`, `pctLap` | Rises monotonically from about 0 toward 100 (or 1.0; record the scale); `pctLap` resets each lap |
| C12 | Rival state | Follow a rival closely | rival `pos`, `spd` | The rival's position is within a few metres of yours when side by side; its speed is plausible |
| C13 | Wrong way | Turn around and drive backwards about 50 m | `wrongWay` | Becomes 1 when the HUD shows WRONG WAY and returns to 0 when you turn back |
| C14 | Collision candidate | Hit a wall at low speed; bump a rival | `volStatus` bits | bit2 (wall) / bit3 (car) appear on impact. If not, mark the candidate FAILED; the plugin hook is used instead |
| C15 | Finish | Finish the race | `finished`, `hasBeenWon` | Player `finished` goes 0 to 1 on crossing the line; `hasBeenWon` is 1 if you won |
| C16 | Pause | Press Esc during the race | `simTime` | `simTime` stops while paused and resumes after |

Items that fail: record the observed behaviour in the row, mark them FAILED, and report before Task 3 (Gate: if the player-state items C2 to C6 fail, stop).
