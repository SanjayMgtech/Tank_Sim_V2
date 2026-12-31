// Player requests, role input routing, UI ownership (Section 4/10). The only actor on the client
// side that reliably owns a real per-client NetConnection, so every Server RPC in the framework is
// declared here - see Docs/Tank_Simulation_Setup_Guide.md's RPC table for caller/validation/reliability.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/PlayerController.h"
#include "InputCoreTypes.h"
#include "Core/TSTypes.h"
#include "Engine/NetSerialization.h"
#include "Player/TSHostVRPawn.h"
#include "Tank/TSAITankSpawner.h"
#include "Tank/TSDriverControlsComponent.h"
#include "UI/TSRoleDebugRowWidget.h"
#include "Environment/TSEnvironmentCatalog.h"
#include "TSTankPlayerController.generated.h"

class ATSCrewPawn;
class ATSTankPlayerState;
class UTSCommanderScreenWidget;
class UTSHostVoicePanelWidget;
class UTSHostAIPanelWidget;
class UTSHostDockWidget;
class UTSEnvironmentPanelWidget;
class UTSVoiceRouterSubsystem;
class UTSVoiceSubsystem;
class UTSRoleDebugWidget;
class UTSSessionSubsystem;
class UTSUISubsystem;
class UUserWidget;
class UInputMappingContext;
class UWidgetComponent;

DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FTSOnRoleRequestResult, ETSCrewRole, RequestedRole, bool, bAccepted);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_ThreeParams(FTSOnPlayModeRequestResult, ETSPlayMode, RequestedMode, bool, bAccepted, ETSPlayModeDenial, Reason);

UCLASS()
class ATSTankPlayerController : public APlayerController
{
	GENERATED_BODY()

public:
	ATSTankPlayerController();

	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;
	virtual void OnRep_PlayerState() override;
	virtual void SetupInputComponent() override;

	UFUNCTION(BlueprintPure, Category = "Tank Simulation")
	APawn* GetAssignedTank() const;

	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Session")
	UTSSessionSubsystem* GetSessionSubsystem() const;

	// --- Desktop / VR: this player's two bodies ---------------------------------------------------
	// A crew member owns one pawn of EACH play mode for the whole session and possesses whichever one
	// their assigned mode calls for; the other is parked (hidden, unpossessed). Holding both means a
	// mid-match switch is a possession swap rather than a spawn, so nothing has to be rebuilt and no
	// other machine sees an actor appear.
	//
	// Both are spawned and assigned by ATSGameMode::EnsureCrewPawnsFor on the server. They replicate
	// to this player alone (COND_OwnerOnly) - nobody else needs to know which bodies you keep.

	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Crew")
	ATSCrewPawn* GetCrewPawnForMode(ETSPlayMode Mode) const;

	// Server only. Called by the GameMode as it spawns or adopts each pawn.
	void SetCrewPawnForMode(ETSPlayMode Mode, ATSCrewPawn* CrewPawn);

	// Server only. Tears down both, including the parked one the engine knows nothing about.
	void DestroyCrewPawns();

	// This player's assigned mode, read from the PlayerState. Desktop before one has replicated.
	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Crew")
	ETSPlayMode GetPlayMode() const;

	// Ask the server to move this player into the other mode. Self-serve: the host assigns modes in
	// the lobby, but a player may switch their own body at any time (requirement: mid-match switch).
	// A toggle into VR with no headset attached is dropped locally and logged - see CanUseVRMode.
	UFUNCTION(BlueprintCallable, Category = "Tank Simulation|Crew")
	void TogglePlayMode();

	// --- Headset reporting ------------------------------------------------------------------------
	// Whether a headset is plugged into THIS machine is something only this client can see, so it is
	// measured here and sent up. The server keeps it on the PlayerState and refuses VR without it.

	// True when this local player could actually run stereo right now. Client-side truth; on the
	// server or a remote copy it falls back to the replicated PlayerState flag.
	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Crew")
	bool CanUseVRMode() const;

	// Re-measures the local headset state and reports it if it has changed. Called on BeginPlay and
	// on a slow timer, so plugging a headset in mid-session enables VR without a reconnect.
	UFUNCTION(BlueprintCallable, Category = "Tank Simulation|Crew")
	void ReportLocalHeadsetState();

	UFUNCTION(Server, Reliable, WithValidation)
	void ServerReportHeadsetConnected(bool bConnected);

	// Result of a play-mode request, delivered to the asking client so a refusal can be shown rather
	// than looking like a dead button.
	UFUNCTION(Client, Reliable)
	void ClientPlayModeRequestResult(ETSPlayMode RequestedMode, bool bAccepted, ETSPlayModeDenial Reason);

	UPROPERTY(BlueprintAssignable, Category = "Tank Simulation|Crew")
	FTSOnPlayModeRequestResult OnPlayModeRequestResult;

	UFUNCTION(Server, Reliable, WithValidation, BlueprintCallable, Category = "Tank Simulation|Crew")
	void ServerSetPlayMode(ETSPlayMode NewMode);

	UFUNCTION(Server, Reliable, WithValidation, BlueprintCallable, Category = "Tank Simulation|Lobby")
	void ServerSetDriveControlMode(ETSDriveControlMode NewMode);

	// --- Commander stations ----------------------------------------------------------------------
	// The Commander has two seats on the tank: the scope (CommanderScoopScene) and the instrument
	// screen (CommanderScreenScene). C, the VR switch button and the button on the Commander screen
	// all land on ToggleCommanderStation.

	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Commander")
	ETSCommanderStation GetCommanderStation() const;

	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Commander")
	bool IsLocalCommander() const;

	// Scope <-> Screen. Does nothing unless this player holds the Commander seat.
	UFUNCTION(BlueprintCallable, Category = "Tank Simulation|Commander")
	void ToggleCommanderStation();

	UFUNCTION(BlueprintCallable, Category = "Tank Simulation|Commander")
	void SetCommanderStation(ETSCommanderStation NewStation);

	// Reliable: a one-shot request, and a dropped one would read as a dead key.
	UFUNCTION(Server, Reliable, WithValidation, BlueprintCallable, Category = "Tank Simulation|Commander")
	void ServerSetCommanderStation(ETSCommanderStation NewStation);

