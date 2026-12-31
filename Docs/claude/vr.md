# VR: modes, pawns, input, menus

_Desktop vs VR pawns, when stereo turns on, OpenXR input traps (empty/long descriptions, 2D keys, project-settings contexts), VR test cases T0-T6, the VR main menu._

Part of the project notes; the hard rules in the root [CLAUDE.md](../../CLAUDE.md) apply to everything here.

## ✅ VR mode — headset when present, flat when not (2026-09-07)

Feature work, like the multiplayer fixes: own commits, own manual test. One build runs both ways;
there is no VR build, no VR map and no VR toggle. `ATSVRPawn::ApplyVRMode` decides on possession,
per client, from "is a headset connected" and "is this player allowed one".

C++: `Source/Tank_Sim_V2/Player/TSVRModeLibrary.{h,cpp}` (the one place that answers both
questions), plus VR handling on `ATSVRPawn`, host exclusion on `ATSHostCameraPawn`.

### ⚠ UE 5.7 has NO generic `MotionController_*` keys
This is the VR analogue of the `DefaultKeyMappings` trap, and it fails exactly as silently.

XR keys are **per controller profile**, declared in
`Engine/Source/Runtime/InputCore/Classes/InputCoreTypes.h`:
```
OculusTouch_Left_Trigger_Click   ValveIndex_Right_Thumbstick_2D   Vive_Left_Trackpad_2D  ...
```
`grep MotionController InputCoreTypes.cpp` returns **0 hits**. Binding `MotionController_Left_*`
compiles, saves, exports and does nothing at all.

**`FKey` import does not validate.** Proven: `Key.import_text("TotallyFakeKey123")` round-trips
verbatim. There is no Python-side validity check either — `KismetInputLibrary` is not exposed and
`get_all_keys` does not exist. So a key name cannot be verified after the fact from script.
**Read the name out of `InputCoreTypes.h` before authoring it**, or pick it in the editor's key
picker, which only offers real keys.

Real asymmetries in that header — these look like typos and are not:
- only `OculusTouch_LEFT_Menu_Click` exists; there is no Right equivalent
- Index has `Grip_Axis` / `Grip_Force`, **no** `Grip_Click`
- Vive has a **trackpad**, no thumbstick
- Touch left is X/Y, right is A/B

**A thumbstick needs no swizzle.** `IA_Drive` is Axis2D; WSAD needed Swizzle/Negate because a 1D
key only writes X, but `*_Thumbstick_2D` is already Axis2D and maps straight through.

### ⚠ In VR the Gunner's aim fires NO input action
The aim trace hung off `IA_AimTurret`. In a headset the player aims by turning their head, which
triggers no action, so the trace would never have run — the turret would have sat frozen for the
whole session with nothing in the log, on a code path that works perfectly on a desktop.

The trace now lives in `UpdateGunnerAim()`, called from the input action on a desktop **and from
`Tick` in VR**. Tick is enabled only for a local VR Gunner (`UpdateAimTickEnabled`), so no other
crew pawn pays for it. `IMC_Gunner` deliberately has **no** motion-controller binding for
`IA_AimTurret` — head aim is the mechanism.

Generalise: **any input-driven feature has to be re-checked for VR, because the HMD generates pose,
not events.** Anything that only runs on an action callback is dead in a headset.

### The host is never VR, and stereo alone is not enough to make that true
Two separate things keep the host flat, and killing only one leaves a broken half-state:
1. stereo rendering off (`UTSVRModeLibrary::SetVRModeEnabled(false)`), and
2. `Camera->bLockToHmd = false`.

Head tracking can be live while stereo is off, so a host with (2) still set gets a flat screen that
swings around with a headset sitting on the desk. `ATSHostCameraPawn::NotifyControllerChanged`
does both, guarded on `IsLocalController` — doing it for a remote copy would switch VR off on
somebody else's machine.

`ApplyVRMode` also re-checks `PS->IsHost()` rather than relying on pawn choice alone, so the rule
survives a future spectate mode that hands a host a crew pawn.

### Tracking origin: `Local`, not floor or stage
A crew member is strapped into a chair, and the seat scene component already marks where their head
goes. `EHMDTrackingOrigin::Local` centres tracking on the headset's start pose, so the head lands at
the seat. `LocalFloor`/`Stage` would put the player's head on the tank's floor.

### Build wiring
`UHeadMountedDisplayFunctionLibrary` lives in the **XRBase plugin** in UE5; the types
(`EHMDTrackingOrigin`) stayed in the **HeadMountedDisplay module**. Both are needed. XRBase also has
to be listed in `Tank_Sim_V2.uproject` — UBT warns
`does not list plugin 'XRBase' as a dependency` and that would bite at packaging time, not here.

### Widget interaction is scaffolding, not a feature
No crew widgets exist yet. What is in place: a **deactivated** `UWidgetInteractionComponent` on the
right hand, `IMC_VR_Widget` (IA_Primary on the right trigger), and
`ATSVRPawn::SetVRWidgetInteractionEnabled(bool)`, which points the laser and adds that context at
**priority 3** — above the role context — so the trigger clicks the widget instead of firing the
gun. Call it when a widget is shown/hidden; nothing guesses.

### ✅ `bVRTestAutoAssign` removed (2026-12-16)
The VR bring-up shortcut on `ATSTeamMatchGameMode` (`bVRTestAutoAssign`, `VRTestTeam`, `VRTestRole` and its
`ShouldDesignateAsHost` override) is gone. It put a lone Play-In-Editor player straight into a seat by
skipping the host-admin rule, so it could not ship. No asset had it switched on, so nothing changed at
runtime. `ATSGameMode::ShouldDesignateAsHost` stays `virtual`. To test one seat alone, use the
`TSAutoTeam` / `TSAutoRole` URL options on a client (see [testing.md](testing.md)).

### WarZone team spawn points
`TSTeamSpawn_TeamA..D` are now four `TargetPoint`s in `WarZone`, ground-traced and placed as two
opposing lines (A/C face +X at -2600, B/D face back at +1400). Without them
`GetSpawnTransformForTeam` falls back to a world-origin offset and logs a warning.
Maps used to be git-ignored; they are now tracked through **Git LFS** (`.gitattributes`), so these
actors reach another clone with `WarZone.umap`.

### ⚠ Never toggle stereo during possession — it crashes in SetupPlayerInputComponent
First run in a real headset crashed with this stack and nothing in the log:
```
ATSVRPawn::SetupPlayerInputComponent   TSVRPawn.cpp:360
ATSGameMode::PostLogin                 TSGameMode.cpp:207   <- Super::PostLogin
ATSTeamMatchGameMode::PostLogin        TSTeamMatchGameMode.cpp:28
```
The reported line is a red herring — it is a null-guarded `BindAction`. The real cause is the
frame below it. `ApplyVRMode` ran from `PossessedBy`, which is inside
`AGameModeBase::RestartPlayer` inside `PostLogin`: **possession is still in progress and
`SetupPlayerInputComponent` has not run yet.** `EnableHMD(true)` rebuilds the viewport and its
render target, so flipping stereo there pulls the ground out from under the input setup that runs
immediately afterwards.

**Anything that rebuilds the viewport must be deferred out of the possession/restart call stack.**
`ApplyVRMode` now does `SetTimerForNextTick(... ApplyVRModeDeferred)`. The role mapping context is
still applied synchronously — that is plain Enhanced Input bookkeeping and is safe there.

