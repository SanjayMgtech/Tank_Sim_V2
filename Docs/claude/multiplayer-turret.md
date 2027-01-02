# Multiplayer model and the turret replication fixes

_How UE replication works here, why a Pawn turret did not replicate, the HUD Accessed-None guards, and the two turret aiming fixes (jitter gate, client aim point)._

Part of the project notes; the hard rules in the root [CLAUDE.md](../../CLAUDE.md) apply to everything here.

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

---

## ✅ Wreck state for late joiners (fixed 2026-12-16)
**Symptom:** a client that joined after a kill saw the wreck as a live tank (hull visible, `Destroyed`
false, its Event Tick still running). Kills after the join were fine. AI fights made it common, because
tanks die with nobody connected.

**Cause:** the master BP sent the kill ONLY as `MC_Explode` (Multicast, Reliable), and `Destroyed` is a plain,
non-replicated BP bool. A multicast reaches only the connections that exist when it is sent - **an RPC is an
event, never state.** Anything a late joiner must see has to be a replicated property.

**Fix, split by the core rule** (C++ owns replication, the Blueprint owns the visuals):
- `ATSTankControllerBase::bWrecked` - `ReplicatedUsing = OnRep_Wrecked`. Set by `MarkWrecked()`
  (BlueprintAuthorityOnly), called in `Event AnyDamage` right after `Set Destroyed`, before `SERVER Explode`.
- `ReceiveApplyWreckState` - BlueprintImplementableEvent + BlueprintCallable, implemented in the master BP
  EventGraph. It holds the LASTING half of what `MC_Explode` used to do, as the SAME nodes rewired (none
  copied, none removed): `Set Destroyed`, `DestroyedFlames` activate, hide `Mesh` and `TracksInstances_R/L`,
  show `Tank_Destroyed`, detach `Decal`, play `Fire`, hide brakes/lights/exhausts, exhaust template, physics off.
- `MC_Explode` now = explosion emitter -> impact sound -> debris sound -> `ReceiveApplyWreckState`;
  `then_1` -> `Server Lights` as before. One-shot effects stay in the multicast, so a late joiner does
  not hear old explosions.
- `OnRep_Wrecked` calls `ReceiveApplyWreckState` only if the BP's `Destroyed` is still false (the multicast
  has not run here). The state is idempotent, so OnRep and multicast arriving in either order is safe.

**Rule for the event:** `ReceiveApplyWreckState` must stay idempotent and hold NO one-shot effects -
it runs on late joiners and may run twice on a connected client.

**Verified** (two `-game` processes, `TSAutoAI`, see [testing.md](testing.md)):
- late join (client joined ~50 s after two AI kills): both wrecks `destroyed=1 wrecked=1 hullVisible=0`
  in the client's first `TSAIStatus`, `wrecked before this machine saw the kill - applying` logged for each;
- kill after the join (the client's own VK1602): `destroyed=1 wrecked=1 hullVisible=0` via `MC_Explode`;
- 0 errors / ensures / Accessed None on both sides; master BP compiles UpToDate with 0 warnings,
  0 errored Blueprints; `TankSim.*` 17/17.

**Graph-editing trap hit here:** node IDs are per GRAPH, not per Blueprint. `K2Node_CallFunction_91` is a
Play Sound in `EventGraph` and a Make Vector in `SplineMirrorCopy`; `connect_pins` without `graph_name`
refused it as ambiguous. Pass `graph_name` on every op in a `batch_execute`.

## ✅ Shell drop: decided by the aim, not by the tank's Camera (2026-12-31, all tanks)
**Was:** `TurretsAndGunsRotCalculation` fed `CalculateBallistix` from `IsThereTarget`, the trace of the tank's own `Camera`. Nobody looks
through it when a crew or the AI aims, so on level ground the gun lay 1.1 deg low at 300 m (about 6 m) and jumped whenever the hull tipped
nose-down. **Now:** both `CalculateBallistix` pins ask C++ `ShouldAddShellDrop(IsThereTarget)`: a possessed tank keeps the old rule; otherwise
drop is added once someone has aimed, unless the point is beyond `MaxShellDropRange` (990 m = the Gunner's ray hit nothing, open sky).
**Measured:** aimed at 300 m, error 0.0 deg parked and at most 0.2 under full braking; settled T-72 and T-90 shells pass 0.1-0.25 m from the
point (unsettled ones spread up to ~5 m: `FinalScattering`). Host + Gunner + Driver as three processes agree. Not tested: headset, two PCs.
