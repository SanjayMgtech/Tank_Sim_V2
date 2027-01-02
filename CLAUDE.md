# VAGANAM (Tank_Sim_V2) - project notes

Multi-crew tank simulator (UE 5.7): VR and desktop crews, LAN sessions, voice, AI tanks. It began as a
Blueprint -> C++ port of the tank controller; attempt 1 failed, and the rules below are why it went right the
second time. They apply to ALL work in this repo.

NOTE: the project was renamed - it is `VAGANAM.uproject`, targets `VAGANAMEditor` / `VAGANAM`, log
`Saved/Logs/VAGANAM.log`. Commands above that name `Tank_Sim_V2.uproject` need that substitution.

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
| ~~Run PIE as Listen Server with 2 players~~ **NO LONGER HUMAN-ONLY** | `run_pie_smoke` still reaches one PIE world, but two `-game` processes give a real listen server + client that a script can drive end to end. See [docs/claude/testing.md](docs/claude/testing.md). A human is still needed to JUDGE SMOOTHNESS - logs cannot see jitter. |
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
  turret ones were deleted outright instead — see *DEAD CODE REMOVED* in [docs/claude/bp-port.md](docs/claude/bp-port.md).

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

## 7. Useful Paths

- Master BP: `/Game/YI_TankCollection/Blueprint/Master/Controller/BP_TankController_Chaos`
- Per-tank BPs: `/Game/YI_TankCollection/Blueprint/<Tank>/Controller/BP_<Tank>_Controller_Chaos`
- AnimBPs: `ABP_Chaos_<Tank>` (main), `ABP_PP_<Tank>` (post-process)
- Wheel BP: `/Game/YI_TankCollection/Blueprint/<Tank>/Controller/BP_TankWheel_Chaos_<Tank>`
- Inputs: `/Game/YI_TankCollection/Inputs/`
- Attempt-1 reference (do not build): `CPP_Port_WIP_DO_NOT_USE_YET/Attempt1_Reference/`
- Pre-reparent BP backups: `CPP_Port_WIP_DO_NOT_USE_YET/PreReparentBackup/`

---

## Topic notes - read the one for the area you are touching

This file holds only what applies everywhere. Detailed notes live in `docs/claude/`. Each source folder has
a small `CLAUDE.md` that imports its topic notes, so they load when you work there - but Blueprint, asset
and map work goes through MCP and loads none of them: read the matching file first.

| Area | File | Read before |
|---|---|---|
| Blueprint -> C++ port | [docs/claude/bp-port.md](docs/claude/bp-port.md) | moving any BP variable/function onto `ATSTankControllerBase`; touching per-tank overrides |
| Game framework / match flow | [docs/claude/framework-flow.md](docs/claude/framework-flow.md) | GameMode, host/team/role assignment, tank spawn, spawn points, firing, team privacy |
| Multiplayer + turret replication | [docs/claude/multiplayer-turret.md](docs/claude/multiplayer-turret.md) | anything replicated or RPC-based; the turret aim path; HUD guards |
| **Tank interior + crew** (index) | [docs/claude/interior/README.md](docs/claude/interior/README.md) | seats, stations, interior meshes/AnimBPs, driver levers and pedals, VR hands, role inputs, Chaos input flag, tank water - small linked files, start at the index |
| VR modes + input | [docs/claude/vr.md](docs/claude/vr.md) | any VR pawn, play mode, XR binding, IMC/Input Action, VR menus |
| Testing | [docs/claude/testing.md](docs/claude/testing.md) | writing/running `TankSim.*` tests or two-process listen-server runs |
| LAN sessions / cross-PC | [docs/claude/networking-sessions.md](docs/claude/networking-sessions.md) | session create/find/join, packaged multi-PC problems |
| Commander screen | [docs/claude/commander-screen.md](docs/claude/commander-screen.md) | radar, attitude dial, vision modes |
| Voice | [docs/claude/voice.md](docs/claude/voice.md) | voice routing, channels, voice UI |
| AI tanks | [docs/claude/ai-tanks.md](docs/claude/ai-tanks.md) | `UTSTankAIComponent`, `ATSAITankSpawner`, AI console commands |
| T-72M1 | [docs/claude/t72.md](docs/claude/t72.md) | the T-72 tank: assets, values, credit, what is tested |
| Steering wheel (Logitech G29) | [docs/claude/wheel-g29.md](docs/claude/wheel-g29.md) | wheel and pedal input, testing it without a wheel |
| Bass shaker | [docs/claude/bass-shaker.md](docs/claude/bass-shaker.md) | seat vibration: hooking it up, `TSShaker`, what shakes and why |
| Demo videos | [docs/claude/demo-video.md](docs/claude/demo-video.md) | filming, editing or sending a video of the tank (only when the user asks for one) |
| Login and user accounts | [docs/claude/accounts.md](docs/claude/accounts.md) | the login screen, trainee / instructor rights, who may host |
| Sky, weather, environment panel | [docs/claude/environment.md](docs/claude/environment.md) | Ultra Dynamic Sky/Weather, the host ENVIRONMENT panel, `UTSEnvironmentComponent` |
| Sumerpur terrain, ground and water effect on tanks | [docs/claude/terrain.md](docs/claude/terrain.md) | the Sumerpur map, ground surfaces, water drag, rebuilding or importing terrain |
| Destructible buildings | [docs/claude/destruction.md](docs/claude/destruction.md) | houses breaking under fire, Geometry Collections, remaking a fractured house |
| **UI look (all widgets)** | [docs/claude/ui-style.md](docs/claude/ui-style.md) | building or changing ANY widget or panel - everything follows the CREW ASSIGNMENT console look |

Add new notes to the topic file they belong to (or a new file + a row here), not to this file.
