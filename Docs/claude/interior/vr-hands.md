# VR hands - meshes, poses, poke, tracking, haptics, the held hand

Index: [README.md](README.md). The lever grab itself: [driver-controls.md](driver-controls.md). VR modes and bindings:
[vr.md](../vr.md). Everything here is on `ATSCrewPawn` / `BP_TSVRPawn`; tunables are `EditDefaultsOnly` there (no rebuild).

## Hand meshes
- `LeftHand` / `RightHand` are bare `MotionControllerComponent`s, which render nothing in UE 5.7. Two `BP_MannequinsXR`
  components ride them (values copied from the VR template's `BP_XRPawn`): `SKM_MannyXR_left/right`, `ABP_MannequinsXR`,
  offset (-2.98, ∓3.5, 4.56), rotation (P ∓25, Y -180/0, R 90), `bMirror` on the left only. Blueprint data; C++ never names them.
- Their variables are still `BP_MannequinsXR` / `BP_MannequinsXR1`. Renaming in the Components panel by hand is safe.
- ⛔ **Adding an SCS component under an inherited NATIVE parent:** `blueprint_query add_component` with a native parent
  fails AND leaves a half-made template under that name; `SubobjectDataSubsystem.add_new_subobject` from Python works; then
  `rename_subobject` onto the leftover name **crashes the editor** (`Obj.cpp:349`). After any failed add, relaunch first.

## Finger poses and hand tracking (`UTSVRHandComponent`, `UI/TSVRHandComponent.*`)
- One per hand (`Left/RightHandInteraction`, Slate users 5/6), live only on the local VR crew pawn (`UpdateVRHands`).
- Drives `ABP_MannequinsXR` `PoseAlphaGrasp/IndexCurl/Point/ThumbUp` (set by name through reflection - `FDoubleProperty`)
  from grip/trigger axes and the capacitive touch sensors (`IA_Hand*` in `IMC_VR_Hands`, every action `bConsumeInput=false`).
- **Optical hand tracking** (Quest 3, controllers down): curls drive the pose, the real `IndexTip` drives poke, a
  thumb-index **pinch** works a lever like the grip. Needs `OpenXRHandTracking` and, over Link, *Developer Runtime Features*.
  Pedals have no hand-tracking equivalent. ⚠ While a controller is held Meta still reports synthetic joints as a
  permanent fist, so tracking is used only after `ControllerIdleSecondsForHandTracking` (2 s) of idle sensors.
- `[VRHands]` logs once a second per hand: pose source, sensors, nearest panel, depth, pressed.

## Fingertip poke on world UI
- The index tip presses any `UWidgetComponent` by passing through its plane (press 0.4 cm past, release 1.2 cm back,
  0.15 s cooldown), haptic tick on press. Works without a trigger, so also for a Levers-mode driver.
- Tuned in a headset: **auto-point** within 10 cm of a panel; **press only from the viewer's face** (armed once the tip was
  in front - hands rise from behind the driver panel); **press point pinned** panel-local where the finger crossed;
  a **fingertip dot** attached to the panel.
- **Do not enlarge panels by scale** (1.6x and 1.2x overflowed the periscope frame). Make buttons bigger inside the widget.
- Confirmed by the user for the Driver panel and Commander screen. Owed: optical tracking over Link.

## Lever feedback cues
| Cue | How |
|---|---|
| where to hold | 4 cm glowing sphere (`M_SimpleGlow`) **attached** to each handle socket; amber, green in reach, hidden while held; local driver only |
| in reach / grabbed / missed / end of travel / released | light tick / full pulse + fist / half-close, no haptic / pulse at pull 1 (re-armed below 0.9) / soft pulse, hand opens |
| main gun / MG | full pulse on both hands / light pulse every 0.08 s on the left while held |
- Haptics use `PlayHapticEffect` with `/Game/XRFramework/Haptics/GrabHapticEffect`. Not `SetHapticsByValue`: OpenXR
  plays a by-value vibration for ONE frame. Firing haptics play on input, so also for a shot the server refuses.

## The held hand is seated on the lever (confirmed by the user)
- On grab the hand's **grip bone** (`weapon_l` / `weapon_r`) is moved onto the grab socket; with `bLockHeldHandToLever` the
  mesh is then **attached** to that socket (KeepWorld). Release re-attaches it to the controller (`RestoreHandMeshFromLever`).
- While attached, `FindHandMesh` checks `Left/RightHandMeshOnLever` first and `SetHandMeshOverride` tells the pose
  component, else the fingers freeze. A held lever forces a full fist.
- **Rule for anything on a moving tank: attach, don't place.** Placing from the pawn's tick lags the tank by a frame and flickers.

## ⛔ Context priority starves gameplay inputs
UE passes IMC priority to OpenXR as `XR_EXT_active_action_set_priority`; the runtime routes a physical input ONLY to the
highest-priority active context that binds it, and `bConsumeInput=false` does not exist at that level. The hand-pose context
at priority 10 took grips and triggers from `IMC_Driver`, the gunner and the widget click. Fixed: `VRHandsMappingPriority = 0`.
**A cosmetic context must sit at or below every gameplay context that shares its keys.**

## ⚠ Python state at editor exit
An exit-time crash in the Python plugin followed `run_python` calls that left module-level engine references. Keep
`run_python` bodies inside a function and `del` it; never park a PIE actor in `builtins`.

Tests: `TankSim.VR.Hands.Maths`, `TankSim.VR.ManualDriving.Feedback`. A transient world has no hand meshes, so seating is headset-only.