	// TSCommanderStation <scope|screen|toggle>
	UFUNCTION(Exec)
	void TSCommanderStation(const FString& Station);

	// Host-driven, alongside the team and seat buttons in the lobby console. Re-checks IsMatchHost()
	// server-side for the same reason the team/role RPCs do: a Server RPC's HasAuthority() is
	// trivially true, so without it any client could put anybody into VR.
	UFUNCTION(Server, Reliable, WithValidation, BlueprintCallable, Category = "Tank Simulation|Lobby")
	void ServerHostAssignPlayerToPlayMode(APlayerState* TargetPlayerState, ETSPlayMode NewMode);

	UFUNCTION(Server, Reliable, WithValidation, BlueprintCallable, Category = "Tank Simulation|Lobby")
	void ServerHostAssignPlayerToDriveControlMode(APlayerState* TargetPlayerState, ETSDriveControlMode NewMode);

	// TSPlayMode <vr|desktop> (or 0-1). Switches THIS player, through the same self-serve RPC.
	UFUNCTION(Exec)
	void TSPlayMode(const FString& Mode);

	// --- Voice -----------------------------------------------------------------------------------
	// This controller is the client end of the voice system: it owns the push-to-talk key, decides
	// whether this seat is push-to-talk or open mic, and is (as ever in this framework) the only actor
	// with a real NetConnection and therefore the only place the Server RPCs can live.
	//
	// It owns no policy. Every request below lands on UTSVoiceRouterSubsystem, which re-checks it on
	// the server - a Server RPC's HasAuthority() is trivially true, so the rule that a Driver cannot
	// join the command net has to be enforced there, not by this client politely not asking.

	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Voice")
	ETSVoiceChannel GetVoiceChannel() const;

	// True only for a Commander: the one seat with a choice of nets. Gates the channel buttons.
	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Voice")
	bool CanChooseVoiceChannel() const;

	// Driver and Gunner: no channel UI, microphone simply open while they hold the seat.
	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Voice")
	bool IsOpenMicSeat() const;

	UFUNCTION(BlueprintCallable, Category = "Tank Simulation|Voice")
	void SetVoiceChannel(ETSVoiceChannel NewChannel);

	// Crew <-> Command. The Commander's most common action, so it gets a one-call entry point.
	UFUNCTION(BlueprintCallable, Category = "Tank Simulation|Voice")
	void ToggleVoiceChannel();

	UFUNCTION(Server, Reliable, WithValidation, BlueprintCallable, Category = "Tank Simulation|Voice")
	void ServerSetVoiceChannel(ETSVoiceChannel NewChannel);

	// --- Host: who am I addressing ---------------------------------------------------------------
	// Keyed by team, because there is one Commander seat per team and the seat outlives the person in
	// it. Sent as the WHOLE selection rather than as toggles: a toggle that is lost leaves the host's
	// panel and the server disagreeing about who is on the net, and nothing would ever correct it.

	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Voice")
	bool IsAddressingTeam(ETSTeamId Team) const;

	UFUNCTION(BlueprintCallable, Category = "Tank Simulation|Voice")
	void ToggleCommandVoiceTarget(ETSTeamId Team);

	UFUNCTION(BlueprintCallable, Category = "Tank Simulation|Voice")
	void SetCommandVoiceTargets(const TArray<ETSTeamId>& Teams);

	UFUNCTION(Server, Reliable, WithValidation, BlueprintCallable, Category = "Tank Simulation|Voice")
	void ServerSetCommandVoiceTargets(const TArray<ETSTeamId>& Teams);

	// --- Keying the microphone -------------------------------------------------------------------

	UFUNCTION(BlueprintCallable, Category = "Tank Simulation|Voice")
	void StartVoiceTransmit();

	UFUNCTION(BlueprintCallable, Category = "Tank Simulation|Voice")
	void StopVoiceTransmit();

	// This machine's own view of whether it is keyed. The replicated, match-wide truth is
	// ATSTankPlayerState::IsVoiceTransmitting - use that for anything another player can see.
	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Voice")
	bool IsLocallyTransmitting() const { return bVoiceKeyHeld || bReportedTransmitting; }

	// Unreliable and refreshed while held, cleared by the router's dead-man timeout. See
	// UTSVoiceRouterSubsystem::NotifyTransmitting for why a terminal release cannot be trusted to
	// arrive, and why making this Reliable would be the wrong fix.
	UFUNCTION(Server, Unreliable, WithValidation, BlueprintCallable, Category = "Tank Simulation|Voice")
	void ServerSetVoiceTransmitting(bool bTransmitting);

	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Voice")
	UTSVoiceRouterSubsystem* GetVoiceRouter() const;

	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Voice")
	UTSVoiceSubsystem* GetVoiceSubsystem() const;

	// The host's transmit panel: one selectable row per team commander, with TX/RX lamps. Shown for a
	// local host on a gameplay map, the same way the Commander screen is shown for a Commander.
	UFUNCTION(BlueprintCallable, Category = "Tank Simulation|Voice")
	void ShowHostVoicePanel(bool bShow);

	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Voice")
	bool IsHostVoicePanelVisible() const;

	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Voice")
	UTSHostVoicePanelWidget* GetHostVoicePanel() const { return HostVoicePanelWidget; }
	UTSRoleDebugWidget* GetLobbyConsoleWidget() const { return RoleDebugWidget; }
	UTSHostAIPanelWidget* GetHostAIPanel() const { return HostAIPanelWidget; }
	UTSHostDockWidget* GetHostDock() const { return HostDockWidget; }
	UTSEnvironmentPanelWidget* GetHostEnvironmentPanel() const { return HostEnvironmentPanelWidget; }
	// The key that shows / hides the mouse cursor (F1 unless a Blueprint changed it), for on-screen hints.
	FKey GetLobbyConsoleFocusKey() const { return LobbyConsoleFocusKey; }

	// TSVoiceChannel <crew|host|toggle>. Commander only; the server refuses anyone else.
	UFUNCTION(Exec)
	void TSVoiceChannel(const FString& Channel);

	// TSVoiceTarget <A|B|C|D|all|none>. Host only.
	UFUNCTION(Exec)
	void TSVoiceTarget(const FString& Team);