Make the toggle idempotent too. Under **Play > VR Preview stereo is ALREADY on**, so an
unconditional `EnableHMD(true)` re-initialised the stereo device on every possession for no reason.
`SetVRModeEnabled` now early-outs when `IsVRModeActive() == bEnable`, which removes the churn
entirely in the normal case.

### ⚠ OpenXR never sees your Enhanced Input bindings unless they are in the PROJECT settings
The log said it outright, and it is easy to scroll past:
```
LogHMD: Warning: No mapping context provided in the OpenXR Input project settings, action
bindings will not be visible to the OpenXR runtime.
```
`OpenXRInput.cpp` builds its action set **at session start** from
`UEnhancedInputDeveloperSettings::DefaultMappingContexts` (Project Settings > Engine > Enhanced
Input). Empty list means it calls `BuildLegacyActions` instead and **no motion-controller binding
reaches the runtime, however correct the IMC assets are.** Adding a context at runtime from the
pawn is too late and does not count.

Registered in `Config/DefaultInput.ini`:
```ini
[/Script/EnhancedInput.EnhancedInputDeveloperSettings]
bEnableDefaultMappingContexts=True
+DefaultMappingContexts=(InputMappingContext="/Game/.../IMC_Driver.IMC_Driver",Priority=0,bAddImmediately=False,...)
```
**`bAddImmediately=False` is load-bearing.** It exposes the context to OpenXR without Enhanced Input
auto-applying it to every local player — applying them all would hand the Driver the Gunner's
bindings and destroy the role gating. `ATSVRPawn` still decides who gets which context.

(Also note the header's own caveat: these contexts must live in the game's root Content directory,
not a plugin.)

### Recentre needs a live head pose
`Could not retrieve a valid head pose for recentering` on every run: the auto-recentre fired before
the XR session produced a pose, so it silently did nothing. Guarded on
`UTSVRModeLibrary::IsHeadTrackingActive()` now; if tracking is not up yet the player still has the
Recenter button.

### Still owed a human test
Nothing here has run in an actual headset. The pawn changes add `UPROPERTY`s, so Live Coding cannot
carry them: close the editor and rebuild the **editor** target first.

### ⚠ `ETriggerEvent::Triggered` fires ONLY while actuated — releasing sends nothing
Reported as "the tank keeps moving forward even after releasing the input", in VR and on desktop.

`IA_Drive` was bound to `Triggered` only. Enhanced Input raises `Triggered` every frame the axis is
actuated and **nothing at all** when it returns to zero, so the release never reached the server,
`UTSTankControlComponent::CurrentDriveInput` kept its last non-zero value, and `BP_SetDriveInput`
went on feeding that throttle for ever.

Verified in the engine before fixing rather than assumed —
`UEnhancedPlayerInput::GetTriggerStateChangeEvent`: `Triggered -> None` yields
`ETriggerEventInternal::Completed`, `Ongoing -> None` yields `Canceled`. So for an action with no
explicit triggers, `Completed` fires exactly once on release. Both now bind to
`ATSVRPawn::Input_DriveReleased`, which sends an explicit `(0,0)`.

**Generalise: any state LATCHED from a `Triggered` binding needs a `Completed`/`Canceled` binding to
clear it.** A one-shot action (fire, reload) is fine on `Triggered` alone; a continuous one the
receiver keeps applying is not.

### ⚠ An Unreliable RPC is the wrong channel for a TERMINAL command
`ServerSetDriveInput` is `Server, Unreliable` — right for a per-frame stream, where a dropped packet
is superseded by the next one. But the **release is a single terminal packet**, and if that one
drops the tank drives away for ever with nothing to recover it.

Fixed with a server-side dead-man switch rather than by making the RPC reliable (a reliable stop can
still be overtaken by a late unreliable non-zero packet and re-latch the throttle).
`UTSTankControlComponent` ticks **only while a non-zero input is latched** and zeroes it after
`DriveInputTimeoutSeconds` (0.5s) without fresh input, logging which throttle it released. A held
input refreshes the timer every frame, so it never fires while someone is driving.

### ⚠ A merge once took the .h from one side and the .cpp from the other
`36813ab` (merge of `origin/SessionCreation`) kept `TSVRPawn.h` / `TSHostCameraPawn.h` from the VR
branch and took both `.cpp` files from the remote, which predated that work. The result **declared
nine functions that nothing defined** and the branch would not link:
```
error LNK2001: unresolved external symbol ATSVRPawn::Tick / ApplyVRMode / IsVRCrewMode /
               UpdateGunnerAim / SetVRWidgetInteractionEnabled /
               ATSHostCameraPawn::NotifyControllerChanged
```
It was invisible for a while because the running editor still held a DLL built *before* the merge.

Repaired by redoing the merge per-file with `git merge-file` against the real base
(`git merge-base`), which reduced it to three genuinely additive conflicts — VR code on one side,
diagnostics on the other — all resolved by keeping both. **If a link error names a function you
know you wrote, suspect a merge that split a header from its implementation**, and check
`git show <merge>^1:<file>` against `^2` before assuming the code was deleted deliberately.

---

## 🧑‍🚀 Desktop and VR are two PAWNS, assigned per player (2026-09-08)

Feature work, like the multiplayer and VR sections above: own commits, own test.

The host now picks **Play in Desktop** or **Play in VR** beside a player's team and seat, and that
choice **possesses a different pawn** rather than only toggling stereo. Each crew member owns BOTH
bodies for the whole session and can move between them mid-match.

### The class split
```
ATSCrewPawn (abstract)          <- everything a crew member DOES
 |- ATSDesktopPawn              <- flat screen; adds nothing but its identity
 \- ATSVRPawn                    <- + stereo, tracking origin, the decision to switch them on
```
`ATSVRPawn`'s entire former body is now `ATSCrewPawn`: seat attachment, role mapping contexts,
driving, firing, the Gunner's aim command. The two concrete pawns cannot drift apart in behaviour
because neither implements any of it.

**The motion controllers and the widget interaction component live on the BASE, which looks wrong
and is not.** `BP_TSVRPawn` stores overrides for `LeftHand`/`RightHand`, and a property that moves
down into `ATSVRPawn` would be silently dropped by a desktop Blueprint duplicated from it. They are
merely inert on a flat screen; a lost override is a RULE 1-class regression. `BP_TSDesktopPawn` was
made by **duplicate + reparent** for exactly this reason — no value was typed in by hand, and the
CDO afterwards reports every input asset with `owner_class: TSCrewPawn`, which is the proof it
rebound rather than orphaned.

### ⚠ A headset no longer puts a player into VR on its own
This is a deliberate behaviour change and the one thing most likely to read as a regression.
`ATSVRPawn::ApplyDisplayModeDeferred` requires `GetAssignedPlayMode() == VR` before it enables
stereo. **Possession is not permission**: with the two class fields unset one Blueprint serves both
modes, so being in `ATSVRPawn` says nothing about the mode the host picked, and a host handed a crew
pawn must stay flat regardless. Plug a headset in and you now get a flat
screen until somebody assigns VR (host button, F2, or `TSPlayMode vr`).

### Wiring
| Piece | Where |
|---|---|
| `ETSPlayMode` (Desktop / VR) | `ATSTankPlayerState::PlayMode`, replicated, carried by `CopyProperties` |
| Both pawns spawned + possession swap | `ATSGameMode::EnsureCrewPawnsFor`, from `HandleStartingNewPlayer` |
| Policy | `ATSGameMode::TrySetPlayMode` — refuses the host, which holds no crew pawn |
| Host-driven | `ServerHostAssignPlayerToPlayMode`, re-checked with `IsMatchHost()` server-side |
| Self-serve | `ServerSetPlayMode` — a player's own body is theirs to move |
| UI | Desktop/VR buttons in the lobby console row; the host's own row stays disabled |
| Keyboard / console | **F2** toggles this player's mode; `TSPlayMode <vr\|desktop>` |

