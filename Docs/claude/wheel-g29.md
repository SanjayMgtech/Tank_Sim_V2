# Steering wheel (Logitech G29) and gear shifter

Unreal does not recognise a G29, so `UTSWheelInputSubsystem` (`Player/TSWheelInputSubsystem.*`) reads it from Windows and passes it on
as **Enhanced Input keys**. Runs only on the machine whose player is the Driver; not in VR Levers mode.

wheel -> `TSWheel_*` keys -> `IMC_Driver` -> `IA_Wheel*` actions -> `ComputeWheelDrive` -> `ServerSetDriveInput` (as the keyboard)

| G29 | Key | Action | Does |
|---|---|---|---|
| Wheel | `TSWheel_Steering` | `IA_WheelSteering` | steering; 180 deg either way = full, 4 deg dead zone |
| Right pedal | `TSWheel_Gas` | `IA_WheelGas` | gas |
| Middle pedal | `TSWheel_Brake` | `IA_WheelBrake` | brake |
| X | `TSWheel_Button0` | `IA_WheelReverse` | forward <-> reverse (3 s message on screen) |
| Paddles | `TSWheel_Button5` / `4` | `IA_WheelLeftLever` / `RightLever` | left / right lever fully pulled |
| Left pedal | `TSWheel_Clutch` | `IA_DriverClutch` | clutch (T-72). Read from Windows axis U, a guess: check with `TSWheel status` |
| Square / circle / triangle | `TSWheel_Button1` / `2` / `3` | `IA_DriverManualGears` / `ParkingBrake` / `Horn` | manual gears / parking brake / horn (T-72) |
| R2 / L2 | `TSWheel_Button6` / `7` | `IA_DriverGearUp` / `GearDown` | gear up / down, clutch pressed (T-72) |
| L3 / R3 | `TSWheel_Button11` / `10` | `IA_DriverTurnLeft` / `TurnRight` | turn signal switch (T-72) |
| Share | `TSWheel_Button8` | `IA_DriverEngine` | start / stop the engine (T-72) |
| Options | `TSWheel_Button9` | `IA_DriverDomeLight` | dome light (T-72) |
| + / - | `TSWheel_Button19` / `20` | `IA_DriverHandThrottle` | hand throttle, hold (T-72) |
| Driving Force Shifter 1-6 | `TSWheel_Button12`..`17` | `IA_DriverShifter` | that gear (T-72) |
| Shifter reverse (push down) | `TSWheel_Button18` | `IA_DriverShifter` | reverse |
| Force feedback | - | - | not used |

## Driving Force Shifter (H-pattern, plugs into the wheel)
- Button numbers are from [Logitech's table for the G29](https://support.logi.com/hc/en-ca/articles/360023349293-Program-gear-assignments-on-the-Driving-Force-Shifter-using-Logitech-Gaming-Software).
  To check: hold a slot and run `TSWheel status` (1st = `0x1000`, reverse = `0x40000`).
- `IA_DriverShifter`'s value is the gear, set per key by a Scalar modifier in `IMC_Driver`; reverse is -10 so it beats 6th if both report.
- **T-72:** putting the lever in a slot switches to manual gears and asks for that gear; the clutch must be down. Refused (clutch up, or engine too
  fast): message on screen, and the gear goes in as soon as it can. Out of every slot for 0.3 s = neutral, also with the clutch down.
- The shifter has 6 gears, the T-72 has 7: from 6th press R2 with the clutch down.
- It acts only when the lever **moves** (`FTSWheelShifter`), so R2 / L2, the keyboard and the VR lever still work, and square goes back to automatic
  until the lever is moved again.
- **Other tanks:** any forward slot = forward, reverse slot = reverse.

- **Change a control in `IMC_Driver`** (keys are listed under "Steering Wheel", buttons 0-23). The Dead Zone modifier sets dead zone and
  range as a share of the 450 deg to one side: lower 0.0089 = 4 deg, upper 0.4 = 180 deg. Pedals: lower 0.05.
- The actions are set on `BP_TSDesktopPawn` and `BP_TSVRPawn`; the subsystem reads their values (no bindings), so `ATSCrewPawn::Input_Drive`
  stays out while the wheel commands. Keys are registered in the game module's `StartupModule`, before the assets load.
- **Windows joystick API (winmm), not Unreal's RawInput plugin:** RawInput is experimental, numbers axes by position and reads 0
  until an axis first moves.
- **The brake pedal never reverses.** Negative throttle is brake AND reverse here, so the pedal lets go below 30 cm/s.
- **A parked tank ignores the wheel**, or a wheel left off centre would make it pivot on its idling engine.
- A pedal counts only after it has been seen released once. The game window must be in front.
- Which Windows axis is which, inverted pedals and USB ids: `[/Script/Tank_Sim_V2.TSWheelInputSubsystem]` in `DefaultGame.ini` (`Axes`, `ProductIds`),
  all defaults for now.
- Console: `TSWheel status` (live values), `TSWheel scan` (wheel plugged in after the game started; lists every controller).
- **Test without a wheel:** `-TSWheelSim="seconds,steer,gas,brake,buttons,clutch;..."` on a client seated as Driver, plus
  `-LogCmds="LogTankSim Verbose"` for one status line a second. It feeds the same keys as a real wheel. Steer is -1..1 over the whole 900 deg; buttons are a bit mask (X 1, square 2, circle 4, triangle 8, paddles 16 / 32, R2 64, L2 128).

## Tested
`TankSim.Wheel.Mapping` (also the shifter; through the real `IMC_Driver`), keyboard W+D after the change, and a networked T-72 drive with the simulated wheel: parked wheel ignored, gas, steering, brake held 4 s without
reversing, reverse, paddle pivot. **Not tested: a real G29.** Axis (X, Y, R) and button (0, 4, 5) numbers and USB ids (046D:C24F, C260) are
the usual ones, unconfirmed.
Shifter, simulated and networked: T-72 clutch-up refusal, 1st to 3rd, neutral, reverse, R2 to 7th, 5th to 2nd refused at 50 km/h and
taken once slower; T-90 forward / reverse.
**Not tested: a real shifter.**

## Known gaps
- The brake is gradual on the T-72 only (`bGradualBrake`, see [t72.md](t72.md)); on other tanks any press is full brake.
- No lasting forward / reverse indicator.
- Rolling downhill in reverse the T-72 reached 18 km/h: no engine braking above maximum revs.
