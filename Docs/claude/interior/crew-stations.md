# Crew seats, stations and station views

Index: [README.md](README.md). Per-tank positions: [t90.md](t90.md), [vk1602.md](vk1602.md). Input: [crew-input.md](crew-input.md).

## Seats and stations are named scene components (RULE 8)
`ATSCrewPawn` looks components up by name on the assigned tank and attaches there (placement = Blueprint data):
| Role | Tried first | Fallback |
|---|---|---|
| Driver | `DriverSeat` | - |
| Gunner | `GunnerScene` | `GunnerSeat` |
| Commander | `CommanderScoopScene` / `CommanderScreenScene` (switched with C, the VR button or the screen button; `ETSCommanderStation`) | `CommanderSeat` |
- The master BP's `DriverSeat` / `GunnerSeat` / `CommanderSeat` sit on the hull; master defaults are (88,-41,106),
  (20,29,147), (-30,23,144), taken from the VK demo level's per-instance overrides. Measure against the **interior**
  mesh, never the hull bounds, or seats land in armour.
- Gunner and Commander must traverse with the turret. `ATSTankControllerBase::AttachTurretCrewSeats()` attaches every
  name in `TurretMountedSeatComponents` (Gunner + Commander seats) to `TurretSocketName` (`turret`) at BeginPlay with
  **KeepWorld**, so designers still place them in hull space. Through MCP a seat cannot be parented to the native
  `VehicleMesh` (`New parent component not found`). The newer `*Scene` stations are parented to the interior's turret
  bone in the Blueprint instead, which does the same job.
- Any scene component (a capture, say) rides the turret if its name is added to `TurretMountedSeatComponents`.
- An actor's name is not its class: the VK demo level's tank is named `BP_PZV_Controller_Chaos_C_2`.

## Crew-only interior (real-size interiors, 2026-12-21)
A real-size interior is bigger than its hull. `ATSTankControllerBase::CrewOnlyInteriorComponents` (per tank BP; EMPTY =
off, the old always-visible behaviour) names the interior components; everything attached below them counts too
(`IsInteriorComponent`, tested by `TankSim.Interior.CrewOnlyClassify`). A 0.25 s timer on every machine decides:
- local player's `AssignedTank` is this tank -> interior visible (`SetVisibility`, local, not replicated) and every other
  primitive of the tank added to that player controller's `HiddenPrimitiveComponents` (+ `bCastHiddenShadow`);
- otherwise -> interior hidden. AI tanks, other teams' tanks and the host's view never show it.
`HiddenPrimitiveComponents` affects ONLY the player's own view: sight / periscope scene captures still draw the hull, and
so does the shadow pass. Log: `[Interior] <tank>: local crew=yes - interior shown (5 parts), hull hidden from own view: 28`.
Only the T-90 uses it (`Tank_SkeletalMesh`, `DriverScreen`). ⚠ Components added at runtime AFTER the switch (e.g. rebuilt
track instances) are not hidden until the next switch. ⬜ Turning out of a hatch would need the hull back while outside.

## Interior mesh tick order
`SyncInteriorMeshTickToPawn()` makes every non-root skeletal mesh tick after the pawn (`AddTickPrerequisiteActor`), so
the interior AnimBP reads this frame's `TurretsRot`, not last frame's. The root is skipped (it carries the physics).
Logs prove the order; whether the lag is visually gone needs a human.

## Station view captures - the cost contract
A `SceneCaptureComponent2D` is close to a whole extra render. As authored, every capture on every tank ran every frame on
every machine, and `RT_Gunner` was 2000x2000. `ATSTankControllerBase` now owns the policy (`CrewViewCaptureComponents`):
- All captures off at BeginPlay; one switched on only for the seat the local player holds on their own tank
  (`GetLocalCrewRoleOnThisTank()`), driven manually at `CrewViewCaptureHz` (30) from `Tick` after `Super::Tick`.
- **That gating is also correctness:** the render targets are shared assets, so two tanks capturing into `RT_Gunner`
  would overwrite each other. If two tanks ever must capture at once, the targets have to become per-instance.
- ⚠ A capture with no `TextureTarget` still renders (and the screen stays black). Check it before blaming the material.
- Cost levers, biggest first: RT resolution, live capture count, `CrewViewCaptureHz`, show flags
  (`bApplyCrewViewPerformanceDefaults`). Untested: `PRM_RenderScenePrimitives` instead of `PRM_LegacySceneCapture`.
- **A capture never sees its own tank** (2026-12-17): `HideOwnTankFromCapture` hides the tank and everything attached to it,
  by actor INSTANCE (by mesh would hide every T-90). Removes only what it added. Side effect: no own barrel in the sight.
- Near clip plane is 0.1 cm project-wide, for close station views.

## ⛔ Never aim with the head from a seat the aim rotates
The VR gunner's turret spun: the seat rides the turret, so looking right traversed the turret, which carried the view right,
for ever. Fix: `bVRGunnerStickAims` (on) routes the VR sticks into the same hull-space command as the desktop mouse
(`SeatViewYaw/Pitch`, `VRStickSlewSpeed`, lead capped by `VRGunnerMaxAimLead` 10°). The head only looks. Headset-only to test
(`IsHeadTrackingActive()` is false in a transient world).