`HandleStartingNewPlayer` is the hook, not `PostLogin`: `AGameModeBase::HandleSeamlessTravelPlayer`
routes through it too, so a travel arrival gets its second pawn without a second code path.
`GetDefaultPawnClassForController` also reads the assigned mode, so a player who chose VR in the
lobby never spends a frame in the desktop pawn.

### The parked pawn
The body you are not in is hidden, non-colliding, unpossessed and never ticks
(`SetCrewPawnActive`). Two traps live here:
- **It must stay a real actor.** Destroying and respawning on each switch would orphan the
  reference the controller replicates and make other machines see an actor appear.
- **`UnPossess` clears the pawn's Owner**, and an unowned hidden actor drops out of relevancy for
  that connection — which would leave the client's own reference to its parked body resolving to
  null. `EnsureCrewPawnsFor` re-owns it after parking.

Seat handling needs no new code: `UnPossess` fires `NotifyControllerChanged`, which detaches the
outgoing pawn, and `Possess` re-runs `RefreshCrewBinding`, which re-seats the incoming one.

### Runtime proof (PIE, WarZone, `ok:true`, 0 errors / 0 warnings / 0 `Accessed None`)
```
crew pawns in world: 2 -> [BP_TSDesktopPawn_C_0, BP_TSVRPawn_C_0]
START     mode=DESKTOP  possessed=BP_TSDesktopPawn_C_0  desktop=..Desktop..  vr=..VRPawn..
TrySetPlayMode(VR) -> True
AFTER-VR  mode=VR       possessed=BP_TSVRPawn_C_0
crew pawns now: 2                        <- swapped possession, spawned NOTHING
TrySetPlayMode(DESKTOP) -> True
AFTER-DSK mode=DESKTOP  possessed=BP_TSDesktopPawn_C_0
```
**The count staying at 2 across the switch is the assertion**, not a detail — a rising count would
mean the swap was really a respawn. That one query for `ATSCrewPawn` returned both is also what
proves they share a base.

### ⚠ Clicking "Play in VR" with no headset used to take the GPU down (fixed 2026-09-09)
Reported as "even when I click VR by mistake, the game crashes". The dump is a GPU crash, not a
script one, which is why nothing in the Blueprint logs pointed at it:
```
LogD3D12RHI: Error: GPU crash detected:
  - Device 0 Removed: DXGI_ERROR_DEVICE_HUNG
```
The log going in tells the whole story:
```
[932] ATSGameMode: '...' is now in Play in VR (pawn 'BP_TSVRPawn_C_0')
[933] Ensure condition failed: InvocationList[CurFunctionIndex] != InDelegate
      Script Stack: /Script/Engine.Pawn.OnRep_PlayerState
[933] UTSVRModeLibrary: VR mode OFF (requested OFF, HMD connected: no)      x3
[935] GPU crash detected: DXGI_ERROR_DEVICE_HUNG
```
**The XR runtime initialises whether or not a headset is attached.** This machine logs
`Initialized OpenXR on Oculus runtime version 1.207.0` and `HMD configured for shader platform
PCD3D_SM5` with nothing plugged in. So "is an XR stack present" is NOT the same question as "can
this client render stereo", and only the second one is safe to act on. `IsHMDAvailable` now demands
both (`IsStereoDeviceUsable() && IsHeadMountedDisplayConnected()`).

**HMD presence is a CLIENT fact, so the server cannot validate it by itself.** That is the whole
reason the old code let the click through: the server accepted, swapped the pawn, and only then did
the client discover it had nothing to render to. The client now reports its headset state up
(`ServerReportHeadsetConnected`, at BeginPlay and on a slow poll so plugging one in later still
counts), the server keeps it on `ATSTankPlayerState::bHeadsetConnected`, and
`ATSGameMode::GetPlayModeDenialReason` refuses VR without it **before anything is spawned,
possessed or written**.

Guarded at five layers, and each catches something the others cannot:
| Layer | Catches |
|---|---|
| lobby VR button disabled + shown blocked | the misclick, before it happens |
| F2 / `TSPlayMode` drop the request locally | a keypress the client already knows the answer to |
| `GetPlayModeDenialReason` on the server | everything, including a modified client |
| `SetVRModeEnabled` refuses at the last moment | a headset unplugged between grant and call |
| unplug mid-match returns the player to Desktop | being stranded in a pawn you cannot render |

### ⚠ `AddDynamic` is NOT `AddUnique` - it ensures on a duplicate
A comment in `RefreshCrewBinding` claimed it was. It is not, and the ensure above is the proof:
`AddDynamic` maps to `Add()`, whose `AddInternal` runs "Verify same function isn't already bound"
(`ScriptDelegates.h:1025`). **`AddUniqueDynamic` is the one that checks first.**

Re-entry there is NORMAL - `NotifyControllerChanged` and `OnRep_PlayerState` both refresh the
binding for the same PlayerState, and the unbind deliberately skips when it has not changed - so
every possession swap double-added. Any `AddDynamic` on a path that can legitimately run twice for
the same object needs to be `AddUniqueDynamic`.

### ⚠ `SetTimerForNextTick` does not de-duplicate
`ApplyDisplayMode` is reached from possession, `OnRep_PlayerState` and the assignment delegate,
which all land in the same frame - and a later commit added a fourth caller. Each queued its own
viewport-mode application, which is the `x3` in the log above. They now coalesce behind a bool onto
one non-virtual timer target, `HandleApplyDisplayModeDeferred`, so the flag is cleared exactly once
however a subclass chooses to chain (`ATSVRPawn` calls `Super` only on the flat-screen fallback).

Runtime proof, PIE on WarZone, `ok:true` with **`Ensure condition failed: 0`** and no GPU crash:
```
START             mode=DESKTOP  headset=False  possessed=BP_TSDesktopPawn_C_0
denial for VR     = NO_HEADSET
denial for DESKTOP= NONE
TrySetPlayMode(VR) with no headset -> False
AFTER-VR-ATTEMPT  mode=DESKTOP  possessed=BP_TSDesktopPawn_C_0    <- NOTHING changed
TrySetPlayMode(DESKTOP)            -> True
```
The point of the middle line is that the refusal is total: no pawn swap, no recorded mode, no
stereo attempt. A misclick costs the player nothing at all.

### Still owed a human test
Whether the switch is clean **with a headset actually attached** is untested - none of the above
can be verified without one, and the guard only proves the headless case is now refused.
Two-window listen server with a Driver on desktop and a Gunner in a headset, and the switch
performed mid-match. Logs prove which pawn is possessed; they cannot see whether the viewport
transition is clean. The pawn changes add `UPROPERTY`s and two new `UCLASS`es, so Live Coding
cannot carry them — the editor target must be rebuilt.

---

### The parked alternative: BP_XRPawn + UTSCrewStationComponent

NOT ACTIVE. Branch `crew-station-component-approach`. Kept because it answers a question this
approach does not: how to use the stock VR template pawn without reimplementing it.

## 🥽 VR phase — BP_XRPawn is the crew pawn (2026-09-08)

### Crew behaviour is a COMPONENT, not a pawn class
`UTSCrewStationComponent` carries the role Input Mapping Contexts, the seat names, and the routing
of local input into `ATSTankPlayerController`'s Server RPCs. Add it to a pawn and that pawn can
crew a tank.

