# AI tanks

_UTSTankAIComponent: patrol/formation/engage, firing and fall-of-shot correction, and the "smart AI" phases - cover, firing positions, odds/withdraw, bounding overwatch and morale._

Part of the project notes; the hard rules in the root [CLAUDE.md](../../CLAUDE.md) apply to everything here.

## 🤖 AI tanks — patrol, formations, engage (2026-12-14)
`UTSTankAIComponent` (`Tank/TSTankAIComponent.{h,cpp}`) crews a tank nobody sits in. Server only. It drives
the SAME paths as the human crew: `UTSTankControlComponent::ApplyDriveInputAuthority` and
`UTSTankWeaponComponent::AimTurretAuthority / FireMainCannonAuthority / ReloadAuthority`. These are the
crew-check-free halves of the `Try*` functions (`Try*` = permission check + the `*Authority` body). Never
reach them from a client RPC. Replication, turret maths and damage are therefore unchanged.

- **States:** Patrol (leader drives `PatrolPoints`) / Formation (followers keep station on
  `FormationLeader`, slot from `ComputeFormationSlot`) / Engage (nearest hostile in `DetectionRange` with
  line of sight; reaction delay, per-shot aim error, short halt to fire, closes to `EngageRange`, backs off
  inside `MinStandoffRange`) / Recover (stuck 3s -> reverse 2s) / Dead (reads the BP's `Destroyed` bool).
- **Sides:** `Team=None` is OPFOR (hostile to every player team). Player tanks are hostile by their crew
  `TeamId`; a tank with no team is ignored.
- **Formation:** the leader's `Formation` is the troop's; `SetFormation` on the leader re-forms everyone.
  If the leader dies, the lowest slot takes over its patrol and the others close up on it.
- **Placing:** `ATSAITankSpawner` in a level (count, class, side, formation, patrol points, difficulty).
  Console on the host: `TSSpawnAI [count] [formation] [metres] [opfor|A..D]`, `TSAIFormation <f>`,
  `TSAIStatus`, `TSClearAI`.
- **Verified 2026-12-14** (PIE WarZone): `TSSpawnAI 3 wedge 150 opfor` + `TSSpawnAI 3 line 25 A`. Contact
  in 1 frame, first shots after the 2s reaction time, 4 kills, leader succession, 0 errors. Tests
  `TankSim.AI.*`.
- **Listen server verified (2026-12-16)**, two `-game` processes, client = Team A Driver (VK1602).
  Host URL: `WarZone?listen?TSAutoAI=12000,-1985,180,3,wedge,opfor,adaptive;0,-1985,0,2,line,A,basic
  ?TSAutoAIDelay=20?TSAutoAIStatus=10`; client adds `?TSAutoAIStatus=10`. The OPFOR troop killed both
  friendly AI and then the client's tank in 3 rounds, and regrouped. On the CLIENT: AI positions matched
  the server's to within a few cm, drive input / turret / aim replicated, shells were visible in flight,
  the client's own tank read `destroyed=1`, and wrecks vanished at `WreckLifetimeSeconds` on both sides.
  - `TSAutoAI` (troops split by `;`, fields as `TSSpawnAIAt`), `TSAutoAIDelay` (default 5 s) and
    `TSAutoAIStatus=<s>` are URL options; see [testing.md](testing.md). `TSAIStatus` on a client lists every
    tank by its replicated state, because the AI component is server-only and does not exist there.
  - ✅ **Fixed (2026-12-16): a late joiner saw tanks destroyed BEFORE it joined as alive.** The Blueprint
    only ever sent the kill as the `MC_Explode` multicast. Now a replicated `bWrecked` carries it - see
    [multiplayer-turret.md](multiplayer-turret.md), "Wreck state for late joiners".
- **Limits pass (same day):** look-ahead sphere sweeps steer around rocks/wrecks/steep faces (walkable
  ground with normal Z > 0.6 is ignored); NavMesh path following when the map has a NavMeshBoundsVolume
  (tank-sized agent in `DefaultEngine.ini`; WarZone now has one - see "Closed" below; a map without one drives straight + avoidance);
  target leading by time of flight (`ProjectileSpeed`); difficulty presets Basic/Adaptive/Elite (reaction,
  first-round error, `ErrorCorrectionPerShot` fall-of-shot correction, spotting range); AI tanks on the
  commander radar (added in `RebuildIntel`, hostility via `AreHostile`); Search state drives to the last
  known position for `SearchSeconds`.
- **Firing line is checked from the GUN, not the hatch.** Measured: a shell hit the ground 56m short because
  the hatch-height LOS saw over a crest the gun could not clear. `HasClearShot` traces from `GunHeight`; when
  blocked, the tank closes in instead of firing.
- **Shells:** `BP_MainTurret_Projectile` template InitialSpeed 200 m/s, gravity 0.5. The Blueprint may set
  speed at spawn; `ProjectileSpeed` (lead) is an estimate, not read from the weapon.
- **Verified:** `TSSpawnAI 3 wedge 205 opfor adaptive` vs `TSSpawnAI 3 line 25 A basic`: the enemy advanced
  from 180m, corrected aim from ~1.6 deg to 0.00 over successive shots, and destroyed all three recruit tanks.
  The radar showed 5 contacts / 3 hostile per tank. Tests `TankSim.AI.*` 3/3, all `TankSim.*` 16/16.
- **Closed (same day):**
  - WarZone has a `NavMeshBoundsVolume` over the whole 2 km landscape and a tank-sized NavMesh
    (`RecastNavMesh-Tank`, radius 250). Verified: an 818 m straight line routes as an 847 m, 12-point path.
    ⚠ **The agent size must be a `SupportedAgents` entry on `NavigationSystemV1`.** Setting `AgentRadius` on
    `RecastNavMesh` alone was silently overwritten and built a 35 cm human-sized mesh. Maps are tracked
    in Git LFS (not ignored any more), so the volume travels with `WarZone.umap` once that change is committed.
  - The approach is not slow any more: measured 0.8 throttle, gear 2, ~5 m/s. The old ~1 m/s came from the
    out-of-range halt bug and from `ComputeDriveTowards` slowing down over 4x the arrive radius.
  - Wrecks are removed after `WreckLifetimeSeconds` (180 s, 0 keeps them). Shells already destroy themselves:
    0 left in the world 25 s after a fight.
- **AI tanks are T-90s by default** (`ATSAITankSpawner::ResolveAITankClass`, soft path loaded at runtime).
  `TSSpawnAI ... <tank>` picks t90|t72|leopard2a7|m1a2|merkava|proxy|vk1602; a placed spawner with no
  `TankClass` also gets the T-90.
- **Fall-of-shot correction (`TrackShell`).** The aim point ignores shell drop, and the turret Blueprint does
  not fully correct for it on every tank: T-90 rounds struck ~3.5 m short at 155 m while aim error read 0.00,
  and 30 rounds killed nothing. The AI now catches its own round via `AddOnActorSpawnedHandler` (instigator =
  owner, has a ProjectileMovementComponent), takes the round's last CLEAN flight line (before any bounce: a
  turn of more than ~10 deg or a 30% speed loss ends it), reads the miss at closest approach, and shifts
  `AimCorrection` by `FallOfShotGain`. Measure each round ONCE: the first version re-applied the same miss
  every tick, and measuring after a ricochet turned near hits into 9-12 m "misses". Verified: an Elite T-90
  killed a VK1602 in 3 rounds (previously 30+ rounds, no kill).
