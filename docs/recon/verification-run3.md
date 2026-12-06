# Recon verification, run 3 (live game, probe.py)

Source: third section of `probe-run1.txt` (local, not committed). 61 racing samples (about 1 minute). Brake was used (2 samples, max 1.0). The race was restarted by the player at the start of this section; it was not finished.

## What this run shows
| Item | Result | Evidence |
|---|---|---|
| Race restart behaviour | OBSERVED | The first 5 samples show the previous, paused race (`simTime` frozen at 149.303, speed 10.2, pctRace 7.04). At the restart, `simTime` went **forward** (149.303 to 150.036), not back to 0, `staging` was 1 (countdown), speed 0, pctRace 0 and the car jumped about 464 m back to the start. `frame` and `t` are therefore **not** reset by a restart |
| `hasBeenWon` on restart | **NOT RESET** | `hasBeenWon` read 1 (left over from the run 2 win) in all 61 samples, including after the restart. Do not use `hasBeenWon` to detect a win. Use `finished == 1` together with the final rank (1 = win) |
| Rank | PASS | rank moved between 4 and 1 several times in a minute |
| Brake input | PASS | brake 0 to 1.0 when used |
| Collision (C14) | STILL INCONCLUSIVE | `volStatus`, `world`, `object` and `ground` were 0 in all 61 samples. It is not known whether a wall or car was hit in this run |
| Speed vs position | PASS | one apparent outlier (ratio 124) is the restart teleport, not a speed error |

## Consequences for the plan
- Reset detection must rely on the **non-running state seen after the reset** (staging 1 / countdown), not on time or frame going backwards. The Task 7 rule accepts a `running` frame after a non-running one, so this works; the "frame/t goes backwards" branch will not fire in the real game.
- `simTime` keeps counting across restarts. Any code that assumes it starts at 0 per race is wrong.
- Win detection: `finished == 1` and rank 1 at that moment. Not `hasBeenWon`.
- The first samples of a section may belong to the previous (paused) race: the plugin and env must treat a `staging 1` frame as the start of a new episode.
