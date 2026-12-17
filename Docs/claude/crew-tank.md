# Crew stations and the tank interior

_Team tank and role inputs, bRequiresControllerForInputs, crew seats on the turret, periscope render-target cost, interior driver controls (pedals/levers AnimGraph), the baked VK1602 interior._

Part of the project notes; the hard rules in the root [CLAUDE.md](../../CLAUDE.md) apply to everything here.

## ✅ VR crew wiring — team tank, role inputs, crew seats (2026-09-07)

Feature work, not port repair: it changes gameplay behaviour and needs a two-window listen-server
test, so it gets its own commits and its own test, exactly like the multiplayer turret fixes above.

The ask was "spawn the VK1602 per team, driver drives with WSAD, gunner aims with the mouse, each
role sits in its own seat". Almost all of the machinery already existed. Three things were broken,
and all three were invisible.

### ⚠ UE 5.7 moved Input Mapping Context keys — `Mappings` is DEAD
This is the big one, and it silently voids every IMC authored by a script written before 5.7.

```cpp
UE_DEPRECATED(5.7, "Use the DefaultKeyMappings struct instead.")
TArray<FEnhancedActionKeyMapping> Mappings;              // ignored at runtime
FInputMappingContextMappingData   DefaultKeyMappings;    // the ONLY one read
```
`UInputMappingContext::ForEachKeyMapping` iterates `DefaultKeyMappings.Mappings` and
`MappingProfileOverrides` — never `Mappings`. `PostLoad` migrates the old array **once**, guarded on
`GetLinkerCustomVersion(...) < EnhancedInputMappingContextProfileMappingsUpdate`, so an asset that
has already been re-saved under 5.7 keeps a fully populated `Mappings` array that does nothing at
all.

Found state: `IMC_Shared` had six mappings in the dead array and an EMPTY `DefaultKeyMappings`;
`IMC_Gunner` had lost fire/MG/reload the same way; `IMC_Driver`'s WSAD had survived into the live
array but with **no modifiers**, so all four keys wrote +X and forward/back/left/right were one
input. Nothing logs a warning for any of this — the keys simply do nothing.

**Reading an IMC through `get_editor_property('mappings')` tells you nothing.** Use
`project_query export_asset_text` and read which array the keys are actually in.

**Axis modifiers are mandatory for WSAD on an Axis2D action.** `IA_Drive` is Axis2D and
`Input_Drive` reads Throttle from `Y`, Steering from `X`, but a 1D key only ever writes X:
```
W  Swizzle YXZ            S  Negate + Swizzle YXZ            A  Negate            D  (none)
```

**A modifier must be outered to the IMC asset.** `unreal.InputModifierNegate()` from Python lands in
`/Engine/Transient`; the reference saves, but the instanced subobject does not, and the modifier
comes back **null** on the next load — the axis remap is silently lost. Build them with
`unreal.new_object(cls, outer=imc, name=...)` and prove it by reloading the package
(`EditorLoadingAndSavingUtils.reload_packages`) and re-reading.

### The role mapping context never reached a client
`ATSVRPawn` applied the role IMC and subscribed to `OnAssignmentChanged` from `PossessedBy`, which
runs on the **server only**. Every remote crew member therefore had no input context and no seat,
and it looked fine in standalone PIE because there the server is the only machine.

`APawn::NotifyControllerChanged()` is the correct hook — `Pawn.cpp` calls it from `PossessedBy`,
`OnRep_Controller` **and** `UnPossessed`. `OnRep_PlayerState` has to lead there too: on a client the
controller and the PlayerState arrive in either order and the role is only readable once both are
in. Unbind the previous PlayerState first, or a possession change leaves a stale subscription
driving this pawn's seat for a player it no longer represents.

