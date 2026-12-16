# VR hands and manual driving

_Hand meshes, fingertip poke and finger poses, optical hand tracking, manual (lever/pedal) driving, lever grab points, grip feedback and haptics, the held hand on the lever, the hand-pose context priority trap, and the VR gunner spin fix._

Part of the project notes; the hard rules in the root [CLAUDE.md](../../CLAUDE.md) apply to everything here.

## 🖐 Manual (VR hand) driving — pedals on the triggers, levers on the grips (2026-09-10)

Fills the gap left by the Stick/Levers switch: `ETSDriveControlMode::Manual` used to mean only "the
stick is off". It now drives the tank from the hands. Everything lives on `ATSCrewPawn` and is gated
on `IsLocalManualDriver()` - local controller, Driver role, Manual mode - so no other seat or mode
is affected.

| Control | Binding (`IMC_Driver`) | Action |
|---|---|---|
| Gas pedal | `*_Right_Trigger_Axis` | `IA_DrivePedalGas` (Axis1D) |
| Brake pedal | `*_Left_Trigger_Axis` | `IA_DrivePedalBrake` (Axis1D) |
| Left lever | `OculusTouch/Vive_Left_Grip_Click`, `ValveIndex_Left_Grip_Force` | `IA_LeverGripLeft` (Bool) |
| Right lever | same, right hand | `IA_LeverGripRight` (Bool) |

**Pedals are on the triggers because a seated VR player has no feet on anything** - a stated design
choice, not a limitation to route around. Analog triggers map naturally onto pedal pressure.

**The grips are ALREADY bound in `IMC_Shared`** (left -> `IA_Grab`, right -> `IA_Interact`). The two
lever-grip actions therefore have **`bConsumeInput = false`**; with the default `true`, the Driver
context (priority 1) would silently swallow those shared actions for the driver.

### The mapping
`ComputeManualDriveInput(Gas, Brake, LeftPull, RightPull)` -> `(throttle = gas - brake,
steering = right - left)`, clamped. Static and BlueprintPure specifically so it can be tested
without a headset - 7/7 cases pass, including both levers cancelling and out-of-range clamping.
A tracked vehicle turns towards the side whose lever is pulled, so the left lever alone gives
negative steering - the same sign the stick and the interior lever animation already use.

