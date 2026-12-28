# Plan: gauges, switches, gunner and commander controls (T-90)

Index: [README.md](README.md). Why some of this needs Blender work: [t90-accuracy.md](t90-accuracy.md).
Written 2026-12-21. Build status per use case: [crew-use-cases.md](crew-use-cases.md).

## How aiming and firing work TODAY (code, `ATSCrewPawn`)
- **Gunner** has ONE aim command. Mouse (desktop) or right stick (VR, `ApplyVRStickSlew`) moves it;
  `UpdateGunnerAim` turns it into a world aim point; the tank then turns the **turret** toward its yaw and the
  **gun** toward its pitch. So turret and gun already move as separate axes - from one input, which is also how
  the real T-90's two-handle panel works (twist = traverse, tilt = elevate).
- Fire: `IA_FireMainCannon`, `IA_FireMachineGun`, `IA_Fire` (+ `IA_SelectMainCannon/MachineGun`, `IA_ReloadWeapon`).
  Nothing in the interior is touched to fire.
- **Commander**: switches between the sight and the screen station (`IA_SwitchCommanderStation`), turns his own
  view independently of the turret (`IA_RotateCommanderView` -> `AddCommanderViewYaw`), requests intel and issues
  crew commands (`ETSCrewCommand`: Regroup, HoldPosition, Advance, Retreat). He cannot aim or fire the gun.

## What the model offers (pieces found inside each part)
| Part | Inside it | Use |
|---|---|---|
| `SM_Driver_Dial_01..07` | 10 pieces each, one is the **needle** | speed, engine RPM, gear, + 4 more |
| `SM_Driver_Pilot_Lights` | **12 lamps** (lens + bezel): a row of 6 and a 2x3 block | warning lamps |
| `SM_Gunner_Gauge` | one dial with a needle | e.g. gun elevation or rounds left |
| `SM_Gunner_Wall_Buttons` | 71 pieces | ammo selector / autoloader panel |
| `SM_Gunner_Knurl` | a 5 cm knurled knob (not a handwheel) | sight zoom |
| `SM_Gunner_Handset` | handset | crew intercom |
| `SM_Commander_Lower_Grip_L/R` | two grips under the sight | turn the commander's view; override button |
| `SM_Commander_Toggle_Bank` | **8 toggles** (2 columns x 4 rows) | vision modes, lamps, radio |
| `SM_Commander_Small_Dial` | knob | sight zoom |
| `SM_Commander_Crank`, `_Lever` | crank, lever | manual cupola traverse; spare |
| `SM_Commander_Lower_Display` | display | `CommanderScreen` widget ([commander-screen.md](../commander-screen.md)) |
Today all of this is one merged mesh with 6 bones, so none of it can move.

## Design (one pattern for everything, data in the Blueprint - RULE 8)
1. **Blender**: give each needle and each toggle lever its own bone (`Dial_01_Needle`, `Toggle_1`...), add the
   gunner's two handles with bones. Re-import onto the existing skeleton ([t90-accuracy.md](t90-accuracy.md)).
2. **Gauges** read a value the tank already has (`ForwardSpeedMPH`, engine RPM and gear from the Chaos movement
   component, gun pitch, ammo count) through `GetInterior*` accessors, the same way the levers do. The AnimBP turns
   each needle; the sweep is data on the tank BP (`InteriorGauges`), NOT an alpha like the levers: a dial sweeps 240°, and an alpha blend takes the short way round. Values
   with no simulation behind them (fuel, coolant) stay at a fixed resting value until there is one.
3. **Lamps**: small emissive stand-ins (or one light each) placed as named components over the lenses; C++ switches
   them on from tank state (engine on, Levers mode, damage, low ammo, turret not traversing...).
4. **Switches**: a named box component on each switch (`Switch_<Action>`). VR: poke it (poke already works,
   [vr-hands.md](vr-hands.md)). Desktop: click it at the station. Pressing sends the same server call a key would,
   so a switch is just another way to press a key - no second code path. The toggle bone shows the replicated
   state, so every crew member sees it flip.
5. **Gunner handles (VR)**: grip a handle and the hand owns the aim, like the driver's levers: twisting the hands
   left/right traverses the turret, tilting them forward/back elevates the gun (a rate, like the stick today). Right
   trigger fires the main gun, left trigger the machine gun. Desktop keeps the mouse.
