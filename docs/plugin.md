# nfsrl plugin (Task 4: loader, state export, logging)

`plugin/` builds `nfsrl.asi`, a 32-bit DLL that Ultimate ASI Loader (`game\dinput8.dll`, already installed) loads from `game\scripts\`. It exports the game state once per frame over TCP `127.0.0.1:5555` as the newline-delimited JSON of `python/nfsrl/protocol.py`. It reads game memory only. The single write is the hook described below. Controls, reset and time scale come in Task 5. Commands that arrive now are received, logged once and ignored.

## Build, test, install

```powershell
powershell -ExecutionPolicy Bypass -File plugin\build.ps1            # configure + build + 8 offline tests
powershell -ExecutionPolicy Bypass -File plugin\build.ps1 -Install   # same, then copy nfsrl.asi to game\scripts\
```

Toolchain: `C:\mw\x32\mingw32\bin` (i686 g++ 16.2, cmake, ninja). The script puts it on PATH. The DLL is statically linked and imports only KERNEL32, WS2_32 and the Windows UCRT (`api-ms-win-crt-*`, part of Windows 10/11). Build outputs live in `plugin\build\` and are not committed. That folder also holds `nfsrl_wronghash.asi`, a self-test build whose expected hash is deliberately wrong, so it must always refuse.

## Load sequence (`dllmain.cpp` → `plugin.cpp`)

1. Open `nfsrl.log` next to `speed.exe` and log `nfsrl loaded ...`.
2. Gate (`version_check.cpp`). All four checks must pass:
   - the SHA-256 of `speed.exe` is `80774c2e...253c`;
   - the image base is 0x400000;
   - the MainLoop entry bytes at 0x663D30 are `E8 0B 91 DF FF E8 16 39`;
   - the hook site 0x66667D holds `E8 AE D6 FF FF`, a call to 0x663D30.
   On any mismatch the plugin logs `REFUSED to patch: <reasons>` and does nothing more, and the game runs unmodified.
3. Hook (`hook.cpp`). The plugin rewrites only the rel32 of main's `call MainLoop` at 0x66667D so it points at an assembly stub. The stub saves the registers, flags, x87 environment and MXCSR. It then runs the frame callback (C++ exceptions are contained) and tail-jumps to MainLoop with the original stack. On process exit the original bytes are restored. The module is pinned while hooked.
4. Server thread (`server.cpp`). It is created last, and Winsock is only touched on that thread. It accepts one client at a time, and a new connection replaces the old one.

## Per frame (game thread, never blocks)

`read_game_state()` reads memory through `ReadProcessMemory` on its own process, so a bad pointer returns an error instead of faulting. `encode_state()` encodes the result. If encoding returns an empty string because of a non-finite value, the frame is skipped and logged. Otherwise the line goes to `TcpServer::publish_state()`, which uses a newest-wins mailbox with a try-lock and an event signal. `collided` is latched there: it is sent as true on every frame until the server thread has taken a frame that carried it, so a client that skips frames still sees each collision. The latch clears outside `running`. Without a client, frames are consumed and discarded.

The server thread sends whole lines only. It takes the newest frame from the mailbox whenever the socket accepts data, and frames published in between are dropped. The plugin-side backlog is bounded: the client socket's `SO_SNDBUF` is 8 KiB (`CLIENT_SNDBUF_BYTES` in `server.cpp`, about 8-16 lines). The client's own kernel receive buffer is **not** bounded by the plugin. A client that reads slower than the game frame rate therefore still finds older lines queued on its side, up to its receive-buffer size. It must drain to the newest line itself; that Python client change is a separate follow-up. When the client disconnects, the game is unaffected. `poll_command()` pops from a bounded queue with a try-lock. The log gets race-state transitions, connects and disconnects, and stats every 18000 frames. Nothing is logged per frame.

## State mapping (`game_state.h` has the authoritative comments)

| Protocol field | Source | Status |
|---|---|---|
| `player.x`, `player.y` | game x, game **z** (ground plane) | verified: y is up (run 1, C4/C5) |
| `player.z` | game y (height) | verified |
| `player.speed` | PVehicle `mSpeed`, m/s, signed | verified (C3) |
| `player.progress` | `mPctRaceComplete / 100` (0..1, whole race) | verified scale 0..100 (C11) |
| `heading` | `atan2(fwd.z, fwd.x)`, **radians** | same plane and convention as `track.py` tangents |
| `steer` | PInput steering −1..1 | verified range; positive steer increases probe `heading_yup` (run 1), so it **decreases** protocol `heading` (= π/2 − heading_yup) |
| `rivals[]` | non-human GRacerInfo → simable table → Volatile; speed = \|velocity\|, progress = pct/100 | verified plausible (C12); unreadable rivals skipped |
| `position` | `mRanking`. 0 or more than the racer count is invalid: report the last valid rank of this race, or 0 if none yet. Forgotten on loading and countdown | verified (C9); 0 is transient |
| `num_racers` | GRaceStatus racer count | verified (C8) |
| `lap` | laps completed (0 at the start, +1 per line crossing) | verified (run 2, C10) |
| `laps` | `1 + round((raceLen − firstLap) / lapLen)`; else `u8 [[PARMS+4]+0x28]`; else 1 | derived value verified = 2 for 2 laps; `totalLaps` is not readable |
| `wrong_way` | AIVehicleHuman byte +0x79C (vtable checked) | tracks reversing (C13); forward-wrong-way not tested |
| `collided` | **UNCALIBRATED proxy**, latched until delivered (see above): an event fires when `(prevSpeed − speed)/dt > 25 m/s²`, brake < 0.5, running, dt > 0, and the position jump is ≤ 50 m | volStatus candidate FAILED (run 3) and is not used |
| `race_state` | see below | |
| `t` | `Sim::_mTime` | not reset by a restart (run 3) |
| `frame` | plugin frame counter since load | not reset by a restart |

`race_state`, checked in this order:

| race_state | Condition | Evidence |
|---|---|---|
| `loading` | not in game (flow ≠ 6), or any pointer on the player path is null or invalid (including GRaceStatus and the player's human racer entry) | |
| `countdown` | staging = 1 (pre-race: staging 1 and active 1, sim time frozen) | runs 1 and 3 |
| `finished` | the player's `finished` flag = 1. It is checked before `running` because activelyRacing stays 1 after the finish | run 2 |
| `running` | staging 0 and activelyRacing 1 | |
| `loading` | staging 0 and activelyRacing 0 | |

Two more rules:
- Staging 1 takes precedence over `finished`, so every restart reads as countdown.
- `hasBeenWon` is never used: a restart does not reset it (run 3). A win is `finished` plus position 1.

## Live checks (PENDING-USER)

These checks need the running game; the step list is in the Task 4 report. In short:
- the log shows `hook installed` and `server: listening on 127.0.0.1:5555`;
- 100 streamed lines parse and match `probe.py`;
- killing the client mid-race keeps the frame rate;
- `nfsrl_wronghash.asi` refuses;
- check L4 (one frame callback per rendered frame).