	// TSVoiceTalk <seconds>. Keys the microphone for a fixed time, so the whole chain can be driven
	// from an unattended -game process with nobody holding a key down.
	UFUNCTION(Exec)
	void TSVoiceTalk(float Seconds);

	UFUNCTION(Exec)
	void TSVoiceStatus();

	// The push-to-talk key as a readable name, for the hint line on the voice panels. An accessor
	// rather than making the key public: a widget needs to DISPLAY it, not to change it.
	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Voice")
	FString PushToTalkKeyDisplayName() const;

	// --- UI Management --------------------------------------------------------------------------

	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|UI")
	TSubclassOf<UUserWidget> TeamSelectionWidgetClass;

	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|UI")
	TSubclassOf<UUserWidget> RoleSelectionWidgetClass;

	UFUNCTION(BlueprintCallable, Category = "Tank Simulation|UI")
	void RefreshSelectionUI();

	UFUNCTION(BlueprintCallable, Category = "Tank Simulation|UI")
	void ShowTeamSelectionUI();

	UFUNCTION(BlueprintCallable, Category = "Tank Simulation|UI")
	void ShowRoleSelectionUI();

	UFUNCTION(BlueprintCallable, Category = "Tank Simulation|UI")
	void HideSelectionUI();

	// --- Local UI ownership ----------------------------------------------------------------------
	// Section 10 makes the PlayerController the owner of this client's UI. On a gameplay map that
	// means two things happen automatically for every local player, host and clients alike:
	// the main-menu Login/Session Browser widgets are swept away, and the role debug panel is shown.

	// Removes any main-menu widget still on screen (Login, Session Browser, ...). Delegates to
	// UTSUISubsystem, which owns the menu-vs-gameplay map rule.
	UFUNCTION(BlueprintCallable, Category = "Tank Simulation|UI")
	int32 RemoveMenuWidgets();

	// The UI presentation router (flat vs world-space) and the menu-map rules live here. Public so
	// Blueprints and tests can ask the same question C++ does, rather than re-deriving it.
	UFUNCTION(BlueprintPure, Category = "Tank Simulation|UI")
	UTSUISubsystem* GetUISubsystem() const;

	UFUNCTION(BlueprintCallable, Category = "Tank Simulation|Debug")
	void ShowRoleDebugWidget(bool bShow);

	// Re-places the host's lobby console and voice panel for the body the host now has: the viewport
	// on the flat free camera, ATSHostVRPawn's world-space panels in a headset. Called by both host
	// pawns once their display mode is applied.
	void RefreshHostPanelPlacement();

	// The Commander's instrument screen (radar + hull/turret attitude + periscope feed). Shown for a
	// local Commander on a gameplay map, removed the moment they are no longer one.
	UFUNCTION(BlueprintCallable, Category = "Tank Simulation|HUD")
	void ShowCommanderScreen(bool bShow);

	UFUNCTION(BlueprintPure, Category = "Tank Simulation|HUD")
	bool IsCommanderScreenVisible() const;

	// The live Commander screen, or null when it is not up. Exposed so Blueprint (and a test probe)
	// can reach the three instrument panels through it rather than rebuilding the lookup.
	UFUNCTION(BlueprintPure, Category = "Tank Simulation|HUD")
	UTSCommanderScreenWidget* GetCommanderScreen() const { return CommanderScreenWidget; }

	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Debug")
	bool IsRoleDebugWidgetVisible() const;

	// Console command: type "TSRoleDebug" in the ~ console to toggle the panel at runtime.
	UFUNCTION(Exec)
	void TSRoleDebug();

	// --- Team / role selection (validated by ATSGameMode) ---------------------------------------
	// Named to match the Developer 1 shared contract (Tank_Simulation_Developer_Documentation.pdf
	// Section 3 "Suggested API").

	UFUNCTION(Server, Reliable, WithValidation, BlueprintCallable, Category = "Tank Simulation")
	void ServerRequestTeamChange(ETSTeamId NewTeam);

	// --- Host-driven assignment (the lobby console in UTSRoleDebugWidget) -----------------------
	// The host picks each player's team and seat rather than every player self-selecting. All three
	// re-check IsMatchHost() server-side: a Server RPC's HasAuthority() is trivially true, so without
	// that check any client could reassign anybody.

	// True only for the controller that owns the listen server (or a standalone session). Gates the
	// assignment buttons client-side and the RPCs server-side.
	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Lobby")
	bool IsMatchHost() const;

	UFUNCTION(Server, Reliable, WithValidation, BlueprintCallable, Category = "Tank Simulation")
	void ServerHostAssignPlayerToTeam(APlayerState* TargetPlayerState, ETSTeamId NewTeam);

	// Requires the target to already be on a team - a seat only exists on a team's tank.
	UFUNCTION(Server, Reliable, WithValidation, BlueprintCallable, Category = "Tank Simulation|Lobby")
	void ServerHostAssignPlayerToRole(APlayerState* TargetPlayerState, ETSCrewRole NewRole);

	// Returns the player to the unassigned state: frees their seat and clears their team.
	UFUNCTION(Server, Reliable, WithValidation, BlueprintCallable, Category = "Tank Simulation|Lobby")
	void ServerHostClearPlayerAssignment(APlayerState* TargetPlayerState);

	// Host only, re-checked server-side. Ends the assignment phase and starts the match. Deliberately
	// does NOT require every seat filled: ATSGameMode::bRequireFullCrewsToStart decides that, and it
	// is off by default so a two-player or solo test can actually get out of the lobby.
	UFUNCTION(Server, Reliable, WithValidation, BlueprintCallable, Category = "Tank Simulation|Lobby")
	void ServerRequestStartMatch();

	// Host only, re-checked server-side. Sets a whole TEAM's alert level (Danger / No Danger), which
	// the team's tank shows - on the VK1602 its warning lights switch on and spin. Allowed before
	// the team's tank exists; it picks the state up when it spawns.
	UFUNCTION(Server, Reliable, WithValidation, BlueprintCallable, Category = "Tank Simulation|Team Alert")
	void ServerHostSetTeamAlertState(ETSTeamId TeamId, ETSTeamAlertState NewState);

