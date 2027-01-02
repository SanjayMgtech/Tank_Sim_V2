# Demo videos of the T-72

_How the demo video is filmed, edited and checked, what the user disliked, and the current files. Read before filming anything._

Part of the project notes; the hard rules in the root [CLAUDE.md](../../CLAUDE.md) apply to everything here.

**Film only when the user says so** (2026-12-31). One "make a video" means one video.

## Current video (2027-01-01)
`Saved/Videos/T72_steering_demo.mp4` (184 MB) and `T72_steering_demo_small.mp4` (49 MB): 42.9 s, 1080p, 60 pictures a second. `Saved/` is not in git.
Made to show that the tank steers with its tracks, not like a car: one track runs slower than the other.

| Shot (name in `shoot.py`) | Shows | Left / right track |
|---|---|---|
| `pivot`, `pivot_high` | 1st gear, turns round the stopped right track; the same from above | 7 / 0 km/h |
| `turn3` | 3rd gear curve | 17 / 13 |
| `close` | the slower right track, 2nd gear | 13 / 7 |
| `road` | hard braking from 43 km/h on the road | same |
| `stop` | engine switched off | - |

Older, do not send: `T72_tracks_demo*` (shows the engine shake that was removed), `T72_driving_demo*` (before the suspension and turning fixes).
Not filmed yet: the cabin, engine start, a climb.

## Making one
Scripts: `Tools/DemoVideo/`. Needs Git Bash, node, ffmpeg and an NVIDIA card. Output: `Saved/DemoVideo/`.
1. `bash Tools/DemoVideo/film.sh sounds` once: exports the game's two engine loops.
2. `HZ=30 RX=960 RY=540 bash Tools/DemoVideo/film.sh try 45 pivot,road`: every 45th picture of some shots. **Look at them before filming in full.**
3. `bash Tools/DemoVideo/film.sh full`: all shots, about 30 minutes for 43 s. TempGuard running, nothing else heavy.
4. `node Tools/DemoVideo/edit.js full`: captions, track bars, sound, a full and a small file.

Shots are the list `SH` in `shoot.py` (place, heading, driving, camera); captions are the list `C` in `edit.js`.
Speeds in the picture are measured while filming: hull speed plus or minus turn rate x half the 2.79 m gauge.

## What makes it look good or bad
The user called the second video bad. Its faults, and what is done now:
- **Shadow side, too dark:** the sun on Sumerpur shines toward (0.40, -0.59, -0.70), so put the camera at a world angle of about 95-165 deg from the tank.
- **Lamps glared red and yellow:** `dark()` sets every lamp on the tank to 0, in the film only.
- **Empty orange ground:** use places with houses and trees: (-409000, -155000), (-409000, -175000); road (-396750, -386500) heading 150.
- **Big caption boxes:** now one thin bar. Short plain sentences.
- Picture settings (`GRADE`): exposure +0.45, shadow gamma 1.2, film toe 0.5. They belong to the film camera; the game is unchanged.

## Traps
- The last picture of every shot is empty (the tank is removed before it is taken) and flashed at each cut. `edit.js` drops it.
- ffmpeg's `concat` list shifted everything by one picture. Use numbered pictures (`seq/`).
- Use `-UseFixedTimeStep`, or the movement in the film is not the real movement.
- The crew does not see their own tank rock at engine start / stop, so `stop` leaves the seat before filming.
- The film run is a single game without sound; the engine sound is added in `edit.js` from the recorded revs.

## Check before sending
Every picture present; no flashes (ffmpeg `signalstats`, brightness of each picture against its neighbours: 0.4 of 255 at most here); tilt and height change
smoothly in `tel.json`; the first picture of each shot has the right caption; listen to the sound (nobody has judged it yet).

**Credits must stay in the picture:** T72M1 by DustyMojito (CC BY 4.0), Copernicus DEM, Copernicus Sentinel, OpenStreetMap ([terrain.md](terrain.md)).