- **Fixed: the ~37 s hold-fire stall at 35-45 m.** `HasClearShot` traced to the CORRECTED aim point, which
  fall-of-shot correction had pushed below ground, so every shot read as blocked. It now traces to the lead
  point. When the shot really is blocked at close range the tank sidesteps 25 m to a flank. A "holding fire"
  log every 3 s names which gate failed (laid / steady / inRange / clearShot / settled).
- **One main-gun hit kills** (shell Damage 100 vs Health 100), so accuracy decides every fight.
- **Gun dispersion is real and must gate firing.** `FinalScattering[0]` on the tank is the gun's spread in
  degrees: ~2 at rest, 10-118 while moving or traversing. Firing on the move gave 4-17 m random misses, and
  the fall-of-shot correction chased that noise. The AI now fires when settled (<= `MaxFireScatterDegrees`
  2.3), or after `MaxSettleWaitSeconds` (3 s) ready if under the per-difficulty hard cap (Basic 10, Adaptive
  6, Elite 4). Correction gain is 0.3 with the step capped at 2.5 m. Result: Elite T-90s 16 rounds / 3 kills.
- **Impacts come from events, not tick sampling.** `UTSAIShellWatcher` binds to the shell's
  `OnProjectileStop` / `OnProjectileBounce`; the hit's TraceStart/End give the flight direction.