### The gunner's mouse moved nothing
`Input_AimTurret` traced along the camera's forward vector, but on a desktop nothing ever rotated
that camera, so the ray fired straight out of the hull for ever. The action value is a look delta,
not an aim point; it now turns a seat-relative view rotation that the same trace reads. **Relative,
not world, and not the controller's rotation** — the seat rides the hull, so the view must turn with
the tank. Skipped while `GEngine->XRSystem->IsHeadTrackingAllowed()`, where the head is already the
aim and a written relative rotation would fight the tracked pose.

### RULE 2 was being violated in shipped code
`ATSGameMode`'s constructor filled `DefaultTankClass` with `ConstructorHelpers::FClassFinder` on
`BP_T90_Controller_Chaos` — the exact construct RULE 2 forbids (boot deadlock, packaged-build
crash). It also meant a GameMode Blueprint that had never set the field *looked* configured and
quietly spawned a T90. Removed; the class is Blueprint data now, and `GetTankClassForTeam` logs an
error when nothing is set. **Consequence:** a GameMode Blueprint relying on that inherited default
now has none. `/Game/TankSimulation/Core/BP_TSGameMode` is such an asset (a stale duplicate,
referenced by no map) — it will log the error if anything ever uses it.

### Seat placement — take the values a human already authored
`DriverSeat`/`GunnerSeat`/`CommanderSeat` on the master BP were untuned placeholders. The demo level
`Controller_Demo_VK1602Leopard` already held better ones as **per-instance overrides** on its placed
tank, measured against the Leopard interior; those are now the Blueprint defaults, so a
runtime-spawned tank seats its crew where someone had already decided they belong:
```
DriverSeat (88,-41,106)   GunnerSeat (20,29,147)   CommanderSeat (-30,23,144)
interior mesh bounds  X[-81..182]  Y[-93..93]  Z[50..216]   (all three inside)
```
Two traps worth keeping:
- **Measure the interior, not the hull.** `SK_VK1602Leopard` is 571x303x325; the crew compartment is
  the separate `Tank_SkeletalMesh` component (`WW2_VK1602Leopard_Interior`), 264x187x166. Seats
  placed against the hull bounds land inside armour.
- **The demo level's tank is named `BP_PZV_Controller_Chaos_C_2` but its class is
  `BP_VK1602Leopard_Controller_Chaos_C`.** The Blueprint was made from a Panther and the placed
  actor kept the old object name. Do not read an actor's name as its class.

### Runtime proof
```
BP_SetDriveInput(1.0, 0.0) on the spawned VK1602 -> speed 500.6 and 407.5 cm/s   (throttle path)
DefaultTankClass = BP_VK1602Leopard_Controller_Chaos_C   after a package RELOAD, not just in-session
seats resolve on the VK child: Driver (88,-41,106)  Gunner (20,29,147)  Commander (-30,23,144)
spawned tank carries TankCrew, TankControl, TankWeaponSystem, TankCommander
PIE clean: 0 Accessed None, 0 index warnings, 0 "has no scene component named"
```

**Still owed a human test** (see the human-only table): two-window listen server on `WarZone` with
one Driver and one Gunner, after closing the editor and rebuilding the **editor** target — the pawn
changes add `UPROPERTY`s, so Live Coding cannot carry them.


---

## ⚙ `bRequiresControllerForInputs` — the flag the whole crew model depends on

**Verified 2026-09-07 by reading the Chaos source and measuring, after this cost a long
debugging session.** An earlier note in this file claimed the flag was already False on all six
tanks. It was **True on all seven Blueprints, master included** — the value had never persisted.

`ChaosVehicleMovementComponent.cpp:1177`:
```cpp
bool bProcessLocally = bRequiresControllerForInputs
    ? (Controller && Controller->IsLocalController()) : true;

if (bProcessLocally && PVehicleOutput)
{
    // automatic gear shift 0 -> 1 lives HERE
    // CalcThrottleBrakeInput  lives HERE
    // the entire mechanical simulation lives HERE
}
```
Nobody possesses the tank under the three-crew model, so `Controller` is null and
`bProcessLocally` was false.