It then goes out through the **same `ServerSetDriveInput` the stick uses**, every frame while
non-zero (the RPC is Unreliable and the server's dead-man switch releases after 0.5s), with one
terminal `(0,0)` on the transition to idle. Because it lands in the replicated `CurrentDriveInput`,
**the interior lever and pedal animation follows the hands for free** - the hand owns the input,
the input owns the pose. That is how the "both cannot own the pose" conflict actually resolves.

### How a lever is held
Grip press -> `TryGrabLever`: the hand must be within `LeverGrabRadius` of the tank's
`LeftLeverGrabSocket` / `RightLeverGrabSocket` (a socket OR bone name, found on whichever skeletal
mesh has it). Left hand takes only the left lever, right hand only the right. The hand position is
recorded in **tank space**, so driving along never reads as pulling. Pull =
`dot(handDelta, LeverPullAxisLocal) / LeverPullDistance`, clamped 0..1. Release springs the lever
back to rest. **Every grip press logs the measured distance**, grabbed or not:
```
[ManualDrive] Left grip: hand 42.3 cm from lever grab point (reach 60.0) -> GRABBED
```

### ⚠ Measured: the lever bones are PIVOTS on the floor, not handles
```
LEFT  grab point  tank-local (127.0, -46.8,  62.0)   93cm from DriverSeat
RIGHT grab point  tank-local (128.6, -42.2,  61.3)   94cm from DriverSeat
DriverSeat (head) tank-local (102.1, -40.9, 151.3)
```
`b_L_Lever` / `b_R_Lever` are ~89cm below the driver's head and ~5cm apart. The skeleton has no
handle bone, so the handle position is mesh geometry, not skeleton data. The guessed 30cm radius
would have required reaching to the floor; it is **60** as an interim. The precise fix is data, not
code: place `LeverHandle_L` / `LeverHandle_R` sockets on the handle tips in `Tank_New_Skeleton` and
point the two grab-socket properties at them, then drop the radius to ~15.

### ⚠ Gate the Gunner's tick work when adding another tick user
`Tick` used to be enabled only for a local Gunner, so it called `UpdateGunnerAim()` unconditionally
- and that SENDS an aim point to the server. Enabling tick for a manual Driver without gating it
would have had the Driver steering the turret. `Tick` now returns before the Gunner work unless
`IsLocalGunner()`. Any future tick user needs the same care.

### Leaving Manual cannot strand an input
`UpdateAimTickEnabled` (re-run on every assignment change, mode changes included) calls
`ResetManualDriving` whenever the player stops being a manual Driver while anything is held,
sending the terminal STOP if a command was going out.

### The interior poses are now C++ DEFAULTS
They were wiped from `BP_VK1602Leopard_Controller_Chaos` three times - the reload-assets modal, a
binary merge conflict, and another session re-saving the Blueprint from an older copy (`be83ca5`).
Each time every control collapsed to a zero pose. As C++ defaults, a Blueprint that stores nothing
still gets them; delta serialisation means the Blueprint only ever stores a value that DIFFERS from
the default, so there is nothing left for a stale save to clobber. Verified: the VK Blueprint reads
gas travel `0.090694` and brake roll delta `19.998` with no override of its own.

### Verified vs owed
Verified: build clean; T0 (21 descriptions, 0 problems) and T1 (54 XR keys, 0 mismatches) pass with
the new actions; the four actions are assigned on `BP_TSVRPawn` and survive a package reload; the
drive mapping is numerically correct; both lever grab points resolve on the real interior mesh.

**Owed a headset test:** grab reach (60cm from the pivot is a measured-geometry estimate), the pull
direction (`LeverPullAxisLocal` defaults to backwards, -X), and the Index grip, which has no
`Grip_Click` and uses `Grip_Force` on a Boolean action exactly as `IMC_Shared` already does.

### ⚠ Editor crashed at EXIT inside the Python plugin (2026-09-10) - keep script state local
`EXCEPTION_ACCESS_VIOLATION` in `python311` / `UnrealEditor_PythonScriptPlugin`, logged AFTER
`LogExit: Preparing to exit` - i.e. during shutdown, after every package had saved. Nothing was
lost and the next launch showed no recovery modal. The dump carries module names only, no symbols,
so the cause is **not proven**. Leading suspect: `run_python` calls had left module-level references
to engine objects (CDO handles, and a bound UFUNCTION: `f = unreal.TSCrewPawn.compute_manual_drive_input`),
which Python then touched after the engine had freed them. Cheap to avoid, so do: put `run_python`
bodies inside a function and `del` it afterwards, and never park a PIE actor in `builtins` across
PIE teardown.

---

## 🖐 Visible VR hands on `BP_TSVRPawn` (2026-09-10)
The crew pawn's `LeftHand` / `RightHand` are bare `MotionControllerComponent`s, and UE 5.7 motion
controllers render nothing on their own, so the hands were **invisible** in the headset. Two
`BP_MannequinsXR` components now ride them, with values copied verbatim from the VR template's
`BP_XRPawn` (`HandLeft` / `HandRight`): `SKM_MannyXR_left/right`, `ABP_MannequinsXR`, offset
`(-2.98, ∓3.5, 4.56)`, rotation `(P ∓25, Y -180/0, R 90)`, `bMirror` true on the left only. They are
Blueprint data (RULE 8); C++ has no reference to them. They sit in the idle pose; closing the fingers
on grip is not wired yet.

Their variable names are the auto-generated `BP_MannequinsXR` / `BP_MannequinsXR1`, on purpose:

### ⛔ Adding an SCS component under an INHERITED NATIVE parent - what crashed, what works
- `blueprint_query add_component` with `parent: LeftHand` answers `Parent component not found` (it
  only sees SCS parents, like `reparent_component`). **It still leaves a half-made template behind
  in memory** under the name you asked for.
- `SubobjectDataSubsystem.add_new_subobject(AddNewSubobjectParams(parent_handle=<native handle>,
  new_class=..., blueprint_context=bp))` from Python **works** - it is what the Components panel
  itself calls - and attaches correctly to the native parent (verified on a spawned instance).
- **`rename_subobject` then CRASHED THE EDITOR**, a fatal assert rather than an error:
  `Renaming an object (..._GEN_VARIABLE) on top of an existing object (HandMeshLeft_GEN_VARIABLE) is
  not allowed` (`Obj.cpp:349`) - the leftover from the failed `add_component` held the name. Nothing
  was saved, so nothing was lost, but it cost a crash and a relaunch.

So: after ANY failed add, relaunch (or pick a name nothing has touched) before renaming. Renaming
these two to `HandMeshLeft` / `HandMeshRight` is safe in the Components panel by hand.

## ✋ Lever handles, grip feedback and firing haptics (2026-09-10)
Asked for: "grip the TOP of the lever", "feedback that I am holding it", "a point showing where to
hold", "haptics on shooting". All four done; test `TankSim.VR.ManualDriving.Feedback` covers what a
transient world can see.

### Grab points are now measured HANDLE sockets
`LeverHandle_L` / `LeverHandle_R` on `Tank_New_Skeleton`, parented to `b_L_Lever` / `b_R_Lever`, are
the new defaults of `LeftLeverGrabSocket` / `RightLeverGrabSocket`. Placed from the mesh, not by eye:
GeometryScript `copy_mesh_from_skeletal_mesh` -> `get_largest_vertex_bone_weight` per vertex -> the
388 vertices skinned to each lever -> centroid of the top 6cm of a 69cm rod -> into bone space.
Verified on a spawned mesh at 0.00cm from the measured centroid. Reach is now 15cm (was 60 while the
grab points were floor pivots).

- Sockets go on via **`animation_query add_socket`**. Python cannot do it: `SkeletalMeshSocket.socket_name`
  is read-only to `set_editor_property`.
- These bones carry a **x100 scale** (bone-space units are metres), so socket offsets look tiny (0.666).

### ⚠ The authored "pulled" lever pose moves the handle FORWARD
Composing the C++ pose pair onto the parent bone: rest -> pulled (roll +10) moves the handle
**11.6cm along +X, away from the driver**. The rest pose itself sits ~20° back from the mesh's bind
pose, putting the handle ~31cm from the driver's head, so a pull-BACK pose would drive it into the
chest. `LeverPullAxisLocal = +X`, `LeverPullDistance = 11.6`: the handle stays under the hand 1:1.
To make it a pull instead: re-author the pulled pose at roll -10 and flip the axis to -X.

### The held lever is drawn from the HAND on the driver's own machine
`ATSTankControllerBase::SetLocalLeverPullOverride` - local, never replicated, unsmoothed. Needed
because steering is right-minus-left: both levers pulled equally is zero steering, so the replicated
pose would leave both levers at rest in the player's hands. Other crew still see the
steering-derived pose. The crew pawn tracks which tank it overrides (`LeverOverrideTank`) so a seat
change cannot strand the override on the old tank.

### Feedback cues (all `ATSCrewPawn` properties, assets set on `BP_TSVRPawn` - RULE 2)
| Cue | How |
|---|---|
| where to hold | glowing marker on each handle socket (`/Engine/BasicShapes/Sphere` + `M_SimpleGlow`, 4cm), amber; **green** when the hand is in reach; hidden while held; local Driver only |
| in reach | light haptic tick on entering reach |
| grabbed | full haptic pulse + hand closes (`PoseAlphaGrasp`=1) + **hand drawn on the handle** (hand mesh shifted by the controller-to-socket gap; the socket rides the animated bone) |
| missed grip | hand half-closes (0.5), no haptic |
| end of travel | haptic pulse when pull reaches 1, re-armed below 0.9 |
| released | soft pulse, hand opens, hand back on its controller |
| main cannon | full pulse on BOTH hands |
| machine gun | light pulse on the left hand every 0.08s while held |

- Haptics use **`PlayHapticEffect`** with the template's `/Game/XRFramework/Haptics/GrabHapticEffect`
  (`HapticFeedbackEffect_Curve`), not `SetHapticsByValue`: OpenXR applies a by-value vibration for
  ONE frame (`duration = CurrentDeltaTime`), so a pulse would need re-sending every tick.
- `PoseAlphaGrasp` is set **by name through reflection** (`FDoubleProperty` - Blueprint floats are
  doubles), because `ABP_MannequinsXR` is a Blueprint type. The VR template drives the same variable.
- Firing haptics play on the INPUT, locally - immediate, but they also play for a shot the server
  then refuses (reloading).

Owed a headset: whether 15cm reach, the 4cm marker, and the haptic strengths feel right. All are
`EditDefaultsOnly` on `BP_TSVRPawn` / the tank - tune in Class Defaults, no rebuild.

## ✋ Held hand is SEATED on the lever and ATTACHED to it (2026-10-07)
Driver "hand placement on grip". Confirmed working in the headset by the user.
- On grab, the hand mesh's **grip bone** (`LeftHandGripBone` / `RightHandGripBone`, default `weapon_l` /
  `weapon_r` - both exist on `SK_MannequinsXR`, checked) is moved ONTO the lever's grab socket, keeping
  the orientation the hand had as it closed. Lining up the controller instead left the handle a few cm
  off the palm, because the hand mesh is offset from its controller. No such bone -> falls back to the old
  controller-gap shift, silently.