	// --- Instructor AI troops (UTSHostAIPanelWidget) -----------------------------------------------
	// Host only, re-checked server-side. Not compiled out of Shipping: this is an instructor tool,
	// unlike the TSSpawnAI console commands.
	UFUNCTION(Server, Reliable, WithValidation, BlueprintCallable, Category = "Tank Simulation|AI")
	void ServerHostSpawnAITroop(const FTSHostAITroopRequest& Request);

	// Removes the whole troop TroopTank belongs to, with its route.
	UFUNCTION(Server, Reliable, WithValidation, BlueprintCallable, Category = "Tank Simulation|AI")
	void ServerHostRemoveAITroop(APawn* TroopTank);

	// Re-skills the whole troop TroopTank belongs to.
	UFUNCTION(Server, Reliable, WithValidation, BlueprintCallable, Category = "Tank Simulation|AI")
	void ServerHostSetAITroopSkill(APawn* TroopTank, ETSAIDifficulty NewDifficulty);

	// What a world click would hit right now: under the cursor when it is shown, else along the centre
	// of the view. The AI tool uses it for clicks and for its live cursor marker.
	bool TraceWorldPoint(FHitResult& OutHit) const;
	// The mouse is over a host panel, the dock or a dropdown list (so a click there is not a map click).
	bool IsCursorOverHostUI() const;

	// The house UI look (docs/claude/ui-style.md): the lobby console's live style, else its class
	// defaults, else the C++ defaults. Every panel builds from this so a Blueprint restyle reaches all.
	FTSLobbyConsoleStyle GetLobbyConsoleStyle() const;

	UFUNCTION(Server, Reliable, WithValidation, BlueprintCallable, Category = "Tank Simulation|AI")
	void ServerHostRemoveAllAI();

	// --- Instructor environment (UTSEnvironmentPanelWidget) --------------------------------------
	// Host only, re-checked server-side. Writes one Ultra Dynamic Sky / Weather variable for everyone;
	// Value is the variable's text form ("True", "3.5", "NewEnumerator2").
	UFUNCTION(Server, Reliable, WithValidation, Category = "Tank Simulation|Environment")
	void ServerHostSetEnvironmentValue(ETSEnvTarget Target, FName Property, const FString& Value);

	// Host only. Changes the weather over TransitionSeconds; bRandom hands it to Random Weather Variation.
	UFUNCTION(Server, Reliable, WithValidation, Category = "Tank Simulation|Environment")
	void ServerHostChangeWeather(UObject* Preset, bool bRandom, float TransitionSeconds);

	// --- Lobby console focus ---------------------------------------------------------------------
	// Whether this local player's cursor is being lent to the lobby console. This is deliberately NOT
	// derived from the match state: doing so meant the host held FInputModeGameAndUI (no camera look,
	// no reliable WASD) for as long as the match had not started - which, before ServerRequestStartMatch
	// existed, was forever. Focus is now an explicit toggle the player owns.

	UFUNCTION(BlueprintCallable, Category = "Tank Simulation|Lobby")
	void SetLobbyConsoleFocused(bool bFocused);

	UFUNCTION(BlueprintCallable, Category = "Tank Simulation|Lobby")
	void ToggleLobbyConsoleFocus();

	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Lobby")
	bool IsLobbyConsoleFocused() const { return bLobbyConsoleFocused; }

	// Console command: type "TSLobbyFocus" in the ~ console if the bound key is unavailable.
	UFUNCTION(Exec)
	void TSLobbyFocus();

	// --- Test console commands -------------------------------------------------------------------
	// Drive the whole lobby+gameplay flow from the ~ console, so a listen-server test can be run
	// headlessly (two -game processes) instead of needing someone to click the lobby UI. Without
	// these, the tank only ever spawns on a host's mouse click and nothing about the networked crew
	// path can be automated.
	//
	// These grant NO new authority: each one routes through the same Server RPC the UI uses, and the
	// server re-validates exactly as before - a player can still only assign themselves, and
	// TSStartMatch is still refused for anyone who is not the host. Bodies compile out of Shipping.

	// TSTeam <A|B|C|D> (or 0-3). Requests a team for THIS player.
	UFUNCTION(Exec)
	void TSTeam(const FString& Team);

	// TSRole <Driver|Gunner|Commander> (or 0-2). Requests a crew seat for THIS player.
	UFUNCTION(Exec)
	void TSRole(const FString& InRole);

	// Returns this player to unassigned.
	UFUNCTION(Exec)
	void TSClear();

	// Host only (re-checked server-side). Ends the assignment phase.
	UFUNCTION(Exec)
	void TSStartMatch();

	// TSTeamAlert <A|B|C|D> <danger|clear|toggle>. Host only (re-checked server-side).
	UFUNCTION(Exec)
	void TSTeamAlert(const FString& Team, const FString& State);

	// TSDrive <throttle> <steering> <seconds>. Holds the drive input for a duration, because a single
	// call is cleared by Chaos on the next tick and proves nothing.
	UFUNCTION(Exec)
	void TSDrive(float Throttle, float Steering, float Seconds);

	// TSControl <clutch|up|down|manual|park|horn|turn|throttle|dome|gyro> [value]. The driver's own controls, for tests.
	UFUNCTION(Exec)
	void TSControl(const FString& Control, float Value);

	// TSFire <cannon|mg> [count]. Gunner only - the server enforces the capability.
	UFUNCTION(Exec)
	void TSFire(const FString& Weapon);

	// Logs the assigned tank's gear / RPM / throttle / speed / location. Assert on GEAR and RPM, not
	// speed: on a sloped map an unpowered tank rolls at ~100 cm/s (see CLAUDE.md).
	UFUNCTION(Exec)
	void TSTankStatus();

	// Lists every team's tank as THIS machine sees it, stamped with the shared server clock so logs from
	// two machines can be compared. ?TSAutoTeamTanks=<seconds> repeats it, on the host or a client.
	UFUNCTION(Exec)
	void TSTeamTanks();

	// --- AI tanks (host / listen server only; bodies compile out of Shipping) ---------------------
	// TSSpawnAI [count] [formation] [distance m] [side] [difficulty]. Spawns a troop ahead of the
	// view, on the ground, facing back towards you. Formation: column|line|wedge|echelonleft|
	// echelonright. Side: opfor (default - fights every player team) or A|B|C|D to fight alongside
	// that team. Difficulty: basic|adaptive (default)|elite. Tank: t90 (default)|t72|leopard2a7|m1a2|
	// merkava|proxy|vk1602.
	UFUNCTION(Exec)
	void TSSpawnAI(int32 Count, const FString& Formation, float DistanceMetres, const FString& Side, const FString& Difficulty, const FString& Tank);