**The failure mode is silent and looks exactly like success.** `SetThrottleInput` still stores
`RawThrottleInput = 1.0`, so `GetThrottleInput()` reads 1.0 and every log line up the chain looks
right. What does not happen: the gearbox never leaves **Neutral (gear 0)** and the engine never
revs above its **600 RPM idle**. Symptom: "the tank does not move" with no error anywhere.

| | before | after |
|---|---|---|
| gear | 0, never shifts | 0 → 1 → 2 |
| engine RPM | 600 (idle) | 804 |
| forward speed | ~100 cm/s (sliding downhill) | 513 cm/s under power |

**Children do NOT inherit the master's value.** Each per-tank Blueprint holds its own stored
override, so setting it on `BP_TankController_Chaos` alone changes nothing. Set it on all seven
and verify:
```python
mv = [c for c in cdo.get_components_by_class(unreal.ChaosVehicleMovementComponent)][0]
mv.set_editor_property('bRequiresControllerForInputs', False)
```
`set_component_property` also works, and works on children too, despite the human-only table's
warning about inherited-component overrides — that warning is about creating a *new* override;
changing one that already exists is fine.

### ⚠ Speed is NOT evidence on a sloped map
The WarZone spawn is on an incline and an unpowered tank rolls at **~100 cm/s with
`CurrentDriveInput = (0,0)`**. Forward speed and displacement therefore cannot distinguish
"driving" from "sliding downhill", and were used to wrongly report success twice in one session.
Assert on **gear** and **engine RPM** instead, or on speed well above the roll rate.

### ⚠ Injecting an input ACTION skips the key mapping
`pie_inject_input_action` calls `InjectInputForAction`, which starts at the Input Action and
therefore proves nothing about the IMC key bindings — the exact layer UE 5.7's
`DefaultKeyMappings` deprecation breaks. A pass there means "the action is wired", not "W works".
To test the key layer you need a human at the keyboard, or a check of the live
`DefaultKeyMappings` array.

### Open question for multiplayer
With the flag False, `bProcessLocally` is true on **every** machine, so each client runs the
mechanical simulation on its own copy rather than only the authority. Epic leaves a comment right
above that line asking the same thing:
```cpp
// IsLocallyControlled will fail if the owner is unpossessed (i.e. Controller == nullptr);
// Should we remove input instead of relying on replicated state in that case?
```
Untested here. Watch for the same class of fault as the turret jitter (two writers fighting) in a
two-window listen-server test. Single-player and server-side driving are verified.

---

## 🪑 Crew seats, the interior mesh, and the turret (2026-09-08)

### Seats were all bolted to the HULL — two of the three were wrong
`DriverSeat` / `GunnerSeat` / `CommanderSeat` are SCS scene components at the root of
`BP_TankController_Chaos`, i.e. attached to the hull. That is correct for the Driver and wrong for
the other two: a Gunner and Commander sit in the turret basket and must traverse with the gun, or
the turret swings around them while they stay facing the hull's forward.

**It cannot be fixed by parenting in the Blueprint through this tooling.** The seats are SCS
components and the turret bone lives on `VehicleMesh`, an inherited NATIVE component;
`reparent_component` only sees SCS nodes and answers `New parent component not found: VehicleMesh`.
So `ATSTankControllerBase::AttachTurretCrewSeats()` does it at BeginPlay instead, with
**KeepWorldTransform** — designers keep placing seats in the viewport in hull space exactly as
before, and the attach only changes what they RIDE. RULE 8 stays intact: placement is still
Blueprint data.

`TurretSocketName` (default `turret`) and `TurretMountedSeatComponents` (Gunner + Commander, the
Driver deliberately absent) are `EditDefaultsOnly`. The vendor meshes share the `turret` bone name
— verified on both the VK1602 and the T90.