- With `bLockHeldHandToLever` (default on) the mesh is then **attached** to the lever socket
  (`KeepWorldTransform`), so the lever bone carries it at render time. Placing it per tick from the pawn
  lagged the lever and flickered - the same trap as the lever markers (attach, don't place). Release
  re-attaches it under its controller and restores its rest relative transform (`RestoreHandMeshFromLever`).
- While attached the mesh is no longer under the motion controller, so `FindHandMesh` checks
  `Left/RightHandMeshOnLever` first, and `UTSVRHandComponent::SetHandMeshOverride` tells the pose component
  where it went - without it the fingers freeze mid-close for as long as the lever is held.
- A held lever forces a full fist: `Point=0`, `IndexCurl=1`, `ThumbUp=0`, whatever the sensors say.
- All three properties are `EditDefaultsOnly` on `BP_TSVRPawn` - tune without a rebuild.
- Not covered by `TankSim.*`: a transient world has no hand meshes, so the seating path is headset-only.

## ⛔ VR Gunner turret SPUN - head aim from a turret-mounted seat is a feedback loop (2026-09-10)
Headset report: "gunner have rotation problem ... it keeps on spinning". Structural, not a typo:
`UpdateGunnerAim` traced along the HEAD's forward vector, and the Gunner's seat rides the turret.
Look 10° right -> turret traverses right -> it carries the seat and the view right -> the head is
still 10° right of centre -> the turret keeps going, until the player looks dead ahead. The stick
slew (`VRSlewYaw`, an offset added to the head direction) made it worse: a constant offset meant the
turret spun even with the head straight. The log showed the player fighting it with the stick
(`IA_AimTurret` swinging to +/-0.93 over and over).

The desktop path never had this because its command (`SeatViewYaw/Pitch`) is held in HULL space and
never reads the camera. Fix: **`bVRGunnerStickAims` (default on)** routes the VR sticks into that
same command - `IsGunnerMouseDrivingGun()` is now true in a headset too - at `VRStickSlewSpeed`
deg/s, lead capped by the new `VRGunnerMaxAimLead` (10°, not the mouse's 45°, so a held stick stops
about when released). The head only looks. `UpdateGunnerAimCommand` no longer zeroes the camera's
relative rotation in a headset - there it IS the tracked head.

**Generalise: never aim with the head from a seat the aim rotates.** Head aim needs a hull-fixed
seat; a turret-mounted one must aim with something that is not the view. Turning the flag off
restores head aim and the loop with it.

Not automatable: `IsHeadTrackingActive()` is false in a transient world, so no test reaches the VR
branch. Needs the headset.

---

## ✋ VR hands: fingertip poke, finger poses, hand tracking (2026-10-01)
`UTSVRHandComponent` (`UI/TSVRHandComponent.{h,cpp}`), one per hand on `ATSCrewPawn`
(`LeftHandInteraction` / `RightHandInteraction`, Slate users 5/6), live only on the local VR crew pawn
(`UpdateVRHands`, from `UpdateAimTickEnabled`).
- **Poke:** the index fingertip presses any `UWidgetComponent` by passing through its plane (press at
  0.4cm past, release 1.2cm back out, cooldown 0.15s). Custom hit source, same reason as
  `UTSVRPointerComponent`. Haptic tick on press (`PokeHapticScale`). Coexists with the laser pointers -
  no trigger needed, so it also works for a Manual-mode Driver. Tuned in a headset (2026-10-01):
  - **Auto-point** within `AutoPointDistance` (10cm) in front of a panel. Requiring the player to lift
    the finger off the trigger to point made it unusable - the log showed the fingertip at the panel
    centre with `canPoke=0` every time.
  - **Press only from the viewer's face**, armed only after the tip was in front. The driver panel sits
    nearer the face than the resting hands, so hands rise from BEHIND it.
  - **Press point pinned** where the finger crossed the plane (panel-local, so a moving tank carries
    it). Fingers go 3-7cm through and drift; a click needs the release on the same button.
  - **Fingertip dot** on the panel (reuses the lever marker sphere + glow), shrinks as you approach,
    green on press, ATTACHED to the panel.
  - `[VRHands]` log once a second per hand: pose source, sensors, nearest panel, depth, pressed.
- **Do NOT enlarge the panels by scale.** 1.6x and 1.2x were both tried and reverted: the DriverPanel
  fills the periscope screen frame exactly and overflowed it (edges clipped). Make the buttons
  bigger INSIDE the widget instead. CommanderScreen is still small (10x6cm) - user wants it revisited.
- ⚠ **While a controller is held, Meta's runtime still reports hand JOINTS** (a synthesised hand around
  the controller - `XR_EXT_hand_tracking_data_source`), and it is a permanent fist. Trusting it made
  both hands read grasp=1/point=0 all session. Optical hand tracking is used only after the controller
  sensors have been idle `ControllerIdleSecondsForHandTracking` (2s).