### Cover (Phase 1 of "smart AI", verified 2026-12-14)
`TakeCover` state. Triggers (`EvaluateTakeCover`): bracketed (>= 2 hostile rounds passing within 15 m in
8 s), reloading, or health below 50%. `FindCoverPoint` tests rings at 15/30/50 m (16 directions), keeps
spots hidden from the threat (Visibility trace from its gun to our turret top) that are not closer to it,
on ground, not steep, on the NavMesh, and prefers the nearest. No cover in reach -> it fights on (backing
off into the open got tanks killed). While moving it keeps the gun on the threat, REVERSES when the cover
is behind (so the front armour faces the enemy), re-checks every 2 s and re-picks (max 3) when the threat
moving has exposed the spot. Holds 6 s, longer while reloading or wounded, then rejoins the fight.
- Gives up only on NO PROGRESS (10 s without getting 1 m closer or turning 10 deg towards it, after a 12 s
  grace). A fixed time limit failed: reversing on a slope at low PIE frame rate took 43 s for 30 m.
- Test commands: `TSSpawnAIAt <x> <y> <yaw> [count] [formation] [side] [difficulty] [tank]` (repeatable
  positions) and `TSAITakeCover` (every AI tank takes cover from the nearest tank now).
- Repeatable WarZone scenario: `TSSpawnAIAt 21552 -1985 180 3 wedge opfor adaptive` +
  `TSSpawnAIAt 3552 -1985 0 3 line A basic`. Seen: 2 tanks reached cover (hidden: yes), held, rejoined.
- ⚠ **WarZone's `ProceduralFoliageVolume` is an invisible WorldStatic brush over the map (top z=950).**
  Any WorldStatic object-type or channel trace hits it first: the cover search found 0 points, and the
  spawner's ground trace put tanks on it. Use `ECC_Visibility` and reject pawn hits.
- Python cannot spawn into a PIE world (`begin_deferred_actor_spawn_from_class` is not exposed). Use the
  console commands in a `run_pie_smoke` probe.

### Firing positions (Phase 2 of "smart AI": hull-down + shoot-and-scoot, verified 2026-12-15)
Part of Engage, not a new state: while `bRepositioning` the gun stays on the target and nothing fires.
- **Hull-down on contact** (`bSeekHullDown`): once per target, if the hull (`HullCheckHeight` 120cm) is
  visible from the target's gun, `FindFiringPosition` searches rings at 0.35/0.7/1.0 x
  `FiringPositionSearchRadius` (30 m) for a spot with a clear shot that hides the hull. No hull-down spot ->
  fight from here (an open spot is not worth the drive).
- **Shoot-and-scoot** (`bShootAndScoot`): after every shot, move at least `ScootMinDistance` (10 m) to a
  spot with a clear shot (hull-down preferred) while the gun reloads. Measured ~10 s per scoot.
- Difficulty: Basic neither, Adaptive hull-down only, Elite both.
- Scoring: hull-down +30 m equivalent; `FiringPositionTurnCost` 40cm/deg of hull turn (nose OR tail first) -
  a 10 m scoot at 90 deg to the hull took ~20 s, mostly pivoting; shortest drive; slight preference for range.
- Candidates are tested 40cm stricter (muzzle lower, hull higher) because the tank stops up to 4 m off the
  point and a crest line is sensitive to that. Before the margin a tank arrived with `clear shot: NO`.
- Short moves hold throttle >= 0.9 until 6 m out (`ComputeDriveTowards` slows over 4x the arrive radius,
  which kept a 10 m move crawling for 15 s). Caps: `ScootMaxSeconds` 15, `HullDownMaxSeconds` 25, plus the
  same progress-based give-up as cover. `TSAIReposition` orders a move now (test command).
- Shared helpers from cover: `DriveToPoint` (reverses when the point is behind), `ProjectToDrivableGround`.

### ⛔ Fall-of-shot correction ran away into crests - two loops, both fixed (2026-12-15)
Seen once tanks started fighting from crests (48 rounds, 1 hit). `ReportShellImpact` carried the shell's
LAST segment on to the target to read high/low. Two ways that lies:
1. **A round that strikes the ground well short** of the target (more than `MaskedImpactShortOfTargetCm`,
   15 m) is often still CLIMBING over the crest, so the extrapolation read "high" and the aim was pushed down
   into the same crest, six rounds in a row to the -10 m cap. Now read as an angle off the gun's sight line,
   carried to the target's range. Within `MaskedLowToleranceCm` of the sight line = **masked**: no
   correction, fire held `MaskedHoldSeconds`, move to another firing position.