Measured with the turret at 135°: Driver moved 0.6uu (stayed in the hull), Gunner 65uu and
Commander 69uu (swung with the turret).

### Interior crew compartment is a SEPARATE skeletal mesh with its own skeleton
On the VK1602 it is the `Tank_SkeletalMesh` component (asset `Tank_New`, skeleton
`Tank_New_Skeleton`) — **not** the hull's `SK_VK1602Leopard`. It had **no AnimClass at all**, so
nothing drove its bones and the interior turret basket never moved.

`ABP_VK1602Leopard_Interior` now drives bone `b_Upper` from `GetInteriorTurretRotation()`, which
reads `TurretsRot[0].Yaw` — the same array the exterior turret uses, so the two cannot drift apart.

**Transform (Modify) Bone must be Additive in COMPONENT space.** Bone space put the yaw onto the
bone's *pitch* (its local frame is rolled ~90°), and Replace mode wipes the bind orientation
entirely. Verified: turret +135.145 -> bone +135.11 from bind, turret -44.870 -> bone -44.90, with
pitch ~0 and roll preserved.

`USkeletalMeshComponent` has **no** `SetBoneRotationByName` — that is on `UPoseableMeshComponent`.
An AnimBP is the only route for a skeletal mesh.

Other bones on that skeleton, unused so far: `b_Lower`, `b_Brake`, `b_Brake_001`, `b_Gas`,
`b_L_Lever`, `b_R_Lever` (driver controls).

### ⚠ Interior animation lagged a frame behind the gun — it was TICK ORDER
`TurretsAndGunsRotCalculation` writes `TurretsRot` in the pawn's Event Tick, but the interior mesh
could evaluate its AnimBP *before* that ran, drawing last frame's angle while the exterior gun drew
this frame's. Only the interior shows it, because `VehicleMesh` is the root and does not have the
problem. `SyncInteriorMeshTickToPawn()` calls `AddTickPrerequisiteActor(this)` on every non-root
skeletal mesh. The root is deliberately skipped — it carries the vehicle physics.

Logs prove ordering, never smoothness. **Whether the lag is visually gone still needs a human.**

## 📺 Crew station views (periscope render targets) — the cost contract

Each station has a `SceneCaptureComponent2D` drawing into a render target that a screen mesh in the
crew compartment displays. **A scene capture is close to a whole extra render of the world**, so the
default settings are a trap: as authored, every capture on every tank ran with `bCaptureEveryFrame`
on **every machine** — server and remote copies included — so a two-tank match rendered the world
four extra times a frame for views nobody was looking through. `RT_Gunner` was also **2000x2000**,
i.e. twice the pixel count of a 1080p main view, per capture, per frame.

`ATSTankControllerBase` now owns the policy (`CrewViewCaptureComponents` and friends):
- Every capture is silenced at BeginPlay; one is switched back on only for the seat the local player
  actually holds, and only on their own tank. `GetLocalCrewRoleOnThisTank()` answers that, and
  `IsLocalGunnerOfThisTank()` is now a thin wrapper over it.
- `CaptureScene()` is driven manually at `CrewViewCaptureHz` (30 by default) instead of every frame.
- Called from `Tick` **after** `Super::Tick`, so the Blueprint's Event Tick has already written
  `TurretsRot` — a sight riding the turret captures this frame's gun angle, not last frame's.

**The gating is correctness, not just frame time.** The render targets are shared assets: two tanks
capturing into `RT_Gunner` would overwrite each other and both sights would show the wrong tank's
view. One capture per station per machine is what makes a single shared asset safe. If two tanks
ever need to capture at once, the render targets have to become per-instance.

⚠ **A capture with no `TextureTarget` still renders.** `GunnerSceneCaptureComponent` shipped with
none assigned, so it did the full scene render every frame and discarded it — invisible in a profile
unless you know to look, and the gunner screen was black the whole time. Check `TextureTarget` on
every capture before blaming the material.

