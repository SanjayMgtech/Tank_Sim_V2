# Crew use cases for the interior

What each crew member can do with the interior today, and what the T-90 model would support next.
Index: [README.md](README.md). Analysed 2026-12-21 from the live Blueprint, the skeleton and the source
`T90_Crew_Rig.blend` part list.

Status: ✅ works  ·  🟡 built but unverified on this tank  ·  ⬜ missing  ·  💡 possible, needs work

## What the T-90 model gives us
The `.blend` keeps every part as its own object (~210 parts); the FBX merges them into one mesh with one
material (`MI_T90_Crew_Cabin`). **26 bones since 2026-12-21** (Phase B): the original 6 (`Turret`, driver handles, driver foot pads) plus needles,
toggles, knobs, the commander grips and the new gunner yoke - [t90.md](t90.md). Driven so far: `Dial_01..03_Needle`.

## Driver (hull seat, does not traverse)
| Use case | Model parts | T-90 | VK1602 | Notes |
|---|---|---|---|---|
| Steer with the two levers (desktop: A/D, VR stick) - levers animate | `SM_Driver_Port/Starboard_Handle` (bones) | ✅ measured in PIE 2026-12-21 | ✅ | [driver-controls.md](driver-controls.md) |
| Steer by GRABBING the levers (VR, Levers mode) | same | ✅ confirmed in a headset 2026-12-21 (Levers mode) | ✅ | [t90.md](t90.md) |
| Gas + brake pedals (desktop W/S, VR stick; VR Levers mode: right/left trigger) | `SM_Driver_Port/Starboard_Foot_Pad` (bones) | ✅ triggers confirmed in a headset 2026-12-21 | ✅ | brake = reverse throttle, no separate brake channel |
| Clutch, gear lever, parking brake latch, horn button | `DriverPart_*` components (T-72 only) | ✅ host + 2 clients 2026-12-28, headset owed | - | [t72.md](../t72.md) |
| Look out through the periscope screen | `SM_Driver_Glass_*`, `DriverScreen` + `DriverSceneCaptureComponent` | ✅ components present | ✅ | |
| Driver panel (speed, position) | - | not wanted: real dials instead (user, 2026-12-22) | ✅ | `UTSDriverPanelWidget`; its vision buttons -> dash switches (plan A4) |
| Live dials: speed (big left, x10 km/h), RPM (second, x500), gear (small, top left) | `SM_Driver_Dial_01..03` | ✅ PIE + client 2026-12-22, headset look owed | - | dials 04..07 have nothing simulated behind them and stay still; warning lamps: T-72 only ([t72.md](../t72.md)) |

## Gunner (turret, traverses with the basket)
| Use case | Model parts | T-90 | Notes |
|---|---|---|---|
| Sit at the binocular sight | `SM_Gunner_Left/Right_Glass_1`, hoods | ✅ `GunnerScene` placed 8 cm behind the eyepieces | [crew-stations.md](crew-stations.md) |
| Aim + fire through the sight screen | `GunnerScreen` + `GunnerSceneCaptureComponent` (on `main_gun`) | ✅ | VR aims with the sticks, never the head |
| 💡 Pick up the handset to talk to the crew | `SM_Gunner_Handset` | ⬜ static | VR grab -> voice channel ([voice.md](../voice.md)) |
| 💡 Aim + fire with the two-handle panel (twist = traverse, tilt = elevate, triggers fire) | `Gunner_Yoke` (new 2026-12-21) | 🟡 bone + grips in the model, not wired | plan C3 |
| 💡 Sight zoom knob | `SM_Gunner_Knurl` (a 5 cm knob, not a handwheel) | 🟡 bone `Gunner_Knurl`, not driven | plan C5 |
| 💡 Ammo / mode buttons by poke | `SM_Gunner_Wall_Buttons`, `SM_Gunner_Gauge` | ⬜ | a small widget component on the wall, poke works already ([vr-hands.md](vr-hands.md)) |

## Commander (turret, two stations, switched with C / VR button)
| Use case | Model parts | T-90 | Notes |
|---|---|---|---|
| Scope station (twin-eyepiece sight) | `SM_Commander_Twin_*` | ✅ `CommanderScoopScene` | |
| Screen station (radar, attitude, vision modes, voice) | in front of `SM_Commander_Lower_Display` | ✅ `CommanderScreen` widget 2026-12-22 (desktop view; headset + clicks owed) | [commander-screen.md](../commander-screen.md) |
| 💡 Override traverse with the hand grips | `SM_Commander_Lower_Grip_L/R` | 🟡 bone `Commander_Grips`, not driven | plan C4 |
| 💡 Toggles for vision modes by poke | `SM_Commander_Toggle_Bank`, `SM_Commander_Small_Dial` | 🟡 bones `Toggle_1..8`, `Commander_Zoom_Knob` | widget over the toggle bank |

## Everyone
- ✅ The basket (`Turret` bone) traverses with the gun; Gunner and Commander ride it.
- ✅ Every crew member sees the driver's levers and pedals move (replicated input).
- 🟡 T-90 size (2026-12-21): REAL SIZE, drawn only for its own crew (was 0.55 / 0.65, then 0.515) - [t90-accuracy.md](t90-accuracy.md).
  `DriverSeat` set and the driver bay confirmed in a headset; gunner and commander seats still owed a headset look.
- ✅ The roof and hatch lids (`SK_T90_Crew_Covers`) are on the T-90 since 2026-12-21; hatches are always closed (no open-hatch use case yet).

## Suggested order
Full plan for gauges, switches, gunner and commander controls: [controls-plan.md](controls-plan.md); what the model
is missing (gunner handles, correct scale): [t90-accuracy.md](t90-accuracy.md).
1. ~~Driver levers + pedals on the T-90~~ - data done and measured 2026-12-21; headset test owed.
2. ~~`CommanderScreen` on the T-90, live driver dials~~ - done 2026-12-22 (no `DriverPanel`, by choice).
3. Settle the interior scale with a headset look.
4. Then the 💡 rows, each needing new bones or a widget.