- **Pose:** drives `ABP_MannequinsXR` `PoseAlphaGrasp/IndexCurl/Point/ThumbUp` from grip axis, trigger
  axis and the capacitive trigger/thumb touch sensors (`IA_Hand*Left/Right` in `IMC_VR_Hands`, priority
  10, every action `bConsumeInput=false` because the same keys drive pedals, guns and lever grips).
- **Optical hand tracking** (Quest 3, controllers down): read with `GetHandTrackingState`; finger curls
  drive the pose, the real `IndexTip` joint drives the poke, and a thumb-index **pinch** works a lever
  like the grip. Needs `OpenXRHandTracking` (enabled) and, over Link, *Developer Runtime Features* on in
  the Meta Quest Link app. Pedals have no hand-tracking equivalent.
- **Lever markers flickered while driving** because they were placed at the socket's world location
  from the pawn's tick, which runs before the tank's physics/anim - a frame behind a moving tank. They
  are now ATTACHED to the lever socket (`FindLeverGrabMesh`) and hidden while that hand's grip is
  closed. Any world-positioned marker on a moving vehicle has the same trap: attach, don't place.
- Test: `TankSim.VR.Hands.Maths` (poke depth, finger curl). **Confirmed working in the headset by the
  user** for the Driver panel and the Commander screen. Still owed: optical hand tracking over Link.