	// TSSpawnAIAt <x> <y> <yaw> [count] [formation] [side] [difficulty] [tank]. Same as TSSpawnAI but at
	// exact map coordinates (cm, the ground is found below), so a test scenario is repeatable.
	UFUNCTION(Exec)
	void TSSpawnAIAt(float X, float Y, float YawDegrees, int32 Count, const FString& Formation, const FString& Side, const FString& Difficulty, const FString& Tank);

	// TSAITakeCover: every AI tank takes cover from the nearest other tank, now (test of the cover move).
	UFUNCTION(Exec)
	void TSAITakeCover();

	// TSAIReposition: every engaged AI tank moves to a firing position (hull-down first) now.
	UFUNCTION(Exec)
	void TSAIReposition();

	// TSAIMorale <0..1> [opfor|A..D]: set every AI tank's morale (optionally one side's) - scenario/test hook.
	UFUNCTION(Exec)
	void TSAIMorale(float Value, const FString& Side = TEXT(""));

private:
	FTransform PendingAISpawnOrigin;
	bool bHasPendingAISpawnOrigin = false;
public:

	// TSAIFormation <formation>. Re-forms every AI troop.
	UFUNCTION(Exec)
	void TSAIFormation(const FString& Formation);

	// Lists every AI tank: state, target, position. On a client the AI component does not exist (it is
	// server-only), so a client lists every tank by its REPLICATED state instead: what that machine sees.
	UFUNCTION(Exec)
	void TSAIStatus();

	// Destroys every AI-driven tank.
	UFUNCTION(Exec)
	void TSClearAI();

	// One-shot dump of everything that decides whether VR input and VR UI work. Added because
	// repeated asset-level fixes kept being followed by "still not working" with no way to tell
	// WHICH layer was failing. Reports live runtime state, not what the assets claim.
	UFUNCTION(Exec)
	void TSDriveMode(const FString& Mode);

	// TSVision <day|night|thermal|cycle>. Switches the LOCAL crew station's periscope filter.
	//
	// Unlike every other TS* command this sends no RPC and asks no permission: the vision mode only
	// changes post processing on this machine's own capture, and it reveals nothing the player's
	// periscope was not already rendering. Keeping it local is what makes that true - route it
	// through the server and it becomes shared state that could show one crew member another's view.
	UFUNCTION(Exec)
	void TSVision(const FString& Mode);

	// Toggles the Commander screen regardless of seat, for testing it from any role.
	UFUNCTION(Exec)
	void TSCommanderScreen();

	UFUNCTION(Exec)
	void TSVRDiag();

	// Session testing from the console, on the menu: host a LAN session / find one and join it.
	// Same code path as the menu buttons.
	UFUNCTION(Exec)
	void TSHost();

	UFUNCTION(Exec)
	void TSJoinFirst();

	// Periodic VR input heartbeat. Reads IA_Drive / IA_AimTurret straight off the player input, so it
	// reports a value even when the BindAction callback never fires - which is the one distinction
	// the existing Input_Drive log cannot make ("no value arrived" vs "value arrived, we ignored it").
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Debug")
	bool bLogVRInputDiagnostics = true;

	virtual void PlayerTick(float DeltaTime) override;

private:
	void LogVRInputHeartbeat(float DeltaTime);

	// The crew pawns' Blueprint graphs add screen-space crew/role HUDs (UTSHUDWidgetBase) to the
	// viewport on every assignment change and never remove the old ones. In a headset a viewport
	// widget floats in front of the face, and on any machine the copies stack. Twice a second: keep
	// only the newest of each class, and collapse them while this player is in VR (restored on desktop).
	void UpdateScreenSpaceCrewHUDs();
	float CrewHUDSweepTimer = 0.f;
	TArray<TWeakObjectPtr<UUserWidget>> CrewHUDsHiddenForVR;

	float VRInputLogTimer = 0.f;
	bool bVRInputWasNonZero = false;

public:

	// URL options that apply the commands above once this controller is actually ready:
	//   ...WarZone?listen?TSAutoTeam=A?TSAutoRole=Driver?TSAutoStart=1
	//   127.0.0.1?TSAutoTeam=A?TSAutoRole=Driver?TSAutoDrive=1,0,8
	//   127.0.0.1?TSAutoTeam=A?TSAutoRole=Gunner?TSAutoFire=cannon
	//   127.0.0.1?TSAutoTeam=A?TSAutoRole=Commander?TSAutoVoiceChannel=host?TSAutoVoiceTalk=3
	//        ^ the unattended voice test: seat a Commander, move them onto the host net, key the
	//          microphone. The host log should then show the router unmuting them.
	//   127.0.0.1?TSAutoName=Viper-1?TSAutoTeam=A?...      join under a call sign instead of the machine name
	//   /Game/TankSimulation/Maps/MainMenu?TSAutoHost=1      host a LAN session, like the menu button
	//   /Game/TankSimulation/Maps/MainMenu?TSAutoJoin=1      find a LAN session and join the first one
	// -ExecCmds cannot do this - it runs during engine init, long before a PlayerController or a
	// PlayerState exists, so the exec silently routes nowhere. These fire on a short delay after
	// BeginPlay instead, which is what makes an unattended listen-server test possible at all.

	UFUNCTION(Server, Reliable, WithValidation, BlueprintCallable, Category = "Tank Simulation")
	void ServerRequestRoleChange(ETSCrewRole NewRole);

	UFUNCTION(Client, Reliable)
	void ClientRoleRequestResult(ETSCrewRole RequestedRole, bool bAccepted);

	UFUNCTION(BlueprintCallable, Category = "Tank Simulation|Crew")
	void ReadyToSpawn();

	UFUNCTION(Server, Reliable, WithValidation, BlueprintCallable, Category = "Tank Simulation|Crew")
	void ServerReadyToSpawn();

	UPROPERTY(BlueprintAssignable, Category = "Tank Simulation|Crew")
	FTSOnRoleRequestResult OnRoleRequestResult;