2. **The target ducks behind a crest**: rounds sail over where it was and every reading says "high" again.
   Runaway guard: correction already >= 80% of its cap and the miss is still the same way -> reset the
   correction and treat the line as masked.
After: 3 hits from 8 rounds, corrections stay under ~2 m. Log lines: `short round`, `firing line MASKED`,
`reading unreliable`.

### Odds (Phase 3 of "smart AI": do not pick a losing fight, verified 2026-12-15)
`AssessOdds` (every 1 s): friendly strength = sum of health fractions of live tanks on our side within
`SupportRadius` (300 m), us included; hostile strength = sum over every enemy we know of. Odds = friendly /
hostile (`ComputeOddsRatio`, capped at 10). `TSAIStatus` prints e.g. `2 v 3, odds 0.67`.
- **Withdraw** (new state) below `WithdrawOdds`, back only at `RegroupOdds` 1.0 (`ShouldWithdraw` has the
  hysteresis). Basic never withdraws (`bAssessOdds` off), Adaptive 0.5, Elite 0.6: so 2 v 3 fights, 1 v 3 runs.
- **Hold ground** below `HoldGroundOdds` 0.85: never advance; a blocked line is fixed by moving to a firing
  position nearby, not by driving at a stronger enemy.
- Withdraw route (`FindWithdrawPoint`): 0.5x/1x `WithdrawDistance` within +-80 deg of straight away from the
  enemy centroid, must open the range, prefers hidden from EVERY known enemy, a friend further back to rally
  on, and level ground (`8 x climb` penalty - a fallback 9 m up a hill stalled 44 s and the tank died alone).
- Movement: reverse while the enemy can see us (front armour towards it), then turn round ONCE and drive
  (`bWithdrawTurnedAway` latches - flipping with each blink of line of sight pivoted 13 s on the spot).
- At the fallback point it waits `WithdrawHoldSeconds` (30). Then: still outnumbered and unseen -> keep
  hiding; spotted -> fall back again (max 3 legs); else fight. Spotted while waiting -> shoots back FROM
  THERE (`bCheckedHullDownForTarget` set first: driving off to a hull-down spot got a troop killed moving).
- **Troops act together**: the leader decides; followers mirror it and take spots beside the leader's
  fallback point (`FormationSlot` alternates sides). Deciding per tank split a troop in two.
- **Contacts are shared into each tank's own memory** (`KnownHostiles`, `KnownHostileMemorySeconds` 15).
  Looking them up from friends at assessment time lost them when the friend died: the last survivor sat at
  "1 v 0" with its killers 150 m away. While withdrawing nothing expires except a confirmed kill - hiding
  is not the enemy leaving (forgetting them sent a tank straight back after 23 s).
- Test scenarios: `TSSpawnAIAt 21552 -1985 180 1 wedge opfor elite` + `TSSpawnAIAt 3552 -1985 0 3 line A
  adaptive` (1 v 3: withdraw); same with 2 v 3 (hold ground); 3 v 3 (fight, then the chain as tanks die).
- Test: `TankSim.AI.Odds` (ratio + hysteresis).

### Bugs fixed during Phase 3 (all older than it, exposed by it)
- **Path-corner stall**: `ResolveWaypoint` skipped path points within 6 m, but Search arrives within
  `ArriveRadius` 8 m - a corner 6-8 m away was "arrived at" and never skipped; a searching tank stopped dead
  163 m short for good. Skip radius is now `max(6 m, ArriveRadius + 2 m)`, never past the final point.
- **Stronger side gave up the hunt** at `SearchSeconds`: at odds >= 1.5 it now presses to the last known
  position (up to 3x `SearchSeconds`). Search logs progress every 3 s.
- **Gun elevation was never checked**: "laid" was turret bearing only, so a gun at its depression limit
  fired every round 5 m high. `FirePitchToleranceDegrees` (1) compares `GunsRot[0]` (hull space, carried to
  world) with the wanted pitch; 4 s on bearing but > 3 deg off in elevation -> treat as masked and move.
  FIRE and "holding fire" lines now show the elevation error.