**Do NOT reparent `BP_XRPawn` onto `ATSVRPawn`.** Both declare `VROrigin` and `Camera`, so
reparenting collides name-for-name and leaves a dead native camera plus duplicate motion
controllers — RULE 1's exact failure mode. The component exists precisely so the template pawn can
stay untouched.

Two things make it host-agnostic:
- it finds the viewpoint **by name** (`ViewCameraComponent`, default `Camera`), and both
  `ATSVRPawn` and `BP_XRPawn` call theirs `Camera`;
- it self-wires from `APawn::ReceiveRestartedDelegate` / `ReceiveControllerChangedDelegate`, so a
  Blueprint host needs **no graph nodes** — just the component and its data. Input binds on pawn
  restart, because the InputComponent does not exist before possession.

Both GameModes spawn `BP_XRPawn`. `ATSVRPawn` still compiles but is no longer used; it is the
non-VR fallback until someone deletes it.

### ⚠ IMC_Default bundles locomotion WITH grab and the menu
The template's `IMC_Default` holds `IA_Move` and `IA_Turn` **and** `IA_Grab_*` **and**
`IA_Menu_Toggle_*`. Removing the context to stop a seated crew member teleporting would also kill
grabbing and the menu in the cockpit. So the four locomotion exec paths are gated instead —
`IA_Move` Triggered/Started/Completed and `IA_Turn` Triggered, each through
`Branch(CrewStation->IsSeatedInTank())` with the ORIGINAL chain on the **False** pin.

Verified both directions, which matters — a gate that always blocks looks identical to a working
one until someone leaves the tank:
```
seated   + IA_Move/IA_Turn injected 200 frames -> moved 0.2uu (tank settling only)
unseated + IA_Turn                             -> yaw 0 -> 45, snap turn still works
```

### The VR template content is ~57MB and was untracked
`Content/VRTemplate`, `XRFramework`, `XRMannequins`, `VRSpectator`, `Weapons`,
`LevelPrototyping` — 187 files. Committed because both GameModes now reference `BP_XRPawn_C`, so
without it a fresh clone has a broken DefaultPawnClass.

---

## 🥽 VR INPUT — an Axis2D action MUST bind a 2D XR key (root cause, 2026-09-08)

**Symptom:** "VR inputs aint working." Driving and gunner stick aim did nothing in the headset.
Everything looked correct: valid `FKey` names, mappings in the live `DefaultKeyMappings` array,
modifiers outered to the asset, all five IMCs listed in `DefaultMappingContexts`. Nothing logged a
warning. **This was self-inflicted** — a previous session had it working and this session broke it
by "improving" the bindings into separate `_X` / `_Y` keys.

### The rule
**The XR key's component type must match the Input Action's `ValueType`.** An `Axis2D` action can
only bind a `*_2D` key. Binding it to a 1D key (`..._Thumbstick_X`, `..._Thumbstick_Y`) leaves the
action **silently unbound in VR**.

What was authored, and why each layer accepted it anyway:

| Layer | Behaviour on `IA_Drive` (Axis2D) + `OculusTouch_Left_Thumbstick_Y` |
|---|---|
| `FKey` validity | fine — `_X`/`_Y` genuinely exist in `InputCoreTypes.h` |
| Enhanced Input | fine — happily stores it, and it would work on a desktop |
| `OpenXRInput.cpp` | builds ONE OpenXR action per Input Action, typed from `ValueType`: `ToActionType(Mapping.Action->ValueType)` -> `XR_ACTION_TYPE_VECTOR2F_INPUT` |
| `SuggestBindingForKey` | component `y` -> suggests the **float** path `/user/hand/left/input/thumbstick/y`; component `2d` is special-cased to append **nothing**, giving `/user/hand/left/input/thumbstick` |
| OpenXR runtime | a Vector2f action's binding path "must refer to the parent of input values ... that parent path must contain subpaths `/x` and `/y`". Otherwise "the runtime **may** provide an alternate binding for the action or **it will be unbound**" |

So the action ends up **unbound and inactive**, and `isActive = XR_FALSE` produces no log line
anywhere. `_2D` is not merely the tidier option — it is the only legal one for an Axis2D action.

**Scope, stated honestly:** this explains the two Axis2D actions (`IA_Drive`, `IA_AimTurret`) going
dead. Boolean actions on `*_Trigger_Click` were correctly typed and unaffected. Whether a runtime
*also* rejects the whole `xrSuggestInteractionProfileBindings` array (called once per interaction
profile with every binding at once, `OpenXRInput.cpp` ~line 566) is runtime-dependent and was NOT
confirmed here — do not assume one bad key kills every VR input.

### Getting a per-stick layout without 1D keys
The ask was left stick = throttle, right stick = steering — two different sticks feeding one Axis2D
action. The instinct is to bind `Left_Thumbstick_Y` and `Right_Thumbstick_X`. That is the trap above.

Bind **both 2D keys** and mask each with a `Scalar` modifier so they occupy disjoint axes:

| Key | Scalar | Contributes |
|---|---|---|
| `<Profile>_Left_Thumbstick_2D` | `(0,1,0)` | Y only -> Throttle |
| `<Profile>_Right_Thumbstick_2D` | `(1,0,0)` | X only -> Steering |

Enhanced Input combines both mappings for the action, so the result is `(rightX, leftY)` — exactly
the requested layout, with every suggested path XR-legal. Identical masks give the Gunner right
stick = traverse, left stick = elevation on `IA_AimTurret`.

