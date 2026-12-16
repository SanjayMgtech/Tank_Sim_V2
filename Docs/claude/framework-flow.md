# Game framework and match flow

_Menu -> session -> travel -> lobby -> team/role assignment -> tank spawn -> a gameplay request, plus team spawn points, firing, and team privacy (PlayerState relevancy)._

Part of the project notes; the hard rules in the root [CLAUDE.md](../../CLAUDE.md) apply to everything here.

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

---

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