- **Formation follower rammed an unreachable slot** (stuck -> back up -> retry, 4 cycles in 25 s): after
  2 recoveries in 30 s with the leader halted, it holds where it is until the leader moves.

### Bounding overwatch and morale (Phase 4 of "smart AI", verified 2026-12-15)
**Bounding overwatch** (`Bounding` state, `bBoundingOverwatch`): a troop of 2+ advancing on a known enemy
position (a search, not a fight) splits by `FormationSlot` - element 0 = leader + even slots, element 1 =
odd slots. One element drives a `BoundDistance` (30 m) bound while the other halts; every gun in the troop
covers the objective. The leader (`UpdateBoundingLeader`) swaps elements once all movers report done.
Any contact, withdrawal or cover in the troop PAUSES every move; a target in sight ends bounding (normal
Engage). Ends at `BoundEndRadius` (40 m) from the objective or after `BoundingMaxSeconds`.
- A bound ends on arrival (6 m), on NO PROGRESS for `BoundStallSeconds` (8 s; 12 s in the first 10 s for
  the pivot), or at `BoundTimeoutSeconds` 60. A fixed 24 s timer cut EVERY 40 m bound short at PIE's low
  frame rate (measured ~1.5 m/s average incl. pivoting) - progress-based again, as for cover and withdraw.
- Measured: 30 m bounds complete in 18-26 s, elements alternate, 0 stuck.

**Morale** (`bUseMorale`, 0..1, `TSAIStatus` prints it): loses -0.2 per friend destroyed nearby (-0.35 for
the troop leader), -0.02..-0.07 per round inside `IncomingFireRadiusCm`, -0.8 x health lost when hit; gains
+0.15 per kill and `MoraleRecoveryPerSecond` 0.01/s after 10 s with nothing close. Losses x
`MoraleLossScale` (Basic 1.4, Adaptive 1.0, Elite 0.6); `BaseMorale` Basic 0.8 / Adaptive 0.9 / Elite 1.0.
- **Shaken** (< 0.5): aim error and reaction time x `ComputeMoralePenalty` (up to 2x), never advances
  (hold ground), withdraw threshold raised by (0.5 - morale) (`ComputeEffectiveWithdrawOdds`), so a shaken
  crew leaves a 2 v 3.
- **Broken** (< 0.2): withdraws whatever the odds, on its own (does not wait for the leader); rallies at
  `RallyMorale` 0.4 if the odds allow. The log says "WITHDRAWING - crew broken".
- Test hook: `TSAIMorale <0..1> [opfor|A..D]`. Verified: 3 crews set to 0.15 pulled out at 3 v 1; one
  friend's death dropped the others to 0.00; the survivor recovered to 0.57 while hidden.
- Tests: `TankSim.AI.Odds` covers both morale helpers.