	// --- Tank gameplay requests (validated by the tank's components) ----------------------------
	// Drive/aim are Unreliable: they are sent every frame of input and a dropped packet is
	// immediately superseded by the next one. Fire/reload/intel/commands are discrete, meaningful
	// actions and are Reliable so none are silently lost.

	UFUNCTION(Server, Unreliable, WithValidation, BlueprintCallable, Category = "Tank Simulation")
	void ServerSetDriveInput(float Throttle, float Steering);

	// Clutch, gear selector, brake latch, horn. Reliable: each is one deliberate movement of a control.
	UFUNCTION(Server, Reliable, WithValidation)
	void ServerDriverControl(ETSDriverControl Control, float Value);

	// The control did not move; says why.
	UFUNCTION(Client, Reliable)
	void ClientDriverControlRefused(ETSDriverControlResult Reason);

	UFUNCTION(Server, Unreliable, WithValidation, BlueprintCallable, Category = "Tank Simulation")
	void ServerAimTurret(FVector_NetQuantize AimPoint);

	UFUNCTION(Server, Reliable, WithValidation, BlueprintCallable, Category = "Tank Simulation")
	void ServerFireMainCannon();

	// A main gun shell fired on this client hit a breakable building (Environment/TSDestruction).
	UFUNCTION(Server, Reliable)
	void ServerReportBuildingHit(const struct FTSBuildingHit& Hit);

	UFUNCTION(Server, Unreliable, WithValidation, BlueprintCallable, Category = "Tank Simulation")
	void ServerFireMachineGun();

	// Fires whichever weapon is currently selected (UTSTankWeaponComponent::SelectedWeapon), which
	// only the server sets - see ServerSelectWeapon. Unreliable and called every frame IA_Fire (LMB)
	// is held, the same pattern ServerFireMachineGun already uses, since it now also has to carry an
	// automatic machine-gun stream and a reliable RPC sent every frame can disconnect the client.
	UFUNCTION(Server, Unreliable, WithValidation, BlueprintCallable, Category = "Tank Simulation")
	void ServerFire();

	// Reliable and discrete - a dropped weapon-switch request should not leave the Gunner holding
	// the wrong weapon with no way to notice, unlike a per-frame fire/aim stream where the next
	// packet simply supersedes a lost one.
	UFUNCTION(Server, Reliable, WithValidation, BlueprintCallable, Category = "Tank Simulation")
	void ServerSelectWeapon(ETSWeaponSlot Slot);

	UFUNCTION(Server, Reliable, WithValidation, BlueprintCallable, Category = "Tank Simulation")
	void ServerRequestReload();

	UFUNCTION(Server, Reliable, WithValidation, BlueprintCallable, Category = "Tank Simulation")
	void ServerRequestCommanderIntelRefresh();

	UFUNCTION(Server, Reliable, WithValidation, BlueprintCallable, Category = "Tank Simulation")
	void ServerIssueCrewCommand(ETSCrewCommand Command);

protected:
	// Pop WBP_TeamSelection / WBP_RoleSelection automatically as soon as this player lacks a team or a
	// seat. Off by default: assignment is host-driven through the lobby console, and a self-select
	// panel appearing on top of it lets two players race for the same seat. Turn it back on for a
	// free-for-all lobby where everyone picks their own.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|UI")
	bool bAutoShowSelectionUI = false;

	// Auto-create the role debug panel for this local player on gameplay maps.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Debug")
	bool bShowRoleDebugWidgetOnGameplayMaps = true;

	// Put the Commander's screen up in the viewport automatically when this player is assigned the
	// Commander seat. Off by default: the screen lives on a WidgetComponent inside the tank
	// (BP_VK1602Leopard_Controller_Chaos), so a viewport copy would only double it up. The exec
	// command TSCommanderScreen still toggles a viewport copy for testing.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|HUD")
	bool bShowCommanderScreenForCommander = false;

	// Optional Blueprint restyle. Left empty, the pure-C++ UTSCommanderScreenWidget is used, which
	// needs no asset at all - it builds its own split layout and every panel paints itself.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|HUD")
	TSubclassOf<UTSCommanderScreenWidget> CommanderScreenWidgetClass;

	// Below the role debug panel deliberately, so the lobby console stays clickable on top of it.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|HUD")
	int32 CommanderScreenZOrder = 10;

	// --- Voice ------------------------------------------------------------------------------------

	// Push to talk. A raw FKey rather than an Enhanced Input action for the same reason the lobby and
	// play-mode keys are: it must work from the host camera pawn and from either crew pawn, and those
	// three share no mapping context. A VR seat reaches the same behaviour by calling
	// StartVoiceTransmit / StopVoiceTransmit from a motion-controller action.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Voice")
	FKey PushToTalkKey = EKeys::V;

	// Driver and Gunner run an open microphone: no key to hold, no channel to choose. Turn this off to
	// put every seat on push-to-talk, which is the right setting for a noisy room.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Voice")
	bool bOpenMicForCrewSeats = true;

	// How often a held key is re-reported to the server. Must be comfortably shorter than the router's
	// TransmitTimeoutSeconds, or a held microphone releases itself.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Voice", meta = (ClampMin = "0.05"))
	float VoiceTransmitRefreshSeconds = 0.25f;

	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Voice")
	bool bShowHostVoicePanelForHost = true;

	// Optional Blueprint restyle. Left empty, the pure-C++ panel is used and no asset is needed.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Voice")
	TSubclassOf<UTSHostVoicePanelWidget> HostVoicePanelWidgetClass;

	// Above the Commander screen, below the lobby console.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Voice")
	int32 HostVoicePanelZOrder = 20;

	UPROPERTY(Transient)
	TObjectPtr<UTSHostVoicePanelWidget> HostVoicePanelWidget;

	// Adds or removes the host voice panel to match this player's current standing, for the same
	// reasons and at the same moments as RefreshCommanderScreen.
	void RefreshHostVoicePanel();

	// The instructor AI troop tool, shown for the host on a gameplay map (desktop; the instructor
	// view is never used in VR).
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|AI")
	bool bShowHostAIPanelForHost = true;

	// Below the voice panel and the lobby console.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|AI")
	int32 HostAIPanelZOrder = 15;

	UPROPERTY(Transient)
	TObjectPtr<UTSHostAIPanelWidget> HostAIPanelWidget;