6. **Commander grips (VR)**: grip to turn the commander's view (today's stick axis); a button on the grip is
   **target designation** - the turret slews to where the commander is looking and the gunner's aim follows. That
   is a new server-authorised action (commander overrides gunner aim) and needs its own test.

## Plan (2026-12-21) - each step is one change, tested before the next (RULE 3)
Values the tank already has: `ForwardSpeedMPH`, `CurentRPMRatio` (sic), gear from the Chaos movement component,
`TurretsRot`/`GunsRot`, ammo from `UTSTankWeaponComponent::GetMainCannonAmmo/GetMachineGunAmmo`. Poke on any
`UWidgetComponent` already works ([vr-hands.md](vr-hands.md)). Done before this plan: scale 0.55/0.65, roof, levers,
pedals.

### Phase A - Unreal only, no Blender (can start now)
| # | Use case | How | Test |
|---|---|---|---|
| A0 | ✅ Driver head in the right place | `DriverSeat` (191.1, 1.3, 149.8), set by the human 2026-12-21 | verified on a fresh spawn |
| A1 | ❌ Driver panel - DROPPED 2026-12-22 (user) | speed is on the real dials (C1); its vision-mode buttons become dash switches in A4 | - |
| A2 | ✅ Commander screen (2026-12-22) | `CommanderScreen` widget component in front of `SM_Commander_Lower_Display` ([t90.md](t90.md)) | seen from the seat on desktop; owed: headset look, clicking / poking its buttons |
| A3 | ✅ Pilot lamps on the T-72 (2026-12-24); T-90: not placed yet | `Lamp_<ETSInteriorLamp>` mesh components, server decides, one replicated bitmask ([t72.md](../t72.md), "Driver warning lamps") | `TankSim.Interior.Lamps`; lamps followed a two-process drive on the client |
| A4 | Switches by poke / click | One `UTSInteriorSwitchComponent` (widget-less box) per switch, named `Switch_<Action>`, placed on the toggle bank and gunner wall. Poke (VR) or click (desktop) calls the SAME server function as the key - no second path. First set: DRIVER vision mode (the T-90 has no driver panel), commander vision mode, station toggle, request intel; gunner select cannon / MG, reload | automation test: pressing a switch == pressing the key (same RPC, same permission check); PIE log |
| A5 | Handset -> intercom | Grab `SM_Gunner_Handset` area (VR) = push-to-talk on the crew channel ([voice.md](../voice.md)) | voice routing test + headset |

### Phase B - ✅ DONE 2026-12-21 (20 bones + gunner yoke, re-imported; details in [t90.md](t90.md))
New bones only, every existing bone and socket name kept ([t90-accuracy.md](t90-accuracy.md) re-import rules):
`Dial_01..07_Needle` (driver), `Gunner_Gauge_Needle`, `Toggle_1..8` (commander bank), `Commander_Grips` (one bone, both grips),
`Gunner_Knurl`, `Commander_Zoom_Knob`, and **new geometry**: the gunner's two-handle control under the sight, ONE bone `Gunner_Yoke` (both grips move together, like the real panel).
Verified after import: old 6 bones unchanged (0.0000 diff), new bones within 0.005 cm of Blender, `LeverHandle_L/R` unchanged in PIE, AnimBP + T-90 BP compile, basket still (-3,0,55) x0.65, `TankSim.*` 18/18.

### Phase C - needs Phase B
| # | Use case | How | Test |
|---|---|---|---|
| C1 | ✅ Live driver gauges (2026-12-22): speed, RPM, gear | `InteriorGauges` on the tank BP + `GetInteriorGaugeRotation(index)`; one AnimBP node per needle ([t90.md](t90.md)) | `TankSim.Interior.GaugeAngle`; host + client read the same; owed: headset look |
| C2 | Toggles flip | toggle bone shows the replicated state set by A4's switches | PIE: two clients see the same toggle |
| C3 | Gunner aims + fires with the handles (VR) | grab like the levers; twist = traverse rate, tilt = elevation rate into the existing gunner aim; right trigger main gun, left MG; desktop keeps the mouse | maths unit test; headset |
| C4 | Commander grips + target designation | grips turn the commander view; grip button = new server action: turret slews to the commander's aim, gunner aim follows | new permission/replication test; two-process run |
| C5 | Sight zoom knob | `Gunner_Knurl` turn = sight FOV | PIE: FOV changes |

### Not planned yet
Open hatches / turn out, ammo carousel (model has none). Clutch, gear lever, parking brake and horn: done on the T-72 2026-12-28 ([t72.md](../t72.md)).