**Fixed (older bug, exposed here): a kill ended the hunt.** Acquiring a new target cleared the running
search, so a leader that broke off hunting tank A to kill tank B went IDLE afterwards with A 130 m away.
The interrupted search is kept (`PendingSearchLocation`, 60 s) and `ResumeHuntAfterKill` sends the tank to
the freshest enemy known to it or its troop, else to the search it broke off ("target down - hunting the
next one").

### Instructor placement tool (2026-12-16)

**Layout (2026-12-16, later the same day):** the panel now sits at the TOP, beside CREW ASSIGNMENT, and is a drawer of the host dock (key 2, see [ui-style.md](ui-style.md)). Tank / count / side / skill / formation / ranges and the selected troop's skill are dropdowns. Placing steps and button help show in the dock's hint line; the panel's own status line only reports results. CLEAN HUD hides the troop labels, routes and rings.

**One task at a time (2026-12-16, after the user's test):** the header shows the steps `1 SET UP › 2 START › 3 ROUTE › 4 SPAWN` (done green, current amber). SET UP shows the settings + ON THE MAP and a PLACE ON MAP button; while placing, the settings are hidden (locked) and only the troop summary, UNDO POINT, CANCEL and SPAWN TROOP show; a selected troop replaces everything with its card (skill, REMOVE TROOP, DONE). No route is allowed - the troop holds at its start. The HIDE button, the IN PLAY badge and the top-centre step banner were removed as duplicates of the dock and its hint line. Clicks and the cursor marker ignore anything under a panel, the dock or a dropdown.
The host (instructor) places, inspects and removes AI troops from the free camera with `UTSHostAIPanelWidget`
(`UI/TSHostAIPanelWidget.{h,cpp}`), bottom-left on a gameplay map, host only, desktop only (the instructor
view is never used in VR). Pure C++, same palette as the host voice panel; every button has a tooltip.
- **Placing:** set Tank / Count / Side / Skill / Formation (each button cycles; Skill shows its spotting
  range) -> PLACE TROOP -> click the start -> click route points -> SPAWN or Enter. Right click undoes a
  point, Esc cancels. A banner top-centre says what the next click does. A cursor marker shows where the
  click lands, with the next route leg, and in PLACE mode the new troop's sight / fire rings around the
  cursor before the click.
- **Over the world, every troop:** a label (ENEMY / FRIENDLY, count x tank, skill, state - Patrolling,
  ENGAGING, Withdrawing...), a marker per tank (grey = wreck), its looping route, and two ground rings:
  sight (`DetectionRange`) and open-fire (`EngageRange`, capped at sight). Basic has one ring (both 150 m).
  "Show ranges": All troops / Selected only / Off. Red = OPFOR, blue = friendly to a team.
- **Select:** click a troop (or near one, `SelectRadius` 25 m) -> SELECTED box: change its skill
  (`ServerHostSetAITroopSkill` -> `ATSAITankSpawner::SetTroopDifficulty`, whole troop, immediate) or
  REMOVE (`ServerHostRemoveAITroop` -> `RemoveTroop`). Esc / DESELECT / clicking empty ground clears it.
  Other troops fade while one is selected.
- **Ranges** come from `UTSTankAIComponent::DetectionRangeFor` / `EngageRangeFor` (Basic 150, Adaptive 200,
  Elite 250 m sight; all open fire at 150 m). `ApplyDifficulty` uses the same function, so the panel cannot
  disagree with the AI.
- **Clicks / keys:** the controller binds LeftMouse, RightMouse, Enter and Escape (`bConsumeInput` false)
  and forwards them; clicks on widgets never reach it. `TraceWorldPoint`: under the cursor with F1, else
  along the centre of the view. `ECC_Visibility`, as everywhere (the foliage volume trap).
- **Route = looping patrol:** `SpawnHostTroop` spawns a `TargetPoint` per point (Start first, tagged
  `TSHostAIRoute`) as the leader's `PatrolPoints` with `bLoopPatrol`. Patrol until a hostile is detected,
  engage/search, back to the loop. No route = hold position until contact.
- **Troop state is read off the AI components**, which exist only on the server. That works because the
  instructor is always the listen server's local player (`ShouldDesignateAsHost`). A client-side host
  would see no overlay.
- All three host RPCs re-check `IsMatchHost()`; NOT compiled out of Shipping (unlike `TSSpawnAI`).
- Test `TankSim.AI.HostPlacement`: remove by click, troop grouping, re-skill, range helpers, unknown
  tank, clear all (stand-in pawns; ⚠ a bare `APawn` has NO root, so give a stand-in one).
- ⚠ `Cursor` is a `UWidget` member: a local named `Cursor` in a widget is C4458 (like `Slot`).
- **Owed a human run:** look and feel of the rings, labels, banner and panel; clicks and keys in a window.

### Fixed: AI never fired closer than about 100 m (2026-12-23)
`TickEngage` compared the gun's pitch with a line from the actor origin, but the turret Blueprint lays the gun from the `main_gun`
bone, about 1.7 m higher, and adds elevation for shell drop. At 45 m that read as ~2 deg of error for ever ("laid=0").
- The check now uses `ComputeGunLayPitch` from `ATSTankControllerBase::GetMainGunPivotLocation()`. `ShellMuzzleSpeed` and
  `ShellGravityScale` must match `BP_MainTurret_Projectile` (200 m/s, 0.5). The aim point itself is unchanged.
- **Tested in PIE at 45 m:** T-72 and T-90 AI each fired and hit with round 1 (gun off by 0.04 and 0.15 deg).
- **Tested at 150 m** (host + client, `-nullrhi`, basic T-72 v parked crewed T-90): opened fire at once, hit with round 8. Four of the
  misses struck the ground 42-61 m short on the sight line although `clearShot=1`; cause not looked into (no-graphics runs may
  also pose the gun differently). `TankSim.*`: 21/21 passed.