- VR Preview is Standalone (no host, no seat). To test a seat: open WarZone, VR Preview, then run
  `TSPlayMode vr`, `TSTeam A`, `TSRole Driver|Gunner|Commander`, `TSStartMatch` in the PIE world.

---

## ⛔ VR hand-pose context starved the lever grips, pedals and trigger actions (2026-10-07)
Headset report: "grip ain't working" (Manual Driver, VK1602). The log showed `grip=1.00 trig=1.00` in the
`[VRHands]` lines - the pose context received every press - while no `[ManualDrive]` grip line and no
throttle ever appeared. Cause: **a mapping context's priority is not only an Enhanced Input ordering.**
UE passes it to the OpenXR runtime as `XR_EXT_active_action_set_priority` (`FOpenXRInput::SyncActions`),
and the runtime routes a physical input ONLY to the highest-priority active context that binds it.
`bConsumeInput = false` does not exist at that level. `VRHandsMappingPriority = 10` ("above every role
context ... it consumes nothing") therefore took the grips and triggers away from `IMC_Driver` (lever
grips, pedals), the Gunner's trigger and the panel click (`IMC_VR_Widget`).

Fix: `VRHandsMappingPriority = 0` - ties with `IMC_Shared`, below role (1), VR (2) and widget (3). Rule:
**a cosmetic/observer context must sit at or below every gameplay context that shares its keys.** The
hand pose now animates only from inputs no gameplay action uses; lever grabs still close the hand from
code. Owed a headset test.