	void RefreshHostAIPanel();

	// The host's dock (UTSHostDockWidget): opens and closes the host panels, CLEAN HUD, the hint line.
	// Host on a gameplay map, flat screen only - the same conditions as the AI tool.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Host Dock")
	bool bShowHostDockForHost = true;

	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Host Dock")
	int32 HostDockZOrder = 30;

	UPROPERTY(Transient)
	TObjectPtr<UTSHostDockWidget> HostDockWidget;

	void RefreshHostDock();

	// The instructor ENVIRONMENT panel (time, weather, every Ultra Dynamic Sky setting). Same
	// conditions as the AI tool. Its Widget Blueprint is set in DefaultGame.ini (this controller has no
	// Blueprint); loaded on first show, never in the constructor (RULE 2).
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Environment")
	bool bShowHostEnvironmentPanelForHost = true;

	UPROPERTY(Config, EditDefaultsOnly, Category = "Tank Simulation|Environment")
	TSoftClassPtr<UTSEnvironmentPanelWidget> HostEnvironmentPanelClass;

	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Environment")
	int32 HostEnvironmentPanelZOrder = 16;

	UPROPERTY(Transient)
	TObjectPtr<UTSEnvironmentPanelWidget> HostEnvironmentPanelWidget;

	void RefreshHostEnvironmentPanel();

	// 1 / 2 / 3 / 4 open and close CREW / AI TROOPS / COMMAND NET / ENVIRONMENT, H is CLEAN HUD. Only
	// while the dock exists; the host has no tank, so the tank's UseWeapon / ToggleInterface keys are not in play.
	void HandleDockCrewKey();
	void HandleDockAITroopsKey();
	void HandleDockCommandNetKey();
	void HandleDockEnvironmentKey();
	void HandleDockCleanKey();

	// Left click on the world (not on a widget): if the AI tool is waiting for one, trace it and pass
	// the ground point on. Under the cursor when it is shown, else the centre of the view.
	void HandleWorldClick();

	// Right click / Enter / Escape for the AI tool; each does nothing unless the tool is in use.
	void HandleWorldRightClick();
	void HandleAIToolConfirmKey();
	void HandleAIToolCancelKey();

	// Optional Blueprint restyle of the lobby console. Takes precedence over HostLobbyConsoleClass.
	// Left empty, HostLobbyConsoleClass is used, and failing that the pure-C++ UTSRoleDebugWidget - so
	// no WBP asset is required.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Debug")
	TSubclassOf<UTSRoleDebugWidget> RoleDebugWidgetClass;

	// The lobby console Widget Blueprint (WBP_HostLobbyConsole), set in DefaultGame.ini because this
	// controller has no Blueprint of its own to hold the reference. A soft pointer loaded on first
	// show, never in the constructor (RULE 2).
	UPROPERTY(Config, EditDefaultsOnly, Category = "Tank Simulation|Debug")
	TSoftClassPtr<UTSRoleDebugWidget> HostLobbyConsoleClass;

	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Debug")
	int32 RoleDebugWidgetZOrder = 1000;

	// Toggles the lobby console cursor on/off. A raw FKey binding rather than an input action: this
	// must work on the host camera pawn and on a crew pawn alike, neither of which owns a lobby IMC.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Lobby")
	FKey LobbyConsoleFocusKey = EKeys::F1;

	// Switches this player between their desktop and VR pawn. A raw FKey binding rather than an input
	// action, for the same reason as the lobby key above: it has to work from either crew pawn and
	// from the host camera, none of which share one mapping context - and in a headset the player
	// cannot see a keyboard to find a rebound key anyway.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Crew")
	FKey PlayModeToggleKey = EKeys::F2;

	// How often this client re-measures whether a headset is attached, in seconds. Slow on purpose:
	// it exists so plugging one in mid-session eventually enables VR, not to poll hardware hard.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Crew", meta = (ClampMin = "1.0"))
	float HeadsetPollIntervalSeconds = 5.f;

	// Give the host the cursor as soon as it reaches a gameplay map, so crews can be assigned without
	// hunting for the key first. Clients start unfocused - their console rows are read-only.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Lobby")
	bool bFocusLobbyConsoleOnArrivalForHost = true;

	UPROPERTY(Transient, BlueprintReadOnly, Category = "Tank Simulation|Debug")
	TObjectPtr<UTSRoleDebugWidget> RoleDebugWidget;

	// True while the debug panel is down only because this player is in VR, so it can come back if
	// they return to desktop - without overriding a panel they hid themselves with TSRoleDebug.
	bool bRoleDebugHiddenForVR = false;

	// Takes the debug panel off (or back on) as this player enters (or leaves) VR. Arrival on a map
	// only decides once; the play mode can change afterwards, so this runs on every assignment change.
	void RefreshRoleDebugWidget();

	UPROPERTY(Transient)
	TObjectPtr<UTSCommanderScreenWidget> CommanderScreenWidget;

	// Adds or removes the Commander screen to match the local player's current seat. Called from
	// arrival on a gameplay map and from every assignment change, because either can be the one that
	// makes this player a Commander.
	void RefreshCommanderScreen();

	// True when this player is about to render in a headset: assigned Play in VR and a usable HMD
	// present. Includes the host - whose panels move onto world-space panels rather than disappearing.
	bool WillPlayInVR() const;

	// Viewport on a flat screen, the VR host pawn's world-space panel in a headset.
	void PresentLobbyPanel(UUserWidget* Widget, int32 ZOrder, ETSHostVRPanel Panel);
	void UnmountFromHostVRPawn(UUserWidget* Widget);
	bool IsMountedOnHostVRPawn(const UUserWidget* Widget) const;

	// The VR host pawn currently holding our panels. Weak: it is destroyed on a mode switch, and the
	// panels have to be taken back from it before the desktop pawn puts them in the viewport.
	TWeakObjectPtr<ATSHostVRPawn> MountedHostVRPawn;

