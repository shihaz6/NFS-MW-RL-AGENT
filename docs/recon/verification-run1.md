# Recon verification, run 1 (live game, probe.py)

Source: `probe-run1.txt` (local, not committed). Game: patched 1.3 `speed.exe` from `game\` with the ThirteenAG widescreen ASI loaded. One circuit race, 2 laps, 3 AI rivals, about 2.4 minutes of racing (146 samples, 1 per second). The player drove forward, reversed, was overtaken and overtook, paused at the end. The race was not finished and no lap was completed.

## Gate (Task 2): PASSED
Attach OK, SHA-256 MATCH v1.3, MainLoop signature MATCH (the widescreen mod does not break the check). Player vehicle pointer valid (`vt=0x8AA828 OK`, PLAYERS-list and ALL-list agree). Position, speed and inputs respond correctly. Frame-hook work (Task 4) may proceed.

## Per-item results
| Item | Result | Evidence |
|---|---|---|
| C1 attach / flow | PASS | `flow=3` in menus, `flow=6` in race |
| C2 player pointer | PASS | `same=True`, `vt` OK in all samples |
| C3 speed | PASS | `mSpeed` is **metres per second** (distance/dt over 105 samples = 0.99 x mSpeed). Max 69.6 m/s (250 km/h), negative when reversing (-26 m/s) |
| C4 position | PASS | x,z are the ground plane, **y is up** (y range 10 to 113, x/z in the thousands). `static_pos` equals `pos` |
| C5 heading / axes | PASS | up vector is (0, 1, 0). Use `heading_yup`, range -180 to 180 |
| C6 inputs | PASS | steer -1..1, gas 0..1, brake 0..1, nos 0..1, handbrake 0. Which steer sign is left: not recorded |
| C7 race state | PASS, **doc corrected** | Loading: staging 0, active 0. **Countdown / pre-race: staging 1, active 1, with `simTime` frozen** (about 13 s here). **Running: staging 0, active 1.** The older doc text (countdown = staging 1, active 0) is wrong |
| C8 rivals | PASS | `racers=4` (1 human + 3 AI), airacers list count 3 |
| C9 rank | PASS (plausible) | rank moved 1..4 as the player was passed and overtook. A transient `rank=0` appears in the first seconds after loading; treat 0 as invalid |
| C10 laps / total laps | PARTIAL | `laps` stayed 0 (no lap finished). `totalLaps` read `None`; lap count derived from `raceLen / lapLen` gave 2, which matches |
| C11 progress | PASS | `pctRace` 0 to 44.3 (scale 0..100); `pctLap` is 2 x `pctRace` here (2 laps). Decreases while reversing, which is what the reward needs |
| C12 rival state | PASS | rival pos and speed plausible and close to the player when side by side |
| C13 wrong way | PASS, with caveat | `wrongWay=1` in 23 samples, all with negative speed; never 1 at speed above 5. It tracks reversing. It was not tested driving forward the wrong way round the track |
| C14 collision | INCONCLUSIVE | `volStatus` was 0 in all 146 samples. It is unknown whether a wall or car was hit. Candidate unconfirmed; the plan stays to hook the collision callback |
| C15 finish | NOT TESTED | race not finished; `finished` and `hasBeenWon` stayed 0 |
| C16 pause | PASS | `simTime` froze (118.494) once the game was paused and the rank/progress stayed constant |

## Consequences for the plan
- `simTime` is frozen during the pre-race phase, so reset detection must key on `staging`/`active`, not on time advancing. This fits the rule added in Task 7 (non-running frame seen first).
- Speed unit is m/s; observation scaling (`speed/100`) is sensible for 0 to 70 m/s.
- Y is the up axis; use x,z for track projection.
- Steering sign (derived from the log, no human note needed): positive `steer` increases `heading_yup` (49 samples at speed above 15 m/s, correlation 0.68; mean heading change +21.6 degrees per second at steer above 0.2, -15.2 at steer below -0.2). The Track/lateral sign convention must be calibrated against this, not against the words "left/right".
- Still open: `totalLaps` (derive from lengths), collision flag, finish detection (C15), forward-wrong-way behaviour.
