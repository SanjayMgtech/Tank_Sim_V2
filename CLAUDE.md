# Tank_Sim_V2 — Blueprint → C++ Port Guide

This file is the operating manual for porting the tank controller from Blueprint to C++.
Attempt 1 failed. This documents why, and the method that replaces it.

---

## 1. The Core Principle

**C++ owns logic. Blueprint owns data.**

This is Epic's own guidance ([Balancing Blueprint and C++](https://dev.epicgames.com/documentation/en-us/unreal-engine/balancing-blueprint-and-cplusplus?application_version=4.27)).
C++ is for base classes, APIs, math, replication. Blueprint stays the home for
"data-heavy classes mixing logic and configuration" — components, asset references,
and tuning values.

**You reparent a Blueprint. You do not rewrite it.**

The Blueprint keeps existing and keeps holding its data. C++ slides in underneath it
as a new parent class. Nothing about the Blueprint's components or defaults should
need to be retyped by hand — if you are retyping property values into C++, you have
already made the mistake that killed attempt 1.

---

## 2. Hard Rules (violating these caused real, costly bugs)

### RULE 1 — Never `CreateDefaultSubobject` for a component the Blueprint already has
If the component exists in the Blueprint's Components panel (SCS), **leave it there**.
Recreating it in the C++ constructor re-bases the component, which means every single
property on it (mass, collision profile, intensity, auto-activate, ...) must be manually
copied into C++. Anything missed silently reverts to an engine default.

Attempt 1 recreated ~23 components this way. Result: a long tail of silent regressions,
each one only discoverable by diffing property-by-property against a backup.

### RULE 2 — Never load assets in the constructor
No `ConstructorHelpers::FObjectFinder`. No `ConstructorHelpers::FClassFinder`.
Epic explicitly advises against hard-referencing assets in C++ constructors.

