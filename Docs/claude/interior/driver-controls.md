# Driver controls - levers and pedals, end to end

Index: [README.md](README.md). Per-tank data: [t90.md](t90.md), [vk1602.md](vk1602.md). Hands: [vr-hands.md](vr-hands.md).

## The pipeline
```
desktop W/S/A/D, VR stick (Stick mode)  --\
VR triggers = pedals, VR grips = levers --+--> ServerSetDriveInput --> CurrentDriveInput (replicated)
            (Levers mode only)                                            |
                                     ThrottleControl / TurningControl <---+---> GetInterior*Alpha (smoothed)
                                                                               --> interior AnimBP --> bones
```
- **Everything reads the replicated `CurrentDriveInput`**, so Gunner and Commander see the same lever positions.
- Smoothed in `Tick` with `FInterpTo` (`InteriorControlInterpSpeed`, 8; 0 disables) - raw input is a step.
- Accessors on `ATSTankControllerBase`: `GetInteriorThrottleAlpha` / `BrakeAlpha` (0..1, from X > 0 / X < 0),
  `GetInteriorSteeringAlpha` (-1..1), `GetInteriorLeft/RightLeverAlpha` (0..1). VK-only pose accessors:
  `GetInteriorGas/BrakePedalRotation|Location`, `GetInteriorLeverRotation|Location(bLeft)`.
- **Brake = reverse throttle.** The vehicle has no separate brake input; repoint `GetInteriorBrakeAlpha` if one is added.
- `bLogInteriorControlState` logs the alphas.

## Stick / Levers mode (`ETSDriveControlMode`, Analog / Manual)
- `ATSTankPlayerState::DriveControlMode`, replicated, **Analog by default**. Rules in `ATSGameMode::TrySetDriveControlMode`;
  `ServerSetDriveControlMode` (self) and `ServerHostAssignPlayerToDriveControlMode` (host-gated, re-checked on the server);
  `TSDriveMode Analog|Manual`; **Stick / Levers** buttons on each crew-assignment row.
- **Manual is refused for a non-VR player** (it would leave them no control); the row disables the button.
- In Manual, `ATSCrewPawn::Input_Drive` returns early so the stick cannot fight the hands.
  `Input_DriveReleased` is deliberately NOT gated - a mode switch mid-hold must still stop the tank.

## Manual (VR hands) driving - all on `ATSCrewPawn`, gated on `IsLocalManualDriver()`
| Control | `IMC_Driver` binding | Action |
|---|---|---|
| gas pedal | right trigger axis | `IA_DrivePedalGas` (Axis1D) |
| brake pedal | left trigger axis | `IA_DrivePedalBrake` (Axis1D) |
| left / right lever | `*_Grip_Click` (Touch, Vive), `ValveIndex_*_Grip_Force` | `IA_LeverGripLeft/Right` (Bool, **`bConsumeInput=false`** - the grips are also `IA_Grab`/`IA_Interact` in `IMC_Shared`) |
- Pedals are triggers because a seated VR player has no feet on anything (design choice).
- `ComputeManualDriveInput(Gas, Brake, LeftPull, RightPull)` = (gas - brake, right - left), clamped. Static and pure, tested.
  Left lever alone gives negative steering, the same sign as the stick and the animation.
- Sent through the **same `ServerSetDriveInput`** every frame while non-zero (Unreliable RPC; the server's dead-man switch
  releases after 0.5 s), plus one terminal (0,0) on going idle. `UpdateAimTickEnabled` -> `ResetManualDriving` sends that
  STOP whenever the player stops being a manual driver, so leaving Manual cannot strand an input.
- **Grab:** grip press -> `TryGrabLever`; the hand must be within `LeverGrabRadius` of the tank's `Left/RightLeverGrabSocket`
  (socket OR bone, found on whichever skeletal mesh has it - `FindLeverGrabMesh`). Each hand takes only its own side.
  Every press logs `[ManualDrive] Left grip: hand 42.3 cm from lever grab point (reach 15.0) -> GRABBED`.
- **Pull** = `dot(handDelta, LeverPullAxisLocal) / LeverPullDistance`, 0..1, hand recorded in **tank space** so driving
  along never reads as pulling. Release springs the lever back.
- **The held lever is drawn from the hand** on the driver's own machine: `SetLocalLeverPullOverride` (local, unsmoothed),
  because both levers pulled equally is zero steering and the replicated pose would show both at rest.
  `LeverOverrideTank` stops a seat change stranding it. Other crew still see the steering-derived pose.

## Checklist - enabling grab-driving on a new interior (all data, no code)
1. Interior AnimBP moves the lever and pedal bones from `GetInteriorLeft/RightLeverAlpha` and `GetInteriorThrottle/BrakeAlpha`.
2. Sockets `LeverHandle_L` / `LeverHandle_R` on the **handle tips** (`animation_query add_socket`), parented to the lever bones
   so they ride the animation. Measure from the mesh, not by eye.
3. On the tank Blueprint CDO: `LeverPullAxisLocal` = the direction the handle tip moves from alpha 0 to 1, in tank space;
   `LeverPullDistance` = that travel in cm (keeps the lever 1:1 under the hand); `LeverGrabRadius` if the cabin is cramped.
4. Verify: `-game` client with `TSAutoDrive` + `bLogInteriorControlState` (Analog), then a headset in Levers mode.
   Do NOT inject `CurrentDriveInput` with `set_editor_property` on a PIE component - it read back (1,0) while the
   C++ getter returned (0,0). Drive the real entry point.

## Verified vs owed
VK1602: driving, poses and grab confirmed by the user in a headset. T-90: steps 1-3 done and the lever/pedal motion
measured in PIE on 2026-12-21; the headset half of step 4 CONFIRMED by the user 2026-12-21 (Levers mode: grab + trigger driving work). ⚠ A new VR driver starts in Stick (Analog) mode - grips and triggers do nothing until `TSDriveMode Manual` or the Levers button.
**Quick PIE check without a second process:** in WarZone PIE run `TSTeam A`, `TSRole Driver`, `TSStartMatch`, then
`TSDrive <throttle> <steering> <seconds>`, and read `LeverHandle_*` socket locations off `Tank_SkeletalMesh` in a probe.
Owed on any tank: the Index grip (`Grip_Force` on a Bool action) and whether 15 cm reach feels right.
