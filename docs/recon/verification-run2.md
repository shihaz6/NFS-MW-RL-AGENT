# Recon verification, run 2 (live game, probe.py)

Source: second section of `probe-run1.txt` (the probe appends to the same log file; local, not committed). Same patched game and ASI setup as run 1, a different track (z about -340 to 830, x about -4550 to -3620). A full 2-lap circuit race against 3 AI rivals, 155 samples (about 2.6 minutes), driven to a win. No braking was used, no walls or cars were deliberately hit.

## Results (items that run 1 left open)
| Item | Result | Evidence |
|---|---|---|
| C10 laps | PASS | `laps` 0 to 1 at 04:55:45 (pctRace 50.1, pctLap resets to 1.4), 1 to 2 at 04:56:57. Race length 6821.8, first lap 3369.5, lap 3452.3, derived laps 2. `totalLaps` still reads `None`; derive it from lengths |
| C11 progress | PASS | `pctRace` 0 to 100.0; `pctLap` max 99.88 |
| C15 finish | PASS | At the final line: `finished` 0 to 1 and `hasBeenWon` 0 to 1, `laps=2`, `pctRace=100.0`, `rank=1` |
| C14 collision | STILL INCONCLUSIVE | `volStatus` 0 in all 155 samples; no deliberate impact was made |
| C13 wrong way | not exercised | `wrongWay` 0 throughout (never reversed) |
| C3/C4 | PASS again | distance/dt over 139 samples = 0.998 x `mSpeed` |

## Behaviour at the finish (matters for the env and plugin)
- `activelyRacing` stays 1 and `staging` stays 0 after the finish. **Finish must be detected from the player's `finished` flag, not from `activelyRacing`.**
- `simTime` stops advancing about 0.05 s after the finish (126.225 for the last 5 samples) and the car keeps its speed value (58.0). The game stops stepping the sim at the post-race screen.
- Rank is final (1) at the line.

## Consequences
- The protocol's `race_state == "finished"` maps to `finished == 1` (now verified).
- The env already terminates on `finished`; the frozen `simTime` after finish is harmless because the episode ends at that frame.
- Remaining unverified: collision flag (needs a deliberate wall and car impact run), forward-wrong-way behaviour, braking input sign check (brake was 0 all run in this race; run 1 saw brake 0..1).