Levers, in descending order of effect: render target resolution, then how many captures are live,
then `CrewViewCaptureHz`, then the show flags (`bApplyCrewViewPerformanceDefaults`). Not touched:
`PrimitiveRenderMode` is still `PRM_LegacySceneCapture` on these components — `PRM_RenderScenePrimitives`
is generally the faster UE5 path and is worth measuring.

**A station capture never sees its own tank (2026-12-17).** `HideOwnTankFromCapture` runs when a capture
is switched on and adds the tank actor plus every actor attached to it (recursive: weapon actors, seated
crew pawns) to that capture's `HiddenActors`. By actor INSTANCE, never by mesh - with several T-90s in a
map, hiding by mesh would hide them all. Lives on `ATSTankControllerBase`, so every tank Blueprint gets it.
It removes only what it added last time, so other `HiddenActors` entries are left alone. Side effect: the
Gunner's sight no longer shows its own barrel.

A capture can be made to ride the turret with no code at all: add its component name to
`TurretMountedSeatComponents`, which attaches any named scene component to the turret socket at
BeginPlay. As it stands both captures sit on the hull, so the Gunner's sight does not traverse.

---

## 🕹 Interior DRIVER controls — pedals and steering levers (2026-09-09)

The VK1602 interior skeleton (`Tank_New_Skeleton`) carries driver control bones alongside the
turret basket:
```
b_root > b_Lower > b_Brake > b_Brake_001
                 > b_Gas
                 > b_L_Lever
                 > b_R_Lever
       > b_Upper > b_UpperSocket        (already driven - see the interior turret section)
```

### C++ side — DONE, builds clean
`ATSTankControllerBase` publishes the driver's input for the interior AnimBP, mirroring how
`GetInteriorTurretRotation` drives `b_Upper`:

| Accessor | Range | Source |
|---|---|---|
| `GetInteriorThrottleAlpha()` | 0..1 | `CurrentDriveInput.X` when positive |
| `GetInteriorBrakeAlpha()` | 0..1 | `CurrentDriveInput.X` when negative |
| `GetInteriorSteeringAlpha()` | -1..1 | `CurrentDriveInput.Y` |
| `GetInteriorLeftLeverAlpha()` | 0..1 | steering when negative |
| `GetInteriorRightLeverAlpha()` | 0..1 | steering when positive |
| `GetInteriorGasPedalRotation()` | FRotator | alpha x `GasPedalFullTravel` |
| `GetInteriorBrakePedalRotation()` | FRotator | alpha x `BrakePedalFullTravel` |
| `GetInteriorLeverRotation(bLeft)` | FRotator | alpha x `LeverFullTravel`, optional right-side mirror |

**It reads the REPLICATED `CurrentDriveInput`**, not local input, so a Gunner or Commander watching
the driver sees the same lever positions. An animation reconstructed from locally-owned input would
only ever be right on the driver's own machine.

**Smoothed in `Tick` via `FInterpTo`** (`InteriorControlInterpSpeed`, default 8). Raw input is a
STEP - a stick or a key goes 0 to 1 in a single frame - and a pedal that teleports reads as broken.
Set the speed to 0 to disable.

**Stated assumption:** reverse throttle drives the BRAKE pedal. This vehicle has no separate brake
input (braking is applied through negative throttle), so there is no dedicated channel to read. If a
real brake input is added, repoint `GetInteriorBrakeAlpha`.

Travel angles are `EditDefaultsOnly` per tank, because each interior is modelled differently - the
defaults are placeholders, NOT measured values.