	// --- Main menu in VR --------------------------------------------------------------------------
	// The menu's Login / Session Browser widgets are created by the crew pawn Blueprint and added to
	// the viewport, which a headset cannot see. While this player's UI is world-space on the menu map
	// (UTSUISubsystem::ShouldUseWorldSpaceUI - in VR, or forced for review), the menu widget on screen
	// is moved onto a panel in front of the head: the SAME instance, so every button handler the
	// Blueprint bound keeps working. It goes back to the viewport on returning to the flat screen.
	// Switch with PlayModeToggleKey (F2), or the controller's Menu button while in VR.

	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Menu", meta = (ClampMin = "50.0"))
	float MenuVRPanelDistance = 170.f;

	// Below eye level, cm, so the panel reads like a screen on a desk rather than a wall at eye height.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Menu")
	float MenuVRPanelHeightOffset = -15.f;

	// Render resolution of the panel. The menu widgets are authored for a 16:9 screen.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Menu")
	FVector2D MenuVRPanelDrawSize = FVector2D(1920.f, 1080.f);

	// Width of the panel in the world, cm.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Menu", meta = (ClampMin = "20.0"))
	float MenuVRPanelWidth = 200.f;

	// Applied while the panel is up so the right trigger clicks through the crew pawn's laser - the
	// crew pawn itself does not apply it on the menu. Soft, loaded on first use (RULE 2).
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Menu")
	TSoftObjectPtr<UInputMappingContext> MenuVRWidgetMappingContext =
		TSoftObjectPtr<UInputMappingContext>(FSoftObjectPath(TEXT("/Game/TankSimulation/Input/Contexts/IMC_VR_Widget.IMC_VR_Widget")));

public:
	// True while a menu widget is being shown on the VR panel.
	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Menu")
	bool IsMenuShownInVR() const { return MenuWidgetOnVRPanel.IsValid(); }

private:
	// Polled on a short timer: the menu Blueprint swaps widgets (Login -> Session Browser) on its own,
	// and stereo is switched by the pawn a tick after the play mode changes, so neither has an event
	// this controller could listen to.
	void UpdateMenuVRPresentation();
	void ShowMenuOnVRPanel(UUserWidget* Widget);
	void ReturnMenuToViewport();
	void PlaceMenuVRPanelInFrontOfHead();
	void SetMenuVRInputApplied(bool bApplied);

	UPROPERTY(Transient)
	TObjectPtr<UWidgetComponent> MenuVRPanel;

	TWeakObjectPtr<UUserWidget> MenuWidgetOnVRPanel;
	bool bMenuVRInputApplied = false;
	FTimerHandle MenuVRPresenterTimerHandle;

private:
	ATSTankPlayerState* GetTankPlayerState() const;

	// PlayerState -> owning PlayerController. Prefers GetOwner(), falling back to a controller scan
	// because a PlayerState's owner can be null for a brief window around (re)connection.
	APlayerController* ResolveControllerForPlayerState(APlayerState* TargetPlayerState) const;

	// Runs one tick after BeginPlay: the menu-map level Blueprint's own BeginPlay has finished by
	// then, so a widget it created in the same frame is caught by the sweep rather than surviving it.
	void ApplyLocalUIForCurrentMap();

	// Single owner of this client's cursor/input mode. Re-derives it from what is actually on screen
	// (menu map, a selection panel, or a focused lobby console) instead of letting each caller set a
	// mode of its own and stomp the others.
	void ApplyInputModeForLocalState();

	// A desktop Commander at the SCREEN station, or a Driver, gets a mouse cursor to click the in-world
	// screen or panel with.
	bool WantsCommanderScreenCursor() const;

	bool IsOnMenuMap() const;

	UFUNCTION()
	void HandleAssignmentChanged();

	bool bLobbyConsoleFocused = false;

	// --- Voice, local state -----------------------------------------------------------------------
	// Recomputed every PlayerTick and reported up on a change, plus a slow refresh while held.

	void VoiceKeyPressed();
	void VoiceKeyReleased();
	void UpdateVoiceTransmitState(float DeltaTime);
	void StopTimedVoiceTransmit();

	bool bVoiceKeyHeld = false;
	bool bReportedTransmitting = false;
	float VoiceReportTimer = 0.f;

	// TSVoiceTalk: releases the key after a fixed time so an unattended process can exercise voice.
	FTimerHandle TimedVoiceTransmitHandle;


	// Last headset state this client told the server about, so the report only goes up on a change.
	// Starts unset so the first measurement always reports, including the common "false" case.
	TOptional<bool> LastReportedHeadsetState;
	FTimerHandle HeadsetPollTimerHandle;

	// TSDrive: repeating timer that re-sends the drive input every tick for the requested duration.
	FTimerHandle TestDriveTimerHandle;
	FTimerHandle TestDriveStopTimerHandle;
	FVector2D TestDriveInput = FVector2D::ZeroVector;
	void TickTestDrive();
	void StopTestDrive();

	// Applies the TSAuto* URL options. Staged, because each step depends on the previous one having
	// round-tripped to the server and replicated back.
	FTimerHandle AutoAssignTimerHandle;
	int32 AutoAssignStage = 0;
	void TickAutoAssign();

	// TSAutoHost / TSAutoJoin, run once shortly after BeginPlay on the menu.
	FTimerHandle AutoSessionTimerHandle;
	void RunAutoSession();

	// TSAutoAI=<x>,<y>,<yaw>,<count>,<formation>,<side>,<difficulty>,<tank>[;<next troop>...] spawns AI
	// troops on the host after TSAutoAIDelay seconds (default 5). TSAutoAIStatus=<seconds> runs
	// TSAIStatus on a repeating timer, on the host OR a client. For unattended listen-server AI runs.
	FTimerHandle AutoAITimerHandle;
	FTimerHandle AutoAIStatusTimerHandle;
	FTimerHandle AutoTeamTanksTimerHandle;
	void RunAutoAI();

	// Replicated to this player only. Both are server-assigned; a client never writes them.
	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Tank Simulation|Crew", meta = (AllowPrivateAccess = "true"))
	TObjectPtr<ATSCrewPawn> DesktopCrewPawn = nullptr;

	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Tank Simulation|Crew", meta = (AllowPrivateAccess = "true"))
	TObjectPtr<ATSCrewPawn> VRCrewPawn = nullptr;

	UPROPERTY()
	TObjectPtr<UUserWidget> ActiveTeamSelectionWidget = nullptr;

	UPROPERTY()
	TObjectPtr<UUserWidget> ActiveRoleSelectionWidget = nullptr;
};