Applied to `IMC_Driver` and `IMC_Gunner` for all three profiles (`OculusTouch`, `ValveIndex`,
`Vive` — note Vive's input is `Trackpad`, not `Thumbstick`).

### ⚠ Related traps confirmed here
- **`GetMappings()` is NOT the deprecated array.** It returns `DefaultKeyMappings.Mappings`, the
  same live data `ForEachKeyMapping` walks. An earlier reading of the deprecation note above led to
  a theory that OpenXR reads the dead `Mappings` array — it does not. Checked, disproven, recorded
  so nobody re-derives it.
- **A 4-token key name is mandatory.** `SuggestBindingForKey` bails when
  `ParseIntoArray("_") != NUM_XR_KEY_TOKENS` (4). Shape is `Profile_Hand_Input_Component`.
- **Modifiers must be outered to the IMC** and verified across a package reload, or they come back
  null. Still true; all 12 new Scalar modifiers survived `reload_packages` with 0 nulls.

### ⚠ A stick cannot aim the gun in VR by rotating the camera
`ApplySeatViewDelta` deliberately early-returns while `IsHeadTrackingActive()` — writing a relative
camera rotation fights the tracked pose, and rotating a VR player's view from a stick is a reliable
way to make them sick. So even with the bindings fixed, gunner stick input would still have been
inert.

`ApplyVRStickSlew` handles it instead: the stick accumulates a yaw/pitch **offset applied to the
head's forward vector** when the aim ray is built in `UpdateGunnerAim`. The head still aims, the
camera never moves, and the stick slews the gun on top of it. Two details that matter:
- **The deflection is a RATE, scaled by `DeltaSeconds`.** A held stick fires `Input_AimTurret` every
  frame; without the scale the gun traverses ~1.7x faster on a 120Hz tethered headset than on a
  72Hz standalone one.
- **Slew yaw rotates about `FVector::UpVector`, not the camera's up.** Tilting your head must not
  roll the direction the gun slews.

This does not replace the head-aim design recorded above — it is additive, and head aim remains the
primary mechanism, with `UpdateGunnerAim` still driven from Tick in VR.

### VR UI removed from the headset (2026-09-08)
`CrewUIPanel.PanelWidgetClass` is set to **None** on both `BP_TSVRPawn` and `BP_XRPawn` — the panel
sat in the player's face and was not wanted. The component and all of `UTSVRUIPanelComponent` /
`UTSVRPointerComponent` remain, so re-enabling is one property, not a re-port. A panel with no
widget class never becomes visible and its collision stays off (`ShouldPanelBeVisible` returns false
on a null class), so the pointer has nothing to hit and the whole path is inert.

### ✅ Test cases — run these on any change to a VR binding or an Input Action's ValueType

**T1 — Every XR key matches its action's ValueType.** Static, cheap, needs no headset, and is the
one test that would have caught this bug. Run it before any VR session.
```python
import unreal
V2 = unreal.InputActionValueType.AXIS2D
BAD = 0
for p in ['IMC_Shared','IMC_Driver','IMC_Gunner','IMC_Commander','IMC_VR_Widget']:
    imc = unreal.load_asset('/Game/TankSimulation/Input/Contexts/' + p)
    for m in imc.get_editor_property('default_key_mappings').get_editor_property('mappings'):
        kn = str(m.get_editor_property('key').get_editor_property('key_name'))
        act = m.get_editor_property('action')
        toks = kn.split('_')
        if len(toks) != 4 or toks[0] not in ('OculusTouch','ValveIndex','Vive'):
            continue                      # not an XR key; SuggestBindingForKey ignores it too
        is2d = toks[3] == '2D'
        wants2d = act.get_editor_property('value_type') == V2
        if is2d != wants2d:
            BAD += 1
            unreal.log_error('%s: %s vs action valuetype %s' % (p, kn, act.get_editor_property('value_type')))
unreal.log('XR key/ValueType mismatches: %d' % BAD)     # MUST be 0
```
**Expected `0`.** Non-zero means those actions will be silently unbound in the headset.

**T2 — Modifiers survive serialisation.** After ANY scripted IMC edit:
```python
pkgs = [unreal.load_package('/Game/TankSimulation/Input/Contexts/IMC_Driver')]
unreal.EditorLoadingAndSavingUtils.reload_packages(pkgs)
# re-read every mapping's modifiers; expect zero None entries
```
**Expected 0 null modifiers.** A null means the modifier was outered to `/Engine/Transient` and the
axis mask is gone — the binding still exists and silently does the wrong thing.

**T3 — The 4-token parse.** Every XR key name must split into exactly 4 `_`-separated tokens. This
is covered by T1's skip clause, with a twist: **if a key you expect T1 to test is being SKIPPED,
that is itself the failure** — OpenXR is ignoring it for the same reason.

**T4 — Axis masks produce the intended layout (desktop).** Inject the action, read what the pawn got:
```
pie_inject_input_action  IA_Drive  (0.0, 1.0)   -> throttle 1.0, steering 0.0
pie_inject_input_action  IA_Drive  (1.0, 0.0)   -> throttle 0.0, steering 1.0
```
**Caveat, already recorded in [interior/crew-input.md](interior/crew-input.md):** injecting an ACTION skips the key layer entirely, so this
validates the pawn's consumption of X/Y, *not* the stick bindings. T1 covers the key layer.

**T5 — Human, in the headset.** The only test that proves the whole chain end to end:

| Role | Input | Expected |
|---|---|---|
| Driver | left stick fwd/back | drives forward/back, no turn |
| Driver | right stick left/right | turns, no throttle |
| Gunner | right stick left/right | turret traverses; **view does not move** |
| Gunner | left stick up/down | gun elevates; **view does not move** |
| Gunner | right trigger | main cannon fires |
| Gunner | left trigger | machine gun fires while held |

Camera movement during either gunner stick test is a regression — it means the slew went back to
rotating the camera.

**T6 — Regression guard: assert gear and RPM, never speed.** Per the sloped-spawn warning above,
check the tank leaves gear 0 and the engine rises above its 600 RPM idle. Speed alone cannot
distinguish driving from rolling downhill.

### ⛔ THE ACTUAL CAUSE of total VR input failure — an EMPTY IMC/Action Description (2026-09-08)

**Correction to the section above.** The Axis2D/`_2D` key mismatch documented above is a real bug and
the fix stands, but it was **NOT** what made VR input dead. The real fault killed the entire OpenXR
action system before any binding mattered. Found by grepping the log for `XR_ERROR`, which is the
first thing to do on any "VR input does nothing" report.

```
Error: xrCreateActionSet(...)                 failed: XR_ERROR_LOCALIZED_NAME_INVALID   [Line 186]
Error: xrCreateAction(Set, ...)               failed: XR_ERROR_HANDLE_INVALID           [Line 134]
Error: xrSuggestInteractionProfileBindings(.) failed: XR_ERROR_HANDLE_INVALID           [Line 566]
Error: xrAttachSessionActionSets(...)         failed: XR_ERROR_VALIDATION_FAILURE       [Line 601]
```

One cascade from one cause. `FOpenXRActionSet` passes the IMC's `ContextDescription` as the OpenXR
`localizedActionSetName`. **Every `IMC_*` in this project had an EMPTY description**, and an empty
localized name is invalid per the OpenXR spec, so `xrCreateActionSet` fails. The resulting handle is
garbage, so every `xrCreateAction` against it fails, so no bindings can be suggested, so the session
attaches nothing. **Result: not one motion-controller input reaches the game — including inputs that
were bound perfectly correctly.**

Same rule for Input Actions: `ActionDescription` becomes the `localizedActionName`. All 12 `IA_*`
were empty too.

**The warnings that were being scrolled past were the tell:**
```
LogHMD: Warning: Input Mapping Context IMC_Driver has a Description, "", which exactly matches
the Description already used by Input Mapping Context IMC_Shared.
```
UE's own de-duplication substitutes the FName for a *duplicate* description — but it only fixes the
second and later ones. The **first** context keeps its empty `""`, and empty is what OpenXR rejects.
So the warning names IMC_Driver while the asset that actually fails is IMC_Shared. Read that warning
as "somebody has an empty description", not as a localisation nicety.

**Fix:** give every IMC a non-empty, unique `ContextDescription` and every InputAction a non-empty,
unique `ActionDescription`. They are user-facing localized strings in the OpenXR runtime's binding
UI, so write them as readable names ("Tank Sim - gunner station"), not identifiers.

### ⚠ `XR_ENSURE` uses `ensure`, so it fires ONCE PER PROCESS
The second XR session in the same editor run logged **only the warnings, no errors** — which looks
exactly like a session that succeeded. It did not; `ensure` had already fired for those call sites
and stays quiet afterwards. **A clean-looking second PIE run proves nothing about XR.** Judge XR
health from the FIRST XR session after an editor launch, or restart the editor before re-testing.

### ⚠ Do not read "VR Preview" as the client
The window title records the truth:
```
'Yarrawah Tank Collection Preview [NetMode: Standalone 0] ... OpenXR Oculus (1.207.0)'
```
`VR Preview` runs a **Standalone** session, and in Standalone `ShouldDesignateAsHost` returns false
by design, so there is no host, nobody can assign a role, `ApplyRoleMappingContext` logs
`role=0 context=<none>`, and **no mapping context is applied at all**. That is a second, independent
way to get "VR inputs do nothing", with a completely different cause from the two above.

Three distinct failures, same symptom. Tell them apart from the log before changing anything:

| Log evidence | Cause | Fix |
|---|---|---|
| `XR_ERROR_LOCALIZED_NAME_INVALID` | empty IMC/Action description | fill descriptions (T0) |
| `role=0 context=<none>` | no team/role assigned | assign from host, or `TSTeam`/`TSRole` |
| no errors, role applied, one stick dead | key/ValueType mismatch | T1 |

**T0 — no empty or duplicate descriptions.** Run this FIRST on any VR input problem; it is the
cheapest of the three and the only one that can kill everything at once.
```python
import unreal
bad = 0; seen = {}
paths = ['/Game/TankSimulation/Input/Contexts/' + n for n in
         ['IMC_Shared','IMC_Driver','IMC_Gunner','IMC_Commander','IMC_VR_Widget']]
for p in paths:
    a = unreal.load_asset(p)
    d = str(a.get_editor_property('context_description')).strip()
    if not d or d in seen:
        bad += 1; unreal.log_error('%s: %r' % (a.get_name(), d))
    seen[d] = a.get_name()
ars = unreal.AssetRegistryHelpers.get_asset_registry(); seen2 = {}
for asset in ars.get_assets_by_path('/Game/TankSimulation/Input/Actions', recursive=True):
    o = asset.get_asset()
    if not isinstance(o, unreal.InputAction):
        continue
    d = str(o.get_editor_property('action_description')).strip()
    if not d or d in seen2:
        bad += 1; unreal.log_error('%s: %r' % (o.get_name(), d))
    seen2[d] = o.get_name()
unreal.log('empty-or-duplicate descriptions: %d' % bad)   # MUST be 0
```
**Expected `0`.** Currently 0 across 5 contexts and 12 actions.

> ⚠ **This check is INCOMPLETE as written — it misses the length condition.** A description must
> also be **under 128 chars** (`XR_MAX_LOCALIZED_ACTION_SET_NAME_SIZE`). An oversized one produced
> the identical `XR_ERROR_LOCALIZED_NAME_INVALID` cascade *after* this check reported 0, which read
> as a regression. Add `or len(d) >= 128` to both conditions above. See the RESOLVED section at the
> end of this file.

**T0b — the log check, which is faster than any of this.** After the first VR session of an editor
run: `grep -a "XR_ERROR" Saved/Logs/Tank_Sim_V2.log`. **Expected: no hits.** Any hit means the XR
action system failed to build and no binding work can possibly help until it is fixed.

### ⚠ SUPERSEDED 2026-09-28 — the host now HAS a VR mode (still not crew)
The host still holds no team, seat or crew pawn, but it now has a play mode like everyone else:
`ATSHostCameraPawn` on a flat screen, `ATSHostVRPawn` in a headset (`ATSGameMode::HostVRCameraPawnClass`,
swapped by `SwapHostPawnFor`). The VR host flies on the sticks (left = fly along head heading, right X =
snap turn, right Y = climb, right grip = faster), and the controller's OWN lobby console and voice panel
widgets are handed to two world-space `UWidgetComponent`s on the pawn (`RefreshHostPanelPlacement` /
`PresentLobbyPanel`), clicked with a right-hand laser + right trigger, toggled with left Y. Left trigger
is push-to-talk. Input is `IMC_HostVR` + `IA_Host*`, registered in `DefaultMappingContexts`.

**VR is now automatic:** `ATSGameMode::bAutoSelectVRWhenHeadsetConnected` (default on) switches any
player - crew or host - to VR when their client reports a headset (on the false->true TRANSITION only,
so a player who picks Desktop keeps it). A report arriving before the player has a pawn only records the
mode, because a listen-server host reports from BeginPlay inside Login, before it is designated host.
Everything below about the host being flat-only is historical.

### (historical) DESIGN CONFIRMED — the host is NOT crew and NOT VR (2026-09-08)
Asked and answered by the user directly. The host is an admin/spectator: `TryAssignTeam` and
`TryAssignRole` refuse `PS->IsHost()`, the host possesses `ATSHostCameraPawn`, and
`ATSHostCameraPawn::NotifyControllerChanged` forces stereo off and clears `bLockToHmd`. **This is
intended, not a bug** — do not "fix" it by letting the host take a seat.

Consequence to design around, because it causes real confusion in testing:
**a VR player must always be a JOINING CLIENT, never the host.**

In PIE this bites immediately: only one instance can own the headset, and UE always gives OpenXR to
**instance 0** (`[NetMode: Standalone 0] ... OpenXR Oculus` in the window title). Instance 0 is also
the natural one to host from — so by default the headset lands on the one machine structurally
barred from playing. **Host from instance 1 and join with instance 0**, or run two `-game` processes
and pass `-nohmd` to the server and `-vr` to the client.

### ✅ VR movement — everything downstream of the thumbstick is PROVEN (2026-09-08)
Unattended two-process listen-server run (`-nohmd` both sides, so this tests the game path, not XR):
```
before   gear=0 target=0 rpm=600  throttle=0.00 speed=0.0   Y=-999
during   gear=1 target=1 rpm=1451 throttle=1.00 speed=354.8 Y=-754
during   gear=2 target=2 rpm=963  throttle=1.00 speed=489.6 Y=-98
during   gear=2 target=2 rpm=1038 throttle=1.00 speed=681.6 Y=+728
```
Gear leaves neutral and RPM rises off its 600 idle - the assertions that actually mean "driving",
per the sloped-spawn warning. ~1,700 units travelled.

Also confirmed in the same run: `ApplyRoleMappingContext role=1 context=IMC_Driver applied=YES
shared=YES (client)`, and all 12 `IA_*` properties are set on `BP_TSVRPawn` (each `BindAction` is
guarded by `if (IA_X)`, so a single null would silently drop that input with no log line - worth
re-checking whenever an input stops working).

**So the ONLY unproven link in VR movement is physical thumbstick -> `IA_Drive`.** Everything after
it - role assignment, IMC application, the Server RPC, `BP_SetDriveInput`, the Chaos sim - works.
Do not re-debug those; reproduce this run first if in doubt.

Command (client side; server is the same without the TSAuto options):
```
"127.0.0.1?TSAutoTeam=A?TSAutoRole=Driver?TSAutoStart=1?TSAutoDrive=1,0,6" -game -nohmd
```

Remaining suspects for that last link, in order:
1. the interaction profile actually bound at runtime. Quest 3 uses Touch Plus
   (`XR_META_touch_controller_plus` is advertised in the log); UE's `OculusTouch` key prefix
   suggests `/interaction_profiles/oculus/touch_controller`. Meta's runtime normally accepts that
   as a fallback, but this has NOT been verified here.
2. the Scalar-mask two-stick layout - derived from how Enhanced Input combines mappings for one
   action, not from a documented Epic pattern. Untested in a headset.

---

## ✅ RESOLVED — VR input and VR UI both working (2026-09-09)

**Confirmed working in the headset by the user.** This section supersedes the "Remaining suspects"
list at the end of the previous VR section — both suspects there were wrong, and are struck below.

Four independent faults produced one symptom ("VR inputs aint working"). Each had to be fixed
before the next became visible, which is why several rounds of "fixed it / still not working"
happened. **When VR input is dead, assume more than one cause and work the table in order.**

| # | Fault | Evidence that names it | Fix |
|---|---|---|---|
| 1 | Empty `ContextDescription` / `ActionDescription` on every IMC and Input Action | `XR_ERROR_LOCALIZED_NAME_INVALID` on `xrCreateActionSet` | give every one a non-empty, unique string |
| 2 | `IMC_VR_Widget`'s description was **136 chars**, over the 128 limit | same error, still firing after fix 1 | shorten to under 128 |
| 3 | Axis2D actions bound to 1D `_X`/`_Y` XR keys | no error at all; action silently unbound | bind `*_2D`, mask axes with `Scalar` |
| 4 | The flat role debug panel rendered across the headset view | "UI is still in my face" | skip it for a non-host with an HMD |

### The one that hid the longest: a localized name has THREE constraints, not two
Fix 1 was necessary but incomplete, and the incompleteness looked exactly like a regression - the
identical four-error cascade came straight back. The missed condition was **length**:

```cpp
FTCHARToUTF8_Convert::Convert(Info.localizedActionSetName,
    XR_MAX_LOCALIZED_ACTION_SET_NAME_SIZE, *InLocalizedName, InLocalizedName.Len() + 1);
```
A 136-char string into a 128-byte buffer is **not politely truncated** - the conversion leaves the
field malformed and `xrCreateActionSet` returns `XR_ERROR_LOCALIZED_NAME_INVALID`. The handle is
then garbage, so every `xrCreateAction`, every suggested binding and the session attach all fail on
it. **One oversized description on one context kills every VR input in the project.**

So the rule is: **non-empty AND unique AND under 128 characters.** Checking only the first two is
what let this survive a "fix". `T0` in the previous section now checks all three.

Not a risk, checked and cleared: the raw `actionSetName` / `actionName` are sanitised by UE's own
`FilterActionName`, so the `IMC_*` / `IA_*` FName casing and underscores are fine. Only the
localized string reaches the runtime's validator.

### What the working input actually looks like in the log
This is the signature to compare against, and it also proves the Scalar-mask layout works:
```
IA_Drive=(-0.000, 0.955)   X=0, Y varies  -> LEFT stick, throttle only
IA_Drive=( 0.103, 0.000)   Y=0, X varies  -> RIGHT stick, steering only
IA_Drive=( 1.000, 1.000)   clean +/-1     -> WASD, not a stick
```
**Fractional values can only come from an analog stick.** That single observation separates "the
sticks work" from "only the keyboard works", and it is worth checking before theorising - a run
that shows only clean ±1.000 values has not actually tested the sticks at all.

### ~~Remaining suspects~~ - both were WRONG, recorded so nobody re-investigates them
- ~~the Quest 3 interaction profile (`XR_META_touch_controller_plus` vs UE's `oculus/touch_controller`)~~
  Never a problem. Meta's runtime accepts the base profile, and the analog values above prove the
  bindings resolved.
- ~~the Scalar-mask two-stick layout~~ Works exactly as designed - see the axis separation above.

### The diagnostic that ended the guessing loop
After several asset-level fixes each followed by "still not working", the approach changed from
fixing to **instrumenting**. Two things, both cheap, both worth keeping:

- **`TSVRDiag`** (console, `!UE_BUILD_SHIPPING`) - one-shot dump of HMD/XR state, pawn and role,
  which mapping contexts are *actually applied*, live values for the four gameplay actions, every
  widget in the viewport, and every world-space panel on the pawn.
- **The `[VRInput]` heartbeat** on `ATSTankPlayerController::PlayerTick` - reads `IA_Drive` and
  `IA_AimTurret` straight off `UEnhancedPlayerInput`, **independently of any BindAction callback**,
  and appends the tank's gear / RPM / throttle / speed:
  ```
  [VRInput] role=1 vr=on | IA_Drive=(0.000, 0.955) ... | INPUT ARRIVING | gear=1 rpm=1438 speed=350.5
  ```
  Rate: 0.5s while deflected, 5s while idle, always on the idle<->moving edge. Silent until a role
  exists. Disable with `bLogVRInputDiagnostics`.

The heartbeat is the important one. `Input_Drive`'s own log only fires when the binding fires, so
it cannot distinguish **"no value ever arrived"** from **"a value arrived and we ignored it"** -
and that was precisely the unknown. Reading the action value directly answers it in one line.

### Method notes worth carrying forward
- **`grep -a "XR_ERROR" Saved/Logs/Tank_Sim_V2.log` is the FIRST thing to run** on any VR input
  report. It would have found faults 1 and 2 immediately; instead they were reasoned around for
  several rounds.
- **`XR_ENSURE` uses `ensure`, which fires once per process.** A clean-looking second PIE run in the
  same editor session proves nothing. Judge XR health from the first XR session after a launch.
- **A `-game` process with `-vr` exercises the real OpenXR path** and can be launched and read
  without a human in the headset. That is how fix 2 was verified (`XR_ERROR` 4 -> 0, no fallback to
  legacy actions) rather than handed back untested.
- **Absence of the fallback warning is the positive signal.** `No mapping context provided in the
  OpenXR Input project settings` missing from the log proves `BuildEnhancedActions` ran; its
  presence would mean OpenXR silently used legacy actions and no IMC binding could ever work.
- **Self-inflicted damage is a real category.** Fault 3 was introduced *by this work* - a previous
  session had working `*_Thumbstick_2D` bindings and they were "improved" into `_X`/`_Y`. The note
  already in this file ("a thumbstick needs no swizzle") was the warning, and it was overridden.
  Read the existing notes as constraints, not as background.

### ⚠ A local or parameter named `PI` will not compile
`UE` defines `PI` as a math macro, so `const UEnhancedPlayerInput* PI = ...` expands to a constant
and fails with a bare `error C2059: syntax error: 'constant'` that names nothing useful. Same
family as the `Role` and `Mesh` shadowing traps in the root [CLAUDE.md](../../CLAUDE.md). Use `PlayerInputPtr`.

Also: the Chaos accessors (`GetThrottleInput`, `GetCurrentGear`, `GetEngineRotationSpeed`) are
**not const-qualified**, so a `const UChaosWheeledVehicleMovementComponent*` cannot call them.

### VR UI — what was actually in the way
Not the world-space `CrewUIPanel` (that had already been disabled and was inert). It was the
**role debug panel**, created by `bShowRoleDebugWidgetOnGameplayMaps`, which defaults to **true**
and adds a screen-space widget for every local player. Screen-space widgets render plastered across
the view in a headset. `ATSTankPlayerController` now skips it for any non-host player with an HMD.

The gate tests **HMD availability**, not `IsVRModeActive()`, and that distinction matters:
`ApplyVRMode` is deferred a tick (it rebuilds the viewport, which is unsafe inside the possession
call stack), so stereo is still off at the moment this decision is made even for a player who is
about to be in VR. "Is a headset present and is this player eligible for it" is decidable then;
"is stereo on" is not.

**Generalise: any screen-space widget added on a gameplay map needs a VR gate.** This one was a
debug aid; a real HUD would have the same problem and needs the world-space panel path instead.


### ⚠ A merge did the header/cpp split AGAIN — and the build still passed (2026-09-09)
The failure this file already warns about (`36813ab`, a merge that kept a `.h` from one side and the
`.cpp` from the other) recurred, with a nastier twist: **it compiled and linked clean.**

While resolving a merge, `git checkout --ours Source/Tank_Sim_V2/Player/TSCrewPawn.cpp` was run on a
file that was **not** conflicted. That silently discarded edits already made to it, leaving
`ApplyVRStickSlew` **declared in the header, defined nowhere, and called from nowhere**. A
declared-but-undefined function only fails at link time if something REFERENCES it, so the linker
never looked and `Result: Succeeded` was reported. The gunner's VR stick slew was simply dead.

Two rules from this:
- **Never `git checkout --ours/--theirs` a path that is not in the conflict list.** Check
  `git diff --name-only --diff-filter=U` first; on a non-conflicted path those flags resolve against
  the index and throw away working-tree work.
- **A green build does NOT prove a merge kept your code.** Grep for each feature by name afterwards.
  Counting occurrences across the `.h` and `.cpp` catches the split instantly - a symbol appearing
  once when it should appear three times (declaration, definition, call site) is the signature.

The merge also moved every crew behaviour from `ATSVRPawn` into a new `ATSCrewPawn`
(`ATSVRPawn` is now ~47 lines over it, and `ATSDesktopPawn` is its sibling). **Anything previously
added to `ATSVRPawn` now belongs on `ATSCrewPawn`** - resolving such a conflict "in place" puts the
code on a class the game no longer uses for that behaviour.

### 🥽 VR is now opt-IN per player — `ETSPlayMode`, and `TSAutoPlayMode` for tests (2026-09-09)
The Desktop/VR pawn split changed how a player enters VR. Stereo is no longer implied by having a
headset:
```cpp
const bool bWantVR = bAutoEnableVRWhenHMDPresent
    && GetAssignedPlayMode() == ETSPlayMode::VR    // <- the new requirement
    && !IsOwnerMatchHost()
    && UTSVRModeLibrary::IsHMDAvailable();
```
`ATSTankPlayerState::PlayMode` defaults to **`ETSPlayMode::Desktop`**, so a joining VR player gets
`BP_TSDesktopPawn` and its periscope render targets instead of stereo. **Symptom: "everything is
dark in VR."** That is the desktop periscope view, not a rendering fault.

Set it with the existing `TSPlayMode VR|Desktop` console command (routes through
`ServerSetPlayMode`), or from the host via `ServerHostAssignPlayerToPlayMode`.

**`TSAutoPlayMode=VR` added** so unattended tests exercise the VR path rather than silently falling
back to Desktop:
```
"127.0.0.1?TSAutoPlayMode=VR?TSAutoTeam=A?TSAutoRole=Driver?TSAutoStart=1?TSAutoDrive=1,0,6" -game -vr
```
It runs as **stage 0, before team and role**, because the play mode decides which crew pawn is
spawned and possessed - setting it later seats the player in one pawn and then swaps it. The
existing stages shifted down by one; the timer now also starts for `TSAutoPlayMode` alone, so the
mode can be tested without requesting a team.

Verified: `TSPlayMode: requesting Play in VR` -> `VR mode ON` -> 0 `XR_ERROR` -> gear 0 -> 1 and
RPM 600 -> 844 under throttle. Note the VR client covers noticeably less ground in the same 6s
window than the `-nohmd` run (~194uu vs ~1700uu) - stereo rendering costs frames, and `TSDrive`
holds for wall-clock seconds. **Compare VR drive numbers only against other VR runs**, the same
rule already recorded for `run_pie_smoke` versus the raw baselines.

---

## 🥽 Main menu in VR — flat by default, F2 / left Y to switch (2026-10-07)
Reported from a packaged build: "if VR is connected I can't control the main menus as it's switched to
VR view". Cause: the MainMenu map runs `BP_TSGameMode`, the controller reports its headset, and
`HandleHeadsetConnected` put the player into VR **on the menu** - stereo on, while the Login / Session
Browser widgets (created by the crew pawn Blueprint, `AddToViewport`) stayed screen-space: invisible in
the headset and unusable from the desk.

- **No automatic VR on a menu map.** `HandleHeadsetConnected` returns early when `!CanSpawnTeamTanks()`.
  The headset is still recorded on the PlayerState, so a request is allowed, and the automatic switch
  still happens on the gameplay map (travel gives a fresh PlayerState that reports again).
- **Switch:** `PlayModeToggleKey` (F2) on the keyboard; in the headset the Menu action (Quest left Y,
  `IMC_Shared`) toggles back to Desktop - VR only, because Escape is bound to the same action.
  The menu keeps the SAME pawn (`EnsureCrewPawnsFor` does nothing on a menu map); the pawn re-applies
  stereo from the play mode. Do NOT swap pawns on the menu: the menu flow's delegates are bound to it.
- **VR menu = the same widget on a panel.** `ATSTankPlayerController::UpdateMenuVRPresentation` (0.2s
  timer, menu map only) moves whichever menu widget is in the viewport (`UTSUISubsystem::
  GetMenuWidgetsInViewport`, same rule as the sweep) onto a runtime `UWidgetComponent` in front of the
  head while `ShouldUseWorldSpaceUI()`, and back to the viewport when it is not. Same instance, so every
  Blueprint button binding keeps working; a Login -> Session Browser swap is picked up by the poll.
  While up it applies `IMC_VR_Widget` (priority 3) so the right trigger clicks via `PointerRight`;
  fingertip poke works as on any widget component. Placement/size: `MenuVRPanel*` on the controller.
- **Test without a headset:** set `UTSUISubsystem.PresentationOverride = ForceWorld` in PIE. Verified:
  Login -> panel (cursor off), clicking Login on the panel moved the Session Browser onto it, None ->
  back to the viewport (cursor on); `TankSim.*` 13/13. **Owed a headset test:** panel distance/size feel,
  trigger click and poke on the menu, and F2 / left Y in a packaged build.

---

## VR graphics settings (2026-12-29)

`UTSVRModeLibrary::SetVRModeEnabled` applies the settings listed in `DefaultGame.ini` `[TankSim.VRGraphics]` when stereo
comes on and puts the old values back when it goes off. Add or remove `+Settings=name=value` lines there, no rebuild needed.
Console: `TSVRGraphics 1` / `TSVRGraphics 0` compares the two by eye. Test: `TankSim.VR.GraphicsProfile`.

Measure two-eye cost WITHOUT a headset: run the game with `-emulatestereo -RenderOffscreen -windowed -ForceRes -ResX=3664 -ResY=1920`.
Without `-RenderOffscreen` Windows may shrink the window to the monitor and the numbers come out half as big: check the
size of a screenshot. Measured numbers are in [terrain.md](terrain.md), "Frame cost". Looks and comfort still need a check in a headset.

**Headset test, Quest over Link, T-72 driver on Sumerpur (2026-12-29):** 26.8 ms per frame (37 per second, worst 5 % 52 ms) at 72 Hz.
Graphics card 27.4 ms, game thread 26.6 ms, of which 12.6 ms is counted as "UI" (not investigated yet). The street measurement in
terrain.md does not include the cabin, the periscope's extra view (2048x768) or Link's own load. The host ran on the same laptop.
The heat guard froze the game after about 30 s of driving (CPU 90, GPU 85 C).
**Correction, same day (driver's seat, two eyes, no headset, 3664x1920):** 20 ms graphics card, only 6.6 ms real game work, UI 0.6 ms.
So the graphics card is the limit. The game thread's uneven 5-33 ms in the headset is the headset wait (`xrWaitFrame` in
`OnBeginSimulation_GameThread`); the steady 12.6 ms "UI" there is still unexplained and needs a trace taken with the headset on.
**Washed-out ground in the T-72 periscope, solved:** overexposure. The view adapts to the dark cabin, so the glass now lets less light
through (`Transmission` 0.3, see [t72.md](t72.md)).
**Where the driver's seat time goes:** the periscope's extra view about 5.7 ms (shadows 1.0, clouds 0.6, grass 0.5, the rest is the plain
cost of one more view); clouds and fog drawn for the player's own eyes, which cannot see out, 2-3 ms, now skipped (`bDriverCabinIsClosed`).
After both changes, tank standing still (averages): graphics card 17.6 -> 14.8 ms, whole frame about 18.5 -> 16.6 ms; with `r.ScreenPercentage=80`
11.4 and 14.4 ms. The budget at 72 Hz is 13.9 ms. 80 percent is on in VR since 2026-12-29. Not yet repeated in the headset.