### ~~⬜ HAND-OFF — the AnimGraph wiring is not done~~ — DONE by script, CONFIRMED WORKING BY THE USER (2026-09-10)
> **Superseded. Do not follow the node settings below.** They describe the earlier additive
> "full travel" design, which was replaced by measured pose pairs. The live wiring is
> **Replace Existing in Parent Bone Space**, plus TranslationMode Replace on `b_Gas` - see
> *"The interior control AnimGraph, built by script and verified"* further down. The
> `*FullTravel` properties named here no longer exist. Kept only as a record of the first design.
**Why:** the accessors above are unread until `ABP_VK1602Leopard_Interior` calls them, so nothing
moves yet.

**Where:** `/Game/YI_TankCollection/Blueprint/WW2_VK1602Leopard/ABP_VK1602Leopard_Interior`,
AnimGraph, alongside the existing `b_Upper` Transform (Modify) Bone node.

**What:** four more Transform (Modify) Bone nodes chained into the same pose, each fed from the
pawn (the graph already holds a tank pawn reference for `b_Upper`):

| Bone | Feed from | Notes |
|---|---|---|
| `b_Gas` | `GetInteriorGasPedalRotation` | pedal |
| `b_Brake` | `GetInteriorBrakePedalRotation` | `b_Brake_001` is its child and follows |
| `b_L_Lever` | `GetInteriorLeverRotation(bLeft=true)` | |
| `b_R_Lever` | `GetInteriorLeverRotation(bLeft=false)` | set `bMirrorRightLeverTravel` if it bends the wrong way |

Set Rotation Mode to **Additive**, and start in **Component** space - `b_Upper` needed exactly that
because its local frame is rolled ~90 degrees, and these bones are on the same rig. If a control
rotates about the wrong axis, that is the travel FRotator's component, not a code change: move the
angle between Pitch/Yaw/Roll on `GasPedalFullTravel` / `BrakePedalFullTravel` / `LeverFullTravel`.

**How we verify:** drive in PIE and watch the interior - gas pedal down on forward, brake pedal down
on reverse, left lever back when turning left, right when turning right, all easing rather than
snapping. Then confirm on a listen-server client watching another player drive, which is the case
the replicated source exists for.

### ⛔ CORRECTION — Monolith reaches these assets fine; the PARAM NAME was wrong (2026-09-09)
An earlier version of this section claimed `animation_query` and `blueprint_query` could not reach
AnimBlueprints, and handed the wiring off to a human on that basis. **That was wrong**, and the
hand-off was unnecessary.

Every one of those calls passed `blueprint_path` / `anim_blueprint_path`. The actual parameter is
**`asset_path`** for both namespaces. With the wrong key the action received an empty path, so the
error read:
```
AnimBlueprint not found:          <- note: NOTHING after the colon
```
**An empty value after the colon means a bad parameter NAME, not a missing asset.** That is the tell
to read, and it distinguishes "this tool cannot do it" from "I called it wrong" in one glance.

The lesson is RULE 7's own advice, applied to myself: *check the namespace action list rather than
assuming*. `describe_query action_schema` with `{namespace, action}` returns the exact parameter
names and would have settled it in one call, before three rounds of hand-off and a wasted human
round-trip.

The whole AnimGraph was then built by script - see below.

### ⬜ NEXT — VR hand interaction on these controls
Requested and deliberately deferred. The animation above is INPUT-DRIVEN: the bones follow
`CurrentDriveInput`. Grabbing a lever in VR is the opposite direction - the hand moves the bone and
the bone produces the input - so the two cannot both own the pose. Expect to need an authority
switch per control (driven-by-input vs driven-by-hand) rather than layering grab on top.

### 🕹 `ETSDriveControlMode` — the host's Stick/Levers switch (2026-09-09)
Answers the authority conflict flagged above: the interior lever bones can be driven BY the input
(the stick moves the tank, the levers follow) or they can BE the input (a VR hand pulls a lever,
which produces the drive command). **Both cannot own the pose**, so this is a switch, not a layer.

Wired exactly like `ETSPlayMode`, because it is the same shape of decision:
- `ATSTankPlayerState::DriveControlMode`, `ReplicatedUsing = OnRep_Assignment`, **Analog by default**
  (a stick works on every device; Manual needs VR hands and a rigged interior)
