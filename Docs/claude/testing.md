# Automated testing

_Unattended two-process listen-server tests (TSAuto* options) and the TankSim.* automation tests, including test-world teardown._

Part of the project notes; the hard rules in the root [CLAUDE.md](../../CLAUDE.md) apply to everything here.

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

**Cool runs (laptop overheats):** use `UnrealEditor-Cmd.exe` with `-nullrhi -nohmd -nosound -unattended "-ExecCmds=t.MaxFPS 30"` (host + client loads in
under a minute). `TankSim.*` runs the same way: `/Engine/Maps/Entry -nullrhi "-ExecCmds=Automation RunTests TankSim;Quit"` (~70 s).
⚠ The host is the instructor and is never given a seat, so `TSAutoTeam`/`TSAutoRole` only work on a CLIENT.

**Compare tanks between machines:** `?TSAutoTeamTanks=0.25` on every URL (or `TSTeamTanks`) logs each team's tank with the shared server
clock. `driver=-` for another team is team privacy, not a fault. `?TSTank=t72` on the host picks the tank.

**AI tanks in the same run** (server URL): `?TSAutoAI=<x>,<y>,<yaw>,<count>,<formation>,<side>,<difficulty>,<tank>`
(several troops split by `;`), `?TSAutoAIDelay=<s>` (default 5), and `?TSAutoAIStatus=<s>` on either side
for a periodic `TSAIStatus`. On a client that lists every tank's REPLICATED state - position, turret, drive,
aim, reload, `Destroyed` - plus shells in flight. See [ai-tanks.md](ai-tanks.md) for the verified run.

Console commands (also usable by hand in `~`): `TSTeam A|B|C|D`, `TSRole Driver|Gunner|Commander`,
`TSClear`, `TSStartMatch`, `TSDrive <throttle> <steering> <seconds>`, `TSTankStatus`. They route
through the same Server RPCs the UI uses, so server validation is unchanged and they grant no extra
authority. Bodies compile out of Shipping.

**`TSDrive` holds the input on a timer, and must.** One `ServerSetDriveInput` is cleared by Chaos on
the very next tick; a single call measures a stationary tank and looks like a failure. Same trap as
calling a drive RPC in a Python loop — every call lands in one frame.

**Still human-only:** judging whether the client's *view* is smooth. Logs prove values, not jitter.

---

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
| `TankSim.Steering.TrackedTurnRadius` | T-72 turning radius per gear, and with half steering |
| `TankSim.Wheel.Mapping` | G29: `IMC_Driver` mappings, actions set on both pawns, modifiers -> (throttle, steering) |
| `TankSim.VR.ManualDriving.LeverPull` | hand travel -> 0..1 pull: 9 cases incl. push-away, sideways, unnormalised and zero axis |
| `TankSim.VR.ManualDriving.Pipeline` | the REAL VK1602 + GameMode: seat/mode gating, the GameMode's VR rule, pedals -> tank input, grab reach, grab -> pull -> RPC -> tank input, both levers + pedal together, the interior bone landing halfway between the measured poses, release, and leaving Manual sending the terminal STOP |

**Hold a real key from a script** (goes through Enhanced Input, unlike `TSAutoDrive`): start on `/Engine/Maps/Entry` with
`-ExecCmds="Input.+key W,open 127.0.0.1?TSAutoTeam=B?TSAutoRole=Driver?TSAutoStart=1"`. Given directly on a joining client it is dropped: no player yet.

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

## Performance benchmark (built 2026-12-16, NOT yet run to completion)
`powershell -NoProfile -ExecutionPolicy Bypass -File Tools\Bench\bench.ps1 -Label <name>` runs WarZone
standalone with 6 AI tanks fighting, records frames with the CSV profiler and prints a ~10-line summary
(`Tools/Bench/summarize.js`), kept in `Saved/Profiling/Bench/<name>.txt`.
- Capture starts on the CSV event `Cmd: flushlog`: the engine emits `Cmd: <command>` for each `-ExecCmds`
  entry when it runs it on the first game ticks, i.e. after the map has loaded. Boot capture would mix in
  the 60 s+ WarZone load.
- Launched through PowerShell `Start-Process` because `-csvStartOnEvent="Cmd: flushlog"` holds a space and
  needs an exact quoted argument. Git Bash launches also lost track of the process.
- The first full run was stopped on purpose before capture began; no baseline numbers exist yet.
- Heat: one run at a time, editor closed.