`FClassFinder` on a **Blueprint class** is the worst case: it is a
[known boot deadlock](https://forums.unrealengine.com/t/static-constructorhelpers-fclassfinder-in-uobject-constructors-can-cause-deadlock-during-boot/263572)
and [crashes packaged builds](https://forums.unrealengine.com/t/constructorhelpers-fclassfinder-causing-project-to-crash/351974).
In attempt 1 this hung the editor at "Compiling Blueprints" on every launch, and only
triggered once Blueprints were parented to the C++ class.

Instead: declare `UPROPERTY(EditDefaultsOnly)` `TSoftObjectPtr` / `TSubclassOf` and let the
**Blueprint set the value**. Load lazily at `BeginPlay` if you must load in code.

### RULE 3 — Move one thing at a time, and test it
Never transcribe a whole graph in one pass. Attempt 1 did, and accumulated at least six
independent regressions before anyone pressed Play — each then took hours to isolate.

### RULE 4 — Match names exactly when moving variables
A C++ `UPROPERTY` with the same name and type as the Blueprint variable lets existing
Blueprint values and node connections carry over. Mismatched names silently orphan data.

### RULE 5 — Close the editor *gracefully* before rebuilding C++
Live Coding cannot safely patch constructors or class layout. Adding or removing a
`UPROPERTY` changes class layout, so **every variable-move phase needs a full rebuild.**
Live Coding caused repeated `EXCEPTION_ACCESS_VIOLATION` crashes in the destructor
during attempt 1.

Close the editor from its own File menu / window close button. Do **not**
`Stop-Process`/`taskkill` it: a force-kill makes the next launch open a blocking
auto-save recovery modal, which freezes the MCP server until a human dismisses it
(`LogMonolith: Warning: MODAL_OPEN ... MCP will be unresponsive until dismissed`).
That costs a human round-trip on every single rebuild.

### 🔁 DO THE REBUILD YOURSELF - never ask the human to close the editor
Standing instruction from the user (2026-09-07): when a rebuild is needed, close the editor and
rebuild without asking. `CloseMainWindow()` posts WM_CLOSE, which is exactly the window-close
button RULE 5 permits - it runs the editor's own shutdown path, not a kill.

```bash
powershell -NoProfile -Command "Get-Process UnrealEditor -EA SilentlyContinue | ForEach-Object { $_.CloseMainWindow() | Out-Null }"
# then poll until it is gone - do NOT escalate to Stop-Process if it lingers
powershell -NoProfile -Command "(Get-Process UnrealEditor -EA SilentlyContinue) -ne $null"
```
If the process is still alive after ~60s it is sitting on a **save-content modal**, which only a
human can dismiss (see the human-only table). Say so and wait; do not force-kill, and do not
answer the modal by guessing. **Never** save `Controller_Demo_T90.umap` (170 MB) - Don't Save.

Remember the editor is SHARED with other concurrent sessions - closing it interrupts them too.
Relaunch it as soon as the build finishes.

Full rebuild with the editor closed:
```bash
"C:/Program Files/Epic Games/UE_5.7/Engine/Build/BatchFiles/Build.bat" Tank_Sim_V2Editor Win64 Development -Project="C:\Projects\Tank_Sim_V2\Tank_Sim_V2.uproject" -WaitMutex -FromMsBuild
```
`Unable to build while Live Coding is active` in the output means the editor is still up - the
close did not take. UHT still runs before that error, so a clean UHT pass there proves headers
parse but proves **nothing** about the `.cpp` files.

Relaunch afterwards:
```bash
"C:/Program Files/Epic Games/UE_5.7/Engine/Binaries/Win64/UnrealEditor.exe" "C:\Projects\Tank_Sim_V2\Tank_Sim_V2.uproject"
```
If Live Coding was used, delete stale patches before relaunching, or the editor may hang/crash:
```bash
rm -f Binaries/Win64/UnrealEditor-Tank_Sim_V2.patch_*
```

### RULE 6 — Never leave stray `.uasset` files in `Content/`
The editor scans and compiles everything under `Content/` at startup. A stray backup
Blueprint there gets loaded and compiled. Keep backups in
`CPP_Port_WIP_DO_NOT_USE_YET/`, never in `Content/`.

### RULE 7 — When the tooling cannot do it, HAND IT OFF. Do not experiment.
The MCP surface cannot do everything the editor UI can. When a step has no action for it,
**stop and ask the human** instead of trying near-miss actions to see what happens. A wrong
guess here does not just fail — it can corrupt a Blueprint in memory and cost a recovery cycle.

This rule exists because of a real incident: with no rename-parameter action available,
`set_function_params` was tried on a live function. Its description says "**Add** input/output
parameters" and it meant it literally — it appended a duplicate of every parameter and output.
Recovery took a package reload plus a human clicking through a modal. The human then did the
rename by hand in about a minute.

**Hand-off format — give all four, briefly:**
1. **Why** — what is blocked and what it unblocks.
2. **Where** — exact asset, graph, panel.
3. **What** — the precise change, with exact names/values.
4. **How we verify** — what will be checked afterwards to prove it worked.

**Before starting any step, ask: is there an action for this?** If not, it is a hand-off.
Check the namespace action list rather than assuming an action exists because it "should".

### RULE 8 — Prefer the SIMPLEST mechanism a designer can edit
Before writing placement, tuning or layout data as C++ properties, ask whether it could just be
a **thing in the Blueprint** — a component, a curve, a data asset. If a human will ever want to
adjust it, they should be able to adjust it by dragging or typing in the editor, not by editing a
header and waiting for a rebuild.

This is the same principle as RULE 1 and the core "C++ owns logic, Blueprint owns data" split,
applied to *new* code rather than ported code. It is easy to honour the rule while porting and
then quietly break it the moment you add something new.

**Worked example — VR crew seat placement.** The first version put three `FVector` offsets on
`ATSVRPawn` as `EditDefaultsOnly` properties, plus mesh socket names, plus fallback logic to pick
between them. Two mechanisms, numbers typed into a header, and the same seats for all six tanks.

The replacement is three **scene components** on the tank Blueprint named `DriverSeat`,
`GunnerSeat`, `CommanderSeat`. C++ only looks them up by name; where they sit is Blueprint data.
That is strictly better on every axis:
- a designer drags a gizmo and sees exactly where the player's head will be
- each per-tank Blueprint overrides its own seats — which matters, the six hulls differ
- **it subsumes sockets**: parent the seat component to a mesh socket in the Components panel and
  it rides that socket, with no code change
- one mechanism instead of a socket path plus an offset fallback path

Signs you are on the wrong side of this rule: a `FVector`/`FRotator`/`FTransform` UPROPERTY that
describes *where something goes*; two code paths that exist only to choose between two ways of
authoring the same value; a "fallback default" for data that a designer was always going to set.

Keep the C++ side to a **name lookup plus a loud warning** when the Blueprint has not provided the
thing. Silence here is the RULE 1 failure mode all over again — the crew member ends up standing
at the tank's origin and it reads as "seating is broken" rather than "nobody placed the seat".

### ⚠ A parameter or local named `Role` will not compile
`AActor` declares a deprecated member `Role` (legacy `ENetRole`), and UHT builds with
`-WarningsAsErrors`, so C4458 shadowing is a hard error:
```
error C4458: declaration of 'Role' hides class member
```
This has now bitten three times — `ATSGameMode::TryAssignRole` (named `RequestedRole`),
`ATSTankControllerBase::Tick` (named `InDeltaSeconds`, because Phase 7 moved a Blueprint variable
called `DeltaSeconds` onto this very class — so even an engine override's standard parameter name
is not safe here) and
`ATSVRPawn::GetSeatComponentNameForRole` (named `InRole`). Use `InRole`, `CrewRole` or
`RequestedRole`, never bare `Role`, for parameters AND locals on any `AActor` subclass.

**`Mesh` is the same trap.** `AWheeledVehiclePawn` declares a member `Mesh`, so a loop variable
`for (USkeletalMeshComponent* Mesh : Meshes)` inside `ATSTankControllerBase` is also a hard error.
Name it `MeshComp`. Assume any short, obvious name (`Mesh`, `Role`, `Owner`, `Controller`) is
already taken somewhere in the `AActor` chain.

### Spawned sessions and git worktrees — Unreal is NOT reachable from a worktree
`.mcp.json` starts the Monolith proxy from `Plugins/Monolith/Binaries/monolith_proxy.exe`.
`Plugins/` is **not tracked in git**, so a worktree never contains it and the proxy reports
`CONNECTION_CLOSED` every time. A subagent spawned into a worktree therefore cannot touch the
editor at all, and will end up working in the main checkout instead — which looks like an empty
worktree and an untouched branch even when the work was done. Do not read an empty worktree as
"nothing happened"; check the main checkout too.

Fixed 2026-09-04 by making that path absolute in `.mcp.json` (the file is untracked, so this is
local-only and does not affect other clones). Also note: only ONE editor and ONE main checkout
serve all concurrent sessions, so log lines and file writes may come from another agent — always
stage commits with an explicit pathspec, never `git add -A`.

### Things ONLY the human can do (known list — extend as found)
| Task | Why the tooling cannot |
|---|---|
| Rename a Blueprint **function parameter** | No rename-parameter action; `set_function_params` is additive. Done in the function's Details panel; the editor fixes up call sites and keeps connections (verified Phase 15). |
| Dismiss editor modal dialogs | A modal blocks the game thread, so MCP is unresponsive until a human clicks. Seen with "Save Content", the reload-assets confirm, and the auto-save recovery prompt after a force-kill. |
| ~~Run PIE as Listen Server with 2 players~~ **NO LONGER HUMAN-ONLY** | `run_pie_smoke` still reaches one PIE world, but two `-game` processes give a real listen server + client that a script can drive end to end. See *Automated listen-server testing* below. A human is still needed to JUDGE SMOOTHNESS - logs cannot see jitter. |
| Drive real gameplay events | e.g. `DamageCausedUI` is only written by a macro reached through an actual damage-caused event; macros are inlined and cannot be invoked directly. |
| Anything that is a Blueprint **editor-UI** operation with no MCP action | Reordering pins, graph-level refactors. NOTE: editing a macro's internals was previously listed here and is WRONG - `add_node`/`connect_pins` work on a macro graph (proven on `UpdateDamageCausedUI`). Test before declaring something human-only. |
| Override an **inherited** component's property on a CHILD Blueprint | `set_component_property` only sees a Blueprint's own SCS ("Component not found: DriverSeat" on the child). The override lives in the Inheritable Component Handler, which neither the MCP surface nor Python can create. `SubobjectDataSubsystem` can *read* it (`k2_gather_subobject_data_for_blueprint`). Select the component in the child's Components panel and type the value; verify with `get_inherited_component_override`. |

### Open hand-offs (keep current)
- ~~Replication test~~ **DONE 2026-09-04.** A/B listen-server test showed identical behaviour  before and after the port. Phase 9 verified; the remaining turret faults are pre-existing  feature gaps, documented separately.
- **Parameter renames** are only needed if a port hits shadowing. `WheelRotationDefinition`
  turned out NOT to need one (Phase 17) - its tuning arrives as parameters. Ask only when a
  concrete port is actually blocked.
- **Space-in-name variables** (`Player Controller`, `Is Vehicle taken?`, `Debug Camera`) need a
  Blueprint rename before they could ever be ported. The list used to be longer; the legacy
  turret ones were deleted outright instead — see *DEAD CODE REMOVED*.

---

## 3. Project Facts

### Class structure (original, working)
```
AWheeledVehiclePawn (engine)
└── BP_TankController_Chaos          <- master BP: ALL shared logic + components
    ├── BP_T90_Controller_Chaos       <- per-tank: overrides data only (mesh, camo, wheels)
    ├── BP_Leopard2A7_Controller_Chaos
    ├── BP_M1A2_Controller_Chaos
    ├── BP_Merkava_Controller_Chaos
    ├── BP_Proxy_Controller_Chaos
    └── BP_VK1602Leopard_Controller_Chaos
```
Per-tank BPs are **data only**. The master BP holds the logic. This is already a correct
separation — the port should preserve it, with C++ sliding in under the master BP.

### Components (~23, all defined in the master BP)
`VehicleMesh` (root, prop name is `Mesh`), `VehicleMovementComp`, `Light_R`, `Light_L`,
`P_Exhaust`/`1`/`2`, `SlideBackRight`, `SlideBackLeft`, `SpringArmArcade`, `SpringArmSniper`,
`Camera`, `Brake_L`, `Brake_R`, `TurretMotor`, `TankEngine`, `Fire`, `Tank_Destroyed`,
`Decal`, `DestroyedFlames`, `TrackPath_R`, `Debug Camera` (note the space), `BP_TankWeapon`,
`MainGunSpringTimeline`, `AimTimeline`.

**These all stay in the Blueprint.** Do not recreate them in C++.

### Master BP `Event Tick` order (verified from the graph)
```
Branch → Set DeltaSeconds → Set ForwardSpeedMPH → Sequence:
  then_0: ChassisDistanceDefinition → Set SaggingDegreeR/L
  then_1: (if !UseGeometricTracks) UpdateTracksMID ×2 → TrackPathAnimations ×2
  then_2: (if UseGeometricTracks) TrackPathShift ×2 → TrackPathAnimations ×2 → SetTracksTransform ×2
  then_3: UpdateHUD → UpdateSound → UpdateCrosshairPositionAndSize → TracksDecal → HullAccelerationDefinition →
          AntennaCalculation
  then_4: TurretsAndGunsRotCalculation → Sequence(WheelRotationDefinition ×8, ForEach → Scattering)
```
**`ThrottleControl` and `TurningControl` are NOT in Tick.** They are called only from input
bindings. Attempt 1 wrongly added `TurningControl()` to `Tick()`.

### Input architecture
Enhanced Input. `IMC_Default` + ~25 `IA_*` actions in `/Game/YI_TankCollection/Inputs/`.
Input callbacks set state (e.g. `MoveRightAxis`) and call the control function directly.
An untouched axis fires **no** event — so nothing overwrites state while driving straight.

### Known-good baseline (proven)
The original Blueprint tank **drives correctly**. Verified by spawning
`BP_T90_Controller_Chaos` (pre-reparent) and calling `ThrottleControl(1.0)` repeatedly:
it moved **3372 units in ~3 seconds**. The identical test on the attempt-1 C++ tank produced
**zero net movement**. Use this as the regression test.

### Startup map is heavy
`Content/YI_TankCollection/Maps/Tank_T90/Controller_Demo_T90.umap` is **170 MB**.
Editor cold start is legitimately slow (several minutes). Distinguish *slow* from *hung*:
```bash
tasklist //FI "IMAGENAME eq UnrealEditor.exe" //V     # CPU Time rising = working, flat = hung
```

---

## 4. Attempt 1 — Regressions Found (reference list)

All were silent. All came from recreating components/values in C++ instead of leaving them
in the Blueprint. If the new port is done correctly, **none of these can happen again.**

| Component | Property | Original | Attempt 1 | Effect |
|---|---|---|---|---|
| `DestroyedFlames` | `bAutoActivate` | False | True | Tank on fire from spawn |
| `VehicleMovementComp` | `Mass` | 30000 | 1500 | 20× too light |
| `VehicleMovementComp` | `DifferentialType` | AllWheelDrive | RearWheelDrive | Drivetrain wrong |
| `VehicleMovementComp` | `IdleBrakeInput` | 1.0 | 0.0 | Rolls on slopes |
| `VehicleMovementComp` | `bLegacyWheelFrictionPosition` | True | False | Friction solve differs |
| `VehicleMovementComp` | `SleepThreshold` | 1.0 | 10.0 | — |
| `VehicleMovementComp` | `HandbrakeInputRate` | 3/3 | 12/12 | — |
| `VehicleMovementComp` | `YawInputRate` | 1.5/3 | 6/10 | Turn response |
| `VehicleMovementComp` | `TorqueControl.Enabled` | True | False | Arcade assist off |
| `VehicleMesh` | `bReplicates` | True | False | — |
| `VehicleMesh` | `PhysMaterialOverride` | PM_Metal | None | Surface behavior |
| `Tank_Destroyed` | collision profile | NoCollision | BlockAllDynamic | Wreck blocks world |
| `Light_R/L`, `Brake_L/R` | `IntensityUnits` | Lumens | Unitless | Wrong brightness |
| `Light_R/L` | `ShadowBias` | 0.008 (0.04 Proxy) | 0.5 | Shadow artifacts |
| `Debug Camera` | `RelativeLocation` | (-230,0,30) | (0,0,0) | Camera at origin |

**Logic/structure bugs (separate class of error):**
- `TurningControl()` added to `Tick()` — not in the original graph.
- Input mapping context added only in `BeginPlay`, gated on `GetController()`. For this pawn
  `PossessedBy` fires **before** `BeginPlay`, so the controller was null and input never bound.
- `SetBrakeInput(Throttle * -1)` applied full brake when reversing.
- `TankWeaponComponentClass` left unset → weapon system absent.
- Vehicle stuck in gear 0 (Neutral) — never auto-shifted; root cause never confirmed.

**Unresolved:** even after fixing all of the above, the attempt-1 tank still would not move.
Root cause never found. This is why we restart rather than keep patching.

---

## 5. The Phase Plan

Each phase is small, independently testable, and reversible. **Do not start a phase until
the previous one passes its test.** Commit after each green phase.

### Phase 0 — Baseline
Confirm the original Blueprints work before changing anything.
- All `Content/` Blueprints at original state, no C++ tank class in `Source/`.
- **Test:** editor opens; PIE runs; T90 drives (throttle → real displacement).
- Commit as the known-good baseline.

### Phase 1 — Empty C++ base class
Create `ATSTankControllerBase : AWheeledVehiclePawn`. `Blueprintable`.
**No components. No asset loads. No logic.** Constructor body effectively empty.
- **Test:** compiles; editor opens; nothing else changed.

### Phase 2 — Reparent the master BP
Reparent `BP_TankController_Chaos` to `ATSTankControllerBase`.
Components and all data stay in the Blueprint.
- **Test:** editor opens; **T90 still drives**; no visual/behaviour change at all.
- This is the critical gate. If driving breaks here, stop — nothing has been ported yet,
  so the fault is in the reparent itself.

### Phase 3 — Verify all six tanks
- **Test:** each of the six tanks opens, compiles clean, and drives.

### Phase 4+ — Move variables, one small group per phase
Order: simple scalars → structs → arrays. Match names and types exactly.
- **Test after each group:** values still show correct in the Blueprint defaults; tank drives.

**The move is simpler than expected — you do NOT hand-delete the Blueprint variable.**
Declare the `UPROPERTY` in C++ with the *exact* same name and type, rebuild, and reopen.
UE's Blueprint compiler sees the parent now provides that property, drops the duplicate
Blueprint variable by itself, and rebinds every existing Get/Set node to the native
property. Verified on the Phase 4 group: all 16 nodes kept their original node IDs, the
Blueprint compiled `UpToDate` with 0 errors / 0 warnings, and `remove_variable` then
reports "Variable not found" because it is already gone.

Mapping rules learned:
- BP `double` → C++ `double`; BP `float` → C++ `float`. Do not collapse them.
  (`ForwardSpeedMPH` is the one float in the scratch set; everything else is double.)
- BP `int` → `int32`; BP `struct:Vector` → `FVector` (`FVector::ZeroVector`);
  `struct:Rotator` → `FRotator` (`FRotator::ZeroRotator`).
- **Carry non-zero defaults across.** Most scratch defaults to 0, but not all —
  `TrackSpeedModifier` defaults to `1.0`. Initialising it to 0 would silently scale
  track animation to nothing. Read the default from the BP; never assume zero.
- **Copy misspellings verbatim.** `CurentRPMRatio` is missing an 'r' in the Blueprint.
  "Fixing" the spelling in C++ breaks the name match and orphans the data (RULE 4).
- Carry the BP category string across verbatim, including `|` subcategories
  (e.g. `Category = "Hidden (Used for logic)|Chassis"`), or the details panel regroups.
- `instance_editable: false` → `BlueprintReadWrite` only. Adding `EditAnywhere` would
  expose a variable the Blueprint deliberately hid.

**Pick each group by blast radius, not by convenience.** Before moving anything, run
`find_variable_references` and check whether any per-tank child Blueprint overrides the
default. Variables that are pure runtime scratch (default 0, written every tick, read
only inside the master BP) carry no per-tank data and therefore cannot reproduce the
attempt-1 failure mode. Move those first. Save variables that hold real tuning values
(`MaxSpeedKMH`, `WheelRadius*`, `TracksAmount`, ...) for later phases, and verify the
child override survives the move.

**A variable may be referenced only from code the drive test never runs.** Before moving one,
check *which graph* its references live in — an `Old` suffix or category, or a function absent
from Tick, means the normal drive test will never touch it and the value stays 0 all session.
**Do not read that as a failed rebind, and do not accept it as a pass either.** Prove it by
invoking the owning function directly and diffing the values across the call:
```
t.call_method('<TheFunction>')
```
This is how Phase 6's `TurretRotation` / `MGRotation` / `TurretYaw` / `TurretPitch` were proven,
via the then-existing `UpdateTurretRotation_Old` and `UpdateMachineGunRotation_Old`. Those
functions and those four properties have since been **deleted** as dead code — see
*DEAD CODE REMOVED* below — so the technique outlives its first example.

**Check the AnimBPs before moving anything chassis-related.** `ABP_Chaos_<Tank>` declares
its *own* variables with the same names as several pawn variables — it Sets them in its
EventGraph (copying from the pawn) and Gets them in the AnimGraph. Confirmed on
`ABP_Chaos_T90`:
- Externally consumed → **higher risk class, own phase, own test:** `SaggingDegreeR/L`,
  `WheelRotFrontL/R`, `WheelRotMiddleL/R`, `WheelRotRearL/R`, `WheelRotAccessoryL/R`.
- Only its own bools, no pawn coupling → safe: `ChassisLockedL/R`.
- Not referenced at all: `HullZRot`, `ChassisAcceleration*`, `ChassisDistance*Component*`.

Because names are preserved exactly, an external consumer should keep resolving — but it
widens the blast radius, so these get their own phase and a test that checks the *animation*
(wheels turning, track sag), not just that the value is non-zero on the pawn.

Watch for a naming trap here: some `ABP_Chaos_T90` nodes read `WheelRot AccessoryR`
**with a space**, while the pawn's variable is `WheelRotAccessoryR` without one. They are
two different variables that look identical at a glance.

**Variables with spaces in the name cannot be ported directly** — `Player Controller`,
`Is Vehicle taken?`, `Debug Camera`. (Five more once belonged here — `Turret Rotation Speed`,
`MG Yaw`, `Clipping Range Min/Max`, `Turret Height Range Clip`, `MGRotation Speed` — all dead
legacy turret variables, since deleted rather than renamed. Deleting beats renaming when the
value has no readers.) A C++ identifier cannot
contain a space, so an exact name match is impossible and RULE 4 cannot be satisfied.
These need a deliberate rename phase of their own (rename in the BP first, let the
editor fix up every node, verify, commit — *then* port). Do not sneak a rename into an
unrelated phase.

### Phase N — Move functions, one function per phase
Order: **leaf functions first** (no callers inside the graph), working upward.
For each: implement in C++ as `BlueprintCallable`, delete the Blueprint version, recompile.
- **Test after each:** the specific behaviour that function drives still works, and the tank
  still drives.

**Never move `Tick`, input bindings, or `ThrottleControl`/`TurningControl` until every
function they call has already been moved and individually verified.**

---

## 5b. Progress Log

| Phase | Status | Result |
|---|---|---|
| 0 — Baseline | ✅ PASS | T90 drove **7921 units / 3s**. Editor clean. |
| 1 — Empty C++ base | ✅ PASS | `ATSTankControllerBase : AWheeledVehiclePawn` created, empty ctor. Builds; editor opens; class registers. |
| 2 — Reparent master BP | ✅ PASS | `BP_TankController_Chaos` reparented. All **21 BP components intact** + 2 native. `Mass=30000`, `AllWheelDrive`, `IdleBrakeInput=1.0` all correct **with zero hand-copying**. T90 drove **6310 units / 3s**. Log clean — zero errors, and no `CreateWidget null class`. |
| 3 — All six tanks | ✅ PASS | All 6 load, correct values, chain = `ATSTankControllerBase → BP_TankController_Chaos → BP_<Tank>_Controller_Chaos`. |
| 4 — Vars: chassis distance accumulators | ✅ PASS | `ChassisDistanceR/L`, `ChassisDeltaDistanceR/L` moved to C++. CDO now reports `owner_class: TSTankControllerBase` for exactly those 4; all other ~150 still `BP_TankController_Chaos_C`. All 16 Get/Set nodes rebound (same node IDs). BP compiles `UpToDate`, 0 errors/warnings. PIE: values accumulate correctly (see below), 0 `Accessed None`, 0 BP runtime errors. |
| 5 — Vars: chassis accel / rot / move scratch | ✅ PASS | `ChassisAccelerationR/L`, `HullZRot`, `ChassisDistanceZRotComponentR/L`, `ChassisDistanceXMoveComponentR/L` moved. All 11 native props present on the CDO; `remove_variable` reports "not found" for the moved names. BP `UpToDate`, 0 errors/warnings, 0 errored BPs. PIE clean. Graceful editor close worked — no recovery modal. |
| 6 — Vars: turret / MG scratch (**first structs**) | ✅ PASS, partly **since deleted** | `MainTurretAndGunRotation`, `TurretRotation`, `MGRotation` (FRotator), `TurretYaw`, `TurretPitch` (double), `TurretBlocking`, `IsTurretRotating` (bool). All 18 native props present; moved names gone from the BP. `TurretRotation` still 10 refs / same node IDs. BP `UpToDate`, 0 errors/warnings, 0 errored BPs. PIE clean. **`TurretRotation`, `MGRotation`, `TurretYaw`, `TurretPitch` were later deleted as dead code** — see *DEAD CODE REMOVED*. |
| 7 — Vars: antenna / UI / misc (**FVector, float, int32**) | ✅ PASS | 14 moved: `HullSpeedWorld`, `HullAccelerationWorldInverted`, `TurretSpeedLocalInverted` (FVector), `CrosshairTraceClamp`, `AimPointCorrectionUI`, `CurrentAmplitudeMultiplierR/L`, `FilletsCompensation`, `HullDeltaXLocation`, `DeltaSeconds`, `CurentRPMRatio`, `TrackSpeedModifier` (double), `ForwardSpeedMPH` (float), `DamageCausedUI` (int32). 32 native props total. All 6 tanks match master on every default. BP `UpToDate`, 0 errors/warnings, 0 errored BPs. PIE clean. **13/14 proven at runtime; `DamageCausedUI` structural only** (see below). |
| 8 — Vars: scratch **ARRAYS** | ✅ PASS | 11 moved: `VibrationOffset_R/L`, `FinalScattering` (TArray&lt;double&gt;), `SplinePointLocation`, `SplinePointPerpendicularVectors`, `AntennaCurrentSpeed` (TArray&lt;FVector&gt;), `CopyPointIndices` (TArray&lt;int32&gt;), `TurretsRotUnstabilized`, `TurretsRotPrevFrame`, `GunsRotUnstabilized`, `GunsRotPrevFrame` (TArray&lt;FRotator&gt;). 43 native props. All lengths match across all 6 tanks. BP `UpToDate`, 0 errors/warnings, 0 errored BPs. |
| 9 — Vars: **REPLICATED** | ✅ PASS — **verified not a regression** | Properties moved correctly: 46 native props, `UPROPERTY(Replicated)` + `DOREPLIFETIME`, lengths correct on all 6 tanks, 0 LogNet warnings. A/B listen-server test (2026-09-04) at `c783cbf` vs current gives **identical** behaviour in both directions, so the port neither broke nor fixed replication. The multiplayer turret faults are PRE-EXISTING — see below. |
| 10 — Vars: object / component **references** | ✅ PASS | 7 moved: `BaseTrackMaterial`, `RightTrackMID`, `LeftTrackMID`, `TracksInstances_R/L`, `TrackPath_L`, `VehicleMovement`. 53 native props. **All 21 SCS components still intact.** BP `UpToDate`, 0 errors/warnings, 0 errored BPs. PIE clean. 6/7 runtime-proven. |
| 11 — Vars: first real tuning values | ❌ **FAILED, REVERTED** | Moving the four `WheelRadius*` lost **19 of 24 per-tank overrides** — every tank fell back to the master default. Reverted; all overrides restored, nothing lost. See below. |
| 11 (retry) — vibration/sagging tuning, **middle path** | ✅ PASS | 9 moved: `SpeedInfluence`, `MaxSpeedInfluence`, `AccelerationInfluence`, `MaxAccelerationInfluence`, `TrackFrequency`, `DecayRate`, `InteractionAmplitudeMultiplier`, `SaggingMaxDistance`, `ProportionalCoefficient`. 62 native props. All 9 verified correct on master **and all 6 tanks** (`problems=0`). BP `UpToDate`, 0 errors/warnings, 0 errored BPs. PIE clean. |
| 12 — **First function move**: `VibrationCalculation` | ✅ PASS | Ported 1:1 to C++. Call site in `PointLocationCalculation` rebound with **every pin intact, 0 orphaned**, node retargeted to `TSTankControllerBase`. Math verified **bit-exact** (delta 0.000e+00) on 3 input pairs. BP `UpToDate`, 0 errors/warnings, PIE clean. |
| 13 — `HullAccelerationDefinition` | ✅ PASS | Ported 1:1. Call site retargeted to `TSTankControllerBase`, all pins intact, 0 orphaned. `HullSpeedWorld` matches the mesh's physics velocity **exactly** (delta 0.0000) at two sample points; inverted acceleration non-zero. BP `UpToDate`, PIE clean. |
| 13a — `SaggingCalculation` | ⛔ BLOCKED, later UNBLOCKED | Parameter shadowed a moved member. Resolved in Phase 15/16. |
| 14 — Tuning w/ **override re-application** + `UpdateTracksMID` | ✅ PASS | Moved `TilingSegmentLength`, `InvertTrackDirection` (both differ per tank), re-applied all overrides, then ported `UpdateTracksMID`. Overrides **survived an editor restart** (`problems=0`). Function math matches to float precision. |
| 15 — **Rename** `SaggingCalculation` param (manual) | ✅ PASS | `HullDeltaXLocation` -> `InHullDeltaXLocation`, done by hand in the editor. Both call sites kept their wiring; signature clean; 0 errored BPs. |
| 16 — `SaggingCalculation` | ✅ PASS | Ported 1:1 as **BlueprintPure**. Call site retargeted, no exec pins added, 0 orphaned. Math **bit-exact** (delta 0.000e+00) across both branches and both clamp boundaries. |
| 17 — `UseGeometricTracks` + `WheelRotationDefinition` | ✅ PASS | Only member the function reads is `UseGeometricTracks` (True on all 6, zero override risk). **All 8 call sites** retargeted, 0 orphaned. Math **bit-exact** across both track modes and both wheel sides. |
| 18 — `Stabilization` + `RecalculateGunAndTurretRotation` | ✅ PASS | Verified live (1 EventGraph call site) before porting. `Stabilization` false on master + all 6 tanks, no override to lose. `RotCorrector` is a BP function-LOCAL, stays a C++ local. All 8 comparisons **bit-exact** across BOTH `Stabilization` branches; turret yaw lands 18.237/21.763 mirrored around the seed of 20.0, proving the sign select. `G[0]` proves ComposeRotators is quaternion composition, not addition (`A+B` would give `(5.0,-3.339,-4.0)`). Call site retargeted, 0 orphaned pins. BP `UpToDate`, PIE `ok:true`. |
| 19 — `SelfCollisionCheck` (needs GOLDEN-VALUE method) | ⬜ next | Last portable function. See the CORRECTION section. |
| — SCS component access pattern | ⬜ blocked | Unlocks 11 more functions. A decision, not a port. |

**Phase 14 — the override re-application procedure, proven end to end.**
The loss happened exactly as predicted, then was recovered:
```
P14PRE     TilingSegmentLength : all six = 70.0   (lost 6)
P14PRE     InvertTrackDirection: five = False     (lost 5)   SUMMARY lost=11
P14APPLY   set per child + save
P14RESTART TilingSegmentLength master=70.0 : T90=69.58 Leo=66.424 M1A2=78.66 Merk=42.56 Proxy=36.7 VK=29.15
P14RESTART InvertTrackDirection master=False: T90..Proxy=True VK=False    problems=0
```
**Verify after an editor RESTART, not just in-session.** In-memory CDO values look correct
immediately after `set_editor_property` whether or not they serialised. Only a restart proves
the override actually reached the `.uasset`.

`UpdateTracksMID` numeric proof — and note it read T90's *overrides* (69.58 / True), not the
master defaults, which is what proves the re-application works functionally:
```
dist=100.0 got=-0.437194586 expected=-0.437194596 delta=1.035e-08 MATCH
dist=250.0 got=-0.592986465 expected=-0.592986490 delta=2.587e-08 MATCH
dist=33.3  got=-0.478585809 expected=-0.478585801 delta=8.952e-09 MATCH
```
Deltas ~1e-8 are float32 rounding in `SetScalarParameterValue`, not a logic difference. Expect
that whenever a value round-trips through a float material parameter; demand 0.000e+00 only
where the whole path is double.

This function only runs when `UseGeometricTracks` is FALSE, and every tank ships True, so it
never executes in a normal PIE session — it was verified by direct invocation.

### Function port blockers — survey before picking the next one
Every remaining small leaf function is blocked on something. Check these before starting:

| Function | Blocker |
|---|---|
| `SaggingCalculation` | param `HullDeltaXLocation` shadows the moved member — needs a BP param rename first |
| `SplineFilletsCompensation` | reads `TrackThickness` (per-tank); moving it would then shadow `WheelRotationDefinition`'s param |
| `FindSplineXClosestPoint` | reads `TrackPath_R`, a Blueprint **SCS component** — C++ cannot name it without a runtime lookup shim |
| `WheelRotationDefinition` | ~~blocked~~ PORTED in Phase 17 - its tuning arrives as parameters, so nothing needed moving |

**Functions that touch SCS components need a decision, not a port.** Components stay in the
Blueprint under RULE 1, so C++ reaching one means either a name/class lookup at runtime or a
`TObjectPtr` cached at BeginPlay. Both are new code, not a 1:1 move — decide the pattern
deliberately before porting any such function.

**Phase 13 runtime proof:**
```
A  hull=(158.612,-7.397,-86.710)  meshV=(158.612,-7.397,-86.710)  accel=(-40.514,19.023,52.201)
B  hull=(461.341,-0.958,11.194)   meshV=(461.341,-0.958,11.194)   |hull-meshV|=0.0000
```
Ordering matters in this one: the subtraction reads the PREVIOUS frame's `HullSpeedWorld`
before it is reassigned. Swapping those two lines would make the result permanently zero and
still compile, still drive, still look fine.

## ⛔ BLOCKER — a function parameter cannot shadow a moved member

UHT rejects this outright:
```
Error: Function parameter: 'HullDeltaXLocation' cannot be defined in 'SaggingCalculation'
as it is already defined in scope 'ATSTankControllerBase' (shadowing is not allowed)
```
Blueprint happily allows a function parameter with the same name as a member variable. **C++
does not.** `SaggingCalculation` takes a parameter `HullDeltaXLocation`, and the member of that
name moved to C++ in Phase 7, so the function can no longer be ported as-is.

There is no clean escape: the parameter name cannot change (call-site pins rebind by name) and
the member name cannot change (RULE 4). `UPARAM(DisplayName=...)` only alters the label, not the
internal pin name used for reconnection, so it would orphan the link.

**Moving a variable can retroactively block a function port.** Before moving any variable,
check whether a Blueprint function takes a parameter of the same name. Known collisions:

| Function | Parameter | Collides with | Status |
|---|---|---|---|
| `SaggingCalculation` | `HullDeltaXLocation` | member moved in Phase 7 | already blocked |
| `WheelRotationDefinition` | `TrackThickness`, `WheelSpeedCorrectionUV` | still BP variables | ported anyway (Phase 17) - but NEVER move these two, it would break it |

To unblock one, rename the parameter in the Blueprint first, let the editor fix up the call
sites, verify, commit — then port. Treat that as its own phase; do not fold a rename into a function move.

### ⚠ `set_function_params` CANNOT rename — it is purely ADDITIVE
Do not reach for it to rename a parameter. Passing the full intended signature does not
replace the old one; it **appends a second copy of every parameter**, suffixing name clashes:
```
inputs: SaggingDegree, HullDeltaXLocation, ChassisDeltaDistance, ChassisLocked,
        SaggingDegree1, InHullDeltaXLocation, ChassisDeltaDistance1, ChassisLocked1
outputs: SaggingDegreeNew, SaggingDegreeNew1
```
There is no rename-parameter action in the MCP surface (`rename_variable` and `rename_function`
exist; a parameter equivalent does not). **Renaming a function parameter is a manual edit in
the Blueprint editor's function Details panel**, where UE renames the pins and fixes up every
call site itself.

**Recovery, if it happens anyway:** the damage is in memory only until something saves. Check
`git status` first — if the `.uasset` is unmodified, nothing has been lost. Then either close
the editor and answer *Don't Save*, or revert in place with:
```python
pkg = unreal.load_package('/Game/.../BP_TankController_Chaos')
unreal.EditorLoadingAndSavingUtils.reload_packages([pkg])
```
That raises a modal ("Would you like to reload these assets? This will revert any changes") —
answer **Yes**, which blocks MCP until a human clicks it. Verified full recovery afterwards:
signature back to 4 inputs / 1 output, both call sites pin-for-pin identical to the captured
baseline, BP `UpToDate`, 0 errored BPs, and PIE healthy with the Phase 14 overrides intact
(`sagR=1.0000 tile=69.58 invert=True`).

**Capture the baseline before touching a signature.** `get_node_details` on every call site,
recording each pin and the variable feeding it, is what made it possible to prove the recovery
was exact rather than merely plausible.

### Renaming a Blueprint function parameter — it works, and it is safe
Done manually in the function's Details panel (there is no MCP action for it). The editor
renames the pin on every call site and keeps the connection. Verified on
`SaggingCalculation`: both EventGraph call sites showed the pin as `InHullDeltaXLocation`
still wired to the same `HullDeltaXLocation` variable, every other pin unchanged, nothing
orphaned, 0 errored Blueprints. Capture each call site's pins first so the check is a
comparison, not a guess.

**Phase 16 numeric proof** — chosen to hit BOTH branches and BOTH clamp limits, not just a
happy path:
```
sd=0.5 hx=2.0  cd=0.0  lock=True   got=0.400000000 expected=0.400000000 delta=0.000e+00
sd=0.2 hx=0.0  cd=3.0  lock=False  got=0.350000000 expected=0.350000000 delta=0.000e+00
sd=0.9 hx=-4.0 cd=0.0  lock=True   got=1.000000000 expected=1.000000000 delta=0.000e+00  (upper clamp)
sd=0.1 hx=0.0  cd=-5.0 lock=False  got=0.000000000 expected=0.000000000 delta=0.000e+00  (lower clamp)
```
A single mid-range input would have passed even if the clamp or the branch select were wrong.
Pick inputs that exercise every path through the function.

### A function taking its tuning as PARAMETERS needs none of it moved
`WheelRotationDefinition` looked like the worst case — it uses `WheelRadius`,
`TrackThickness`, `WheelSpeedCorrectionUV` and four start angles, all per-tank values. It was
not. Every one of those arrives as a **parameter**, passed in by the Blueprint callers. The
only member it reads is `UseGeometricTracks`, which is True on all six tanks.

So it ported with **zero** tuning values moved and **zero** override risk. Read the graph
before assuming a function needs its tuning migrated — check whether the values come from
`FunctionEntry` pins or from `VariableGet` nodes.

### ⛔ PERMANENT — never move `TrackThickness` or `WheelSpeedCorrectionUV`
They are parameter names of `WheelRotationDefinition`. Moving either to C++ would make the
parameter shadow a `UPROPERTY`, which UHT rejects, retroactively breaking this port (the
Phase 13 failure mode). C++ never needs them — they arrive as parameters. Same reasoning
applies to any per-tank value that is only ever passed in.

**Phase 17 numeric proof** — four combinations, cross-checking each other:
```
geo=True  left=True   got=-660.919818774 expected=-660.919818774 delta=0.000e+00
geo=True  left=False  got=-659.919818774 expected=-659.919818774 delta=0.000e+00
geo=False left=True   got=-665.094443949 expected=-665.094443949 delta=0.000e+00
geo=False left=False  got=-664.094443949 expected=-664.094443949 delta=0.000e+00
live wheels FR=-501.520 MR=-344.406 RR=-445.058
```
Left/right differ by exactly 1.0, matching the `lg=1, rg=2` inputs, so the side select is
right. Geo/UV differ by the speed correction's effect on circumference, so that branch is
right too. Distinct live wheel values show the 8 call sites feeding different per-tank radii
through the C++ function. Test `UseGeometricTracks` both ways by setting it on the live PIE
actor and restoring it afterwards — the UV path is otherwise never exercised.

**Phase 12 numeric proof** — computed independently in Python and compared:
```
amp=2.0 phase=30.0   got=0.412081776  expected=0.412081776  delta=0.000e+00 MATCH
amp=0.5 phase=123.4  got=-0.494520258 expected=-0.494520258 delta=0.000e+00 MATCH
amp=3.0 phase=0.0    got=2.003125004  expected=2.003125004  delta=0.000e+00 MATCH
```

## Moving a FUNCTION — the procedure

Functions behave differently from variables in one important way: **a name clash is a hard
compile error, not an auto-resolve.** With the C++ function added and the Blueprint one still
present you get:
```
The function name in node VibrationCalculation is already used
Overriden function is not compatible with the parent function. Check flags: Exec, Final, Static.
```
That is the expected intermediate state. Add C++ first, then `remove_function` on the
Blueprint, then recompile — the call sites rebind by name. Doing it in this order keeps the
call site resolving to *something* the whole time.

### Signature must match exactly — pins rebind by NAME
Read the Blueprint signature with `get_function_signature` before writing any C++.
- **`is_pure: false` → `BlueprintCallable`, never `BlueprintPure`.** An impure Blueprint
  function's call site wires exec pins; a pure C++ function has none, orphaning them.
- **A NAMED output must become an out-parameter with that exact name.** `VibrationCalculation`
  outputs `VibrationOffset`; returning a `double` from C++ produces a pin called `ReturnValue`
  and silently orphans the link. `void F(..., double& VibrationOffset)` preserves it.
- **Parameter names must match** — pins are matched by name, not position.
- Carry `Category` and the description across (`meta=(ToolTip=...)`) so the node reads the same.

### Verify a moved function numerically, not just "it ran"
Call the C++ function directly in PIE with several input pairs and compare against the formula
computed independently. `delta=0.000e+00` proves a 1:1 port; "the tank still drives" does not.
Then confirm the downstream consumers still populate.

Confirming the rebind: `get_node_details` on the call site should show the title retargeted
(`Target is TSTank Controller Base`) and every pin with `is_orphaned: false`.

Kismet equivalents: `DegSin(A)` is `FMath::Sin(FMath::DegreesToRadians(A))` — same operation,
not a re-derivation. Check the Kismet source before substituting any math node.

**Phase 11 retry runtime proof** — consumers show the values are actually read:
```
START  trackFreq=1500.0 sagMax=20.0 propCoef=5.0 decay=0.30 maxSpdInf=0.60
END    consumers: sagR=1.0000 sagL=1.0000 ampR=0.6000 vibR0=-0.9278 vibLen=19
```
`ampR` = exactly 0.6000, the `MaxSpeedInfluence` cap. `sagR`/`sagL` = 1.0000 is
`SaggingCalculation`'s `Clamp(0,1)` result from dividing by `SaggingMaxDistance`.

### THE MIDDLE PATH — the rule for tuning values from here on
Move a tuning value **only** when a C++ function will actually read it, and prefer values with
no override risk.

- **Safe to move:** the 26 values identical across all six tanks. No override exists to lose.
- **Move only when a function port needs it:** the 18 values that genuinely differ. Each one
  requires the full re-application procedure above — record, move with an `Edit` specifier,
  re-apply all six overrides, re-verify. Do not batch these for convenience.
- **Never move "for completeness."** A tuning value sitting in the Blueprint costs nothing.
  Moving one buys nothing unless C++ reads it, and it carries permanent regression risk.

Run the six-tank comparison on **every** tuning-value phase, even when the values are known to
be identical. It is cheap, and it is the only thing that catches the failure mode.

## ⚠ THE BIG ONE — child Blueprint overrides do NOT survive the move

**Moving a variable to C++ preserves graph node references but DISCARDS every per-tank
Class Defaults override.** The override is serialised against the Blueprint-owned property;
once that property becomes native, the child's stored value no longer resolves and the tank
silently falls back to the C++ default.

This is precisely what killed attempt 1. Phases 4–10 never exposed it because every value
moved there was identical across all six tanks — the fallback happened to equal the override.
The first phase to move genuinely differing values reproduced it immediately:
```
WheelRadiusFront  master=22.5
   T90 expect=23.19 got=22.5 *** LOST ***      Proxy expect=47.3 got=22.5 *** LOST ***
SUMMARY lost_overrides=19
```

**Recovery is easy IF you have not saved anything.** The loss happens in memory at load; the
child `.uasset` files on disk keep their overrides. `git checkout` the header, rebuild, and the
values return (verified: `still_lost=0`). **Never save a child Blueprint after a failed
tuning-value move — that bakes the loss in permanently.**

### Required procedure for ANY variable with per-tank overrides
1. **Before moving**, dump the value from all six tanks and record it (table below).
2. Move the property to C++ with an `Edit` specifier — `EditDefaultsOnly` when the Blueprint
   has Instance Editable unchecked, `EditAnywhere` when it is checked. Without an `Edit`
   specifier the property will not even appear in Class Defaults, so it can never be re-tuned.
3. **Re-apply every override explicitly** (`set_cdo_property` per child Blueprint) and save the
   six child Blueprints.
4. Re-verify all six against the recorded table. Only then is the phase green.

Step 3 is not optional and is easy to forget, because the tank still drives perfectly with the
wrong values.

### Per-tank override table — 18 variables that genuinely differ
Captured before the Phase 11 attempt. **This is the recovery data. Do not delete it.**

| Variable | master | T90 | Leo | M1A2 | Merk | Proxy | VK |
|---|---|---|---|---|---|---|---|
| MaxSpeedKMH | 60 | 60 | 69 | 69 | 65 | 60 | 60 |
| MaxTurningSpeed | 45 | 45 | 45 | 45 | 45 | 45 | 36 |
| TracksAmount | 50 | 78 | 80 | 75 | 120 | 70 | 68 |
| WheelRadiusFront | 22.5 | 23.19 | 22.716 | 29.94 | 23.2 | 47.3 | 32.7 |
| WheelRadiusMiddle | 38 | 36.02 | 30.583 | 29.94 | 28.79 | 36.25 | 45.35 |
| WheelRadiusRear | 22 | 27.16 | 23.6 | 27.1 | 24.64 | 28.1 | 32.35 |
| WheelRadiusAccessory | 11 | 11 | 11 | 11 | 11 | 11 | 12 |
| TilingSegmentLength | 70 | 69.58 | 66.424 | 78.66 | 42.56 | 36.7 | 29.15 |
| TrackThickness | 4 | 7.26 | 5.6976 | 7.86 | 3.97 | 6.0 | 6.6 |
| WheelStartingAngleGeoR | 0 | -12 | -2 | 9 | 5 | 2 | 0 |
| WheelStartingAngleGeoL | 0 | -12 | 0 | 3 | 10 | 2 | 0 |
| WheelStartingAngleUVR | 0 | -14 | -5 | 3 | -3 | 0 | 0 |
| WheelStartingAngleUVL | 0 | -14 | -3 | 6 | -2 | 0 | 0 |
| WheelSpeedCorrectionUV | 0 | -0.4 | -5.6 | 0.2 | 0.3 | 0.0 | 0.1 |
| MiddleWheelXOffset | 0 | 0 | 16 | -23.561 | -14 | 0 | 0 |
| InvertTrackDirection | **False** | True | True | True | True | True | False |
| TargetArmLengthMax | 2000 | 2000 | 2000 | 2000 | 2000 | 2000 | 1800 |
| TargetArmLengthMin | 1000 | 1000 | 1000 | 1000 | 1000 | 1000 | 800 |

Note `InvertTrackDirection`: the master default is **False** but five of six tanks override it to
True. Losing that flips the track direction on five tanks.

These 26 are identical across all six tanks and therefore carry no override risk:
`SaggingMaxDistance=20, ProportionalCoefficient=5, SpeedInfluence=0.3, MaxSpeedInfluence=0.6,
AccelerationInfluence=0.2, MaxAccelerationInfluence=1.0, TrackFrequency=1500, DecayRate=0.3,
InteractionAmplitudeMultiplier=0.4, FrontSagTangent=0, RearSagTangent=0, GeoTracksFlipR/L=False,
ReverseTurnInReverse=False, UseGeometricTracks=True, HealthMax=100, LightIntensityLights=25,
EmissiveIntensityLights=5, GravityForce=-70, SniperCameraMaxZoom=4, CameraZoomStep=1000,
SniperLagSpeed=30, TargetArmLengthArcade_2=-60, EditorSplinePreview=True, PhysWheelsAmount=0,
UniqueTrackMeshesAmount=0`

**Phase 10 runtime proof:**
```
midR=MID_MI_Tank_T90_Track_1   midL=MID_MI_Tank_T90_Track_0
instR=4  instL=4
splineL=NODE_AddSplineComponent-0   move=VehicleMovementComp   baseMat=NULL
```
`TrackPath_L` resolving to a `NODE_AddSplineComponent` confirms it is a runtime-created
reference, not an SCS component. `VehicleMovement` correctly caches the native
`VehicleMovementComp`.

### A reference VARIABLE is not a COMPONENT — check before moving
Run `get_components` first. In this Blueprint the real SCS components include `TrackPath_R`
and `BP_TankWeapon`; the similarly-named `TrackPath_L` and `VehicleMovement` are plain
variables holding runtime-assigned references. Note the asymmetry: **`TrackPath_R` is a
component, `TrackPath_L` is a variable.** Moving a variable is fine; declaring a `UPROPERTY`
over an SCS component is the RULE 1 mistake that sank attempt 1. Re-run `get_components` after
the move and confirm the count is still 21.

Use `TObjectPtr<T>`, not raw `T*`: UHT runs with `-WarningsAsErrors` and raw object pointers in
a `UPROPERTY` can be reported as a member-pointer violation.

### NOT PORTABLE — the turret/ballistics chain and the vendor structs (surveyed 2026-09-04)
The same "C++ cannot name a Blueprint-generated type" rule that parks `HUD` and `Crosshair` also
parks a large part of the turret system. Surveyed against the live Blueprint, not inferred:

| Thing | Blocking type | Kind |
|---|---|---|
| `UpdateTurretRotation`, `UpdateGunRotation`, `BallisticsCalculation` | param `GunProjectile` is `class:BP_ProjectileMaster_C` | Blueprint class asset |
| `TurretsAndGunsRotCalculation` | calls all three above | transitive |
| `AntennaCalculation` | param `AntennaParameters` is `array:struct:S_Antenna` | Blueprint UserDefinedStruct |
| `CamoVariations`, `TankSplineAnim`, `AntennaParameters` (variables) | `S_CamoOptions` / `S_TankSplineAnim` / `S_Antenna` | Blueprint UserDefinedStruct |

`BP_ProjectileMaster` lives at `/Game/YI_TankCollection/Blueprint/Master/Projectiles/`, and the
three structs at `/Game/YI_TankCollection/Blueprint/Master/Data/`. All are `.uasset`, so none can
appear in a C++ signature.

**`Source/Tank_Sim_V2/Tank/TSTankControllerChaosTypes.h` does NOT unblock this.** It declares
native mirrors (`FTSTankSplineAnim`, `FTSAntenna`, `FTSCamoOptions`) written during the framework
scaffold, but a mirror is a *different type*. Retyping the Blueprint variable from `S_Antenna` to
`FTSAntenna` is a type change, which orphans the stored data and breaks every node — RULE 4. The
header is currently unused by the port. Unblocking these for real means a deliberate struct
migration phase (retype, re-author the per-tank data, re-verify all six), which buys nothing
unless C++ needs to read them.

**Consequence for planning: the turret aiming chain stays in Blueprint permanently**, including
the `TurretsAndGunsRotCalculation` graph that carries the multiplayer aim fix.

### Remaining port surface (measured 2026-09-04, after the dead-code cleanup)
32 functions (~1,656 nodes), 5 macros (202 nodes), EventGraph (742 nodes), 73 variables.

| Category | Count | Nodes | Note |
|---|---|---|---|
| Permanently Blueprint-resident | 11 fns | ~533 | 3 projectile + 7 UI + `TurretsAndGunsRotCalculation` |
| Blocked on the SCS-component decision | 11 fns | ~570 | all the spline / ISM / camera functions |
| Open with no new decision needed | **1 fn** | 67 | `SelfCollisionCheck` only — see the correction below |
| Last by rule | 3 fns + EventGraph | ~818 | `ThrottleControl`, `TurningControl`, `UserConstructionScript`, Tick/input |

### ⚠ CORRECTION — classify a function by its BODY, not its signature
The "open" column above originally listed **five** functions. Three of them were wrong. They
were classified from `get_functions` output — parameter and return types — which says nothing
about what the body reads. Inspecting the graphs moved three straight into the blocked groups:

| Function | Looked like | Actually reads | Verdict |
|---|---|---|---|
| `CameraPitchLimit` | `double` in, `double` out — pure math | `BP_TankWeapon` (`BP_TankWeapon_C`), its `Weapons` array of `S_Weapon`, and the `Camera` SCS component | NOT PORTABLE |
| `ScatteringCalculation` | no params at all | `BP_TankWeapon` | NOT PORTABLE |
| `ChassisDistanceDefinition` | no params at all | `TrackPath_R`, an SCS component | blocked on the SCS decision |

`CameraPitchLimit` is the cautionary one: a `double`-in/`double`-out signature is exactly what a
safe leaf function looks like, and its body reaches two Blueprint-generated types and a
component.

**Cheap way to check before committing to a port:** `search_nodes` for the known blocking
symbols across the whole Blueprint and read off which graphs appear — one query per symbol
covers every function at once, far cheaper than dumping each graph:
```
search_nodes  query: "BP_TankWeapon"      -> 26 hits across 11 graphs
search_nodes  query: "TrackPath"          -> 52 hits across 12 graphs
```
Anything naming `BP_TankWeapon`, `BP_ProjectileMaster`, `HUD`, `Crosshair`, an `S_*` struct, or
an SCS component is not a candidate.

**Net remaining after Phase 18: exactly ONE portable function, `SelfCollisionCheck`.**
It is clean — only the native pawn `Mesh`, three line traces and native math — and is called
once, from `UpdateGunRotation` (itself permanently Blueprint-resident, which is fine; a C++ leaf
under a Blueprint caller is the established pattern).

**It needs a different verification method.** Every port from Phase 12 on was proved by a
bit-exact numeric diff against a formula recomputed independently. `SelfCollisionCheck`'s output
depends on three `LineTraceByChannel` calls against world geometry, so there is no closed-form
expectation to diff against. Use golden values instead:
1. **Before** touching anything, pin the tank's transform explicitly and call the *Blueprint*
   version across several input sets; record the outputs.
2. Port, rebuild, re-pin the identical transform, call the C++ version with the identical inputs.
3. Diff against the recorded goldens.
Capturing the goldens first is not optional — once `remove_function` runs, the reference
implementation is gone and there is nothing left to compare against.

**The port cannot reach 100%, and should not.** About a third of the remaining function nodes are
permanently Blueprint-owned by design — that is the core principle working, not a shortfall.

### NOT PORTABLE — variables typed as Blueprint-generated classes
`HUD` (`W_MainHUD_C`), `Crosshair` (`W_Crosshair_C`) and `BPC_TankWeapon` (`BP_TankWeapon_C`)
cannot be moved. C++ cannot name a Blueprint-generated type, and widening them to a native base
(`UUserWidget*`, `UActorComponent*`) would break every graph node that calls a Blueprint-only
member on them — a type change also violates RULE 4. **These stay in the Blueprint permanently.**
That is the correct end state, not a deferral: C++ owns logic, Blueprint owns data and the
Blueprint-typed references.

### `BaseTrackMaterial` — read twice, never written
2 reads inside the `Set Track Dynamic Material` macro, **0 writes anywhere**, and `None` on the
master and all six tanks. NULL at runtime is therefore correct and unchanged, not a broken
rebind — verified structurally only, like `DamageCausedUI` in Phase 7. A pre-existing oddity
(the macro reads something nothing sets, and the MIDs are still created), left alone.

**Phase 9 runtime proof:**
```
START  turretsRot=10 gunsRot=10 rep=(0.000,0.000,0.000)  t0=(0.000,0.000,0.000)
END    turretsRot=10 gunsRot=10 rep=(4.098,-0.036,-0.004)
END    turrets0=(0.000,-0.602,0.000)  guns0=(5.688,0.000,0.000)
```

### Moving a replicated Blueprint variable — the least visible failure in the port
A Blueprint variable with "Replicated" ticked **silently stops replicating** the moment it
becomes a C++ property unless BOTH exist:
1. the `Replicated` specifier on the `UPROPERTY`, and
2. a `DOREPLIFETIME` entry in `GetLifetimeReplicatedProps`.

Miss either and the value still reads and writes perfectly in a single-player PIE session.
Nothing in the standard test catches it. **Any future phase that moves a replicated variable
must add its `DOREPLIFETIME` line in the same commit.**

Check for RepNotify before choosing the specifier: search the Blueprint for `OnRep` nodes and
`OnRep_*` functions. This project has none, so all three are plain `Replicated`, never
`ReplicatedUsing`.

## 🧹 DEAD CODE REMOVED (2026-09-04)
The legacy turret subsystem is gone. It was never called, and it actively misled this session:
`Rep_ControlRotation`'s name suggested it drove the turret, so a whole multiplayer fix was built
around it before its only two readers turned out to be dead functions.

Removed:
| Thing | Kind | Why |
|---|---|---|
| `UpdateTurretRotation_Old` (79 nodes) | BP function | never called |
| `UpdateMachineGunRotation_Old` (22 nodes) | BP function | never called |
| `ReplicateControlRotation` (17 nodes) + its Tick call | BP function | wrote `Rep_ControlRotation` every frame; nothing read it |
| `Rep_ControlRotation` | C++ (was **Replicated**) | 0 readers; was costing bandwidth for nothing |
| `TurretRotation`, `MGRotation`, `TurretYaw`, `TurretPitch` | C++ | orphaned once the `_Old` functions went |
| 10 `Old`-category variables | BP | `Turret Rotation Speed`, `Clipping Range Min/Max`, `TurretVerticalRange`, `Turret Height Range Clip`, `Turret Rotation Speed Vertical`, `MGVerticalRange`, `MGRotation Speed`, `MG Pitch`, `MG Yaw` |

Native property count: **65 → 60**. The `DOREPLIFETIME` for `Rep_ControlRotation` went too, so only
`TurretsRot` and `GunsRot` remain replicated.

### How the deletion was made safe
1. **Project-wide grep of the `.uasset` binaries**, not just per-asset node searches — Blueprint
   function and variable names appear as strings in the packages, so
   `grep -rl "UpdateTurretRotation_Old" --include="*.uasset"` finds every referencing asset. Both
   names appeared **only** in the master Blueprint.
2. **Followed the cascade.** Deleting the two `_Old` functions dropped `Rep_ControlRotation` to
   0 reads, which made `ReplicateControlRotation` dead, which orphaned four more C++ properties.
   Re-run `find_variable_references` after each removal rather than assuming the first pass found
   everything.
3. **`TurretVerticalRange` hits all six AnimBPs** in a grep — that is the AnimBP's OWN same-named
   variable, not a reference to the pawn's. Separate storage, separate class. Do not read a
   name collision as a dependency.

Verified after: BP `UpToDate`, 0 errored BPs, PIE clean (0 `Accessed None`, 0 index warnings),
tank drove 379 units, turret/wheels/sagging all still working.

## 🗺 END-TO-END LOGIC FLOW (traced from code 2026-09-07 — read this before touching the framework)

Menu → session → travel → lobby → assignment → spawn → gameplay request. Traced from the source,
not inferred. **Section 8 below records a genuine contradiction between two parallel workstreams —
read it before building on either side.**

### 1. Boot and the menu map
```
GameDefaultMap / EditorStartupMap = /Game/TankSimulation/Maps/MainMenu
MainMenu World Settings GameMode  = /Game/TankSimulation/Blueprints/BP_TSGameMode
```
`UTSUISubsystem` hardcodes `MenuMapNames = { "MainMenu" }` and treats widgets whose class name
contains Login / SessionBrowser / SessionList / MainMenu / HostMenu as menu widgets. On every
**non-menu** map load it sweeps them from the viewport, because a widget owned by the
GameInstance survives `ServerTravel` and would otherwise sit on top of the game.

**Nothing in C++ creates the menu widgets.** The only `CreateWidget` calls are the role-debug and
team/role-selection panels. `BP_TSGameMode` creates none. So `WBP_Login` / `WBP_SessionBrowser`
must be spawned by the MainMenu **level Blueprint** (or a menu GameMode). That is the Blueprint
side of the boundary, and it is where to look when "the menu shows nothing".

### 2. Hosting
```
WBP_SessionBrowser
  → UTSGameInstance::CreateSession(MaxPlayers, bIsLAN, bIsPresence, MapPath)   [BlueprintCallable]
  → UTSSessionSubsystem::CreateSession
       destroys a stale NAME_GameSession first and re-enters from the destroy callback
       generates a lobby code, broadcasts OnLobbyCodeGenerated
  → HandleCreateSessionComplete(success)
  → World->ServerTravel("<MapPath>?listen?LobbyCode=<code>")
```
`MapPath` empty falls back to **`/Game/TankSimulation/Maps/WarZone`**. `bUseLobbiesIfAvailable` is
deliberately false — `OnlineSubsystemNull` has no lobby backend.

### 3. Joining
```
FindSessions → HandleFindSessionsComplete → results list
JoinSession(index) → HandleJoinSessionComplete
  → GetResolvedConnectString → PC->ClientTravel(ConnectString, TRAVEL_Absolute)
```

### 4. Arrival: who becomes host
`ATSGameMode::PostLogin` designates the host **before** `Super::PostLogin`, because the parent
restarts the player and `GetDefaultPawnClassForController` reads `bIsHost` to choose the pawn.
Designating afterwards spawns the host into the wrong pawn.

| NetMode | Host designation |
|---|---|
| Listen server | the local controller (whoever created the session) |
| Dedicated server | first to connect, unless `bFirstPlayerHostsOnDedicatedServer` is off |
| **Standalone** | **nobody** — by design, or the lone player would spawn into the free camera with no way to play |

That last row explains a confusing observation: in PIE the play mode has been left on **listen
server**, so player 0 comes up as host with `TSHostCameraPawn`. A true standalone run has no host
at all and the player is an ordinary crew candidate. **Check the net mode before drawing any
conclusion about host behaviour.**

The host holds **no team, no crew role and no seat** — `TryAssignTeam` and `TryAssignRole` both
refuse `PS->IsHost()` outright — and possesses `HostCameraPawnClass` (`ATSHostCameraPawn`).

### 5. Team and role assignment — TWO paths
```
self-serve : ServerRequestTeamChange / ServerRequestRoleChange        (a player picks their own)
host-driven: ServerHostAssignPlayerToTeam / ...ToRole / ...ClearPlayerAssignment
```
Both land on `ATSGameMode::TryAssignTeam` / `TryAssignRole`. The host RPCs **re-check
`IsMatchHost()` server-side** — a Server RPC's `HasAuthority()` is trivially true, so without that
any client could assign anyone.

`bAutoShowSelectionUI` defaults to **false**: the intended lobby is host-driven, so no selection
panel pops up on its own. Set it true for a free-for-all lobby.

### 6. Tank spawn
One tank per team, created lazily by `GetOrSpawnTankForTeam` on first team/role assignment.
`bPreSpawnTeamTanks` (default off) instead spawns `NumTeamsToPreSpawn` tanks at BeginPlay.

Spawn transform comes from an actor **tagged** `TSTeamSpawn_TeamA`..`TeamD`, or a `PlayerStart`
with that `PlayerStartTag`. With neither it logs a warning and falls back to a world-origin offset
at **z=200** — which is a long drop and will leave the tank bouncing on a low floor.

### 7. A gameplay request, end to end
```
VR pawn input → ATSTankPlayerController::Server<Action>          (the PC owns a NetConnection)
              → PS->GetAssignedTank() → FindComponentByClass<U...Component>
              → Try<Action>(Requester, ...)
                   factor 1: FTSPermissions::HasFullAccess(role, capability)
                   factor 2: Crew->HasAccess(Requester, RequiredRole)   ← seat ON THIS TANK
              → writes replicated state → OnRep_ → ITSTankInterface::Execute_BP_<Action>
              → Blueprint does the tank-specific work
```
**Every Server RPC lives on the PlayerController**, never on the tank, because a Server RPC is
silently dropped unless the calling client owns the actor.

### 8. ⚠ A DORMANT possession path (originally mis-recorded here as a live contradiction)

Two parallel workstreams disagree, and the code currently contains both answers.

**`ATSGameMode::HandlePlayerReadyToSpawn` possesses the tank:**
```cpp
APawn* Tank = GetOrSpawnTankForTeam(TeamId);
if (Tank) { PlayerController->Possess(Tank); }
```

**The three-crew design says nobody possesses it.** A Pawn has exactly one Controller, so
possession cannot give three crew members a tank each; they possess their own `ATSVRPawn` and
reach the tank through validated RPCs. Built on that assumption:
- `IsLocalGunnerOfThisTank()`, added precisely because `IsLocallyControlled()` is false on an
  unpossessed tank
- `bRequiresControllerForInputs=False` on all six tanks, because Chaos discards input when there
  is no controller
- crew seat attachment in `ATSVRPawn::UpdateCrewStationAttachment`

Both cannot be right. Under the possession path only one crew member gets the tank and the other
two have no pawn relationship to it; under the three-crew path `HandlePlayerReadyToSpawn` should
seat the player rather than possess.

**CORRECTION after tracing further: the possession path is currently UNREACHABLE, so the two
models are not actually fighting.** `HandlePlayerReadyToSpawn` returns immediately when the
controller already has a pawn:
```cpp
if (!PlayerController || PlayerController->GetPawn()) { return; }
```
`AGameModeBase::PostLogin` has already restarted the player into `DefaultPawnClass`
(`BP_TSVRPawn`), so a PlayerController always has a pawn by then and the `Possess(Tank)` line
never runs. `ReadyToSpawn` is BlueprintCallable and nothing calls it yet either.

Measured confirmation: the tank reports `controller=None, locallyControlled=False` at runtime,
host players get `TSHostCameraPawn` and everyone else `BP_TSVRPawn`.

So **the VR-pawn model is the one executing**, and the three-crew work built on it is consistent
with reality. The possession code is a leftover that would only fire for a pawnless controller.
Decide deliberately whether to delete it or wire `ReadyToSpawn` into the lobby flow — but it is
dormant, not a live conflict. The turret predicates are additive
(`HasAuthority() || IsLocallyControlled() || IsLocalGunnerOfThisTank()`) and hold either way.

### 9. Known holes at the time of tracing
- `MainMenu.umap` and `WarZone.umap` are **untracked** — `.gitignore` line 86 excludes
  `/Content/TankSimulation/Maps`. Only `M_FrameworkTest` is tracked. A fresh clone gets no menu
  map and cannot launch.
- `BP_TeamMatchGameMode` is referenced by nothing.
- `UTSRoleDefinition` (`DA_Role_Driver/Gunner/Commander`) is referenced by no C++ at all.
- `UTSVoiceSubsystem` logs `no IVoiceChat implementation is loaded - voice will be a no-op`.
- Standalone logs `Using CommonUI without a CommonGameViewportClient derived game viewport client`
  — CommonUI input routing will misbehave until the viewport client class is set.

### 10. Running the game standalone from Git Bash
A `/Game/...` argument gets rewritten by MSYS path translation into
`C:/Program Files/Git/Game/...` and the map load fails. Prefix the command with
`MSYS_NO_PATHCONV=1`:
```bash
MSYS_NO_PATHCONV=1 "C:/Program Files/Epic Games/UE_5.7/Engine/Binaries/Win64/UnrealEditor.exe" \
  "C:\Projects\Tank_Sim_V2\Tank_Sim_V2.uproject" "/Game/TankSimulation/Maps/MainMenu" \
  -game -windowed -resx=1280 -resy=720 -log -abslog="...\Saved\Logs\Standalone.log"
```

---

## Unreal multiplayer — the model, and why this tank's turret does not replicate
Researched from Epic's docs (links at the end of this section). Read this before touching
anything networked in this project.

### The model in four rules
1. **The server is authoritative.** It holds the one true game state. Clients own remote proxies
   of Pawns and ask the server to do things.
2. **Property replication flows SERVER → CLIENT ONLY.** A client writing a replicated property
   changes only its own copy; the value never travels upward and is overwritten on the next
   update from the server. There is no such thing as "replicating up".
3. **Client → server is done with a Server RPC.** That is the only upward channel.
4. **Prefer replicated properties over RPCs for state**, and RepNotify over extra RPCs. RPCs are
   for transient events. State that changes constantly should be a replicated property, driven
   by the server.

### Server RPC rules that bite
- **The calling client must OWN the actor.** A Pawn possessed by that client's PlayerController
  is owned. If the actor is not owned by the caller's connection, **the RPC is silently dropped
  and never executes anywhere** — no error at the call site. Symptom: "the call does nothing".
- **Unreliable by default, and correct for per-frame data.** Reliable RPCs cost bandwidth and
  suspend later RPCs until acknowledged; a reliable RPC fired every frame can disconnect the
  client. Aim data every frame must be **Unreliable**.
- `WithValidation` is a trust-and-verify hook; a failed validation **disconnects** the caller.
- A `UFUNCTION(Server, ...)` called from a Blueprint graph must ALSO be `BlueprintCallable`, or
  the graph refuses it with *"should not be called from a Blueprint"*.

### ⚠ THE ONE THAT EXPLAINS THIS PROJECT
**Control rotation does NOT replicate automatically for a `Pawn`.** It does for `Character`,
which is why most tutorials "just work" and this does not. `BP_TankController_Chaos` derives from
`AWheeledVehiclePawn` → `APawn`, so **the server has no idea where a client is aiming.** The
engine replicates view *pitch* only (`RemoteViewPitch`), and this project has
`bUseControllerRotationYaw = false`, so yaw never arrives either.

Epic's own answer for Pawns is manual: on tick, read the aim on the owning client, send it to the
server with a Server RPC, and store it in a replicated property on the server — which then
replicates back down to everyone. Do not multicast it.

### How that maps to this tank (measured, not assumed)
The turret is **not** driven by control rotation. `TurretsAndGunsRotCalculation` aims by
**line-tracing from the Camera component**:
```
Get Camera -> GetWorldLocation + GetForwardVector -> LineTraceByChannel
           -> TargetPoint (local var) -> StabilizingRotation
           -> UpdateTurretRotation / UpdateGunRotation -> TurretsRot / GunsRot
```
`Rep_ControlRotation` was **vestigial** — its only readers were `UpdateTurretRotation_Old` and
`UpdateMachineGunRotation_Old`, both dead code. Replicating it changed nothing visible. All three
have since been deleted (*DEAD CODE REMOVED*). The lesson that cost the time: **verify a
variable's consumers with `find_variable_references` before building on its name.**

So the server's copy of a client's tank traces from a camera that is not looking anywhere useful,
and the turret sits still. That is the whole bug.

### Sources
- [Networking Overview](https://dev.epicgames.com/documentation/unreal-engine/networking-overview-for-unreal-engine)
- [Remote Procedure Calls](https://dev.epicgames.com/documentation/unreal-engine/remote-procedure-calls-in-unreal-engine)
- [Networking and Multiplayer](https://dev.epicgames.com/documentation/en-us/unreal-engine/networking-and-multiplayer-in-unreal-engine)
- [Control rotation not replicating on Pawn (forum)](https://forums.unrealengine.com/t/cant-replicate-control-rotation/1971369)
- [AimOffset replication in multiplayer (article)](https://sohelmoon.medium.com/unreal-engine-4-aimoffset-replication-in-fps-multiplayer-6fe8594b7311)

## ✅ FIXED & VERIFIED — HUD "Accessed None" spam in multiplayer (2026-09-04)
`UpdateDamageCausedUI` wrote to the HUD widget unconditionally:
```
Blueprint Runtime Error: "Accessed None trying to read (real) property HUD"
  Node: Set Visibility / SetText (Text)   Graph: UpdateDamageCausedUI
```
`HUD` is created only for the pawn a player is actually looking through (written in
`PawnSwitching` and the EventGraph). In multiplayer the server also owns the client's tank, and
that copy has no HUD — so every damage event tried to update a widget that does not exist there.

Fix: a `Branch(IsValid(HUD))` immediately after the first `Set DamageCausedUI`:
```
Inputs -> Set DamageCausedUI -> Branch(IsValid(HUD))
                                  True  -> Set Visibility -> SetText -> Delay -> ... (existing)
                                  False -> Outputs
```
**Verified in a multiplayer session: no HUD errors.** The damage counter still accumulates; only
the widget work is skipped. Pre-existing bug, not
port-related — `HUD` was never moved to C++ (it is a Blueprint-only type, see NOT PORTABLE).

**The same guard is now applied to the other UI entry points** (2026-09-04). All of these read
`HUD` and would fail the same way on a non-local pawn, so each gained
`Branch(IsValid(HUD))` at its function entry, true path into the original chain, `else`
left unconnected (they have no outputs, so execution simply ends):
`UpdateHealthBar`, `UpdateZoomRatioUI`, `UpdateChosenVehicleUI`, `UpdateChosenWeaponUI`,
`WeaponSlotsDisplay`.

Two deliberate exclusions:
- **`UpdateHUD` was already guarded** by the original author — its entry runs through an
  `Is Valid` macro before anything else. Nothing to do.
- **`ReloadWeaponUI` is deliberately NOT guarded.** Unlike the others it is not pure UI: its
  Outputs node has TWO exec pins (`Reloaded` / `NotReloaded`) that drive caller logic, and its
  reload progress is stored in the widget itself (`Get Percent` / `Set Percent` on the progress
  bar). Skipping it would leave the caller with no exec path and could break reloading. A guard
  was started, then reverted. If it ever spams, it needs a considered fix, not this pattern.

**Check before guarding: is the function pure UI?** Every exec node a widget call, and no
outputs. If it returns exec pins or stores state, gating the whole thing changes behaviour.


## ✅ FIXED — multiplayer turret aiming (both directions verified 2026-09-04)

**FINAL STATE — both directions work.**

| Direction | Originally | After fix 1 | After fix 2 |
|---|---|---|---|
| Server turret → seen by client | works, jittery | **smooth** ✅ | smooth ✅ |
| Client turret → seen by server | **never worked** | never worked | **works** ✅ |

Neither fault was caused by the Blueprint → C++ port; both were pre-existing, proven by an A/B
test at `c783cbf` before any replicated variable moved to C++.

**Not caused by the port. Proven by A/B test, not by argument.** The same listen-server test was
run at `c783cbf` (Phase 8, before replicated variables moved to C++) and at the current tip.
Results were identical:

| Direction | Pre-port `c783cbf` | Post-port (current) |
|---|---|---|
| Server turret → seen by client | works, jittery | works, jittery |
| Client turret → seen by server | does not work | does not work |

Phase 9 therefore neither broke nor fixed anything, and is marked verified. What remains are two
faults that have always been in the Blueprint:

**1. The client's aim never reaches the server.** Replication is server → client only. The
then-present `ReplicateControlRotation` wrote `Rep_ControlRotation` when `HasAuthority() OR
IsLocallyControlled()`, so a client wrote only its own copy and it never travelled upward. There
was no Server RPC anywhere in this Blueprint. Client turret aiming had never worked in
multiplayer. (That function and that variable are now deleted; the working upward channel is
`ServerSetAimPoint` — see FIX 2.)

**2. The jitter on server → client.** `Event Tick` is gated only on `NOT Destroyed` — no
`HasAuthority`, no `IsLocallyControlled`. A client runs `TurretsAndGunsRotCalculation` every
frame and overwrites `TurretsRot`/`GunsRot` locally, fighting the value replicated from the
server. The two writers alternate, which is what the jitter is.

### ✅ FIX 1 VERIFIED — jitter gate (tested in multiplayer 2026-09-04)
`Event Tick` now gates the `TurretsAndGunsRotCalculation` call on a new C++ helper
`IsTurretSimulatedLocally()` = `HasAuthority() || IsLocallyControlled()` — deliberately the same
condition `ReplicateControlRotation` used at the time (that function has since been deleted).

Confirmed first that `TurretsAndGunsRotCalculation` is the **only** writer of
`TurretsRot`/`GunsRot`: its `Get` feeds a `SetArrayElem`, whereas `ScatteringCalculation` only
reads through `GetArrayItem`. So gating this one call is sufficient.

Graph shape (EventGraph, `K2Node_IfThenElse_2` + `K2Node_CallFunction_7`):
```
Sequence_4.then_4 -> Branch(IsTurretSimulatedLocally)
                       True  -> TurretsAndGunsRotCalculation -> ExecutionSequence_0
                       False -> ExecutionSequence_0
```
The False path goes **straight to `ExecutionSequence_0`** on purpose: that sequence holds the 8
`WheelRotationDefinition` calls and the scattering pass, which must still run on remote tanks.
Skipping only the turret recompute is the entire change.

Single-player regression check: `gate=True`, turret and gun rotations still non-zero, wheels
still turning, PIE clean, 0 errors. Offline behaviour is unchanged by construction — a
single-player pawn is both authority and locally controlled, so every gate passes.

**SINGLE PLAYER VERIFIED BY HAND 2026-09-04** — turret aims normally offline after both fixes.
Worth stating why this needed a separate check: the editor's Play settings had been left on
listen-server, so every `run_pie_smoke` "single player" run in this session was actually a
2-player listen server (two PIE worlds, a window titled *NetMode: Client 1*). Claims of
"single player verified" made from those runs were wrong. **Check the net mode before calling a
PIE run single player** — `grep UEDPIE_ ` in the log shows how many worlds were created.
single-player pawn is both authority and locally controlled.

**VERIFIED IN MULTIPLAYER 2026-09-04.** Two-window listen-server test: the client's view of the
server's turret is now **smooth** — the jitter is gone. Wheels keep turning on the remote tank,
confirming the False path still reaches `ExecutionSequence_0`.

Updated result table:

| Direction | Before fix 1 | After fix 1 |
|---|---|---|
| Server turret → seen by client | works, jittery | **works, smooth** ✅ |
| Client turret → seen by server | does not work | does not work (fix 2, not attempted) |

### ✅ FIX 2 VERIFIED (retargeted) — send the client's AIM POINT, not its control rotation
The first attempt sent `Rep_ControlRotation` and did nothing, because nothing live reads that
variable. Retargeted at what the turret actually consumes: the `TargetPoint` produced by the
camera line trace.

C++:
```cpp
bool ShouldSendAimToServer() const { return !HasAuthority() && IsLocallyControlled(); }
UPROPERTY(BlueprintReadWrite) FVector ReceivedAimPoint;      // written on the SERVER only
UFUNCTION(Server, Unreliable, BlueprintCallable) void ServerSetAimPoint(FVector);
```
Graph, inside `TurretsAndGunsRotCalculation`:
```
LineTrace -> SelectVector(hit, traceEnd, by IsThereTarget)          [existing]
          -> SelectVector(that, ReceivedAimPoint, by IsLocallyControlled)   [NEW]
          -> Set TargetPoint
          -> Branch(ShouldSendAimToServer) -> ServerSetAimPoint(TargetPoint) [NEW]
          -> Set StabilizingRotation                                [existing, both paths]
```
So the owning client traces as before and sends the point up; the server stops trusting its own
meaningless trace for that pawn and uses the received point. The server still runs all the turret
maths and stays authoritative.

`ReplicateControlRotation` was first restored to its original form since that whole path was a
dead end, and later **deleted entirely** along with `Rep_ControlRotation` — nothing read either.

Evidence the channel works (server-world probe, 3 pawns):
```
[2] BP_T90_Controller_Chaos_C_2  recvAim=(16064.0,173.1,-4.4)  turret0yaw=0.473
```
A real aim point traced on the client and stored on the server — the upward channel that has
never existed in this project. BP `UpToDate`, 0 errored BPs, PIE clean.

**VERIFIED 2026-09-04.** Two-window listen-server test: the client's turret is now visible on the
server, and the server -> client direction remains smooth. Multiplayer turret aiming works in
both directions for the first time in this project.

### Both fixes were FEATURE work, not port repair — and were done deliberately as such
They changed gameplay behaviour and needed a two-window manual test, so they were kept out of the
port's behaviour-preserving phases and verified separately. If more multiplayer work follows,
treat it the same way: its own commit, its own listen-server test, never folded into a phase.

### A/B testing is how you separate "port broke it" from "always broken"
The first test reported only "turret not replicating", which was too coarse — it could not
distinguish the two directions, and would have led to blaming the port. Checking out the
pre-port commit, rebuilding, and re-running the identical test settled it in one pass. Test each
direction separately, and record the pre-port result before drawing any conclusion.

### Replication — now tested (was a known gap, closed 2026-09-04)
Phases 4–17 were verified in **standalone** PIE, which does not run client-server replication at
all. That gap is now closed by the A/B listen-server test above. The properties exist, carry the
specifier, are registered, hold their array lengths, are written during play, and behave
identically before and after the port. The faults that remain are pre-existing gameplay gaps, not
port defects.

`run_pie_smoke` / `get_game_world` still reach only one PIE world, so any future replication
question needs a manual two-window test — see the human-only task table.

### AnimBP reads these directly off the pawn
Unlike `WheelRot*`/`SaggingDegree*` (where the AnimBP declares its own same-named copies),
`ABP_Chaos_<Tank>` has **no** `TurretsRot`/`GunsRot` variables of its own — it reads the pawn's
through its `TankPawn` reference. So these names matter across an asset boundary too.

Related trap: the AnimBP **does** declare its own `TurretRotation`, `TurretYaw`, `TurretPitch`,
`ClippingRangeMin/Max`, `TurretRotationSpeed`, `TurretHeightRangeClip` — same names as pawn
variables moved in Phase 6, but separate storage. Do not confuse the two.

**Phase 8 runtime proof:**
```
VibrationOffset_R=19  VibrationOffset_L=19  SplinePointLocation=9
SplinePointPerpendicularVectors=9  CopyPointIndices=9  FinalScattering=2
AntennaCurrentSpeed=30  TurretsRot{Unstabilized,PrevFrame}=10  GunsRot{Unstabilized,PrevFrame}=10
SAMPLE antenna0=(169.7875,24.0094,-13.6778) turretUnstab0=(0,0.1083,0) vibR0=-0.1011
```
The empty-by-default arrays get **sized by the Blueprint at runtime** (19/9/9/9/2), proving the
graph populates the native property. Sampled elements carry real data, so writes reach actual
elements, not just the container.

### Array length is the thing that will bite you
Several arrays ship pre-sized and the graph indexes into them directly. An empty array where
the graph writes index 29 produces
`Attempted to access index N from array 'X' of length 0`. Reproduce the sizes in the
constructor:
```cpp
AntennaCurrentSpeed.Init(FVector::ZeroVector, 30);
TurretsRotUnstabilized.Init(FRotator::ZeroRotator, 10);   // and the other three
```
This is the only thing the constructor is allowed to grow. It creates no components and loads
no assets, so RULE 1 and RULE 2 still hold.
Add these to `run_pie_smoke` `log_patterns.must_absent` for every array phase:
`"Attempted to access index"`, `"out of bounds"`.

### FIXED — AnimBP VibrationOffset warm-up race (was pre-existing, not caused by the port)
**Fixed 2026-09-04 in all six `ABP_Chaos_*`. `run_pie_smoke` now returns `ok:true` with
`"Attempted to access index": 0` on every tank map. Any index warning you see from here on IS a
regression — treat it as one.**

The bug: each `ABP_Chaos_<Tank>` reads its **own** `VibrationOffsetR` / `VibrationOffsetL` (note:
**no underscore**, unlike the pawn's `VibrationOffset_R`) at literal indices up to 18 while those
arrays were still at their length-0 default — **60 warnings per PIE session** on T90. Confirmed
pre-existing: present in `Tank_Sim_V2-backup-2026.09.03-20.55.50.log`, from the Phase 0–3 era,
before any variable was moved. Zero warnings ever named a pawn array.

Root cause was a warm-up race, not a bad wire. The `Set VibrationOffsetR` node is correctly fed by
`Get VibrationOffset_R` off `TankPawn`, but the whole copy chain sits behind
`Event Blueprint Update Animation → Delay(0.0) → IsValid(TankPawn) → Sequence`. The latent `Delay`
defers the copy past the first few AnimGraph evaluations, and the `IsValid` guard means the copy
**never** runs when there is no pawn owner at all — hence the 12 warnings at frame `[0]`, before
PIE even starts.

The fix: give each AnimBP's own array a **zero-filled default** sized to `max literal index + 1`
(`set_cdo_property`, arrays passed as a JSON list). Zero offset is exactly what the failed reads
already returned, so the pre-copy frames render identically, and the per-frame copy overwrites the
whole array as soon as the pawn is available. Lengths: T90 19, Leopard2A7 18, M1A2 14, Merkava 13,
ProxyTank 13, VK1602Leopard 16 (R and L identical per tank; T90's 19 matches the pawn's runtime
`VibrationOffset_R` length exactly).

The `Delay` node was deliberately **left in place** — removing it would not fix the no-pawn frames
and would change the copy cadence, i.e. the vibration timing. The one-frame lag between pawn and
AnimBP values is pre-existing and intact.

Generalise this: **an AnimBP array copied from the pawn must have a non-empty default whenever the
AnimGraph indexes it with a literal.** The AnimGraph evaluates on frames the EventGraph copy has
not reached yet, and in the editor preview it evaluates with no pawn at all.

**Phase 7 runtime proof:**
```
START  dt=0.00000  mph=0.000   rpm=0.0000   hullSpd=(0.00,0.00,0.00)  trackMod=1.000
END    dt=0.33333  mph=10.069  rpm=72.5816  trackMod=1.000
END    hullSpd=(489.87,-0.82,13.70) hullAcc=(-39.84,-0.12,-3.44) turretSpd=(473.865,-3.404,-17.593)
END    ampR=0.6000 ampL=0.6000 fillets=3.6300 hullDX=150.0344 crosshair=27596.5469 aimCorr=82.2626 dmg=0
```
`ampR`/`ampL` land on exactly 0.6000, matching the `MaxSpeedInfluence` cap. `TrackSpeedModifier`
holds 1.0, which is correct — nothing in this scenario modifies it.

**`DamageCausedUI` was NOT exercised at runtime.** Its only writer is the *macro*
`UpdateDamageCausedUI`. Macros are inlined at compile time and are not UFunctions, so unlike
a real function they cannot be invoked via `call_method`, and reaching it needs a
real damage-caused event. It is verified structurally: present natively, absent from the BP
variable list, and its 4 graph references still resolve. Recorded as a known gap rather than
counted as a pass. **A variable whose only writer is a macro cannot be runtime-proven this way** —
either drive the real gameplay event or record the gap honestly.

**Guard for every future phase — compare all six tanks before moving:**
```python
mcdo = unreal.get_default_object(master_bp.generated_class())
for each child BP: cdo.get_editor_property(name) != mcdo.get_editor_property(name) -> OVERRIDE
```
This is the direct check against attempt 1's failure mode. It becomes mandatory, not optional,
once real tuning values (`MaxSpeedKMH`, `WheelRadius*`, `TracksAmount`) start moving.

**Phase 6 runtime proof** — `FRotator` structs marshal correctly, and the legacy group was
proven by *calling the `_Old` functions directly* rather than accepting a static check.
(Historical: that legacy group was later deleted as dead code. The proof stands as the record of
why the move was sound at the time.)
```
START           main=(0.000,0.000,0.000)    blocking=False  rotating=False
LIVE (turned)   main=(-0.115,-3.794,14.058) blocking=False  rotating=True
LEGACY-BEFORE   turretRot=(0,0,0)  mgRot=(0,0,0)  yaw=0.000  pitch=0.000
LEGACY-AFTER    turretRot=(5.051,0.058,0.003)  mgRot=(5.051,0.058,0.003)  yaw=0.058  pitch=5.051
```
Internally consistent: `TurretPitch` == `TurretRotation.pitch`, `TurretYaw` ==
`TurretRotation.yaw`, and pitch tracks the injected control-rotation pitch of 5.0.

**Structs need no special handling.** `FRotator` moved exactly like a scalar — same
name/type/category match, same automatic rebind. Initialise with `FRotator::ZeroRotator`
to match the Blueprint's `(0,0,0)` default.

**Phase 5 runtime proof:**
```
START   accelR=0.0000   accelL=0.0000   HullZRot=0.0000  ZRotR/L=0.0000   XMoveR/L=0.0000
2.0s    accelR=-0.4364  accelL=0.5112   HullZRot=-1.4377 ZRotR/L=-7.1887  XMoveR/L=130.1542
4.5s    accelR=12.5046  accelL=13.4533  HullZRot=-1.3081 ZRotR/L=-6.5403  XMoveR/L=688.2112
```
`ZRot`/`XMove` are exactly R==L (correct on a straight line), and `XMove`=688.21 at 4.5s
independently agrees with the Phase 4 `ChassisDistance` reading at the same timestamp.

**First valid same-harness drive comparison:** Phase 4 end X=-369.93, Phase 5 end X=-367.84
from the same start (230.1 vs 232.2 units). <1% apart — no regression. Use `run_pie_smoke`
numbers only against other `run_pie_smoke` numbers, never against the 7921/6310 baselines.

**Phase 4 runtime proof** — the Blueprint graph writing the *native* properties during PIE:
```
START   dR=0.0000    dL=0.0000    deltaR=0.0000    deltaL=0.0000
1.5s    dR=75.5625   dL=69.0319   deltaR=40.2997   deltaL=34.6010
3.0s    dR=243.5395  dL=228.2148  deltaR=50.1447   deltaL=51.6305
4.5s    dR=700.1340  dL=688.3158  deltaR=118.5525  deltaL=119.5302
```
Monotonic accumulation, R/L symmetric on a straight line, deltas rising with speed.

**Proof the architecture is right:** every value that silently regressed in attempt 1
(section 4 table) is correct here automatically, because it was never moved out of the
Blueprint in the first place.

Current C++ surface: `Source/Tank_Sim_V2/Tank/TSTankControllerBase.{h,cpp}` — empty constructor
by design, plus the 4 Phase 4 chassis distance properties.

---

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

## 🤖 Automated listen-server testing (added 2026-09-07)

Two `-game` processes give a real server/client pair with a real NetDriver, which `run_pie_smoke`
cannot. The blocker used to be that a tank only spawns when a host clicks the lobby UI; the
`TSAuto*` URL options remove that.

```bash
# server
MSYS_NO_PATHCONV=1 "C:/Program Files/Epic Games/UE_5.7/Engine/Binaries/Win64/UnrealEditor.exe" \
  "C:\Projects\Tank_Sim_V2\Tank_Sim_V2.uproject" "/Game/TankSimulation/Maps/WarZone?listen" \
  -game -windowed -resx=800 -resy=450 -log -abslog="C:\Projects\Tank_Sim_V2\Saved\Logs\MPServer.log" &

# client - assigns itself and drives, unattended
MSYS_NO_PATHCONV=1 "C:/Program Files/Epic Games/UE_5.7/Engine/Binaries/Win64/UnrealEditor.exe" \
  "C:\Projects\Tank_Sim_V2\Tank_Sim_V2.uproject" "127.0.0.1?TSAutoTeam=A?TSAutoRole=Driver?TSAutoDrive=1,0,8" \
  -game -windowed -resx=800 -resy=450 -log -abslog="C:\Projects\Tank_Sim_V2\Saved\Logs\MPClient.log" &
```
Wait on `grep -aq "TSAuto: sequence complete"` in the client log, then diff the two logs. Close
both with `CloseMainWindow()`, never a kill.

**`-ExecCmds` does NOT work for this.** It runs during engine init, long before a PlayerController
or PlayerState exists, so an exec routes nowhere and logs *nothing at all* — which reads as "the
command is broken" rather than "it ran too early". That dead end is why the URL options exist.

Console commands (also usable by hand in `~`): `TSTeam A|B|C|D`, `TSRole Driver|Gunner|Commander`,
`TSClear`, `TSStartMatch`, `TSDrive <throttle> <steering> <seconds>`, `TSTankStatus`. They route
through the same Server RPCs the UI uses, so server validation is unchanged and they grant no extra
authority. Bodies compile out of Shipping.

**`TSDrive` holds the input on a timer, and must.** One `ServerSetDriveInput` is cleared by Chaos on
the very next tick; a single call measures a stationary tank and looks like a failure. Same trap as
calling a drive RPC in a Python loop — every call lands in one frame.

**Still human-only:** judging whether the client's *view* is smooth. Logs prove values, not jitter.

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

A capture can be made to ride the turret with no code at all: add its component name to
`TurretMountedSeatComponents`, which attaches any named scene component to the turret socket at
BeginPlay. As it stands both captures sit on the hull, so the Gunner's sight does not traverse.

## 🎯 Team spawn points

`ATSGameMode::GetSpawnTransformForTeam` takes any actor tagged `TSTeamSpawn_TeamA`..`TeamD`, or a
`PlayerStart` with that `PlayerStartTag`. WarZone had none, so tanks fell in at a world-origin
offset of z=200.

Two `TargetPoint`s are now placed and tagged, on ground chosen by a slope survey (sample a 600uu
footprint, take the spots with the smallest height spread):
```
TSTeamSpawn_TeamA  (-4000, -1000, -277.8)  yaw  90   ground spread 11.7uu
TSTeamSpawn_TeamB  (-4000,  1800, -389.5)  yaw -90   ground spread 20.3uu
```
**Flat ground is not cosmetic.** The first attempt put TeamA on a slope where the tank slid
backwards, and `ThrottleControl` then correctly applied FULL BRAKE (`Select(Throttle, Throttle*-1,
bPickA = Throttle>0 AND ForwardSpeedMPH < -1)`) — so pressing forward locked the tank. It read as
"driving is broken" and was not. On the flat spawn the tank reports `speed=0.0` at rest, which also
makes speed a usable signal again.

### ⚠ `unreal.Rotator(a, b, c)` is (ROLL, PITCH, YAW)
Passing a yaw into the second slot pitches the spawn point 90°, and the tank arrives **upside
down**. That is what happened on the first attempt.

### ⚠ WarZone.umap is GITIGNORED
`.gitignore:86` excludes `/Content/TankSimulation/Maps`, so these spawn points do NOT survive a
fresh clone. Un-ignore that folder, or re-place them per checkout.

### ⚠ Python `Vector` will not convert to `Vector_NetQuantize`
`pc.server_aim_turret(unreal.Vector(...))` throws `NativizeStructInstance: Cannot nativize
'Vector' as 'Vector_NetQuantize'`. Two test runs were misread as "the turret does not respond"
before the type error was spotted. Use `unreal.Vector_NetQuantize(x, y, z)`.

## 🔫 Firing

The tank's real firing is `StartShooting` / `StopShooting` on `BP_TankWeapon` — a hold-to-fire
pair, while `ITSTankInterface`'s fire events are single discrete requests. `BP_TankWeapon_C` is a
Blueprint-generated type C++ cannot name, so the master Blueprint implements two one-node events,
`BP_WeaponStartShooting` / `BP_WeaponStopShooting`, and C++ keeps the timing:
- `BP_FireMainCannon` holds the trigger `MainCannonTriggerHoldSeconds` (0.15) then releases.
- `BP_FireMachineGun` starts on the first request and pushes the release out
  `MachineGunReleaseDelaySeconds` (0.25) each frame, so the gun stops when requests stop arriving.
  Must comfortably exceed one frame — `ServerFireMachineGun` is Unreliable.

Verified reaching `StartShooting -> FireWeapon -> UpdateWeaponAmmo -> ReloadWeapon`.

### `WeaponReloadUI` was an infinite per-tick loop without a HUD
It is `Switch on Int -> Reload Weapon UI macro -> NotReloaded -> Delay Until Next Tick -> retry`.
The macro reads `HUD`, which no tank has under the crew model (nobody possesses the tank), so it
never completed and span every tick on every server tank after the first shot. Now guarded with
`Branch(IsValid(HUD))` at the event entry. This is the exception to the earlier note that
`ReloadWeaponUI` must not be guarded — that warning was about the *function's* two exec outputs;
this event's only consumer is its own retry loop.

> ⚠ **TWO COMPETING VR APPROACHES EXISTED.** The section immediately below is the one that is
> LIVE. A second, parallel approach - crew behaviour extracted into `UTSCrewStationComponent` with
> the template's `BP_XRPawn` as the crew pawn - is parked on the branch
> `crew-station-component-approach` and is documented after it. Do not follow both.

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

### 🔻 TEMPORARY — `bVRTestAutoAssign` must be reverted
`ATSTeamMatchGameMode` has a VR bring-up shortcut, off by default:
```
bVRTestAutoAssign   bool         suppresses host designation, force-assigns the joining player
VRTestTeam          ETSTeamId    default TeamA
VRTestRole          ETSCrewRole  change between runs to test each seat
```
Normal flow needs a host plus crew, which makes "put the headset on and check the Driver's stick" a
two-person job. With this on, one Play-In-Editor run drops you straight into a seat.

It **bypasses the host-admin rule on purpose**, which is exactly why it must not ship.
`ShouldDesignateAsHost` was made `virtual` so the flag can suppress host designation *before*
`GetDefaultPawnClassForController` reads `bIsHost` — designating afterwards would spawn the wrong
pawn. Every assignment logs a `Warning` naming the flag.

**Revert `bVRTestAutoAssign` (and the override that supports it) once VR is verified.**

### WarZone team spawn points
`TSTeamSpawn_TeamA..D` are now four `TargetPoint`s in `WarZone`, ground-traced and placed as two
opposing lines (A/C face +X at -2600, B/D face back at +1400). Without them
`GetSpawnTransformForTeam` falls back to a world-origin offset and logs a warning.
**`Content/TankSimulation/Maps` is git-ignored, so WarZone.umap is local-only** — these actors are
not in the repo and will not reach another clone.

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
pawn by `bVRTestAutoAssign` must stay flat regardless. Plug a headset in and you now get a flat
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

## 6. Test Procedure (run after every phase)

1. Close editor fully. Rebuild C++ (Rule 5). Relaunch.
2. Editor reaches full load (not hung — check CPU Time is rising).
3. PIE; drive forward; confirm **real displacement**, not jitter:
   ```
   pie_call_function  K2_GetActorLocation   (before)
   hold/inject IA_MoveForwardBack ~3s
   pie_call_function  K2_GetActorLocation   (after)
   ```
   Baseline is ~3372 units in 3s. Anything near zero is a failure.
4. Check log for `Accessed None`, `CreateWidget called with a null class`, physics errors.
5. Green → commit. Red → revert this phase only; do not stack changes on a failure.

### The drive test is necessary but NOT sufficient
It only exercises what feeds physics. A variable that drives tracks, antennas, camera,
HUD or turret can be completely broken while the tank still drives its baseline distance.
**For each phase, additionally test the thing that phase actually touched** — for a moved
variable, sample it live in PIE and confirm it still gets written:

```
run_pie_smoke  probe_scripts: [{at_seconds: N,
  python: "... t.get_editor_property('<VarName>') ... unreal.log(...)"}]
```
A moved variable that reads 0 for the whole session while the tank moves means the
rebind silently failed. That is the Phase 4+ analogue of attempt 1's silent regressions.

### Comparing drive numbers requires the same harness
The 7921 / 6310 baselines came from one measurement method. `run_pie_smoke` advances PIE
at a much lower frame rate and yields much smaller absolute numbers for the same healthy
tank — those figures are **not** comparable to the baselines. Either re-measure the
known-good state with the identical harness before comparing, or judge that phase on a
targeted signal instead. Do not report a pass or a regression off mismatched harnesses.

---

## 7. Useful Paths

- Master BP: `/Game/YI_TankCollection/Blueprint/Master/Controller/BP_TankController_Chaos`
- Per-tank BPs: `/Game/YI_TankCollection/Blueprint/<Tank>/Controller/BP_<Tank>_Controller_Chaos`
- AnimBPs: `ABP_Chaos_<Tank>` (main), `ABP_PP_<Tank>` (post-process)
- Wheel BP: `/Game/YI_TankCollection/Blueprint/<Tank>/Controller/BP_TankWheel_Chaos_<Tank>`
- Inputs: `/Game/YI_TankCollection/Inputs/`
- Attempt-1 reference (do not build): `CPP_Port_WIP_DO_NOT_USE_YET/Attempt1_Reference/`
- Pre-reparent BP backups: `CPP_Port_WIP_DO_NOT_USE_YET/PreReparentBackup/`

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
**Caveat, already recorded above:** injecting an ACTION skips the key layer entirely, so this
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
family as the `Role` and `Mesh` shadowing traps already recorded above. Use `PlayerInputPtr`.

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

## 🖥 Commander screen - radar, attitude dial, vision modes (2026-09-09)

Feature work, like the multiplayer and VR sections above: own commits, own test.

Three instruments in one split panel: the periscope FEED on the left, the RADAR top right, the
hull/turret ATTITUDE dial bottom right. `UTSCommanderScreenWidget` builds that split itself and
`ATSTankPlayerController` puts it up for a local Commander on a gameplay map.

### It is ALL C++, and no asset is required for any of it
Every panel paints itself with `FSlateDrawElement` in `NativePaint`. No WBP, no textures, no
materials, no render-target material - nothing to author, nothing to keep in sync, nothing to break
on a fresh clone.

That is a deliberate trade, not laziness. A radar is thirty lines of geometry plus a sweep angle; as
a widget tree it needs art nobody has drawn, cannot scale to an arbitrary contact count, and cannot
draw a moving sweep at all without a flipbook.

**A WBP subclass still wins.** `RebuildWidget` only builds the default layout when
`WidgetTree->RootWidget` is empty, and `BindPanelsFromWidgetTree` then finds the three panels **by
class**, so a hand-authored tree binds exactly the same way. The default costs no asset; authoring
one later costs no code change.

| Class | File |
|---|---|
| `UTSCommanderScreenWidget` | `UI/TSCommanderScreenWidget.{h,cpp}` - the split; panel classes swappable |
| `UTSRadarWidget` | `UI/TSRadarWidget.{h,cpp}` |
| `UTSTankAttitudeWidget` | `UI/TSTankAttitudeWidget.{h,cpp}` |
| `UTSVisionFeedWidget` | `UI/TSVisionFeedWidget.{h,cpp}` |

### The radar reads REPLICATED intel, never the local world
Contacts come from `UTSTankCommanderComponent`'s `FTSCommanderIntel`, which the server builds and
`GetIntelFor` filters by the viewer's `RadarIntel` access level. Walking the local world for tanks
would have been one line and would have handed every client a wallhack.

Two changes were needed to make that source usable as a live instrument:
- **`FTSRadarContact`** (new) carries position, hull heading, team, hostile and self flags. The old
  `KnownEnemyPositions` / `TankPlacements` arrays are still populated - Blueprint graphs read them.
- **`bAutoRefreshIntel` (default ON, `IntelRefreshHz` = 4)** puts intel on a server timer.
  `TryRefreshIntel` was pull-only, so without this the blips sit wherever the last manual refresh
  left them and the radar reads as broken. `TryRefreshIntel` keeps its permission gate; the timer
  calls `RebuildIntel` directly, because a server timer has no requester to gate on.

**`ContactId` must stay stable across refreshes** - it is the tank actor's `GetUniqueID()`. The
widget keys its interpolation off it. Array position is NOT stable and cannot be used for this.

Raising `IntelRefreshHz` buys accuracy, not smoothness: the widget interpolates between updates at
frame rate regardless. It is a replicated array of positions for every tank in the match, so it is
bandwidth.

### Radar drawing notes
- **The sweep is a fading trail of radial lines, not a wedge.** A filled wedge needs a triangle fan;
  the trail gives the same afterglow out of line elements alone and reads correctly at any size.
- **Blips fade over one revolution after the sweep crosses them.** That persistence is what makes the
  sweep look like it is doing something rather than a decoration spinning over static dots.
- **Out-of-range contacts are dropped, not clamped to the rim.** A clamped blip reads as a contact
  sitting exactly at maximum range, which is a lie.
- `bRotateWithHull` (default ON) is heading-up, so a bearing read off the scope is a bearing the
  Driver can be given directly. The N/E/S/W marks then move as the hull turns - they are the only
  thing left on the scope that says where north is.

### The attitude dial - why the HULL is the static one
Hull static and facing up, COMPASS behind it counter-rotating by hull yaw, LAUNCHER on top rotating
by turret yaw **relative to the hull**. Rotate both and the eye cannot tell a 20 degree traverse from
a 20 degree hull turn; pinning the hull is what makes the traverse readable.

The turret angle comes from `GetMainGunAimRotation()` - the ACHIEVED aim, out of the same
`TurretsRot`/`GunsRot` arrays the AnimBP draws the barrel from, so the dial cannot disagree with what
the player sees on the tank.

`CompassTexture` / `HullTexture` / `LauncherTexture` are optional and replace the vector shapes when
set (authored facing UP = 0 degrees). That is a fallback so the panel is never empty, not a second
way of authoring the same value.

WARNING: **angle interpolation must go the short way round.** `FInterpTo` on raw degrees takes the
long way every time the value crosses +/-180 and the dial spins backwards through a full turn. Use
the `UnwindDegrees` delta form (`InterpAngleDegrees` in `TSTankAttitudeWidget.cpp`).

### Vision modes - post process on the station capture, and LOCAL only
`ETSVisionMode { Normal, NightVision, Thermal }`, applied by
`ATSTankControllerBase::SetCrewViewVisionMode` to whichever station capture is currently live.

Not replicated and not server-validated, on purpose: it changes post processing on one
`SceneCaptureComponent2D` on one machine and reveals nothing the player's own periscope was not
already rendering. Route it through the server and it becomes shared state that could show one crew
member another crew member's view.

**`AuthoredCrewViewPostProcess` snapshots each capture's settings at BeginPlay**, and every mode
change restores that snapshot before applying the filter. Two reasons, both real: switching back to
Normal must return the designer's own grading rather than an engine default, and layering one mode's
grading on top of the previous one's is how a filter chain ends up permanently green.

WARNING: **the built-in night vision brightens with COLOUR GAIN, not exposure bias.**
`ConfigureCrewViewCapture` turns the EyeAdaptation show flag off (it makes the sight pump while
traversing), so an `AutoExposureBias` would have nothing to bias. Bloom is likewise force-enabled for
night vision only - it is off by default for cost, and an image intensifier without blooming
highlights does not read as one.

`VisionModeMaterials` (per-mode post-process material, Blueprint data) overrides the built-in look
when set. **A real thermal ramp needs one** - inverted luminance through a gradient is not something
colour grading can express, so the built-in Thermal is white-hot high-contrast mono, which is a
decent approximation and not the real thing.

### The feed always shows the LOCAL player's own seat, and that is not a limitation
The tank deliberately runs exactly one capture per machine, for the seat the person at that machine
occupies (that policy, and why the render targets being shared assets makes it a correctness
requirement rather than an optimisation, is documented above). Pointing the widget at another station
would display whatever stale frame that render target last held - a frozen image, which reads as a
bug. So the widget offers no station selector.

`GetCrewViewRenderTarget` returns null in three different ways - no tank, no seat, or no
`TextureTarget` on that station's capture - and the panel names which one it hit rather than showing
an identical black rectangle for all three. (`GunnerSceneCaptureComponent` shipped with no
`TextureTarget`, so this is not hypothetical.)

**The Commander station has NO capture component yet.** `CrewViewCaptureComponents` has no Commander
row, so a Commander sees "NO FEED" with that reason printed. Adding one is Blueprint data, not code:
a `SceneCaptureComponent2D` on the tank BP, a render target assigned to it, its name in
`CrewViewCaptureComponents`, and its name in `TurretMountedSeatComponents` if the periscope should
traverse with the turret. Left undone deliberately - where a commander's periscope sits is a
placement decision (RULE 8), and `RT_Gunner` at 2000x2000 is the standing warning about sizing one
carelessly.

### Switching modes
`TSVision <day|night|thermal|cycle>` (exec, local, sends no RPC - the only TS* command that does
not), clicking the feed panel, or `UTSVisionFeedWidget::CycleVisionMode` from Blueprint. The click
only works where the widget is hit-testable, which is why the other two routes exist.

### WARNING: VR gets no commander screen, by the same rule as the role debug panel
`RefreshCommanderScreen` skips it for a non-host with an HMD. A screen-space widget renders plastered
across a headset view. The test is **HMD availability, not `IsVRModeActive()`** - `ApplyVRMode` is
deferred a tick, so stereo is still off at that moment even for a player about to be in VR.

The Commander's instruments belong on a world-space panel in the turret for VR. That does not exist,
so in a headset the Commander has no screen rather than a broken one.

### WARNING: `Slot` is a `UWidget` member - the Role/Mesh/PI trap again
`if (UHorizontalBoxSlot* Slot = Box->AddChildToHorizontalBox(W))` is a hard error
(`C4458: declaration of 'Slot' hides class member`, `UWidget::Slot`). Use `BoxSlot`. Add `Slot` to
the list of short obvious names already taken - alongside `Role`, `Mesh` and `PI`.

### WARNING: an anonymous-namespace helper is NOT file-local in a unity build
Two widgets each defined `PolarToLocal` and `DrawCentredText` in an anonymous namespace - normally
the correct way to keep a helper private to one `.cpp`. This module builds as a UNITY build, so
those files become ONE translation unit and the two anonymous namespaces are the same namespace:
```
error C2084: function 'PolarToLocal' already has a body
```
**The trap is that it builds fine at first.** UBT's *adaptive* unity excludes recently-changed files
from the blob, so the duplication compiles cleanly while you are working on those files and breaks
on the next build, once they stop being "recently changed" - the failure lands nowhere near the
edit that caused it, and the first line of the log names the innocent file.

Fix: one definition in a NAMED namespace. `UI/TSWidgetPaintUtils.h` now holds the shared Slate
painting helpers. The invariant to check is a grep, not a build: each helper must be defined exactly
once across `Source/`.

Related: **never name a helper `DrawText`.** `<windows.h>` defines it as a macro, so in a unity blob
that pulls Windows headers in, every call site is silently rewritten to `DrawTextW`. The shared one
is `DrawTextAt`.

### WARNING: `FSlateColorBrush` cannot be a UCLASS member
It has no default constructor and UHT generates one for the vtable helper:
`error C2512: 'FSlateColorBrush': no appropriate default constructor available`, raised from the
generated `.gen.cpp` rather than from your own file. Use a plain `FSlateBrush` with
`DrawAs = ESlateBrushDrawType::Image` and no resource - it draws solid white, which every call then
tints.

### What IS verified, and the one thing that is NOT
Verified in the editor, PIE on WarZone, `ok:true` with 0 errors / 0 warnings / 0 `Accessed None`
across several runs:
```
[CmdScreen] NativeConstruct - radar=yes attitude=yes vision=yes    <- layout built, panels bound by class
P1 panels radar=Radar attitude=Attitude vision=VisionFeed          <- the generated tree, found by class
LIVE team=TEAM_A role=COMMANDER  screenVisible=True                <- RefreshCommanderScreen raised it
                                                                      from the role assignment alone
P7 intel contacts=1 placements=1                                   <- the server auto-refresh timer runs
P2 cycle1=NIGHT_VISION cycle2=THERMAL cycle3=NORMAL                <- vision modes cycle on the live tank
```
The contact count of 1 is the player's own tank, which the radar deliberately draws at the centre
rather than as a blip - so `radar contacts=0` is correct here, not a failure.

### ⚠ NOT verified: the instruments never TICKED or PAINTED in an editor-driven session
`GetTickCount()` stayed at **0** for the whole session, and the one-shot `first NativeTick` /
`first NativePaint` log lines never appeared - while `NativeConstruct` did, and the editor's frame
counter advanced ~450 frames past it. `IsInViewport()` was true throughout.

So the dial readouts sitting at `hull=0.000 traverse=0.000` are **not** a data problem: the widget
resolves its PlayerState and its assigned tank correctly in the same probe. Nothing is updating them.

**A wrong turn worth recording.** This was first diagnosed as "child UUserWidgets are not reliably
ticked inside a parent's tree", and the panels were restructured to be driven from the screen's own
`NativeTick`. That restructure is kept (one clock, explicit ordering, works for a hand-authored WBP
too) but it FIXED NOTHING - the screen does not tick either. The tell was there and was misread:
the first diagnosis only checked the children.

Two red herrings ruled out along the way, so nobody re-checks them:
- `GetDesiredSize()` is `(0,0)` on every panel. **Expected** - these are paint-only widgets with no
  child content. `AddToViewport` anchors to `(0,0,1,1)`, so the slot stretches them regardless.
- Editor background throttling. The frame counter advanced normally; this is not a slow tick.

**What is left to try**, cheapest first:
1. Press Play by hand with the editor focused and look. If the panels animate, the whole thing is an
   artefact of driving PIE over MCP from an unfocused editor, and only the harness note needs adding.
2. If they do not animate, compare `GetCachedGeometry().to_tuple()` on the commander screen against
   `UTSRoleDebugWidget`, which reaches the viewport through the identical `AddToViewport` path in the
   same session. Cached geometry is written during paint, so a non-zero one there and a zero one here
   localises the fault to this widget rather than the environment.

The rest still owed:
- a Commander sees the split panel; a Driver and a Gunner do not
- the sweep animates; hostile blips are red and bracketed, friendlies green
- driving turns the compass while the tank stays put; traversing swings the launcher
- `TSVision night` / `thermal` visibly change the feed (needs a station with a render target)
- two-window listen server: the client's blip moves on the host's radar and vice versa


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


## 🧪 Automated VR tests — `TankSim.VR.*` (2026-09-10)

**Run everything with one call** (in the running editor, no PIE, no headset, ~0.1s):
```
editor_query run_automation_tests  {"prefix": "TankSim"}      # 8 tests, all must pass
```
Source: `Source/Tank_Sim_V2/Tests/TSManualDrivingTests.cpp`. Run it after ANY change to VR input,
an Input Action, an IMC, the crew pawn's input handling, or the interior control poses.

| Test | Covers |
|---|---|
| `TankSim.VR.InputBindings` | The old T0/T1 checks, now C++: every IMC/Action description non-empty, **< 128 chars**, unique; every XR key's component type matches its action's ValueType (`*_2D` only on Axis2D); the four manual-driving actions exist with the right type, `bConsumeInput` (false on grips), 3 profile bindings each in `IMC_Driver`, and are assigned on `BP_TSVRPawn` |
| `TankSim.VR.ManualDriving.Mapping` | pedals + levers -> (throttle, steering): 7 cases incl. cancelling and clamping |
| `TankSim.VR.ManualDriving.LeverPull` | hand travel -> 0..1 pull: 9 cases incl. push-away, sideways, unnormalised and zero axis |
| `TankSim.VR.ManualDriving.Pipeline` | the REAL VK1602 + GameMode: seat/mode gating, the GameMode's VR rule, pedals -> tank input, grab reach, grab -> pull -> RPC -> tank input, both levers + pedal together, the interior bone landing halfway between the measured poses, release, and leaving Manual sending the terminal STOP |

### Why this approach, and not an XR simulator
Researched: the **Meta XR Simulator** is a genuine fake OpenXR runtime with simulated controllers
and record/replay automation (supported from UE Meta XR plugin v57). It is the right tool for a
FULL end-to-end headless run, but it replaces the OpenXR runtime a real Quest Link session uses, so
it is an opt-in install, not a default. **OpenXRSim** (github.com/sanky369/OpenXRSim) does similar;
it is third-party and unvetted. These native tests cover every layer that does not need an XR
runtime and name the ones they cannot reach - see the table at the top of the test file.

### Techniques that made it possible - reuse them
- **Hands can be placed directly.** `UMotionControllerComponent::TickComponent` only writes the
  transform when the controller reports TRACKED, so with no XR runtime a placed hand stays placed.
- **`APlayerController::SetAsLocalPlayerController()` is public.** It makes a controller local with
  no `ULocalPlayer` - a transient test world has no viewport to attach one to, and every
  manual-driving path is gated on `IsLocalController()`. No test seam needed on our controller.
- **A Server RPC called on the authority in a standalone world runs locally**, so the pawn's real
  `ServerSetDriveInput` call reaches the tank's control component exactly as in play.
- **`friend struct FTSManualDrivingTestAccess`** on `ATSCrewPawn` and `ATSTankControllerBase` gives
  the test the private handlers and state, so it drives the real code rather than a copy of it.
- **Spawn the pawn BLUEPRINT, not the native class.** The native crew pawn carries no input assets
  and rightly logs an ERROR saying so - and any logged error fails an automation test. The first
  run failed on exactly that, with every assertion passing.
- `ComputeLeverPull` was extracted from a lambda into a static so the pull maths is testable alone.

### What these tests do NOT prove
The key -> action layer is checked statically (types and bindings), not fired - input handlers are
called directly because `InjectInputForAction` needs a `ULocalPlayer`. OpenXR accepting the bindings
still needs a `-game -vr` run with `grep XR_ERROR`. And whether a 60cm reach and a backwards pull
FEEL right is a human in the headset, last.

**Expected warnings, not failures:** the Pipeline and Flow tests each log 3, all environmental in a
transient world - no `TSTeamSpawn_TeamA` actor (there is no level, so the tank drops at the
world-origin fallback), `UTSVoiceSubsystem` with no voice plugin loaded, and missing engine editor
icons. A NEW warning class appearing here is worth reading; these three are not.

### ⚠ A test world MUST be destroyed in TearDown — or the editor crashes minutes later, or at exit
Two editor crashes on 2026-09-10 came from test worlds that were never destroyed. They showed up
~25 minutes after a green run, or on closing the editor, so nothing pointed back at the tests:
```
Assertion failed: Vehicle != 0   ChaosVehicleManager.cpp:137          <- Pipeline test (real VK1602)
Ensure: Tickable subsystem MassSignalSubsystem /Temp/Untitled_2 ... destroyed while still initialized
  then EXCEPTION_ACCESS_VIOLATION in CoreUObject                      <- Flow test
```
**`UGameInstance::Shutdown()` does NOT destroy the world.** It only drops the WorldContext, so the
world lives on until a later GC or engine exit, which tears it down out of order. Every fixture now
ends with `GEngine->DestroyWorldContext(World); World->DestroyWorld(false);`. A fixture that spawns
a Chaos vehicle also `Destroy()`s each `AWheeledVehiclePawn` FIRST, while its physics scene is still
alive, because `FChaosVehicleManager` holds weak pointers and `check()`s them on the way out.

**Check for a leak without waiting for a crash:** after `run_automation_tests`, every
`Bringing World /Temp/Untitled_N` line in the log must be followed by a `CleanupWorld for Untitled`.
A missing one is a leaked world. Verified after the fix: 4 of 4 cleaned up, 5 forced GCs, and a
graceful editor close with no crash dir and 0 ensures.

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

## 🌐 Cross-machine session hosted but the other PC can't travel to it (2026-09-11)

Reported symptom: host creates a session, a second PC on the same LAN sees it in the browser, but
`JoinSession` never results in a working connection - the client never lands on the host's map. Two
processes on the HOST machine (host + join) work every time. This is the tell, not a red herring:
Windows treats a connection back to your own machine's address as reachable no matter which adapter
that address nominally belongs to, so a same-machine test passes even when the advertised address is
wrong - only a genuinely different machine on the LAN exposes it.

### Root cause traced into the engine, not guessed
`UTSSessionSubsystem::JoinSession` (`Source/Tank_Sim_V2/Networking/TSSessionSubsystem.cpp`) calls
`Sessions->GetResolvedConnectString(SessionName, ConnectString)` then
`PC->ClientTravel(ConnectString, TRAVEL_Absolute)` - this project's OSS is `OnlineSubsystemNull`
(`[OnlineSubsystem] DefaultPlatformService=Null`), so that connect string is whatever address the
HOST embedded in its LAN broadcast reply at session-creation time, not anything the client itself
measures. Traced in the installed engine
(`Engine/Plugins/Online/OnlineSubsystemNull/Source/Private/OnlineSessionInterfaceNull.cpp:30`):
```cpp
void FOnlineSessionInfoNull::Init(const FOnlineSubsystemNull& Subsystem)
{
    HostAddr = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM)->GetLocalHostAddr(*GLog, bCanBindAll);
    ...
```
`GetLocalHostAddr` (`Engine/Source/Runtime/Sockets/Private/BSDSockets/SocketSubsystemBSD.cpp:537`)
first honours an explicit `-multihome=<ip>`, otherwise opens a UDP "connect" to the private address
`172.31.255.255:256` purely to ask Windows' routing table which local adapter it would use - a
common trick to find the "default route" NIC without actually sending a packet. **That probe
address is itself inside `172.16.0.0/12`** - the exact range Docker Desktop's default bridge, WSL2's
NAT network and Hyper-V's "Default Switch" occupy on a Windows dev machine. If any of those has
installed a *more specific* route touching that block, Windows' routing table hands the probe to the
virtual adapter instead of the real LAN NIC, and `GetResolvedConnectString` then advertises an
address that only exists inside that machine's own virtual network - reachable from itself, invisible
to anything else on the LAN. This is precisely the kind of dev machine most likely to be running this
project (Hyper-V is enabled on the machine this was fixed on: `vEthernet (Default Switch)` at
`172.28.176.0/20`), so treat it as the leading hypothesis on any Windows box with WSL2/Docker/Hyper-V
installed, not an edge case.

**Measured, not assumed - and it can look fine at the exact moment you check.** `Find-NetRoute
-RemoteIPAddress 172.31.255.255` on the machine this was fixed on resolved correctly to the real
Wi-Fi address, because that machine's specific Hyper-V subnet (`172.28.176.0/20`) happens not to
contain `172.31.255.255`. The failure is about whichever virtual adapter's subnet is active *at the
moment CreateSession runs*, which can differ by machine, by which containers/WSL distros are running,
and over time - a clean measurement right now does not retroactively prove the bug never fired during
an earlier test.

### The fix: detect it and self-correct via the same `-multihome` mechanism
`UTSSessionSubsystem::ApplyLanAddressWorkaroundIfNeeded()`, called once from `Initialize()` (so it
runs before any `CreateSession`/`JoinSession`, on every game instance - host and client both):
1. If `-multihome=` is already on the command line, do nothing - never fight an explicit override.
2. Otherwise call `GetLocalHostAddr()` exactly as the engine would, and check whether the result
   falls in `172.16.0.0/12` (the virtualization NAT ranges above) or `169.254.0.0/16` (APIPA - an
   adapter with no DHCP lease, i.e. no real address at all).
3. If it does, walk `GetLocalAdapterAddresses()` (already filtered by the engine to "up"
   Ethernet/Wi-Fi adapters) for the first address that ISN'T in those ranges, and append
   `-multihome=<that address>` to `FCommandLine` via `FCommandLine::Append` - `GetMultihomeAddress`
   re-parses the command line on every call rather than caching it at boot, so this takes effect
   for the very first `CreateSession`/`JoinSession` even though it runs deep into gameplay code, well
   after engine init.
4. If every "up" adapter looks virtual (or the default already looked fine), do nothing - fails safe
   to the pre-existing behaviour rather than guessing.

`-multihome` also governs the listen server's own bind address (`GetLocalBindAddresses()` in
`Engine/Source/Runtime/Sockets/Private/SocketSubsystem.cpp` checks it first, same as
`GetLocalHostAddr`), so the advertised address and the address the socket actually listens on always
agree - the fix can't advertise one IP while binding another.

**Always logged, override or not** (`LogTankSim`, tag `[Session] LAN address auto-detection`) - this
is the line to grep on both machines next time a cross-machine session fails. If the two logs show
different subnets, or either one shows `172.16-31.x.x` with no override reported, the address is the
problem. If both machines report a plausible, matching-subnet LAN address and it still doesn't work,
the address was never the problem - see the checklist below.

### If the address fix doesn't fully resolve it - the two causes code cannot fix
Neither of these can be verified from here (no second physical machine to test against), and neither
is something game code can reach into:
1. **Windows Firewall on the HOST**, separate from antivirus. A packaged, non-shipping `.exe` doesn't
   always get the "Windows Defender Firewall has blocked some features" prompt reliably (silently
   dismissed once, a `Public` network profile, or a previous "Block" click), and LAN *discovery* can
   still work over UDP broadcast/reply while the actual inbound game-port connection is blocked -
   which matches "session visible, travel fails" just as well as the address bug does. Check
   `Get-NetConnectionProfile` (must be `Private`, not `Public`, for that network), and add an explicit
   inbound rule for the packaged exe's game port (default 7777) if unsure:
   `netsh advfirewall firewall add rule name="Tank_Sim_V2" dir=in action=allow program="<path to
   packaged .exe>" protocol=UDP localport=7777`.
2. **Router AP/client isolation.** Common on home Wi-Fi "guest" networks and some mesh systems:
   broadcast/ARP traffic still gets relayed (so LAN discovery keeps working) while direct
   device-to-device unicast is blocked (so the join handshake never completes) - the exact same
   symptom split as cause 1, from the opposite end of the cable. Put both machines on the same wired
   switch or the router's main (non-isolated) SSID to rule this out.

Check both before re-opening the address investigation - they produce an identical symptom and
neither leaves a trace in this project's own logs.

## ⛔ The real cross-PC blocker: the host never became a SERVER (2026-09-11, packaged build)
First two-PC test of the packaged build: "I can't see any session", and "the host has no free-roam
pawn". Both are one bug, and it is NOT the address/firewall/router list above. The host logs said it:
after `ProcessServerTravel: .../WarZone?listen` there was **no** `Created socket for bind address:
0.0.0.0:7777`, the travel went through `/Temp/Untitled_1` (the seamless transition map), and the host
got `spawned ... crew pawn` instead of the host camera.

**Seamless travel ignores `?listen`.** `ATSGameMode` sets `bUseSeamlessTravel = true` (to carry crews
between maps), and the MENU uses that GameMode too, so `World->ServerTravel("WarZone?listen")` from
the standalone menu was seamless. Seamless travel keeps the world's existing net driver - a
standalone menu has none - so WarZone loaded **standalone**: no listen socket (nobody can ever join),
and `ShouldDesignateAsHost` returns false in `NM_Standalone`, so no host and no free camera.
**PIE never shows this**: Play in listen-server mode makes the menu world a server already. Only a
packaged/`-game` run exposes it. (A comment in `ATSGameMode`'s constructor claimed the first hop was
"non-seamless whatever this says" - wrong, now corrected.)

Fix in `UTSSessionSubsystem::HandleCreateSessionComplete`: when `GetNetMode() == NM_Standalone`, open
the map with `UGameplayStatics::OpenLevel(World, Map, true, "listen?LobbyCode=...")` (non-seamless,
honours `listen`); `ServerTravel` stays for hops made by an existing server.

Verified with two `-game` processes on one PC (host `MainMenu?TSAutoHost=1`, client
`MainMenu?TSAutoJoin=1`):
```
HOST    [Session] Host opening /Game/TankSimulation/Maps/WarZone?listen as a listen server (non-seamless)...
HOST    LogNet: Created socket for bind address: 0.0.0.0:7777
HOST    ATSGameMode::PostLogin '...EA57' netmode=2 local=yes -> host=YES      (netmode 0 before the fix)
HOST    ATSHostCameraPawn: host possessed the free-roam camera
CLIENT  [Session]   result: host='...EA57...' address=192.168.1.5:7777 code= players=1/12 ping=13ms
CLIENT  LogNet: Welcomed by server (Level: /Game/TankSimulation/Maps/WarZone, ...)
```

### Diagnostics added so the next two-PC test is readable from the logs alone
- **Every `[Session]` message is now also logged** (`LogTankSim`). They were screen-only, so the
  packaged logs from both PCs contained nothing about what the search or host did.
- Each search result logs `host / address / lobby code / players / ping`.
- `ATSGameMode::PostLogin` logs `netmode` (0 standalone, 1 dedicated, 2 listen, 3 client) and the
  host decision - `netmode=0` on a hosted map IS this bug.
- Test hooks (not Shipping): URL options `MainMenu?TSAutoHost=1` / `MainMenu?TSAutoJoin=1`, console
  commands `TSHost` / `TSJoinFirst`, and `UTSSessionSubsystem::FindAndJoinFirstSession(Attempts)`
  (searches every 2s until it finds one). Cross-PC: run the packaged exe with the map URL as the first
  argument, e.g. `Tank_Sim_V2.exe "/Game/TankSimulation/Maps/MainMenu?TSAutoJoin=1"`.

### ⚠ After the fix: the laptop still could not be FOUND - a corporate endpoint firewall (2026-09-11)
With the listen-server fix in, the laptop (`MGTECHLPT222`) hosted correctly (`host=YES`, socket on
7777, and its game owned UDP **14001**, the LAN beacon), and a **direct** join (`Tank_Sim_V2.exe
192.168.1.11`) worked - yet every search from the desktop found 0. Isolated by replaying the game's
own captured 32-byte LAN query at `192.168.1.11:14001` from Python: **no reply to unicast, subnet
broadcast or limited broadcast.** Windows Firewall was OFF on all profiles; the laptop runs **Check
Point Endpoint Security Firewall**, which lets 7777 through but drops inbound UDP 14001. Not
fixable in game code. `-multihome` (the forum fix for multi-adapter hosts) changed nothing here.

Options: host on the machine without the corporate firewall and search from the laptop (outbound
query, stateful reply); have IT allow inbound UDP 14001 + 7777 for `Tank_Sim_V2.exe`; or join by IP
(`open <ip>` in the console). `C:\Projects\Builds\LaptopNetDiag.bat` / `.ps1` (untracked) collects
adapters, profiles, firewall products, who owns 7777/14001, and the session log lines on a remote PC.

**Replaying a captured LAN query is the decisive test** for "host exists but search finds nothing":
bind UDP 14001 locally, let a searching game broadcast, capture the bytes, and send them unicast to
the host's IP:14001 - a reply means discovery is healthy and the broadcast path is at fault; silence
means something on the host drops 14001.

## ⛔ A joining client resolves the host's port as 0 (found 2026-09-11, same-machine repro)

Fixing the address above unblocked the connection attempt far enough to hit the NEXT bug, and it
reproduces on ONE machine with two instances - no second physical PC needed:
```
LogNet: Error: ... ConnectionTimeout ... RemoteAddr: 192.168.0.102:0 ...
```
The address is correct. The port is **0**, and that is not a race - it happens every time this
project creates a LAN session, because of exactly when `FOnlineSessionInfoNull::Init()` runs.

### Root cause, traced the same way as the address bug
`OnlineSessionInterfaceNull.cpp`, `Init()`:
```cpp
HostAddr = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM)->GetLocalHostAddr(*GLog, bCanBindAll);
...
HostAddr->SetPort(GetPortFromNetDriver(Subsystem.GetInstanceName()));   // <- the port comes from HERE
```
`GetPortFromNetDriver` (`OnlineSubsystemUtils.cpp`) looks up `GEngine->FindNamedNetDriver(World,
NAME_GameNetDriver)` for the CURRENT world and returns 0 if there isn't one. `Init()` itself is
called from `FOnlineSessionNull::CreateSession()`, **synchronously, before returning** -
`CreateSession()` is literally the call this project makes from `UTSSessionSubsystem::CreateSession`
while the host is still sitting on the MENU map. `ServerTravel("...?listen...")` only happens
afterwards, from the `OnCreateSessionComplete` delegate
(`UTSSessionSubsystem::HandleCreateSessionComplete`). So at the exact moment `Init()` runs, no
`GameNetDriver` exists for this world yet - `GetPortFromNetDriver` can't find one, returns 0, and
that 0 is what every LAN session this project ever creates advertises, permanently, not
intermittently.

**This was never exposed before now** because the address bug above always failed the connection
first. Nobody had gotten far enough to notice the port was also wrong until the address was fixed.

### The fix - client-side, not a host reorder
`UTSSessionSubsystem::FixUpUnresolvedPort()` (`TSSessionSubsystem.cpp`), called from
`HandleJoinSessionComplete` right after `GetResolvedConnectString`: if the resolved connect string's
port is 0 (or missing), replace it with `FURL::UrlConfig.DefaultPort` - a no-op otherwise. Safe
because this project **never** puts a custom `?Port=` on the travel URL (checked: `HostMapPath +
"?listen?LobbyCode=..."` only), so the listen server always ends up bound to that same default
regardless. Verified at runtime, not assumed - starting a direct `?listen` server on this exact
packaged build logs:
```
LogNet: Name:GameNetDriver Def:GameNetDriver IpNetDriver_... IpNetDriver listening on port 7777
```
matching the engine's compiled-in default (no `[URL] Port=` override anywhere in `Config/`).

**The real fix is reordering the host's create/travel sequence** so `CreateSession` (and therefore
`Init()`) only runs after `ServerTravel(...?listen...)` has actually taken effect and a
`GameNetDriver` exists - that would make the session advertise its real port from the start instead
of needing a client-side correction. Deliberately NOT done here: it changes session-creation timing
on both host and client, needs its own phase and its own test exactly like every other phase in this
file, and the client-side substitution already produces a correct connect string with a change small
enough to reason about completely. Revisit it as its own piece of work, not folded into either
LAN-connectivity patch.

### How to repro this one without a second machine
Two instances of the packaged build on the SAME box, through the real session-browser UI (not the
`TSAuto*` URL shortcuts - those bypass `CreateSession`/`JoinSession` entirely via a direct `?listen`
URL, so they never exercise this code path and will not show the bug): host in one, Find + Join in
the other. This is also how the address bug was originally reported, one message before this one -
"this was not even on different laptops, it was the same laptop with 2 different builds."

## ⛔ Packaged client could not drive - crew pawn read the PlayerState only via its controller (2026-09-15)

Report: in the packaged build the host free-roams fine but a client seated as Driver cannot move the
tank. PIE worked. **Reproduced in the user's own Shipping package on one machine** (host + client, joined
through the menu, host seats the client as Driver, hold W): the seat showed correctly and nothing moved.

### How it was isolated - every layer ruled out by a test, not by reading
| Test | Result | Rules out |
|---|---|---|
| Cooked **Development** build, direct connect, `TSDrive` | drove (gear 0-2, ~1500uu) | cooking, replication, server sim |
| Same, real W key via `keybd_event` | drove | the key -> IA_Drive layer |
| Same, real **menu host/join session** flow | drove | session/travel code |
| Shipping host, W held | free camera moved | key delivery to a Shipping window |
| **Development host + Shipping client** | host logged `Host assign role ... (ok)` then **nothing**: no `BP_SetDriveInput`, no `drive DENIED` | server side. The Shipping client never sent the RPC |

The Development client used the SAME cooked content as the Shipping package (staged with `-skipcook`), so
Blueprint bytecode - including the Development-Only nodes that do exist in `BP_TankController_Chaos` - was
not the difference. No Source/Config file was newer than the Shipping exe, so it was not stale code either.

### Root cause
`ATSCrewPawn` found its player with `GetController()->GetPlayerState()` everywhere. On a client the
controller's `PlayerState` pointer and the pawn's own `PlayerState` replicate **independently**. If both of
the pawn's triggers (`NotifyControllerChanged`, `OnRep_PlayerState`) run before the controller's pointer
lands, `RefreshCrewBinding` finds nobody and returns **without subscribing to `OnAssignmentChanged`** - and
nothing ever retries (`ATSTankPlayerController::OnRep_PlayerState` only refreshed its own UI). When the host
later seats the player, `IMC_Driver` is never added on that client, so W maps to nothing. The seat still
looks right because attachment replicates from the server. Timing-dependent, hence packaged-only.

### Fix
- `ATSCrewPawn::GetCrewPlayerState()` - controller's PlayerState, falling back to the pawn's own
  (`APawn` clears it on UnPossess, so a parked crew pawn still resolves to nobody). Used by
  `RefreshCrewBinding` and `ApplyRoleMappingContext_FromPlayerState`.
- `ATSTankPlayerController::OnRep_PlayerState` re-runs `RefreshCrewBinding` on the possessed crew pawn
  (now public). Idempotent, so the extra call is safe.

Verified: rebuilt **Shipping**, re-staged against the same cook, identical menu flow - the client's
periscope view moved forward and the tank drove into the host's view. One run; the unfixed build failed
2/2 in the same flow.

### Techniques worth reusing
- **Shipping has no logs, so mix configs:** a Development host (logs) with the Shipping client, or the
  reverse, splits "client never sent it" from "server dropped it" in one run.
- **Shipping ignores a map URL on the command line** - both instances land on MainMenu, so drive the menu.
- Window screenshots (`Graphics.CopyFromScreen` on the client rect) + `SetCursorPos`/`mouse_event` clicks +
  `keybd_event` keys drive a Shipping build unattended. Watch for buttons that move when a list row appears
  (Join First Result drops from y=60 to y=71 once a session is listed).
- **Any pawn-side lookup of the player's state must not depend only on the controller's pointer.**

---

## 🎙 Voice: crew intercom and command net (2026-09-16)

Feature work, like the multiplayer and VR sections above: own branch (`voice-communication-system`),
own commits, own test. Nothing here is port repair.

### The model — one function decides everything
`UTSVoiceRouterSubsystem::CanHear(Listener, Speaker)` is the whole design. Every other piece is
plumbing around it.

| Speaker | Listener | Heard when |
|---|---|---|
| Driver / Gunner | same-team crew | always. Open mic, no channel UI, no key to hold |
| Commander on **Crew** | same-team crew | always - they are the third voice in the tank |
| Commander on **Command** | the host | always, *regardless of the host's selection* |
| Host | a Commander | only when that Commander's **team** is in the host's selection |
| Commander | another Commander | **never**, in either direction |

`ETSVoiceChannel` is `None / Crew / Command`. Only the Commander gets a choice; the Driver and
Gunner are pinned to Crew and the host to Command. `IsChannelAllowedFor` is checked **on the
server** before any request is honoured - a Server RPC's `HasAuthority()` is trivially true, so a
greyed-out button is not a security boundary.

**Three asymmetries that look like bugs and are not:**
- **`CanHear(A,B)` and `CanHear(B,A)` can differ.** That is how a radio net with a broadcasting
  controller behaves, and it is deliberate.
- **A Commander sitting on CREW still hears the host.** The channel selector says where the
  Commander *transmits* and whether they hear the intercom; it is not a way to tune the host out.
  Without this the host's multi-select would be pointing at people who may not be listening, and
  "the host needs to talk to all the teams' commanders" would not hold.
- **The host hears a Commander who is not selected.** The selection governs the host's own outgoing
  audio only. A Commander calling for orders that the host is silently not receiving is
  indistinguishable from a broken microphone.

"If the Commander is talking to the host, the Driver and Gunner talk to each other" needs **no
special case** - it falls out of the Commander leaving the intercom. That is the reason the model is
shaped this way rather than as a set of mute rules.

### ⛔ THE ONE THAT WILL COST YOU A DAY - `UpdateGameplayMuteList` is never called by the engine
`UNetConnection::ShouldReplicateVoicePacketFrom` (`NetConnection.cpp:5387`) refuses to forward ANY
voice packet until `PlayerController->MuteList.bHasVoiceHandshakeCompleted` is true on the
**receiving** connection. The only thing in the engine that sets it is
`AGameModeBase::UpdateGameplayMuteList`, and **nothing in the engine calls that** - grep it: the
function exists and has zero callers. The game is expected to call it, and a project that never
does gets completely silent voice with no error, no warning and no log line anywhere.

`ATSGameMode::PostLogin` now calls it for every arrival. If voice ever goes silent across the board,
check that line before checking anything else.

### ⛔ THE HOST WENT PERMANENTLY DEAF - a local listener must NOT use the gameplay mute list (2026-09-16)
Reported as "the host is able to talk to the commander but the commander is not able to talk to the
host". Structural, and exactly one-directional.

**The log names it in one line** - the host muted the other player once, and never unmuted them:
```
06.25.58  Muting remote talker (DESKTOP-...-65199D5C...)     <- the crew player, muted for the host
          ...and NO "Unmuting remote talker (...65199D5C...)" anywhere in the session, ever
06.26.45  Unmuting remote talker (DESKTOP-...-C9A2EF75...)   <- the HOST, unmuted fine on the client
```
Note the timestamp: the mute landed at 06.25.58, **before that player had even been given a seat**.
An unassigned player is correctly inaudible - but from that moment the host could never hear them
again, whatever seat or channel they took.

### Why it only broke one direction
`GameplayMutePlayer` calls `ClientMutePlayer` on a transition. On a **local** PlayerController that
Client RPC executes **in-process**, and `ClientMutePlayer_Implementation` adds
`EVoiceBlockReasons::Muted` to *the very same* `FPlayerMuteList` the router just wrote `Gameplay`
into. Flags become `Gameplay|Muted`. Then:
```cpp
// FPlayerMuteList::GameplayUnmutePlayer
if (RemoveVoiceBlockReason(UnmuteId, Gameplay))   // old=Gameplay|Muted, new=Muted
{                                                  // new still has a client-visible reason
    OwningPC->ClientUnmutePlayer(UnmuteId);        // -> returns FALSE, so this NEVER RUNS
}
```
and `ClientUnmutePlayer` is the only thing that clears `Muted`. **Deadlock: the host can mute
somebody once and can never unmute them again.**

On a REMOTE listener the same two writes land on two DIFFERENT objects - `Gameplay` on the server's
copy, `Muted` on the client's own - so the server-side transition logic stays clean. That is the
whole asymmetry: host -> commander worked perfectly, commander -> host never did.

### The fix: for a LOCAL listener, drive the voice interface directly
`UTSVoiceRouterSubsystem::ApplyLocalListenerDecision` takes over when
`ListenerController->IsLocalController()`, calling
`UOnlineEngineInterface::MuteRemoteTalker` / `UnmuteRemoteTalker` and tracking the transition itself.

This is not a workaround, it is the correct layer. The gameplay mute list is read by
`UNetConnection::ShouldReplicateVoicePacketFrom`, and **a listen server holds no NetConnection to
itself** - so for the host that list gates nothing at all. What actually gates local playback is
`FOnlineVoiceImpl::MuteList`, checked in `SerializeRemotePacket`. That is what the host must write.

Two details that matter:
- **Track the transition yourself.** `MuteRemoteTalker` / `UnmuteRemoteTalker` log at Log level on
  EVERY call, not just on a change - re-asserting each rebuild would print two lines per pair twice
  a second for the whole match.
- **Only RECORD a mute the engine actually accepted.** It refuses for a talker it has not registered,
  and caching a mute that never applied would suppress the retry and leave that player audible.

### ⚠ The engine's mute layer is INERT without an online session - and fails OPEN
`MuteRemoteTalker`, `UnmuteRemoteTalker` and `RegisterRemoteTalker` all begin with
`if (SessionInt && SessionInt->GetNumSessions() > 0 && VoiceEngine.IsValid())`. A direct
`?listen` / `open <ip>` connect creates **no session**, so none of them do anything and the host
hears everyone regardless of channel. It used to be completely silent; the router now says so once
per player:
```
[Voice] the voice interface would not mute 'X' yet, so the host can still hear them. ... Persistent
means no online session is active on this host, which a direct ?listen or 'open <ip>' connect never
creates.
```
**Consequence for testing:** the standard two-`-game`-process harness cannot exercise voice routing,
because neither side has a session. Host through the MENU instead - see below.

### The unattended voice test (this is what proved the fix)
`TSAutoVoiceChannel=<crew|host|toggle>` and `TSAutoVoiceTalk=<seconds>` were added to the `TSAuto*`
family for this. The host must go through the menu so a session exists; the client can connect
directly, because only the HOST's voice interface is under test.
```bash
# HOST - via the menu, so CreateSession runs and remote talkers can be registered
"...\UnrealEditor.exe" "<uproject>" "/Game/TankSimulation/Maps/MainMenu?TSAutoHost=1" -game -nohmd ...

# CLIENT - direct connect keeps the TSAuto options, which a menu join would lose
"...\UnrealEditor.exe" "<uproject>" "127.0.0.1?TSAutoTeam=A?TSAutoRole=Commander?TSAutoVoiceChannel=host?TSAutoStart=1" -game -nohmd ...
```
Then `grep -a "\[Voice\]\|remote talker" <host log>`. The passing signature - the last two lines
are the ones that did not exist before the fix:
```
[761] Muting remote talker (...401A...)
[761] [Voice] host can no longer hear 'DESKTOP-...-401A' (OFF net).
[801] [Voice] '...401A' moved to the CREW net to match their seat (Commander).
[805] [Voice] '...401A' (Commander) is now on the HOST net.
[805] Unmuting remote talker (...401A...)
[805] [Voice] host can now HEAR 'DESKTOP-...-401A' (HOST net).
```
0 errors and 0 `Accessed None` on both processes.

**`TankSim.Voice.*` cannot catch this class of bug** - the matrix was right the whole time; the fault
was entirely in how the decision was pushed into the engine. Read that as a limit of those tests,
not as coverage.

### How routing is actually enforced - and why it is not a client-side mixer
The server decides, per receiving connection, whether a speaker's packets are forwarded at all:
```
UNetConnection::ShouldReplicateVoicePacketFrom(Sender)
  -> PlayerController->IsPlayerMuted(Sender)
  -> FPlayerMuteList::VoicePacketFilterMap        <- written by GameplayMutePlayer / GameplayUnmutePlayer
```
`UTSVoiceRouterSubsystem::RebuildRouting` walks every (listener, speaker) pair and asserts that bit.
**A modified client cannot make itself heard on a net the server has not put it on, because the
packets never leave the server.** Compare a client-side mixer, where everyone receives everything
and is merely asked politely not to play it.

Two engine details that make this cheap:
- `AddVoiceBlockReason` / `RemoveVoiceBlockReason` only act on a *transition*, so re-asserting a
  state already held is free. The rebuild therefore needs no delta tracking of its own.
- The **Gameplay** reason is a separate flag from the plain mute reason, so routing never clobbers a
  mute a player set by hand, and a player un-muting somebody by hand cannot re-open a net the server
  closed.

Rebuilds are driven by a 0.1s maintenance timer: dirty-flag coalescing for the burst of changes that
follows an assignment, plus a 0.5s safety-net rebuild so correctness does **not** depend on having
hooked every mutation site. 12 players is 132 pairs of a map lookup twice a second - measurably
nothing, and far more robust than trying to catch every path that can change a seat.

### Config - BOTH keys are required
```ini
[OnlineSubsystem]
bHasVoiceEnabled=True      ; without this FOnlineVoiceImpl never creates a voice interface
MaxLocalTalkers=1
MaxRemoteTalkers=16
[Voice]
bEnabled=True              ; the capture/encode MODULE - a separate switch
```
Miss either and every microphone gate is inert. The channel model, the routing and the entire UI
still work - they are simply driving silence. `TSVoiceStatus` prints which of the two layers is
present, because "the lamps light but nobody can hear me" and "the lamps do not light" are
completely different faults and are otherwise indistinguishable.

### Why the engine's VoIP and not `IVoiceChat`
`UTSVoiceSubsystem` already wrapped `IVoiceChat` and had been logging *"no IVoiceChat implementation
is loaded - voice will be a no-op"* since the framework scaffold. That path needs a hosted backend
(EOS Voice Chat: product ID, client credentials, an online service). This project ships on
**OnlineSubsystemNull over LAN**, so it would never have carried a byte.

The engine's own VoIP rides the game NetDriver, which this project already has and already depends
on. That path is now transport 1. **The `IVoiceChat` wrapper is kept intact, not deleted** - adopting
a hosted backend later should be a configuration job, not a port. Note that it would move routing
INTO the backend's channels and the gameplay mute list would stop being the thing that decides who
hears whom.

### Transmit state is GAMEPLAY state, not a probe of the audio engine
`ATSTankPlayerState::bVoiceTransmitting` is replicated and is what every TX/RX lamp reads. It is
derived on the owning client (only that machine can know whether a key is held or a microphone has
sound in it), reported up, and held by the server.

This is what makes the whole UI demonstrable and testable **with no audio backend at all**, and it
is why `TankSim.Voice.*` can assert on the model without a microphone.

**The report reuses the drive-input pattern verbatim, and must**: Unreliable RPC, refreshed every
0.25s while held, cleared by a **server-side dead-man timeout** at 0.75s. A terminal release on an
Unreliable channel that is dropped would otherwise leave a lamp lit and a microphone open for the
rest of the match. Making the RPC Reliable is the wrong fix - a reliable stop can still be overtaken
by a late unreliable non-zero packet and re-latch. Same reasoning as
`UTSTankControlComponent::DriveInputTimeoutSeconds`.

### ⚠ Open mic without a voice backend reports nothing - by construction
A Driver's lamp must not be lit from the moment they sit down until they leave; that tells nobody
anything, and it would leave the Commander's "your crew is talking" symbol permanently on. So an
open-mic seat reports transmit only while the backend's **voice-activity detection**
(`IOnlineVoice::OnPlayerTalkingStateChanged`) says sound is actually arriving.

With no backend that delegate never fires, so **open-mic seats report nothing**. That is a real
limitation, not a design choice. Push-to-talk is therefore left available to *every* seat as a
manual override, which is what makes the whole chain demonstrable before voice hardware is in the
picture. Hold **V** (`PushToTalkKey`), or use `TSVoiceTalk <seconds>` from an unattended process.

### The UI
| Widget | Who sees it | What it shows |
|---|---|---|
| `UTSVoiceChannelPanelWidget` | Commander | CREW / HOST rows, each with TX + RX lamps |
| `UTSHostVoicePanelWidget` | host | one selectable row per team commander, ALL / NONE, per-row RX |
| `UTSVoiceIndicatorWidget` | both | the lamps themselves |

The Commander's panel is **inside `UTSCommanderScreenWidget`**, under the attitude dial - that screen
is already where the Commander is looking, and a channel selector they have to look away to find is
one they will not use mid-contact. All three are built entirely in C++, so there is no WBP asset to
author; a Blueprint subclass that provides its own tree still wins, and the panels bind by class.

The host's panel deliberately says which net each commander is currently sitting on, because a
commander on CREW will still *hear* the host but is listening to their tank and may not answer at
once. That is worth knowing before wondering why.

### ⚠ A VR Commander gets no voice panel - same rule as the Commander screen
The Commander panel lives inside `UTSCommanderScreenWidget`, and `RefreshCommanderScreen` already
skips that whole screen for a non-host player with a headset, because a screen-space widget renders
plastered across a headset view. So a VR Commander can still be *routed* correctly and can still
switch nets with `TSVoiceChannel` or a Blueprint call - they simply have no lamps to look at.

That is the existing, documented VR gap widening by one panel, not a new one. The fix is the same
one already owed for the radar and attitude dial: a world-space panel in the turret. The host is
never in VR by design, so the host panel is unaffected.

### ⚠ A paint-only UUserWidget has ZERO desired size
`UTSVoiceIndicatorWidget` draws in `NativePaint` and builds no widget tree, so it collapses to
nothing inside a box. Its parents wrap it in a `USizeBox` with explicit overrides. Putting that in
the parent is correct - how big a lamp should be is a layout question - but it is invisible when
forgotten: no error, just a row with no lamps. `NativePaint` early-outs on a degenerate rect so the
failure is "nothing drawn" rather than a smear.

### ⚠ The lamps do not tick themselves; the panels do not accumulate time
Both panels' `RefreshPanel()` is **idempotent** and takes its pulse from `GetRealTimeSeconds()`
rather than an accumulated delta. That is load-bearing: `UTSCommanderScreenWidget` drives its panels
explicitly (one clock, explicit ordering) AND the panel ticks itself when used standalone, so it is
refreshed twice in a frame. With an accumulator that would double the pulse rate; with a clock it
changes nothing. It also sidesteps the still-open question in this file about whether a nested
`UUserWidget` is reliably ticked.

### ⚠ `Slot` again, and a lambda trap
- `if (UHorizontalBoxSlot* Slot = ...)` is a hard error - `UWidget::Slot`. Use `BoxSlot`. This is the
  same list as `Role`, `Mesh`, `PI`.
- A row-building lambda taking `UButton*&` **will not bind** to a `TObjectPtr<UButton>` member. Take
  `TObjectPtr<UButton>&`.

### Console commands (not Shipping)
```
TSVoiceChannel <crew|host|toggle>    Commander only - the server refuses anyone else
TSVoiceTarget  <A|B|C|D|all|none>    host only, toggles one team or sets the whole selection
TSVoiceTalk    <seconds>             keys the microphone for a fixed time, for unattended runs
TSVoiceStatus                        both transport layers, this seat, and the whole roster
```

### Tests
```
editor_query run_automation_tests  {"prefix": "TankSim.Voice"}
```
`TankSim.Voice.Routing` covers the matrix exhaustively (including the headline
"Driver and Gunner keep talking while the Commander is on the host net", the cross-team seal, and the
no-commander-to-commander-leak rule). `TankSim.Voice.ChannelPolicy` covers the seat policy, and
asserts the invariant that every seat's **resting** channel is one that seat is **allowed** to hold -
without it `EnforceChannelPolicy` would fight itself every maintenance tick.

Both are pure static functions of plain data, which is exactly why `FTSVoiceParticipant` is a
flattened snapshot rather than the rules walking live actors: no world, no NetDriver, no microphone.

### ⬜ STILL OWED A HUMAN TEST - nothing here has carried real audio
Every layer above the audio device is verified; **no sound has been through this system.** A green
test run must not be read as "voice works". What is owed:
1. Two machines (or two `-game` processes), real microphones. Host + a Commander + a Driver + a
   Gunner is the minimum that exercises every rule.
2. Commander on CREW: crew hear each other, all three ways.
3. Commander switches to HOST: Driver and Gunner still hear each other, neither hears the Commander,
   and the Commander's CREW lamp still lights when they talk.
4. Host selects one commander, then two: only the selected ones hear him.
5. A commander on CREW that the host has selected still hears the host.
6. Kill the client mid-transmission: the server's lamp clears within `TransmitTimeoutSeconds`.

The pawn changes add `UPROPERTY`s and several new `UCLASS`es, so **Live Coding cannot carry them** -
close the editor and rebuild before testing.

## 🔒 Team privacy — a client is only sent its own team's PlayerStates (2026-09-24)

`ATSTankPlayerState::IsNetRelevantFor` restricts which PlayerStates replicate to each connection
(`CanPlayerSeePlayer`, tested by `TankSim.Net.TeamPrivacy`): yourself, your teammates, and the
host. The host's connection gets everyone. An unassigned player gets only themselves and the host.
Other teams' players are never sent, so `GameState->PlayerArray` on a client holds only those.
`bReplicateOnlyToTeammates` (default on) turns it off.

Consequences worth knowing before building client-side features:
- **A PlayerState pointer to another team's player resolves to null on a client.** That covers
  `UTSTankCrewComponent`'s occupant pointers on other teams' tanks and `APawn::PlayerState` on
  their crew pawns. Anything client-side that needs to know about other teams must get it from
  server-built data (the way the radar gets `FTSCommanderIntel`), not by walking PlayerStates.
- **After a team change, the old channel stays open for `RelevantTimeout` (5s by default).** During
  that window a former teammate's PlayerState is still present, with their NEW team on it. UI must
  therefore filter by team as well; `UTSRoleDebugWidget` does. `RefreshTeamRelevancy` forces a net
  update on every PlayerState so new teammates appear at once rather than at the 1Hz PlayerState rate.
- Voice is unaffected. Every audible pair is either same-team or involves the host, and the host's
  PlayerState is relevant to everyone.
- Legacy NetDriver only. The project does not enable Iris, which ignores `IsNetRelevantFor`. If
  Iris is ever turned on, this has to move to an Iris net-object filter.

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

NOTE: the project was renamed - it is `VAGANAM.uproject`, targets `VAGANAMEditor` / `VAGANAM`, log
`Saved/Logs/VAGANAM.log`. Commands above that name `Tank_Sim_V2.uproject` need that substitution.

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

## 🎨 T-90 interior is SK_T90_Crew, with its own AnimBP (2026-12-15)
`BP_T90_Controller_Chaos.Tank_SkeletalMesh` (SCS root, under the native `VehicleMesh`) uses
`/Game/TankSimulation/Mesh/Tank_interior/SK_T90_Crew` + **`ABP_T90_Crew_Interior`** (same folder). It briefly
used the VK1602's `Tank_Interior_Baked`; the user replaced that the same day. NoCollision,
`AlwaysTickPoseAndRefreshBones`, update-rate optimisations off.

**Different skeleton from the VK** (`SK_T90_Crew_Skeleton`, 6 bones, every bone rolled 90 in component space):
`Root`, `Turret` (0,55,3.5), `SM_Driver_Port/Starboard_Handle` (+-30.6,-163.41,12.57),
`SM_Driver_Port/Starboard_Foot_Pad` (+-12.1,-192.66,8.19). The driver bay is at mesh **-Y**, so the component
has **yaw +90** (mesh -Y -> tank +X, mesh +X -> tank right). Port = left, starboard = right.

- **Placement:** relative (51.78, 0, 60), yaw 90. X puts the `Turret` bone exactly over the hull `turret` bone
  (-3.22, 0) - measured 0.001cm XY error - so the basket, the Gunner and the Commander share one yaw axis.
  Z 60 sets the floor (45.4) on the hull belly plate (~40). Bounds sit inside the hull on every axis.
- **ABP_T90_Crew_Interior** reads only `ATSTankControllerBase` accessors (Update Animation -> Try Get Pawn
  Owner -> Cast):
  | Bone | Node | Driven by |
  |---|---|---|
  | `Turret` | Additive, Component space, Rotation pin | `GetInteriorTurretRotation` |
  | `SM_Driver_Port_Handle` | Additive, Component, Rotation (0,0,**+25**), Alpha pin | `GetInteriorLeftLeverAlpha` |
  | `SM_Driver_Starboard_Handle` | same | `GetInteriorRightLeverAlpha` |
  | `SM_Driver_Port_Foot_Pad` (brake) | Additive, Component, Rotation (0,0,**-20**), Alpha | `GetInteriorBrakeAlpha` |
  | `SM_Driver_Starboard_Foot_Pad` (gas) | same | `GetInteriorThrottleAlpha` |
  Full travel is the node's **Rotation PIN default**. The pin is exposed, so the node's own Rotation property
  is ignored; edit the pin. Roll +25 tips a handle top back toward the driver, roll -20 tips a pad forward.
  The signs come from the bone axes, not a visual check. The VK pose accessors (`GetInteriorGasPedalRotation` etc.)
  are NOT used: they are VK bone-space absolutes.
- **GunnerSeat:** the BeginPlay attach node now attaches to `Tank_SkeletalMesh` socket **`Turret`** with
  **KeepWorld** (it snapped to the VK's `b_UpperSocket`, which this mesh does not have).
- **Crew stations** (scene components under `Tank_SkeletalMesh`, socket `Turret`, so they traverse with the
  basket). These are the names `ATSCrewPawn` looks for first:
  | Component | Mesh-space eye point | Taken from |
  |---|---|---|
  | `GunnerScene` | (-51, 40, 112), facing mesh -Y | gunner seat centreline, 8cm behind the sight eyepieces (y 31-32, z 111) |
  | `CommanderScoopScene` | (51, 38, 112), facing mesh -Y | behind the twin-eyepiece sight (glass centre x 51) |
  | `CommanderScreenScene` | (51, 45, 109), pitch -21 | looking down at `SM_Commander_Lower_Display` (51, 24, 101) |
  Positions come from the `.blend`, which keeps every part as its own object: Blender (x, y, z) m ->
  `SK_T90_Crew` mesh (x, -y, z) * 100. The FBX is one merged mesh and has no per-part data. Read it headless:
  `blender.exe -b --disable-autoexec T90_Crew_Rig.blend --python <script>` (Steam install). The relative values are
  in the Turret bone's space (roll 90), so they look odd in the Details panel. Verified 0.000cm in mesh space.
  Still needed: no T-90 `DriverSeat` (it is inherited, so it has to be set by hand), no screens or scene captures,
  and no `CommanderScreen` widget component.
- ⚠ **The interior's transform was changed after it was first placed:** it is now (18.75, 0, 72.99), scale
  **0.515**, saved 12:32 on 2026-12-15 by someone other than this session. The stations ride the bone, so they
  scale with it. At 0.515 a human-sized VR crew sits in a half-size cabin.
- ⚠ **`BP_VK1602Leopard_Controller_Chaos` was also edited to use `SK_T90_Crew`** (scale 0.644, still running
  `ABP_VK1602Leopard_Interior`, whose bones this mesh lacks). That breaks `TankSim.VR.ManualDriving.Pipeline` and
  `.Feedback`, which spawn the VK and need `LeverHandle_L/R`. It was not committed by this session.
- ⬜ **No `LeverHandle_L/R` sockets** on `SK_T90_Crew_Skeleton`, so VR Manual-mode lever grabs find nothing on
  the T-90. Measured handle-top centroids (mesh space, for `add_socket` on the handle bones):
  port (-30.6,-174.78,55.27), starboard (30.6,-174.78,55.27). `LeverPullAxisLocal` / `LeverPullDistance`
  are VK-tuned too.
- Verified statically (spawned in the editor world, no PIE): both BPs `UpToDate` 0/0, `TankSim.*` 13/13.
  **Owed a runtime look:** the basket traverses with the gun, the levers and pads move the right way, and
  nothing clips.
