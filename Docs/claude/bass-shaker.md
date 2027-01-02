# Bass shaker (seat vibration)

`UTSShakerSubsystem` (`Tank/TSShakerSubsystem.*`) turns what the tank this PC crews is doing into a 20-80 Hz signal on its **own Windows sound
output**. No SDK or driver is involved: amplifier and shaker are plain audio parts, so any make works. Nothing is replicated.

## Hooking it up
PC -> USB sound adapter -> 3.5 mm / RCA cable -> amplifier -> speaker wire -> shaker bolted under a rigid seat. Planned parts: Nobsound NS-21G
amplifier (bass filter 20-160 Hz, 19 V adapter) and Douk BS-1 shaker (50 W, 6 ohm).
1. Keep the USB adapter **out** of Windows' default output, or game sound and voices reach the seat too.
2. In Windows set the adapter's volume to 100 and turn its sound enhancements off. Amplifier volume at the lowest, bass filter at 80 Hz or above.
3. In the game console: `TSShaker list`, then `TSShaker on <part of the name>`, for example `TSShaker on USB`.
4. `TSShaker test` (one jolt, then an 8 s sweep) while turning the amplifier up slowly. Stop where the shaker starts to knock.

The output, strength and on/off are remembered on that PC (`GameUserSettings.ini`, `[TSShaker]`) and start by themselves next time.

| Command | Does |
|---|---|
| `TSShaker list` / `status` | sound outputs / what is shaking now |
| `TSShaker on [name]` / `off` | start (same output as last time without a name) / fade out and stop |
| `TSShaker strength 0..1` | overall strength, 0.7 at first |
| `TSShaker test` | jolt and sweep, works without a tank |
| `TSShaker on wav` | no hardware: writes `Saved/Shaker.wav` when switched off |

It never picks another output by itself: a missing one is looked for every 2 s, so the adapter can be plugged back in.

## What shakes
| Source | Signal | Based on |
|---|---|---|
| Engine | 2 shakes per turn: 27 Hz at 800 rpm, 67 Hz at 2000 | real rpm; the V12's 6 firings per turn are too fast to feel |
| Tracks | speed / link length, 20-80 Hz, full at 40 km/h | 13.7 cm link (RMSh track) from memory, not confirmed by a source; the later UMSh is 16.4 cm |
| Rough ground, hard braking | low rumble from the hull's acceleration | our tank's movement |
| Gear change, cannon, machine gun | jolt | gear and ammo, which reach every PC |
| Engine catching or coming to rest (T-72) | jolt, then silence while it is off | [t72.md](t72.md), starting and stopping |

Pitches follow the tank; **all strengths are estimates** to tune on the real seat: `FTSShakerTuning`, `[/Script/Tank_Sim_V2.TSShakerSubsystem]` in
`DefaultGame.ini`, for example `Tuning=(CannonJolt=1.2)`. A soft limit keeps the total under the strength setting.

## Tested
`TankSim.Shaker.Signal`; networked T-72 drives recorded to a file (0-27 km/h, gears, braking, 2 cannon shots, machine gun: 99.5 % of the driving
signal between 18 and 85 Hz, no clicks); real playback on the laptop's own output; a missing output.
**Not tested:** the real shaker and amplifier, a USB adapter, unplugging during play, a packaged build.

Test scripts: a server command from Python needs `DEFER` (`DEFER TSFire C`), or it runs on that PC only.
