# LAN sessions and cross-PC play

_Advertised address, listen-server travel, port 0, corporate firewall, packaged-client PlayerState race._

Part of the project notes; the hard rules in the root [CLAUDE.md](../../CLAUDE.md) apply to everything here.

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