- `ATSGameMode::TrySetDriveControlMode` holds the rules
- `ServerSetDriveControlMode` (self-serve) and `ServerHostAssignPlayerToDriveControlMode`
  (host-gated, re-checked server-side - a Server RPC's `HasAuthority` is trivially true)
- `TSDriveMode Analog|Manual` console command
- **Stick / Levers** buttons on each crew-assignment row

**Manual is refused for a non-VR player**, deliberately: switching a desktop driver to Manual would
take their stick away and give them nothing to work the levers with - a dead control scheme that
presents as broken input. The row disables the button rather than offering it and having the server
refuse, because a button that does nothing when clicked reads as a bug.

`ATSCrewPawn::Input_Drive` early-returns in Manual so the stick cannot fight the levers - it would
win every frame it was touched and the levers would appear dead. **`Input_DriveReleased` is
deliberately NOT gated**: switching mode mid-hold must still be able to stop the tank.

**What this does NOT do yet:** nothing produces drive input in Manual mode, because the VR hand
interaction does not exist. Manual currently means "the stick is off". Do not read that as broken -
it is the switch landing before the mechanism it selects. The next step is grabbable levers writing
into the same `ServerSetDriveInput` the stick uses today.

### ✅ The interior control AnimGraph, built by script and verified (2026-09-09)
`ABP_VK1602Leopard_Interior` originally held only THREE nodes - Output Pose, one
Transform (Modify) Bone for `b_Upper`, and Component To Local. **Nothing referenced the driver
control accessors at all**, which is the entire reason nothing moved; the C++ was correct the whole
time. Confirm with `animation_query get_nodes` before theorising about spaces and modes.

What was added, mirroring the existing `b_Upper` chain exactly:

| Layer | Nodes |
|---|---|
| Variables | `GasRotation`, `GasLocation`, `BrakeRotation`, `LeftLeverRotation`, `RightLeverRotation` |
| EventGraph | five accessor calls off the existing `Cast To TSTankControllerBase`, chained after `Set TurretRotation` |
| AnimGraph | four `ModifyBone` nodes chained `b_Upper -> b_Gas -> b_Brake -> b_L_Lever -> b_R_Lever -> Component To Local` |

**Mode and space differ from `b_Upper` on purpose.** `b_Upper` is Additive in Component space
because it applies a turret DELTA. These four carry ABSOLUTE local transforms measured off the
bone, so they are **Replace Existing in Parent Bone Space** - Replace is safe here precisely because
the authored value already contains the bind orientation.

`b_Gas` also needs **TranslationMode = Replace**: its rotation is identical in both measured poses,
so it is pure translation and a rotation-only hookup leaves it dead regardless of the values.

Verified live in PIE - the AnimBP variables receive the C++ values and match the measured rest
poses to three decimals:
```
GasRotation        P -82.781  Y  76.475  R -104.123
BrakeRotation      P -85.945  Y -33.591  R   90.409
LeftLeverRotation  P -89.677  Y 100.339  R -104.800
RightLeverRotation P -87.328  Y -63.008  R   58.656
GasLocation        (1.52548, -0.05801, -0.34803)
```
Compile `UpToDate`, 0 errors, 0 warnings, no bone-not-found messages.

**Useful for any future ABP work:** `animation_query sample_pie_anim_instance` and, as used here,
reading the anim instance straight off the component in a `run_pie_smoke` probe
(`comp.get_anim_instance()` then `get_editor_property`) proves the EventGraph half without a headset
and without a human watching the mesh.

### ⚠ Do not inject state with `set_editor_property` on a PIE component
`set_editor_property('CurrentDriveInput', ...)` reported success and read back `(1.000, 0.000)`
while the C++ getter returned `(0.000, 0.000)` **at the same instant**. Reflection and the member
disagreed, so the injection proved nothing and nearly produced a false bug report against working
code. Drive the real entry point instead - here, a `-game` client with `TSAutoDrive`, which showed
`input=(1.00, -1.00) -> thr=1.000 steer=-1.000` immediately.

---

## 🎨 VK1602 interior swapped to the baked texture set (2026-10-27)
`Tank_SkeletalMesh` on `BP_VK1602Leopard_Controller_Chaos` now uses
`/Game/YI_TankCollection/Mesh/WW2_VK1602Leopard_Interior_Baked/Tank_Interior_Baked` (from
`Interior_Baked.zip`) instead of `.../WW2_VK1602Leopard_Interior/Tank_New`. **The old mesh is untouched -
rolling back is that one component property.**

- Imported on the EXISTING `Tank_New_Skeleton`, so `ABP_VK1602Leopard_Interior` and the skeleton sockets
  `LeverHandle_L/R` and `b_UpperSocket` carry over. `b_UpperSocket` is a SOCKET, not a bone - the VK
  EventGraph snaps `GunnerSeat` onto it at BeginPlay, so it must exist on whatever mesh this component uses.
- Verified identical to the old mesh: all 9 bones (hierarchy and ref pose, 0.000cm / 0.00deg), bounds, the
  three sockets, and the world transform of all 14 components riding the interior (6 on `b_Upper`).
- Material slots keep the old order. The 5 baked parts use `MI_Interior_*` on `M_InteriorBaked`
  (BaseColor, Normal, ORM = R AO / G roughness / B metallic). Every other slot keeps the old material -
  **slot 5 `metal_black` is `M_Driver_View`, the driver's periscope screen. Keep it on any re-import.**
- Runtime: the AnimBP poses the new mesh (levers sit at the animated rest, ~20deg off bind pose); GunnerSeat
  0.00cm from `b_UpperSocket`; `TankSim.*` 13/13. Owed a headset look: overall brightness (if it reads too
  dark, the BaseColor may already contain AO - drop the ORM.R -> AO link in `M_InteriorBaked`).

---

## 🌊 Tank in UIWS water - splashes, ripples, slower (2026-12-17)
UIWS (Unified Interactive Water System) is a **gitignored** code plugin in `Plugins/UIWS`; copy it by hand to
other PCs. WarZone has one pond (`UIWS_Pond` + the required `UIWS_Manager`, Outliner folder `Water`).
- **Ripples** = UIWS's own `UIWSInteractor` component on the tank. It turns on CustomDepth (stencil 1) on every
  mesh of the owner while it moves faster than 50 cm/s; the water body's capture draws ripples from that.
  The sim window is centred on **player pawn 0**, which is fine because crew pawns ride the tank, but a tank
  far from the local player gets no ripples (splashes still show).
- **Splashes + speed** = `UTSTankWaterComponent` (`Tank/TSTankWaterComponent.*`). Every `CheckInterval` it
  traces down (Visibility) at the four track corners; a first hit on a `UIWSWaterBody` means wading. While
  moving it calls `SplashAtlocation` on the bow pair (stern at `TrailingSplashFraction`), and on entering water
  scales the Blueprint's `MaxSpeedKMH` by `WaterSpeedMultiplier` (restored on exit/EndPlay). Runs on every
  machine, so the cap holds wherever `ThrottleControl` runs; no replication needed.
- **UIWS is reached by reflection only** (class path `/Script/UIWS.UIWSWaterBody`, function name) - the game
  module does NOT depend on the plugin, so a clone without it still builds; the component logs and disables.
- `SplashStrengthScale` (3) makes splashes tank-sized: UIWS lerps its effect scale 0.3..0.8 by strength and the
  lerp extrapolates. Only `BP_T90_Controller_Chaos` has the two components so far; add the same pair to other
  tank Blueprints (or the master) to extend it.
- Built and compiled; **not yet seen in play** - looks and feel owed a human run.
