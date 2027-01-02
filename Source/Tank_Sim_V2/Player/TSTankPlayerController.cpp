#include "Player/TSTankPlayerController.h"

#include "Blueprint/UserWidget.h"
#include "ChaosWheeledVehicleMovementComponent.h"
#include "Components/InputComponent.h"
#include "Core/TSGameInstance.h"
#include "Core/TSGameMode.h"
#include "Core/TSGameState.h"
#include "Core/TSTypes.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "Net/UnrealNetwork.h"
#include "Networking/TSSessionSubsystem.h"
#include "Player/TSCrewPawn.h"
#include "Player/TSHostVRPawn.h"
#include "Player/TSVRModeLibrary.h"
#include "Player/TSTankPlayerState.h"
#include "Tank/TSTankControllerBase.h"
#include "Tank_Sim_V2.h"
#include "TimerManager.h"
#include "UI/TSCommanderScreenWidget.h"
#include "UI/TSHostDockWidget.h"
#include "UI/TSHostVoicePanelWidget.h"
#include "UI/TSHostAIPanelWidget.h"
#include "UI/TSEnvironmentPanelWidget.h"
#include "Environment/TSDestruction.h"
#include "Environment/TSEnvironmentComponent.h"
#include "Voice/TSVoiceRouterSubsystem.h"
#include "Voice/TSVoiceSubsystem.h"
#include "UI/TSRoleDebugWidget.h"
#include "Blueprint/WidgetBlueprintLibrary.h"
#include "Components/WidgetComponent.h"
#include "EnhancedInputSubsystems.h"
#include "EnhancedPlayerInput.h"
#include "InputAction.h"
#include "InputMappingContext.h"
#include "Player/TSVRModeLibrary.h"
#include "IXRTrackingSystem.h"
#include "UI/TSUISubsystem.h"
#include "Tank/TSTankCommanderComponent.h"
#include "Tank/TSTankControlComponent.h"
#include "Tank/TSTankCrewComponent.h"
#include "Tank/TSTankWeaponComponent.h"
#include "Tank/TSTankAIComponent.h"
#include "Tank/TSAITankSpawner.h"
#include "EngineUtils.h"
#include "GameFramework/ProjectileMovementComponent.h"

#include "UObject/ConstructorHelpers.h"

ATSTankPlayerController::ATSTankPlayerController()
{
}

void ATSTankPlayerController::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	GetWorldTimerManager().ClearTimer(HeadsetPollTimerHandle);
	GetWorldTimerManager().ClearTimer(TimedVoiceTransmitHandle);
	GetWorldTimerManager().ClearTimer(MenuVRPresenterTimerHandle);
	SetMenuVRInputApplied(false);

	// Close the microphone on the way out. A controller torn down mid-transmission would otherwise
	// leave the local voice engine keyed, and on a seamless travel the same controller comes back.
	StopVoiceTransmit();

	ShowRoleDebugWidget(false);
	ShowCommanderScreen(false);
	ShowHostVoicePanel(false);

	Super::EndPlay(EndPlayReason);
}

void ATSTankPlayerController::ApplyLocalUIForCurrentMap()
{
	UTSUISubsystem* UI = GetUISubsystem();
	if (UI && UI->IsCurrentMapMenuMap())
	{
		// Still in the menu - leave the menu UI alone and do not add the debug panel.
		return;
	}

	const int32 Removed = RemoveMenuWidgets();
	if (Removed > 0)
	{
		UE_LOG(LogTankSim, Log, TEXT("ATSTankPlayerController: removed %d leftover menu widget(s) after entering the gameplay map."), Removed);
	}

	// Screen-space widgets are unreadable in a headset - they render plastered across the view. This
	// panel is a flat-screen debug aid, so a VR player must never get it.
	//
	// The check is HMD AVAILABILITY, not IsVRModeActive(): ApplyVRMode is deferred to the next tick
	// (it rebuilds the viewport, which is unsafe inside the possession call stack), so stereo is
	// still off at this point even for a player who is about to be in VR. Asking "is a headset
	// present and is this player eligible for it" is decidable now; asking "is stereo on" is not.
	//
	// The HOST is the exception: in VR its console moves onto ATSHostVRPawn's world-space panel
	// (see PresentLobbyPanel), so it is created either way.
	const bool bWillBeVR = WillPlayInVR();
	if (bShowRoleDebugWidgetOnGameplayMaps && (!bWillBeVR || IsMatchHost()))
	{
		ShowRoleDebugWidget(true);
	}
	else if (bShowRoleDebugWidgetOnGameplayMaps)
	{
		UE_LOG(LogTankSim, Log,
			TEXT("ATSTankPlayerController: skipping the flat role debug panel - this player has a "
				 "headset and is not the host, so it would render across their view."));
	}

	RefreshCommanderScreen();
	RefreshHostVoicePanel();
	RefreshHostAIPanel();
	RefreshHostEnvironmentPanel();
	RefreshHostDock();

	// The host arrives needing to assign crews; everyone else arrives needing to play.
	SetLobbyConsoleFocused(bFocusLobbyConsoleOnArrivalForHost && IsMatchHost());
}

void ATSTankPlayerController::SetupInputComponent()
{
	Super::SetupInputComponent();

	if (InputComponent && LobbyConsoleFocusKey.IsValid())
	{
		// bConsumeInput false: the key is a UI toggle, not a gameplay action, and must not shadow
		// anything a pawn binds to the same key.
		FInputKeyBinding& Binding = InputComponent->BindKey(LobbyConsoleFocusKey, IE_Pressed, this, &ATSTankPlayerController::ToggleLobbyConsoleFocus);
		Binding.bConsumeInput = false;
	}

	if (InputComponent)
	{
		// World clicks for the instructor AI tool. Does nothing unless the tool is waiting for one, and
		// clicks on a widget never reach here (Slate handles them first).
		InputComponent->BindKey(EKeys::LeftMouseButton, IE_Pressed, this, &ATSTankPlayerController::HandleWorldClick).bConsumeInput = false;
		InputComponent->BindKey(EKeys::RightMouseButton, IE_Pressed, this, &ATSTankPlayerController::HandleWorldRightClick).bConsumeInput = false;
		InputComponent->BindKey(EKeys::Enter, IE_Pressed, this, &ATSTankPlayerController::HandleAIToolConfirmKey).bConsumeInput = false;
		InputComponent->BindKey(EKeys::Escape, IE_Pressed, this, &ATSTankPlayerController::HandleAIToolCancelKey).bConsumeInput = false;

		// The host dock's shortcuts. Each does nothing unless this player has the dock.
		InputComponent->BindKey(EKeys::One, IE_Pressed, this, &ATSTankPlayerController::HandleDockCrewKey).bConsumeInput = false;
		InputComponent->BindKey(EKeys::Two, IE_Pressed, this, &ATSTankPlayerController::HandleDockAITroopsKey).bConsumeInput = false;
		InputComponent->BindKey(EKeys::Three, IE_Pressed, this, &ATSTankPlayerController::HandleDockCommandNetKey).bConsumeInput = false;
		InputComponent->BindKey(EKeys::Four, IE_Pressed, this, &ATSTankPlayerController::HandleDockEnvironmentKey).bConsumeInput = false;
		InputComponent->BindKey(EKeys::H, IE_Pressed, this, &ATSTankPlayerController::HandleDockCleanKey).bConsumeInput = false;
	}

	if (InputComponent && PlayModeToggleKey.IsValid())
	{
		FInputKeyBinding& Binding = InputComponent->BindKey(PlayModeToggleKey, IE_Pressed, this, &ATSTankPlayerController::TogglePlayMode);
		Binding.bConsumeInput = false;
	}

	if (InputComponent && PushToTalkKey.IsValid())
	{
		// BOTH edges. A press-only binding is how a latched state ends up stuck on - the same trap
		// IA_Drive hit, where ETriggerEvent::Triggered fires only while actuated and the release
		// reached nobody. Here the release is what closes the microphone.
		FInputKeyBinding& PressBinding = InputComponent->BindKey(PushToTalkKey, IE_Pressed, this, &ATSTankPlayerController::VoiceKeyPressed);
		PressBinding.bConsumeInput = false;

		FInputKeyBinding& ReleaseBinding = InputComponent->BindKey(PushToTalkKey, IE_Released, this, &ATSTankPlayerController::VoiceKeyReleased);
		ReleaseBinding.bConsumeInput = false;
	}
}

void ATSTankPlayerController::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);

	// Owner-only: which two bodies a player keeps is their own business, and the pawns themselves
	// already replicate to everyone who can see them.
	DOREPLIFETIME_CONDITION(ATSTankPlayerController, DesktopCrewPawn, COND_OwnerOnly);
	DOREPLIFETIME_CONDITION(ATSTankPlayerController, VRCrewPawn, COND_OwnerOnly);
}

ATSCrewPawn* ATSTankPlayerController::GetCrewPawnForMode(ETSPlayMode Mode) const
{
	return (Mode == ETSPlayMode::VR) ? VRCrewPawn : DesktopCrewPawn;
}

void ATSTankPlayerController::SetCrewPawnForMode(ETSPlayMode Mode, ATSCrewPawn* CrewPawn)
{
	if (!HasAuthority())
	{
		return;
	}

	if (Mode == ETSPlayMode::VR)
	{
		VRCrewPawn = CrewPawn;
	}
	else
	{
		DesktopCrewPawn = CrewPawn;
	}
}

void ATSTankPlayerController::DestroyCrewPawns()
{
	if (!HasAuthority())
	{
		return;
	}

	for (TObjectPtr<ATSCrewPawn>* Slot : { &DesktopCrewPawn, &VRCrewPawn })
	{
		ATSCrewPawn* CrewPawn = Slot->Get();
		if (!CrewPawn)
		{
			continue;
		}

		// Clear BOTH slots before destroying: one Blueprint serving both modes means the same pawn
		// is in each, and the second pass would otherwise be handed a pointer to a dead actor.
		if (DesktopCrewPawn == CrewPawn) { DesktopCrewPawn = nullptr; }
		if (VRCrewPawn == CrewPawn) { VRCrewPawn = nullptr; }

		CrewPawn->Destroy();
	}
}

ETSPlayMode ATSTankPlayerController::GetPlayMode() const
{
	const ATSTankPlayerState* PS = GetTankPlayerState();
	return PS ? PS->GetPlayMode() : ETSPlayMode::Desktop;
}

bool ATSTankPlayerController::CanUseVRMode() const
{
	// On the machine that owns this controller, ask the hardware directly - it is the only place
	// that can answer, and it is fresher than the replicated flag.
	if (IsLocalController())
	{
		return UTSVRModeLibrary::IsHMDAvailable();
	}

	const ATSTankPlayerState* PS = GetTankPlayerState();
	return PS && PS->HasHeadsetConnected();
}

void ATSTankPlayerController::ReportLocalHeadsetState()
{
	if (!IsLocalController())
	{
		return;
	}

	const bool bConnected = UTSVRModeLibrary::IsHMDAvailable();
	if (LastReportedHeadsetState.IsSet() && LastReportedHeadsetState.GetValue() == bConnected)
	{
		return;
	}

	LastReportedHeadsetState = bConnected;
	UE_LOG(LogTankSim, Log, TEXT("Headset state -> server: %s"), bConnected ? TEXT("connected") : TEXT("none"));
	ServerReportHeadsetConnected(bConnected);
}

void ATSTankPlayerController::ServerReportHeadsetConnected_Implementation(bool bConnected)
{
	bool bNewlyConnected = false;
	if (ATSTankPlayerState* PS = GetTankPlayerState())
	{
		// Only the TRANSITION counts. The flag survives seamless travel (CopyProperties) and the
		// client re-reports on every map, so acting on "connected" alone would drag a player who had
		// switched back to the keyboard into VR again after every travel.
		bNewlyConnected = bConnected && !PS->HasHeadsetConnected();
		PS->SetHeadsetConnected(bConnected);
	}

	// A headset has appeared on this player's machine: play in it (crew and host alike), unless the
	// GameMode has automatic VR turned off.
	if (bNewlyConnected)
	{
		if (ATSGameMode* GM = GetWorld()->GetAuthGameMode<ATSGameMode>())
		{
			GM->HandleHeadsetConnected(this);
		}
	}

	// A headset unplugged mid-match must not leave the player stranded in a VR pawn it can no longer
	// render. Put them back on the flat screen rather than waiting for them to notice.
	if (!bConnected && GetPlayMode() == ETSPlayMode::VR)
	{
		UE_LOG(LogTankSim, Warning, TEXT("ServerReportHeadsetConnected: '%s' lost their headset while in VR - returning them to Desktop."),
			*GetNameSafe(PlayerState));
		if (ATSGameMode* GM = GetWorld()->GetAuthGameMode<ATSGameMode>())
		{
			GM->TrySetPlayMode(this, ETSPlayMode::Desktop);
		}
	}
}

bool ATSTankPlayerController::ServerReportHeadsetConnected_Validate(bool bConnected)
{
	return true;
}

void ATSTankPlayerController::ClientPlayModeRequestResult_Implementation(ETSPlayMode RequestedMode, bool bAccepted, ETSPlayModeDenial Reason)
{
	if (!bAccepted)
	{
		UE_LOG(LogTankSim, Warning, TEXT("Play mode request refused: %s - %s"),
			*UTSTypeUtils::PlayModeToString(RequestedMode), *UTSTypeUtils::PlayModeDenialToString(Reason));
	}

	OnPlayModeRequestResult.Broadcast(RequestedMode, bAccepted, Reason);
}

void ATSTankPlayerController::TogglePlayMode()
{
	const ETSPlayMode Target = (GetPlayMode() == ETSPlayMode::VR) ? ETSPlayMode::Desktop : ETSPlayMode::VR;

	// Dropped locally rather than sent and refused. F2 is easy to hit by accident, and the client
	// already knows the answer - there is no reason to make a round trip to be told no.
	if (Target == ETSPlayMode::VR && !CanUseVRMode())
	{
		UE_LOG(LogTankSim, Warning, TEXT("TogglePlayMode: no headset connected - staying on Desktop."));
		OnPlayModeRequestResult.Broadcast(Target, false, ETSPlayModeDenial::NoHeadset);
		return;
	}

	UE_LOG(LogTankSim, Log, TEXT("TogglePlayMode: requesting %s"), *UTSTypeUtils::PlayModeToString(Target));
	ServerSetPlayMode(Target);
}

void ATSTankPlayerController::ServerSetPlayMode_Implementation(ETSPlayMode NewMode)
{
	// Self-serve, and deliberately not host-gated: a player switching their OWN body between the
	// headset and the keyboard takes nothing away from anybody. The GameMode still refuses the host.
	if (ATSGameMode* GM = GetWorld()->GetAuthGameMode<ATSGameMode>())
	{
		const bool bAccepted = GM->TrySetPlayMode(this, NewMode);
		UE_LOG(LogTankSim, Log, TEXT("ServerSetPlayMode: '%s' -> %s (%s)"),
			*GetNameSafe(PlayerState), *UTSTypeUtils::PlayModeToString(NewMode),
			bAccepted ? TEXT("ok") : TEXT("rejected"));
	}
}

bool ATSTankPlayerController::ServerSetPlayMode_Validate(ETSPlayMode NewMode)
{
	return true;
}

void ATSTankPlayerController::ServerSetDriveControlMode_Implementation(ETSDriveControlMode NewMode)
{
	// Self-serve like the play mode: choosing whether YOUR hands or YOUR stick drive your own tank
	// takes nothing from anyone. The GameMode still refuses the host and refuses Manual outside VR.
	if (ATSGameMode* GM = GetWorld()->GetAuthGameMode<ATSGameMode>())
	{
		const bool bAccepted = GM->TrySetDriveControlMode(this, NewMode);
		UE_LOG(LogTankSim, Log, TEXT("ServerSetDriveControlMode: '%s' -> %s (%s)"),
			*GetNameSafe(PlayerState), *UTSTypeUtils::DriveControlModeToString(NewMode),
			bAccepted ? TEXT("ok") : TEXT("rejected"));
	}
}

bool ATSTankPlayerController::ServerSetDriveControlMode_Validate(ETSDriveControlMode NewMode)
{
	return true;
}

void ATSTankPlayerController::ServerHostAssignPlayerToDriveControlMode_Implementation(APlayerState* TargetPlayerState, ETSDriveControlMode NewMode)
{
	// Re-checked server-side: a Server RPC's HasAuthority is trivially true, so without this any
	// client could switch anyone else's control scheme.
	if (!IsMatchHost())
	{
		return;
	}

	APlayerController* TargetPC = ResolveControllerForPlayerState(TargetPlayerState);
	if (ATSGameMode* GM = TargetPC ? GetWorld()->GetAuthGameMode<ATSGameMode>() : nullptr)
	{
		const bool bAccepted = GM->TrySetDriveControlMode(TargetPC, NewMode);
		UE_LOG(LogTankSim, Log, TEXT("Host assign drive control mode: '%s' -> %s (%s)"),
			*GetNameSafe(TargetPlayerState), *UTSTypeUtils::DriveControlModeToString(NewMode),
			bAccepted ? TEXT("ok") : TEXT("rejected"));
	}
}

bool ATSTankPlayerController::ServerHostAssignPlayerToDriveControlMode_Validate(APlayerState* TargetPlayerState, ETSDriveControlMode NewMode)
{
	return true;
}

void ATSTankPlayerController::ServerHostAssignPlayerToPlayMode_Implementation(APlayerState* TargetPlayerState, ETSPlayMode NewMode)
{
	if (!IsMatchHost())
	{
		return;
	}

	APlayerController* TargetPC = ResolveControllerForPlayerState(TargetPlayerState);
	ATSGameMode* GM = TargetPC ? GetWorld()->GetAuthGameMode<ATSGameMode>() : nullptr;
	if (!GM)
	{
		return;
	}

	const bool bAssigned = GM->TrySetPlayMode(TargetPC, NewMode);
	UE_LOG(LogTankSim, Log, TEXT("Host assign play mode: '%s' -> %s (%s)"),
		*TargetPlayerState->GetPlayerName(), *UTSTypeUtils::PlayModeToString(NewMode),
		bAssigned ? TEXT("ok") : TEXT("rejected - the host itself holds no crew pawn"));
}

bool ATSTankPlayerController::ServerHostAssignPlayerToPlayMode_Validate(APlayerState* TargetPlayerState, ETSPlayMode NewMode)
{
	return true;
}

bool ATSTankPlayerController::IsOnMenuMap() const
{
	if (const UTSUISubsystem* UI = GetUISubsystem())
	{
		return UI->IsCurrentMapMenuMap();
	}
	const FString MapName = GetWorld() ? GetWorld()->GetMapName() : TEXT("");
	return MapName.Contains(TEXT("MainMenu"));
}

void ATSTankPlayerController::ApplyInputModeForLocalState()
{
	if (!IsLocalController())
	{
		return;
	}

	bool bWantCursor = IsOnMenuMap()
		|| bLobbyConsoleFocused
		|| ActiveTeamSelectionWidget != nullptr
		|| ActiveRoleSelectionWidget != nullptr
		|| WantsCommanderScreenCursor();

	// Never in VR. There is no OS cursor in a headset, so bShowMouseCursor shows nothing - but
	// FInputModeGameAndUI still CAPTURES input, which makes this a silent input sink that looks
	// exactly like "nothing is happening". The UI router owns this decision.
	if (const UTSUISubsystem* UI = GetUISubsystem())
	{
		if (!UI->ShouldUseMouseCursor())
		{
			bWantCursor = false;
		}
	}

	bShowMouseCursor = bWantCursor;

	if (bWantCursor)
	{
		// The defaults hide the cursor while a click is held and can lock it to the viewport, which
		// makes buttons awkward to hit.
		FInputModeGameAndUI InputMode;
		InputMode.SetHideCursorDuringCapture(false);
		InputMode.SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock);
		SetInputMode(InputMode);
	}
	else
	{
		SetInputMode(FInputModeGameOnly());
	}
}

void ATSTankPlayerController::SetLobbyConsoleFocused(bool bFocused)
{
	if (!IsLocalController())
	{
		return;
	}

	bLobbyConsoleFocused = bFocused;
	ApplyInputModeForLocalState();
}

void ATSTankPlayerController::ToggleLobbyConsoleFocus()
{
	// On the menu map the cursor belongs to the menu; toggling it away would strand the player.
	if (IsOnMenuMap())
	{
		return;
	}

	SetLobbyConsoleFocused(!bLobbyConsoleFocused);
}

void ATSTankPlayerController::TSLobbyFocus()
{
	ToggleLobbyConsoleFocus();
}

// --- Test console commands ----------------------------------------------------------------------
// Bodies compile out of Shipping. Everything here goes through the same Server RPCs the lobby UI
// uses, so the server's validation is unchanged and no new authority is granted.

#if !UE_BUILD_SHIPPING
namespace
{
	// Accepts "A".."D", "TeamA".."TeamD" or "0".."3".
	bool ParseTeam(const FString& In, ETSTeamId& Out)
	{
		const FString S = In.TrimStartAndEnd().ToUpper().Replace(TEXT("TEAM"), TEXT(""));
		if (S == TEXT("A") || S == TEXT("0")) { Out = ETSTeamId::TeamA; return true; }
		if (S == TEXT("B") || S == TEXT("1")) { Out = ETSTeamId::TeamB; return true; }
		if (S == TEXT("C") || S == TEXT("2")) { Out = ETSTeamId::TeamC; return true; }
		if (S == TEXT("D") || S == TEXT("3")) { Out = ETSTeamId::TeamD; return true; }
		return false;
	}

	// Accepts "vr"/"desktop" (any unambiguous prefix, and "d"/"flat") or "0".."1".
	bool ParsePlayMode(const FString& In, ETSPlayMode& Out)
	{
		const FString S = In.TrimStartAndEnd().ToUpper();
		if (S.StartsWith(TEXT("V")) || S == TEXT("1")) { Out = ETSPlayMode::VR; return true; }
		if (S.StartsWith(TEXT("D")) || S.StartsWith(TEXT("F")) || S == TEXT("0")) { Out = ETSPlayMode::Desktop; return true; }
		return false;
	}

	// Accepts "Analog"/"Stick"/"0" or "Manual"/"Hands"/"1".
	bool ParseDriveControlMode(const FString& In, ETSDriveControlMode& Out)
	{
		const FString S = In.TrimStartAndEnd().ToUpper();
		if (S.StartsWith(TEXT("A")) || S.StartsWith(TEXT("S")) || S == TEXT("0")) { Out = ETSDriveControlMode::Analog; return true; }
		if (S.StartsWith(TEXT("M")) || S.StartsWith(TEXT("H")) || S == TEXT("1")) { Out = ETSDriveControlMode::Manual; return true; }
		return false;
	}

	// Accepts a name (any unambiguous prefix) or "0".."2".
	bool ParseCrewRole(const FString& In, ETSCrewRole& Out)
	{
		const FString S = In.TrimStartAndEnd().ToUpper();
		if (S.StartsWith(TEXT("D")) || S == TEXT("0")) { Out = ETSCrewRole::Driver; return true; }
		if (S.StartsWith(TEXT("G")) || S == TEXT("1")) { Out = ETSCrewRole::Gunner; return true; }
		if (S.StartsWith(TEXT("C")) || S == TEXT("2")) { Out = ETSCrewRole::Commander; return true; }
		return false;
	}
}
#endif

void ATSTankPlayerController::TSTeam(const FString& Team)
{
#if !UE_BUILD_SHIPPING
	ETSTeamId Parsed = ETSTeamId::None;
	if (!ParseTeam(Team, Parsed))
	{
		UE_LOG(LogTankSim, Warning, TEXT("TSTeam: could not parse '%s'. Use A|B|C|D or 0-3."), *Team);
		return;
	}

	UE_LOG(LogTankSim, Log, TEXT("TSTeam: requesting %s"), *UTSTypeUtils::TeamIdToString(Parsed));
	ServerRequestTeamChange(Parsed);
#endif
}

void ATSTankPlayerController::TSRole(const FString& InRole)
{
#if !UE_BUILD_SHIPPING
	ETSCrewRole Parsed = ETSCrewRole::None;
	if (!ParseCrewRole(InRole, Parsed))
	{
		UE_LOG(LogTankSim, Warning, TEXT("TSRole: could not parse '%s'. Use Driver|Gunner|Commander or 0-2."), *InRole);
		return;
	}

	UE_LOG(LogTankSim, Log, TEXT("TSRole: requesting %d"), static_cast<int32>(Parsed));
	ServerRequestRoleChange(Parsed);
#endif
}

void ATSTankPlayerController::TSPlayMode(const FString& Mode)
{
#if !UE_BUILD_SHIPPING
	ETSPlayMode Parsed = ETSPlayMode::Desktop;
	if (!ParsePlayMode(Mode, Parsed))
	{
		UE_LOG(LogTankSim, Warning, TEXT("TSPlayMode: could not parse '%s'. Use VR|Desktop or 0-1."), *Mode);
		return;
	}

	if (Parsed == ETSPlayMode::VR && !CanUseVRMode())
	{
		UE_LOG(LogTankSim, Warning, TEXT("TSPlayMode: no headset connected - refusing VR."));
		return;
	}

	UE_LOG(LogTankSim, Log, TEXT("TSPlayMode: requesting %s"), *UTSTypeUtils::PlayModeToString(Parsed));
	ServerSetPlayMode(Parsed);
#endif
}

void ATSTankPlayerController::TSVision(const FString& Mode)
{
#if !UE_BUILD_SHIPPING
	ATSTankControllerBase* Tank = Cast<ATSTankControllerBase>(GetTankPlayerState() ? GetTankPlayerState()->GetAssignedTank() : nullptr);
	if (!Tank)
	{
		UE_LOG(LogTankSim, Warning, TEXT("TSVision: no tank assigned to this player."));
		return;
	}

	const FString Trimmed = Mode.TrimStartAndEnd().ToLower();
	ETSVisionMode NewMode = ETSVisionMode::Normal;

	if (Trimmed.IsEmpty() || Trimmed == TEXT("cycle"))
	{
		NewMode = Tank->CycleCrewViewVisionMode();
	}
	else if (Trimmed == TEXT("night") || Trimmed == TEXT("nightvision") || Trimmed == TEXT("nv") || Trimmed == TEXT("1"))
	{
		NewMode = ETSVisionMode::NightVision;
		Tank->SetCrewViewVisionMode(NewMode);
	}
	else if (Trimmed == TEXT("thermal") || Trimmed == TEXT("heat") || Trimmed == TEXT("ir") || Trimmed == TEXT("2"))
	{
		NewMode = ETSVisionMode::Thermal;
		Tank->SetCrewViewVisionMode(NewMode);
	}
	else if (Trimmed == TEXT("day") || Trimmed == TEXT("normal") || Trimmed == TEXT("off") || Trimmed == TEXT("0"))
	{
		NewMode = ETSVisionMode::Normal;
		Tank->SetCrewViewVisionMode(NewMode);
	}
	else
	{
		UE_LOG(LogTankSim, Warning, TEXT("TSVision: could not parse '%s'. Use day|night|thermal|cycle."), *Mode);
		return;
	}

	UE_LOG(LogTankSim, Log, TEXT("TSVision: %s is now in vision mode %d."), *Tank->GetName(), static_cast<int32>(NewMode));
#endif
}

void ATSTankPlayerController::TSDriveMode(const FString& Mode)
{
#if !UE_BUILD_SHIPPING
	ETSDriveControlMode Parsed = ETSDriveControlMode::Analog;
	if (!ParseDriveControlMode(Mode, Parsed))
	{
		UE_LOG(LogTankSim, Warning, TEXT("TSDriveMode: could not parse '%s'. Use Analog|Manual or 0-1."), *Mode);
		return;
	}

	UE_LOG(LogTankSim, Log, TEXT("TSDriveMode: requesting %s"), *UTSTypeUtils::DriveControlModeToString(Parsed));
	ServerSetDriveControlMode(Parsed);
#endif
}

void ATSTankPlayerController::TSClear()
{
#if !UE_BUILD_SHIPPING
	// The host-clear RPC is the only clear path, and it targets a PlayerState. Passing our own is
	// still host-gated server-side, so on a client this is a no-op rather than a privilege hole.
	UE_LOG(LogTankSim, Log, TEXT("TSClear: requesting clear"));
	ServerHostClearPlayerAssignment(GetPlayerState<APlayerState>());
#endif
}

void ATSTankPlayerController::TSStartMatch()
{
#if !UE_BUILD_SHIPPING
	UE_LOG(LogTankSim, Log, TEXT("TSStartMatch: requesting (IsMatchHost=%s locally)"),
		IsMatchHost() ? TEXT("true") : TEXT("false"));
	ServerRequestStartMatch();
#endif
}

void ATSTankPlayerController::TSTeamAlert(const FString& Team, const FString& State)
{
#if !UE_BUILD_SHIPPING
	ETSTeamId TeamId = ETSTeamId::None;
	if (!ParseTeam(Team, TeamId))
	{
		UE_LOG(LogTankSim, Warning, TEXT("TSTeamAlert: unknown team '%s'. Usage: TSTeamAlert <A|B|C|D> <danger|clear|toggle>"), *Team);
		return;
	}

	ETSTeamAlertState NewState;
	if (State.Equals(TEXT("danger"), ESearchCase::IgnoreCase) || State.Equals(TEXT("on"), ESearchCase::IgnoreCase))
	{
		NewState = ETSTeamAlertState::InDanger;
	}
	else if (State.Equals(TEXT("clear"), ESearchCase::IgnoreCase) || State.Equals(TEXT("off"), ESearchCase::IgnoreCase))
	{
		NewState = ETSTeamAlertState::NoDanger;
	}
	else
	{
		const ATSGameState* GS = GetWorld() ? GetWorld()->GetGameState<ATSGameState>() : nullptr;
		NewState = GS && GS->GetTeamAlertState(TeamId) == ETSTeamAlertState::InDanger
			? ETSTeamAlertState::NoDanger : ETSTeamAlertState::InDanger;
	}

	UE_LOG(LogTankSim, Log, TEXT("TSTeamAlert: requesting %s -> %s"),
		*UTSTypeUtils::TeamIdToString(TeamId), *UTSTypeUtils::TeamAlertStateToString(NewState));
	ServerHostSetTeamAlertState(TeamId, NewState);
#endif
}

void ATSTankPlayerController::TSDrive(float Throttle, float Steering, float Seconds)
{
#if !UE_BUILD_SHIPPING
	// A single ServerSetDriveInput is cleared by Chaos on the very next tick, so a one-shot proves
	// nothing. Re-send every frame for the requested duration, the way a held key would.
	StopTestDrive();

	TestDriveInput = FVector2D(Throttle, Steering);
	const float Duration = Seconds > 0.f ? Seconds : 3.f;

	UE_LOG(LogTankSim, Log, TEXT("TSDrive: throttle=%.2f steering=%.2f for %.1fs"), Throttle, Steering, Duration);

	GetWorldTimerManager().SetTimer(TestDriveTimerHandle, this, &ATSTankPlayerController::TickTestDrive, 0.016f, true);
	GetWorldTimerManager().SetTimer(TestDriveStopTimerHandle, this, &ATSTankPlayerController::StopTestDrive, Duration, false);
#endif
}

void ATSTankPlayerController::TSControl(const FString& Control, float Value)
{
#if !UE_BUILD_SHIPPING
	static const TMap<FString, ETSDriverControl> Names = {
		{ TEXT("clutch"), ETSDriverControl::Clutch }, { TEXT("up"), ETSDriverControl::GearUp }, { TEXT("down"), ETSDriverControl::GearDown },
		{ TEXT("manual"), ETSDriverControl::ManualGears }, { TEXT("park"), ETSDriverControl::ParkingBrake }, { TEXT("horn"), ETSDriverControl::Horn },
		{ TEXT("turn"), ETSDriverControl::TurnSignal }, { TEXT("throttle"), ETSDriverControl::HandThrottle }, { TEXT("dome"), ETSDriverControl::DomeLight },
		{ TEXT("gyro"), ETSDriverControl::GyroSet }, { TEXT("gear"), ETSDriverControl::SelectGear },
		{ TEXT("engine"), ETSDriverControl::Engine } };
	if (const ETSDriverControl* Found = Names.Find(Control.ToLower()))
	{
		ServerDriverControl(*Found, Value);
	}
	else
	{
		UE_LOG(LogTankSim, Warning, TEXT("TSControl: use clutch, up, down, manual, park, horn, turn, throttle, dome, gyro, gear or engine."));
	}
#endif
}

void ATSTankPlayerController::TickTestDrive()
{
#if !UE_BUILD_SHIPPING
	ServerSetDriveInput(TestDriveInput.X, TestDriveInput.Y);
#endif
}

void ATSTankPlayerController::StopTestDrive()
{
#if !UE_BUILD_SHIPPING
	GetWorldTimerManager().ClearTimer(TestDriveTimerHandle);
	GetWorldTimerManager().ClearTimer(TestDriveStopTimerHandle);

	if (!TestDriveInput.IsZero())
	{
		TestDriveInput = FVector2D::ZeroVector;
		ServerSetDriveInput(0.f, 0.f);
		UE_LOG(LogTankSim, Log, TEXT("TSDrive: released"));
	}
#endif
}

void ATSTankPlayerController::TSFire(const FString& Weapon)
{
#if !UE_BUILD_SHIPPING
	const FString W = Weapon.TrimStartAndEnd().ToUpper();
	if (W.StartsWith(TEXT("M")))
	{
		UE_LOG(LogTankSim, Log, TEXT("TSFire: machine gun"));
		ServerFireMachineGun();
	}
	else
	{
		UE_LOG(LogTankSim, Log, TEXT("TSFire: main cannon"));
		ServerFireMainCannon();
	}
#endif
}

void ATSTankPlayerController::TSTankStatus()
{
#if !UE_BUILD_SHIPPING
	const ATSTankPlayerState* PS = GetTankPlayerState();
	APawn* Tank = PS ? PS->GetAssignedTank() : nullptr;
	if (!Tank)
	{
		UE_LOG(LogTankSim, Warning, TEXT("TSTankStatus: no assigned tank (team=%s role=%d)"),
			PS ? *UTSTypeUtils::TeamIdToString(PS->GetTeamId()) : TEXT("<no PlayerState>"),
			static_cast<int32>(PS ? PS->GetCrewRole() : ETSCrewRole::None));
		return;
	}

	// The WHEELED subclass, not the base: GetEngineRotationSpeed is declared there.
	UChaosWheeledVehicleMovementComponent* Move = Tank->FindComponentByClass<UChaosWheeledVehicleMovementComponent>();
	if (!Move)
	{
		UE_LOG(LogTankSim, Warning, TEXT("TSTankStatus: %s has no vehicle movement component."), *Tank->GetName());
		return;
	}

	// Gear and RPM are the trustworthy signals. Speed is reported too, but on a sloped map an
	// unpowered tank rolls at ~100 cm/s, so speed alone cannot prove the tank is under power.
	UE_LOG(LogTankSim, Log,
		TEXT("TSTankStatus: %s role=%d | gear=%d target=%d rpm=%.0f throttle=%.2f brake=%.2f speed=%.1f loc=%s | %s"),
		*Tank->GetName(),
		static_cast<int32>(PS->GetCrewRole()),
		Move->GetCurrentGear(), Move->GetTargetGear(),
		Move->GetEngineRotationSpeed(), Move->GetThrottleInput(), Move->GetBrakeInput(),
		Move->GetForwardSpeed(), *Tank->GetActorLocation().ToCompactString(),
		Tank->HasAuthority() ? TEXT("authority") : TEXT("client copy"));
#endif
}

void ATSTankPlayerController::TSTeamTanks()
{
#if !UE_BUILD_SHIPPING
	const ATSGameState* GS = GetWorld() ? GetWorld()->GetGameState<ATSGameState>() : nullptr;
	if (!GS)
	{
		return;
	}
	for (const ETSTeamId TeamId : { ETSTeamId::TeamA, ETSTeamId::TeamB, ETSTeamId::TeamC, ETSTeamId::TeamD })
	{
		const APawn* Tank = GS->FindTankForTeam(TeamId);
		if (!Tank)
		{
			continue;
		}
		const UTSTankCrewComponent* Crew = Tank->FindComponentByClass<UTSTankCrewComponent>();
		const ATSTankPlayerState* Driver = Crew ? Crew->GetOccupant(ETSCrewRole::Driver) : nullptr;
		UE_LOG(LogTankSim, Log, TEXT("TSTeamTanks: t=%.2f %s %s driver=%s mine=%d loc=%s yaw=%.1f speed=%.0f"), GS->GetServerWorldTimeSeconds(),
			*UTSTypeUtils::TeamIdToString(TeamId), *Tank->GetClass()->GetName(), Driver ? *Driver->GetPlayerName() : TEXT("-"),
			Tank == GetAssignedTank() ? 1 : 0, *Tank->GetActorLocation().ToCompactString(), Tank->GetActorRotation().Yaw, Tank->GetVelocity().Size());
	}
#endif
}

UTSUISubsystem* ATSTankPlayerController::GetUISubsystem() const
{
	const UGameInstance* GameInstance = GetGameInstance();
	return GameInstance ? GameInstance->GetSubsystem<UTSUISubsystem>() : nullptr;
}

int32 ATSTankPlayerController::RemoveMenuWidgets()
{
	UTSUISubsystem* UI = GetUISubsystem();
	return UI ? UI->RemoveMenuWidgets() : 0;
}

void ATSTankPlayerController::ShowRoleDebugWidget(bool bShow)
{
	if (!bShow)
	{
		if (RoleDebugWidget)
		{
			UnmountFromHostVRPawn(RoleDebugWidget);
			RoleDebugWidget->RemoveFromParent();
			RoleDebugWidget = nullptr;
		}
		return;
	}

	if (!IsLocalController())
	{
		return;
	}

	// Seamless travel can reuse this PlayerController, in which case RoleDebugWidget still points at
	// the widget built for the world we just left. Drop it rather than re-adding a widget whose
	// GetWorld() is the dead one.
	if (RoleDebugWidget && RoleDebugWidget->GetWorld() != GetWorld())
	{
		UnmountFromHostVRPawn(RoleDebugWidget);
		RoleDebugWidget->RemoveFromParent();
		RoleDebugWidget = nullptr;
	}

	// Also covers the TSRoleDebug console toggle: a VR crew member must not get this panel however it
	// is asked for. A VR host does - on a world-space panel rather than the viewport.
	if (WillPlayInVR() && !IsMatchHost())
	{
		return;
	}

	if (!RoleDebugWidget)
	{
		TSubclassOf<UTSRoleDebugWidget> WidgetClass = RoleDebugWidgetClass;
		if (!WidgetClass && !HostLobbyConsoleClass.IsNull())
		{
			WidgetClass = HostLobbyConsoleClass.LoadSynchronous();
			if (!WidgetClass)
			{
				UE_LOG(LogTankSim, Warning, TEXT("ATSTankPlayerController: HostLobbyConsoleClass '%s' did not load - using the plain C++ lobby console."),
					*HostLobbyConsoleClass.ToString());
			}
		}
		if (!WidgetClass)
		{
			WidgetClass = UTSRoleDebugWidget::StaticClass();
		}

		RoleDebugWidget = CreateWidget<UTSRoleDebugWidget>(this, WidgetClass);
	}

	if (RoleDebugWidget && !IsRoleDebugWidgetVisible())
	{
		PresentLobbyPanel(RoleDebugWidget, RoleDebugWidgetZOrder, ETSHostVRPanel::Console);
		RoleDebugWidget->RefreshNow();
	}
}

void ATSTankPlayerController::RefreshRoleDebugWidget()
{
	if (!IsLocalController() || !bShowRoleDebugWidgetOnGameplayMaps)
	{
		return;
	}

	const UTSUISubsystem* UI = GetUISubsystem();
	if (UI && UI->IsCurrentMapMenuMap())
	{
		return;
	}

	if (WillPlayInVR() && !IsMatchHost())
	{
		if (IsRoleDebugWidgetVisible())
		{
			bRoleDebugHiddenForVR = true;
			ShowRoleDebugWidget(false);
		}
	}
	else if (bRoleDebugHiddenForVR)
	{
		bRoleDebugHiddenForVR = false;
		ShowRoleDebugWidget(true);
	}
}

bool ATSTankPlayerController::IsRoleDebugWidgetVisible() const
{
	return RoleDebugWidget && (RoleDebugWidget->IsInViewport() || IsMountedOnHostVRPawn(RoleDebugWidget));
}

// --- Host panels: viewport on a flat screen, world-space panels in VR -----------------------------

void ATSTankPlayerController::PresentLobbyPanel(UUserWidget* Widget, int32 ZOrder, ETSHostVRPanel Panel)
{
	if (!Widget || !IsLocalController())
	{
		return;
	}

	// A host flying ATSHostVRPawn with stereo up reads its panels in the world: a screen-space widget
	// is invisible in a headset. Same widget instance either way, so nothing about its state is lost.
	ATSHostVRPawn* VRHost = Cast<ATSHostVRPawn>(GetPawn());
	if (VRHost && UTSVRModeLibrary::IsVRModeActive())
	{
		if (Widget->IsInViewport())
		{
			Widget->RemoveFromParent();
		}
		VRHost->MountPanelWidget(Panel, Widget);
		MountedHostVRPawn = VRHost;
		return;
	}

	// Flat. Take it off the VR pawn first - a widget cannot sit in a widget component and the
	// viewport at once, and the VR pawn may still exist for a frame after the swap.
	UnmountFromHostVRPawn(Widget);
	if (!Widget->IsInViewport())
	{
		Widget->AddToViewport(ZOrder);
	}
}

void ATSTankPlayerController::UnmountFromHostVRPawn(UUserWidget* Widget)
{
	if (ATSHostVRPawn* VRHost = MountedHostVRPawn.Get())
	{
		VRHost->UnmountPanelWidget(Widget);
	}
}

bool ATSTankPlayerController::IsMountedOnHostVRPawn(const UUserWidget* Widget) const
{
	const ATSHostVRPawn* VRHost = MountedHostVRPawn.Get();
	return VRHost && VRHost->IsWidgetMounted(Widget);
}

// --- Main menu in VR ---------------------------------------------------------------------------------

void ATSTankPlayerController::UpdateMenuVRPresentation()
{
	if (!IsLocalController())
	{
		return;
	}

	const UTSUISubsystem* UI = GetUISubsystem();
	const bool bWorldMenu = UI && IsOnMenuMap() && UI->ShouldUseWorldSpaceUI() && GetPawn();
	if (!bWorldMenu)
	{
		ReturnMenuToViewport();
		return;
	}

	// The panel holds one widget, and the menu only ever shows one at a time. Should a second ever
	// appear, the newest wins and the log says so rather than silently hiding the other.
	const TArray<UUserWidget*> OnScreen = UI->GetMenuWidgetsInViewport();
	if (OnScreen.Num() > 1)
	{
		UE_LOG(LogTankSim, Warning, TEXT("[MenuVR] %d menu widgets on screen - the VR panel shows only '%s'."),
			OnScreen.Num(), *GetNameSafe(OnScreen.Last()));
	}
	if (OnScreen.Num() > 0)
	{
		ShowMenuOnVRPanel(OnScreen.Last());
	}
}

void ATSTankPlayerController::ShowMenuOnVRPanel(UUserWidget* Widget)
{
	APawn* MenuPawn = GetPawn();
	if (!Widget || !MenuPawn)
	{
		return;
	}

	// One panel per pawn. A new pawn (the player was restarted) gets a fresh one.
	const bool bNewPanel = !MenuVRPanel || MenuVRPanel->GetOwner() != MenuPawn;
	if (bNewPanel)
	{
		if (MenuVRPanel)
		{
			MenuVRPanel->DestroyComponent();
		}

		MenuVRPanel = NewObject<UWidgetComponent>(MenuPawn);
		MenuVRPanel->SetWidgetSpace(EWidgetSpace::World);
		MenuVRPanel->SetDrawAtDesiredSize(false);
		MenuVRPanel->SetDrawSize(MenuVRPanelDrawSize);
		MenuVRPanel->SetPivot(FVector2D(0.5f, 0.5f));
		MenuVRPanel->SetTwoSided(true);
		MenuVRPanel->SetCastShadow(false);
		// The laser traces Visibility and only accepts widget components; a panel that does not block
		// it is visible but dead.
		MenuVRPanel->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
		MenuVRPanel->SetCollisionResponseToAllChannels(ECR_Ignore);
		MenuVRPanel->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
		MenuVRPanel->SetGenerateOverlapEvents(false);
		// World-fixed where it was summoned, not head-locked: a panel welded to the head is the classic
		// way to make people sick.
		MenuVRPanel->SetUsingAbsoluteLocation(true);
		MenuVRPanel->SetUsingAbsoluteRotation(true);
		MenuVRPanel->SetUsingAbsoluteScale(true);
		MenuVRPanel->SetupAttachment(MenuPawn->GetRootComponent());
		MenuVRPanel->RegisterComponent();
		MenuVRPanel->SetWorldScale3D(FVector(MenuVRPanelWidth / FMath::Max(1.f, MenuVRPanelDrawSize.X)));
		MenuVRPanel->SetOwnerPlayer(GetLocalPlayer());
	}

	const bool bWasShowing = MenuWidgetOnVRPanel.IsValid();
	if (MenuWidgetOnVRPanel.Get() == Widget && !bNewPanel)
	{
		return;
	}

	// A widget cannot be in the viewport and in a widget component at once.
	if (Widget->IsInViewport())
	{
		Widget->RemoveFromParent();
	}
	MenuVRPanel->SetWidget(Widget);
	MenuVRPanel->SetVisibility(true);
	MenuWidgetOnVRPanel = Widget;

	if (!bWasShowing || bNewPanel)
	{
		PlaceMenuVRPanelInFrontOfHead();
		SetMenuVRInputApplied(true);
		ApplyInputModeForLocalState();
	}

	UE_LOG(LogTankSim, Log, TEXT("[MenuVR] '%s' is on the VR panel."), *Widget->GetName());
}

void ATSTankPlayerController::ReturnMenuToViewport()
{
	if (!MenuWidgetOnVRPanel.IsValid() && !bMenuVRInputApplied)
	{
		return;
	}

	UUserWidget* Widget = MenuWidgetOnVRPanel.Get();
	if (MenuVRPanel)
	{
		MenuVRPanel->SetWidget(nullptr);
		MenuVRPanel->SetVisibility(false);
	}
	MenuWidgetOnVRPanel.Reset();

	// Only back onto THIS map's screen - a widget left over from the menu must not follow the player
	// into a gameplay map (UTSUISubsystem sweeps those anyway).
	if (Widget && IsOnMenuMap() && !Widget->IsInViewport())
	{
		Widget->AddToViewport();
		UE_LOG(LogTankSim, Log, TEXT("[MenuVR] '%s' is back on the flat screen."), *Widget->GetName());
	}

	SetMenuVRInputApplied(false);
	ApplyInputModeForLocalState();
}

void ATSTankPlayerController::PlaceMenuVRPanelInFrontOfHead()
{
	if (!MenuVRPanel)
	{
		return;
	}

	// The view point already includes the head pose (the pawn's camera follows the HMD).
	FVector HeadLocation;
	FRotator HeadRotation;
	GetPlayerViewPoint(HeadLocation, HeadRotation);

	const FRotator Facing(0.f, HeadRotation.Yaw, 0.f);
	const FVector Location = HeadLocation + Facing.Vector() * MenuVRPanelDistance + FVector(0.f, 0.f, MenuVRPanelHeightOffset);

	// A widget component shows its front along its +X axis, so turn it back to face the head.
	MenuVRPanel->SetWorldLocationAndRotation(Location, FRotator(0.f, Facing.Yaw + 180.f, 0.f));
}

void ATSTankPlayerController::SetMenuVRInputApplied(bool bApplied)
{
	if (bMenuVRInputApplied == bApplied)
	{
		return;
	}

	const ULocalPlayer* LP = GetLocalPlayer();
	UEnhancedInputLocalPlayerSubsystem* Subsystem = LP ? LP->GetSubsystem<UEnhancedInputLocalPlayerSubsystem>() : nullptr;
	UInputMappingContext* Context = MenuVRWidgetMappingContext.LoadSynchronous();
	if (!Subsystem || !Context)
	{
		bMenuVRInputApplied = false;
		return;
	}

	// Priority 3, the same slot the crew pawn uses for widget clicks, so the trigger clicks the panel.
	if (bApplied)
	{
		Subsystem->AddMappingContext(Context, 3);
	}
	else
	{
		Subsystem->RemoveMappingContext(Context);
	}
	bMenuVRInputApplied = bApplied;
}

void ATSTankPlayerController::RefreshHostPanelPlacement()
{
	if (!IsLocalController())
	{
		return;
	}

	// The dock first: leaving for a headset removes it, and it hands the panels back unmoved.
	RefreshHostDock();

	// A non-null pointer means the panel is wanted (hiding one nulls it), so re-present whatever
	// exists: the host just changed body, and the panel has to follow into (or out of) the headset.
	if (RoleDebugWidget)
	{
		PresentLobbyPanel(RoleDebugWidget, RoleDebugWidgetZOrder, ETSHostVRPanel::Console);
	}
	if (HostVoicePanelWidget)
	{
		PresentLobbyPanel(HostVoicePanelWidget, HostVoicePanelZOrder, ETSHostVRPanel::Voice);
	}

	// Entering VR drops the mouse cursor / UI input mode (it would only swallow input in a headset);
	// leaving VR brings it back if the lobby console is focused.
	ApplyInputModeForLocalState();
}

void ATSTankPlayerController::ShowCommanderScreen(bool bShow)
{
	if (!bShow)
	{
		if (CommanderScreenWidget)
		{
			CommanderScreenWidget->RemoveFromParent();
			CommanderScreenWidget = nullptr;
		}
		return;
	}

	if (!IsLocalController())
	{
		return;
	}

	// Same seamless-travel guard as the role debug panel: a reused PlayerController still points at
	// the widget built for the world we just left.
	if (CommanderScreenWidget && CommanderScreenWidget->GetWorld() != GetWorld())
	{
		CommanderScreenWidget->RemoveFromParent();
		CommanderScreenWidget = nullptr;
	}

	if (!CommanderScreenWidget)
	{
		TSubclassOf<UTSCommanderScreenWidget> WidgetClass = CommanderScreenWidgetClass;
		if (!WidgetClass)
		{
			WidgetClass = UTSCommanderScreenWidget::StaticClass();
		}

		CommanderScreenWidget = CreateWidget<UTSCommanderScreenWidget>(this, WidgetClass);
	}

	if (CommanderScreenWidget && !CommanderScreenWidget->IsInViewport())
	{
		CommanderScreenWidget->AddToViewport(CommanderScreenZOrder);
	}
}

bool ATSTankPlayerController::IsCommanderScreenVisible() const
{
	return CommanderScreenWidget && CommanderScreenWidget->IsInViewport();
}

void ATSTankPlayerController::RefreshCommanderScreen()
{
	if (!IsLocalController() || !bShowCommanderScreenForCommander)
	{
		return;
	}

	const UTSUISubsystem* UI = GetUISubsystem();
	if (UI && UI->IsCurrentMapMenuMap())
	{
		ShowCommanderScreen(false);
		return;
	}

	// Screen-space widgets render plastered across a headset view, so a VR player must not get this
	// one - exactly the fault the role debug panel had. The test is HMD AVAILABILITY rather than
	// IsVRModeActive(), because ApplyVRMode is deferred a tick and stereo is still off here even for
	// a player who is about to be in VR.
	//
	// The Commander's instruments belong on a world-space panel inside the turret for VR. That does
	// not exist yet, so in a headset the Commander simply has no screen rather than a broken one.
	const bool bWillBeVR = WillPlayInVR();

	const ATSTankPlayerState* PS = GetTankPlayerState();
	const bool bIsCommander = PS && PS->GetCrewRole() == ETSCrewRole::Commander;

	ShowCommanderScreen(bIsCommander && !bWillBeVR);
}

bool ATSTankPlayerController::WillPlayInVR() const
{
	// A connected headset is NOT enough. VR is opt-in per player (ETSPlayMode, Desktop by default),
	// so a desktop player on a PC with a Quest on Link must still get their screen-space UI. Testing
	// only IsHMDAvailable() hid the Commander screen from exactly that player.
	//
	// Still not IsVRModeActive(): stereo is switched on a tick late, so ask about the assignment.
	//
	// The host is included: it has a VR free camera of its own (ATSHostVRPawn). Callers that hide
	// screen-space UI for VR check IsMatchHost() themselves, because the host's panels MOVE into the
	// world rather than disappearing.
	const ATSTankPlayerState* PS = GetTankPlayerState();
	return PS
		&& PS->GetPlayMode() == ETSPlayMode::VR
		&& UTSVRModeLibrary::IsHMDAvailable();
}

void ATSTankPlayerController::TSCommanderScreen()
{
#if !UE_BUILD_SHIPPING
	const bool bNowVisible = !IsCommanderScreenVisible();
	ShowCommanderScreen(bNowVisible);
	UE_LOG(LogTankSim, Log, TEXT("TSCommanderScreen: %s"), bNowVisible ? TEXT("shown") : TEXT("hidden"));
#endif
}

void ATSTankPlayerController::TSRoleDebug()
{
	ShowRoleDebugWidget(!IsRoleDebugWidgetVisible());

}

ATSTankPlayerState* ATSTankPlayerController::GetTankPlayerState() const
{
	return GetPlayerState<ATSTankPlayerState>();
}

APawn* ATSTankPlayerController::GetAssignedTank() const
{
	const ATSTankPlayerState* PS = GetTankPlayerState();
	return PS ? PS->GetAssignedTank() : nullptr;
}

UTSSessionSubsystem* ATSTankPlayerController::GetSessionSubsystem() const
{
	if (UTSGameInstance* TSGI = Cast<UTSGameInstance>(GetGameInstance()))
	{
		return TSGI->GetSessionSubsystem();
	}
	return GetGameInstance() ? GetGameInstance()->GetSubsystem<UTSSessionSubsystem>() : nullptr;
}

void ATSTankPlayerController::BeginPlay()
{
	Super::BeginPlay();

	if (ATSTankPlayerState* PS = GetTankPlayerState())
	{
		PS->OnAssignmentChanged.AddUniqueDynamic(this, &ATSTankPlayerController::HandleAssignmentChanged);
	}
	RefreshSelectionUI();

	// Server-side controller proxies for remote clients have no viewport of their own; only the
	// machine that actually owns this controller builds UI for it. The sweep + debug panel run one
	// tick later, after the level Blueprint's own BeginPlay has had its chance to add widgets.
	if (IsLocalController())
	{
		GetWorldTimerManager().SetTimerForNextTick(this, &ATSTankPlayerController::ApplyLocalUIForCurrentMap);

		// Tell the server whether this machine has a headset, then keep checking slowly so one
		// plugged in mid-session enables VR without a reconnect. Only the owning client can answer
		// this, and until it does the server treats the player as headset-less and refuses VR.
		ReportLocalHeadsetState();
		GetWorldTimerManager().SetTimer(HeadsetPollTimerHandle, this,
			&ATSTankPlayerController::ReportLocalHeadsetState,
			FMath::Max(1.f, HeadsetPollIntervalSeconds), true);

		// Only the menu map has anything to present; on a gameplay map it would never find a widget.
		if (IsOnMenuMap())
		{
			GetWorldTimerManager().SetTimer(MenuVRPresenterTimerHandle, this,
				&ATSTankPlayerController::UpdateMenuVRPresentation, 0.2f, true);
		}

#if !UE_BUILD_SHIPPING
		// TSAuto* URL options, for unattended listen-server testing. 1.5s, repeating: on a client the
		// PlayerState and the team's tank each have to replicate in before the next step can succeed.
		const bool bAnyAutoOption = GetWorld()
			&& (!FString(GetWorld()->URL.GetOption(TEXT("TSAutoTeam="), TEXT(""))).IsEmpty()
				|| !FString(GetWorld()->URL.GetOption(TEXT("TSAutoPlayMode="), TEXT(""))).IsEmpty()
				|| !FString(GetWorld()->URL.GetOption(TEXT("TSAutoVoiceChannel="), TEXT(""))).IsEmpty()
				|| !FString(GetWorld()->URL.GetOption(TEXT("TSAutoName="), TEXT(""))).IsEmpty());
		if (bAnyAutoOption)
		{
			GetWorldTimerManager().SetTimer(AutoAssignTimerHandle, this, &ATSTankPlayerController::TickAutoAssign, 1.5f, true, 1.5f);
		}

		// Cannot loop: hosting opens the map with a fresh URL and joining travels absolute, so neither
		// option survives into the next world.
		if (GetWorld() && (FCString::Atoi(GetWorld()->URL.GetOption(TEXT("TSAutoHost="), TEXT("0"))) != 0
			|| FCString::Atoi(GetWorld()->URL.GetOption(TEXT("TSAutoJoin="), TEXT("0"))) != 0))
		{
			GetWorldTimerManager().SetTimer(AutoSessionTimerHandle, this, &ATSTankPlayerController::RunAutoSession, 2.f, false);
		}

		// AI troops for an unattended listen-server run (host only; logged and ignored on a client).
		if (GetWorld() && !FString(GetWorld()->URL.GetOption(TEXT("TSAutoAI="), TEXT(""))).IsEmpty())
		{
			const float Delay = FMath::Max(0.1f, FCString::Atof(GetWorld()->URL.GetOption(TEXT("TSAutoAIDelay="), TEXT("5"))));
			GetWorldTimerManager().SetTimer(AutoAITimerHandle, this, &ATSTankPlayerController::RunAutoAI, Delay, false);
		}
		if (GetWorld())
		{
			const float StatusEvery = FCString::Atof(GetWorld()->URL.GetOption(TEXT("TSAutoAIStatus="), TEXT("0")));
			if (StatusEvery > 0.f)
			{
				GetWorldTimerManager().SetTimer(AutoAIStatusTimerHandle, this, &ATSTankPlayerController::TSAIStatus, StatusEvery, true, StatusEvery);
			}
			const float TeamTanksEvery = FCString::Atof(GetWorld()->URL.GetOption(TEXT("TSAutoTeamTanks="), TEXT("0")));
			if (TeamTanksEvery > 0.f)
			{
				GetWorldTimerManager().SetTimer(AutoTeamTanksTimerHandle, this, &ATSTankPlayerController::TSTeamTanks, TeamTanksEvery, true, TeamTanksEvery);
			}
		}
#endif
	}
}

void ATSTankPlayerController::TickAutoAssign()
{
#if !UE_BUILD_SHIPPING
	const UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	const FString AutoPlayMode = FString(World->URL.GetOption(TEXT("TSAutoPlayMode="), TEXT("")));
	const FString AutoTeam = FString(World->URL.GetOption(TEXT("TSAutoTeam="), TEXT("")));
	const FString AutoRole = FString(World->URL.GetOption(TEXT("TSAutoRole="), TEXT("")));
	const FString AutoStart = FString(World->URL.GetOption(TEXT("TSAutoStart="), TEXT("")));

	// TSAutoDrive=<throttle>,<steering>,<seconds>
	const FString AutoDrive = FString(World->URL.GetOption(TEXT("TSAutoDrive="), TEXT("")));

	// Voice, for the unattended listen-server test. The channel has to be requested AFTER the seat,
	// because the server refuses a net the seat is not entitled to - a Commander is only a Commander
	// once TSAutoRole has round-tripped.
	const FString AutoVoiceChannel = FString(World->URL.GetOption(TEXT("TSAutoVoiceChannel="), TEXT("")));
	const FString AutoVoiceTalk = FString(World->URL.GetOption(TEXT("TSAutoVoiceTalk="), TEXT("")));

	switch (AutoAssignStage++)
	{
	case 0:
		// TSAutoName=<call sign>: an unattended player normally arrives under its machine name, because
		// the engine replaces any ?Name= on the connect URL with the login nickname, and only the menu's
		// login box sets that. SetName goes through ServerChangeName, the engine's own rename path.
		{
			const FString AutoName = FString(World->URL.GetOption(TEXT("TSAutoName="), TEXT("")));
			if (!AutoName.IsEmpty())
			{
				UE_LOG(LogTankSim, Log, TEXT("TSAuto: renaming this player to '%s'"), *AutoName);
				SetName(AutoName);
			}
		}
		// FIRST, before team or role. The play mode decides WHICH crew pawn is spawned and
		// possessed, so setting it later would seat the player in one pawn and then swap it.
		if (!AutoPlayMode.IsEmpty()) { TSPlayMode(AutoPlayMode); }
		break;
	case 1:
		if (!AutoTeam.IsEmpty()) { TSTeam(AutoTeam); }
		break;
	case 2:
		if (!AutoRole.IsEmpty()) { TSRole(AutoRole); }
		break;
	case 3:
		if (!AutoVoiceChannel.IsEmpty()) { TSVoiceChannel(AutoVoiceChannel); }
		break;
	case 4:
		if (!AutoStart.IsEmpty() && AutoStart != TEXT("0")) { TSStartMatch(); }
		break;
	case 5:
		// Baseline BEFORE any input: on a sloped map the tank is already rolling, so the after
		// reading only means something next to this one.
		UE_LOG(LogTankSim, Log, TEXT("TSAuto: --- before drive ---"));
		TSTankStatus();
		if (!AutoDrive.IsEmpty())
		{
			TArray<FString> Parts;
			AutoDrive.ParseIntoArray(Parts, TEXT(","));
			const float Throttle = Parts.IsValidIndex(0) ? FCString::Atof(*Parts[0]) : 1.f;
			const float Steering = Parts.IsValidIndex(1) ? FCString::Atof(*Parts[1]) : 0.f;
			const float Seconds = Parts.IsValidIndex(2) ? FCString::Atof(*Parts[2]) : 5.f;
			TSDrive(Throttle, Steering, Seconds);
		}
		break;
	case 6:
	case 7:
	case 8:
	{
		const FString AutoFire = FString(World->URL.GetOption(TEXT("TSAutoFire="), TEXT("")));
		if (!AutoFire.IsEmpty())
		{
			TSFire(AutoFire);
		}

		// Only on the first of the three, so a 3s key does not get re-triggered twice on top of
		// itself and report a hold far longer than asked for.
		if (AutoAssignStage == 7 && !AutoVoiceTalk.IsEmpty())
		{
			TSVoiceTalk(FCString::Atof(*AutoVoiceTalk));
			TSVoiceStatus();
		}

		UE_LOG(LogTankSim, Log, TEXT("TSAuto: --- during drive/fire ---"));
		TSTankStatus();
		break;
	}
	default:
		GetWorldTimerManager().ClearTimer(AutoAssignTimerHandle);
		UE_LOG(LogTankSim, Log, TEXT("TSAuto: sequence complete."));
		break;
	}
#endif
}

void ATSTankPlayerController::RunAutoSession()
{
#if !UE_BUILD_SHIPPING
	if (!GetWorld())
	{
		return;
	}
	if (FCString::Atoi(GetWorld()->URL.GetOption(TEXT("TSAutoHost="), TEXT("0"))) != 0)
	{
		TSHost();
	}
	else if (FCString::Atoi(GetWorld()->URL.GetOption(TEXT("TSAutoJoin="), TEXT("0"))) != 0)
	{
		TSJoinFirst();
	}
#endif
}

void ATSTankPlayerController::RunAutoAI()
{
#if !UE_BUILD_SHIPPING
	if (!GetWorld())
	{
		return;
	}
	if (!HasAuthority() || !IsLocalController())
	{
		UE_LOG(LogTankSim, Warning, TEXT("TSAutoAI: ignored - AI tanks are spawned by the host. Pass it on the server's URL."));
		return;
	}

	// One troop per ';'. Fields: x,y,yaw,count,formation,side,difficulty,tank (trailing ones optional).
	TArray<FString> Troops;
	FString(GetWorld()->URL.GetOption(TEXT("TSAutoAI="), TEXT(""))).ParseIntoArray(Troops, TEXT(";"));
	for (const FString& Troop : Troops)
	{
		TArray<FString> F;
		Troop.ParseIntoArray(F, TEXT(","), false);
		if (F.Num() < 3)
		{
			UE_LOG(LogTankSim, Warning, TEXT("TSAutoAI: '%s' needs at least x,y,yaw."), *Troop);
			continue;
		}
		auto Field = [&F](int32 Index) { return F.IsValidIndex(Index) ? F[Index].TrimStartAndEnd() : FString(); };
		UE_LOG(LogTankSim, Log, TEXT("TSAutoAI: spawning troop '%s'."), *Troop);
		TSSpawnAIAt(FCString::Atof(*Field(0)), FCString::Atof(*Field(1)), FCString::Atof(*Field(2)),
			Field(3).IsEmpty() ? 3 : FCString::Atoi(*Field(3)), Field(4), Field(5), Field(6), Field(7));
	}
#endif
}

void ATSTankPlayerController::TSHost()
{
#if !UE_BUILD_SHIPPING
	if (UTSSessionSubsystem* Sessions = GetGameInstance() ? GetGameInstance()->GetSubsystem<UTSSessionSubsystem>() : nullptr)
	{
		UE_LOG(LogTankSim, Log, TEXT("TSHost: hosting a LAN session."));
		Sessions->CreateSession(12, true, false);
	}
#endif
}

void ATSTankPlayerController::TSJoinFirst()
{
#if !UE_BUILD_SHIPPING
	if (UTSSessionSubsystem* Sessions = GetGameInstance() ? GetGameInstance()->GetSubsystem<UTSSessionSubsystem>() : nullptr)
	{
		UE_LOG(LogTankSim, Log, TEXT("TSJoinFirst: searching the LAN and joining the first session found."));
		Sessions->FindAndJoinFirstSession(8);
	}
#endif
}

void ATSTankPlayerController::OnRep_PlayerState()
{
	Super::OnRep_PlayerState();

	// The possessed crew pawn binds its role input from NotifyControllerChanged and its own
	// OnRep_PlayerState - and on a client both can run before THIS pointer replicates, leaving the pawn
	// subscribed to nothing. Re-run it now that the PlayerState exists, or a seated Driver never gets
	// IMC_Driver and cannot drive. Safe to repeat: RefreshCrewBinding is idempotent.
	if (ATSCrewPawn* CrewPawn = Cast<ATSCrewPawn>(GetPawn()))
	{
		CrewPawn->RefreshCrewBinding();
	}

	if (ATSTankPlayerState* PS = GetTankPlayerState())
	{
		PS->OnAssignmentChanged.AddUniqueDynamic(this, &ATSTankPlayerController::HandleAssignmentChanged);
	}
	RefreshSelectionUI();
}

void ATSTankPlayerController::HandleAssignmentChanged()
{
	RefreshSelectionUI();
	RefreshRoleDebugWidget();
	RefreshCommanderScreen();
	RefreshHostVoicePanel();
	RefreshHostAIPanel();
	RefreshHostEnvironmentPanel();
	RefreshHostDock();

	// A Commander changing station (or losing the seat) changes whether the cursor should be up.
	ApplyInputModeForLocalState();
}

ETSCommanderStation ATSTankPlayerController::GetCommanderStation() const
{
	const ATSTankPlayerState* PS = GetTankPlayerState();
	return PS ? PS->GetCommanderStation() : ETSCommanderStation::Scope;
}

bool ATSTankPlayerController::IsLocalCommander() const
{
	const ATSTankPlayerState* PS = GetTankPlayerState();
	return IsLocalController() && PS && !PS->IsHost() && PS->GetCrewRole() == ETSCrewRole::Commander;
}

void ATSTankPlayerController::ToggleCommanderStation()
{
	SetCommanderStation(GetCommanderStation() == ETSCommanderStation::Screen
		? ETSCommanderStation::Scope : ETSCommanderStation::Screen);
}

void ATSTankPlayerController::SetCommanderStation(ETSCommanderStation NewStation)
{
	if (!IsLocalCommander())
	{
		UE_LOG(LogTankSim, Log, TEXT("SetCommanderStation: ignored - this player is not a Commander."));
		return;
	}
	ServerSetCommanderStation(NewStation);
}

bool ATSTankPlayerController::ServerSetCommanderStation_Validate(ETSCommanderStation NewStation)
{
	return true;
}

void ATSTankPlayerController::ServerSetCommanderStation_Implementation(ETSCommanderStation NewStation)
{
	// Re-checked here: the client's own check is a courtesy, a Server RPC's HasAuthority is not.
	ATSTankPlayerState* PS = GetTankPlayerState();
	if (!PS || PS->IsHost() || PS->GetCrewRole() != ETSCrewRole::Commander)
	{
		UE_LOG(LogTankSim, Log, TEXT("ServerSetCommanderStation: refused for '%s' - not a Commander."),
			*GetNameSafe(PlayerState));
		return;
	}

	PS->SetCommanderStation(NewStation);
	UE_LOG(LogTankSim, Log, TEXT("ServerSetCommanderStation: '%s' -> %s"), *GetNameSafe(PlayerState),
		NewStation == ETSCommanderStation::Screen ? TEXT("SCREEN") : TEXT("SCOPE"));
}

void ATSTankPlayerController::TSCommanderStation(const FString& Station)
{
	if (Station.Equals(TEXT("screen"), ESearchCase::IgnoreCase))
	{
		SetCommanderStation(ETSCommanderStation::Screen);
	}
	else if (Station.Equals(TEXT("scope"), ESearchCase::IgnoreCase))
	{
		SetCommanderStation(ETSCommanderStation::Scope);
	}
	else
	{
		ToggleCommanderStation();
	}
}

bool ATSTankPlayerController::WantsCommanderScreenCursor() const
{
	if (IsLocalCommander() && GetCommanderStation() == ETSCommanderStation::Screen)
	{
		return true;
	}

	// The Driver clicks their in-world panel. They have no mouse look, so the cursor costs nothing.
	const ATSTankPlayerState* PS = GetTankPlayerState();
	return IsLocalController() && PS && !PS->IsHost() && PS->GetCrewRole() == ETSCrewRole::Driver;
}

void ATSTankPlayerController::RefreshSelectionUI()
{
	if (!IsLocalController())
	{
		return;
	}

	if (IsOnMenuMap())
	{
		// The menu is entirely mouse-driven, and nothing else turns the cursor on: bShowMouseCursor
		// was only ever set inside ShowTeam/RoleSelectionUI, which do not run on the menu map (and
		// do not run at all while bAutoShowSelectionUI is false, the host-driven default). Without
		// this the session browser is on screen with no pointer to click it.
		HideSelectionUI();
		return;
	}

	ATSTankPlayerState* PS = GetTankPlayerState();
	if (!PS)
	{
		return;
	}

	if (!bAutoShowSelectionUI)
	{
		// Host-driven lobby: assignment happens in the debug/lobby console, not in a panel that pops
		// up over whatever the player is looking at.
		HideSelectionUI();
		return;
	}

	const ETSTeamId CurrentTeam = PS->GetTeamId();
	const ETSCrewRole CurrentRole = PS->GetCrewRole();

	if (CurrentTeam == ETSTeamId::None)
	{
		ShowTeamSelectionUI();
	}
	else if (CurrentRole == ETSCrewRole::None)
	{
		ShowRoleSelectionUI();
	}
	else
	{
		HideSelectionUI();
	}
}

void ATSTankPlayerController::ShowTeamSelectionUI()
{
	if (!IsLocalController())
	{
		return;
	}

	if (ActiveRoleSelectionWidget)
	{
		ActiveRoleSelectionWidget->RemoveFromParent();
		ActiveRoleSelectionWidget = nullptr;
	}

	if (!ActiveTeamSelectionWidget)
	{
		TSubclassOf<UUserWidget> ClassToUse = TeamSelectionWidgetClass;
		if (!ClassToUse)
		{
			ClassToUse = StaticLoadClass(UUserWidget::StaticClass(), nullptr, TEXT("/Game/TankSimulation/UI/WBP_TeamSelection.WBP_TeamSelection_C"));
		}

		if (ClassToUse)
		{
			ActiveTeamSelectionWidget = CreateWidget<UUserWidget>(this, ClassToUse);
			if (ActiveTeamSelectionWidget)
			{
				ActiveTeamSelectionWidget->AddToViewport(10);
			}
		}
	}

	ApplyInputModeForLocalState();
}

void ATSTankPlayerController::ShowRoleSelectionUI()
{
	if (!IsLocalController())
	{
		return;
	}

	if (ActiveTeamSelectionWidget)
	{
		ActiveTeamSelectionWidget->RemoveFromParent();
		ActiveTeamSelectionWidget = nullptr;
	}

	if (!ActiveRoleSelectionWidget)
	{
		TSubclassOf<UUserWidget> ClassToUse = RoleSelectionWidgetClass;
		if (!ClassToUse)
		{
			ClassToUse = StaticLoadClass(UUserWidget::StaticClass(), nullptr, TEXT("/Game/TankSimulation/UI/WBP_RoleSelection.WBP_RoleSelection_C"));
		}

		if (ClassToUse)
		{
			ActiveRoleSelectionWidget = CreateWidget<UUserWidget>(this, ClassToUse);
			if (ActiveRoleSelectionWidget)
			{
				ActiveRoleSelectionWidget->AddToViewport(10);
			}
		}
	}

	ApplyInputModeForLocalState();
}

void ATSTankPlayerController::HideSelectionUI()
{
	if (!IsLocalController())
	{
		return;
	}

	if (ActiveTeamSelectionWidget)
	{
		ActiveTeamSelectionWidget->RemoveFromParent();
		ActiveTeamSelectionWidget = nullptr;
	}

	if (ActiveRoleSelectionWidget)
	{
		ActiveRoleSelectionWidget->RemoveFromParent();
		ActiveRoleSelectionWidget = nullptr;
	}

	// NOT an unconditional GameOnly: the menu map and a focused lobby console both still need the
	// cursor, and this runs on every assignment change.
	ApplyInputModeForLocalState();
}

// --- Team / role selection ------------------------------------------------------------------

void ATSTankPlayerController::ServerRequestTeamChange_Implementation(ETSTeamId NewTeam)
{
	if (ATSGameMode* GM = GetWorld()->GetAuthGameMode<ATSGameMode>())
	{
		GM->TryAssignTeam(this, NewTeam);
	}
}

bool ATSTankPlayerController::ServerRequestTeamChange_Validate(ETSTeamId NewTeam)
{
	return NewTeam != ETSTeamId::None;
}

bool ATSTankPlayerController::IsMatchHost() const
{
	// Reads the replicated ATSTankPlayerState::bIsHost that ATSGameMode stamps in PostLogin, so this
	// answers correctly on every machine - a client needs to know it is not the host to hide the
	// assignment console, and the server needs to know which of its many controller proxies is.
	// (The old HasAuthority() && IsLocalController() test was only ever true on the host's own
	// machine, and only on a listen server.)
	const ATSTankPlayerState* PS = GetTankPlayerState();
	return PS && PS->IsHost();
}

APlayerController* ATSTankPlayerController::ResolveControllerForPlayerState(APlayerState* TargetPlayerState) const
{
	if (!TargetPlayerState)
	{
		return nullptr;
	}

	if (APlayerController* OwningPC = TargetPlayerState->GetOwner<APlayerController>())
	{
		return OwningPC;
	}

	if (UWorld* World = GetWorld())
	{
		for (FConstPlayerControllerIterator It = World->GetPlayerControllerIterator(); It; ++It)
		{
			if (APlayerController* TestPC = It->Get())
			{
				if (TestPC->PlayerState == TargetPlayerState)
				{
					return TestPC;
				}
			}
		}
	}

	return nullptr;
}

void ATSTankPlayerController::ServerHostAssignPlayerToTeam_Implementation(APlayerState* TargetPlayerState, ETSTeamId NewTeam)
{
	if (!IsMatchHost() || NewTeam == ETSTeamId::None)
	{
		return;
	}

	APlayerController* TargetPC = ResolveControllerForPlayerState(TargetPlayerState);
	ATSGameMode* GM = TargetPC ? GetWorld()->GetAuthGameMode<ATSGameMode>() : nullptr;
	if (!GM)
	{
		return;
	}

	const bool bAssigned = GM->TryAssignTeam(TargetPC, NewTeam);
	UE_LOG(LogTankSim, Log, TEXT("Host assign team: '%s' -> %s (%s)"),
		*TargetPlayerState->GetPlayerName(), *UTSTypeUtils::TeamIdToString(NewTeam),
		bAssigned ? TEXT("ok") : TEXT("rejected"));
}

bool ATSTankPlayerController::ServerHostAssignPlayerToTeam_Validate(APlayerState* TargetPlayerState, ETSTeamId NewTeam)
{
	return NewTeam != ETSTeamId::None;
}

void ATSTankPlayerController::ServerHostAssignPlayerToRole_Implementation(APlayerState* TargetPlayerState, ETSCrewRole NewRole)
{
	if (!IsMatchHost() || NewRole == ETSCrewRole::None)
	{
		return;
	}

	APlayerController* TargetPC = ResolveControllerForPlayerState(TargetPlayerState);
	ATSGameMode* GM = TargetPC ? GetWorld()->GetAuthGameMode<ATSGameMode>() : nullptr;
	if (!GM)
	{
		return;
	}

	const bool bAssigned = GM->TryAssignRole(TargetPC, NewRole);
	UE_LOG(LogTankSim, Log, TEXT("Host assign role: '%s' -> %s (%s)"),
		*TargetPlayerState->GetPlayerName(), *UTSTypeUtils::CrewRoleToString(NewRole),
		bAssigned ? TEXT("ok") : TEXT("rejected - seat taken, or the player has no team yet"));

	// Tell the assigned player's own client, so their UI reacts the same way it would to a self-pick.
	if (ATSTankPlayerController* TargetTankPC = Cast<ATSTankPlayerController>(TargetPC))
	{
		TargetTankPC->ClientRoleRequestResult(NewRole, bAssigned);
	}
}

bool ATSTankPlayerController::ServerHostAssignPlayerToRole_Validate(APlayerState* TargetPlayerState, ETSCrewRole NewRole)
{
	return NewRole != ETSCrewRole::None;
}

void ATSTankPlayerController::ServerHostClearPlayerAssignment_Implementation(APlayerState* TargetPlayerState)
{
	if (!IsMatchHost())
	{
		return;
	}

	APlayerController* TargetPC = ResolveControllerForPlayerState(TargetPlayerState);
	ATSGameMode* GM = TargetPC ? GetWorld()->GetAuthGameMode<ATSGameMode>() : nullptr;
	if (!GM)
	{
		return;
	}

	GM->ClearAssignment(TargetPC);
	UE_LOG(LogTankSim, Log, TEXT("Host cleared assignment for '%s'."), *TargetPlayerState->GetPlayerName());
}

bool ATSTankPlayerController::ServerHostClearPlayerAssignment_Validate(APlayerState* TargetPlayerState)
{
	return true;
}

void ATSTankPlayerController::ServerRequestStartMatch_Implementation()
{
	// Re-checked here, not just on the button: a Server RPC's HasAuthority() is trivially true, so a
	// modified client could otherwise start the match for everyone.
	if (!IsMatchHost())
	{
		return;
	}

	if (ATSGameMode* GM = GetWorld()->GetAuthGameMode<ATSGameMode>())
	{
		GM->StartTankMatch();
	}
}

bool ATSTankPlayerController::ServerRequestStartMatch_Validate()
{
	return true;
}

void ATSTankPlayerController::ServerHostSetTeamAlertState_Implementation(ETSTeamId TeamId, ETSTeamAlertState NewState)
{
	// Re-checked here, not just on the button: a Server RPC's HasAuthority() is trivially true.
	if (!IsMatchHost())
	{
		return;
	}

	ATSGameState* GS = GetWorld()->GetGameState<ATSGameState>();
	const bool bSet = GS && GS->SetTeamAlertState(TeamId, NewState);
	UE_LOG(LogTankSim, Log, TEXT("Host set team alert: %s -> %s (%s)"),
		*UTSTypeUtils::TeamIdToString(TeamId), *UTSTypeUtils::TeamAlertStateToString(NewState),
		bSet ? TEXT("ok") : TEXT("rejected"));
}

bool ATSTankPlayerController::ServerHostSetTeamAlertState_Validate(ETSTeamId TeamId, ETSTeamAlertState NewState)
{
	return TeamId != ETSTeamId::None;
}

void ATSTankPlayerController::ServerRequestRoleChange_Implementation(ETSCrewRole NewRole)
{
	bool bAssigned = false;
	if (ATSGameMode* GM = GetWorld()->GetAuthGameMode<ATSGameMode>())
	{
		bAssigned = GM->TryAssignRole(this, NewRole);
	}
	ClientRoleRequestResult(NewRole, bAssigned);
}

bool ATSTankPlayerController::ServerRequestRoleChange_Validate(ETSCrewRole NewRole)
{
	return NewRole != ETSCrewRole::None;
}

void ATSTankPlayerController::ClientRoleRequestResult_Implementation(ETSCrewRole RequestedRole, bool bAccepted)
{
	OnRoleRequestResult.Broadcast(RequestedRole, bAccepted);
}

void ATSTankPlayerController::ReadyToSpawn()
{
	if (HasAuthority())
	{
		if (ATSGameMode* GM = GetWorld()->GetAuthGameMode<ATSGameMode>())
		{
			GM->HandlePlayerReadyToSpawn(this);
		}
	}
	else
	{
		ServerReadyToSpawn();
	}
}

void ATSTankPlayerController::ServerReadyToSpawn_Implementation()
{
	if (ATSGameMode* GM = GetWorld()->GetAuthGameMode<ATSGameMode>())
	{
		GM->HandlePlayerReadyToSpawn(this);
	}
}

bool ATSTankPlayerController::ServerReadyToSpawn_Validate()
{
	return true;
}

// --- Tank gameplay requests ------------------------------------------------------------------

void ATSTankPlayerController::ServerSetDriveInput_Implementation(float Throttle, float Steering)
{
	if (APawn* Tank = GetAssignedTank())
	{
		if (UTSTankControlComponent* Control = Tank->FindComponentByClass<UTSTankControlComponent>())
		{
			Control->TryApplyDriveInput(GetTankPlayerState(), Throttle, Steering);
		}
	}
}

bool ATSTankPlayerController::ServerSetDriveInput_Validate(float Throttle, float Steering)
{
	return FMath::IsFinite(Throttle) && FMath::IsFinite(Steering)
		&& FMath::Abs(Throttle) <= 1.5f && FMath::Abs(Steering) <= 1.5f;
}

void ATSTankPlayerController::ServerDriverControl_Implementation(ETSDriverControl Control, float Value)
{
	const APawn* Tank = GetAssignedTank();
	UTSDriverControlsComponent* Controls = Tank ? Tank->FindComponentByClass<UTSDriverControlsComponent>() : nullptr;
	if (!Controls)
	{
		return;
	}
	const ETSDriverControlResult Result = Controls->TryControl(GetTankPlayerState(), Control, Value);
	if (Result != ETSDriverControlResult::Done)
	{
		ClientDriverControlRefused(Result);
	}
}

bool ATSTankPlayerController::ServerDriverControl_Validate(ETSDriverControl Control, float Value)
{
	return Control <= ETSDriverControl::BrakePedal && FMath::IsFinite(Value);
}

void ATSTankPlayerController::ClientDriverControlRefused_Implementation(ETSDriverControlResult Reason)
{
	const TCHAR* Text = Reason == ETSDriverControlResult::NeedsManual ? TEXT("AUTOMATIC GEARS ARE ON")
		: Reason == ETSDriverControlResult::NeedsClutch ? TEXT("PRESS THE CLUTCH TO CHANGE GEAR")
		: Reason == ETSDriverControlResult::TooFast ? TEXT("GEAR LOCKED: ENGINE TOO FAST")
		: Reason == ETSDriverControlResult::NeedsNeutral ? TEXT("NEUTRAL OR CLUTCH DOWN TO START THE ENGINE")
		: Reason == ETSDriverControlResult::EngineOff ? TEXT("THE ENGINE IS OFF: PRESS O OR THE STARTER BUTTON")
		: Reason == ETSDriverControlResult::EndOfTravel ? TEXT("NO FURTHER GEAR") : TEXT("NOT THE DRIVER");
	UE_LOG(LogTankSim, Log, TEXT("[DriverControls] refused: %s"), Text);
	if (GEngine)
	{
		GEngine->AddOnScreenDebugMessage(reinterpret_cast<uint64>(this), 2.f, FColor::White, Text);
	}
}

void ATSTankPlayerController::ServerAimTurret_Implementation(FVector_NetQuantize AimPoint)
{
	if (APawn* Tank = GetAssignedTank())
	{
		if (UTSTankWeaponComponent* Weapon = Tank->FindComponentByClass<UTSTankWeaponComponent>())
		{
			Weapon->TryAimTurret(GetTankPlayerState(), AimPoint);
		}
	}
}

bool ATSTankPlayerController::ServerAimTurret_Validate(FVector_NetQuantize AimPoint)
{
	return !AimPoint.ContainsNaN();
}

void ATSTankPlayerController::ServerFireMainCannon_Implementation()
{
	if (APawn* Tank = GetAssignedTank())
	{
		if (UTSTankWeaponComponent* Weapon = Tank->FindComponentByClass<UTSTankWeaponComponent>())
		{
			Weapon->TryFireMainCannon(GetTankPlayerState());
		}
	}
}

bool ATSTankPlayerController::ServerFireMainCannon_Validate()
{
	return true;
}

void ATSTankPlayerController::ServerReportBuildingHit_Implementation(const FTSBuildingHit& Hit)
{
	if (UTSDestructionSubsystem* Destruction = GetWorld()->GetSubsystem<UTSDestructionSubsystem>())
	{
		Destruction->ReportHit(Hit);
	}
}

void ATSTankPlayerController::ServerFireMachineGun_Implementation()
{
	if (APawn* Tank = GetAssignedTank())
	{
		if (UTSTankWeaponComponent* Weapon = Tank->FindComponentByClass<UTSTankWeaponComponent>())
		{
			Weapon->TryFireMachineGun(GetTankPlayerState());
		}
	}
}

bool ATSTankPlayerController::ServerFireMachineGun_Validate()
{
	return true;
}

void ATSTankPlayerController::ServerFire_Implementation()
{
	if (APawn* Tank = GetAssignedTank())
	{
		if (UTSTankWeaponComponent* Weapon = Tank->FindComponentByClass<UTSTankWeaponComponent>())
		{
			Weapon->TryFire(GetTankPlayerState());
		}
	}
}

bool ATSTankPlayerController::ServerFire_Validate()
{
	return true;
}

void ATSTankPlayerController::ServerSelectWeapon_Implementation(ETSWeaponSlot Slot)
{
	if (APawn* Tank = GetAssignedTank())
	{
		if (UTSTankWeaponComponent* Weapon = Tank->FindComponentByClass<UTSTankWeaponComponent>())
		{
			Weapon->TrySelectWeapon(GetTankPlayerState(), Slot);
		}
	}
}

bool ATSTankPlayerController::ServerSelectWeapon_Validate(ETSWeaponSlot Slot)
{
	return true;
}

void ATSTankPlayerController::ServerRequestReload_Implementation()
{
	if (APawn* Tank = GetAssignedTank())
	{
		if (UTSTankWeaponComponent* Weapon = Tank->FindComponentByClass<UTSTankWeaponComponent>())
		{
			Weapon->TryReload(GetTankPlayerState());
		}
	}
}

bool ATSTankPlayerController::ServerRequestReload_Validate()
{
	return true;
}

void ATSTankPlayerController::ServerRequestCommanderIntelRefresh_Implementation()
{
	if (APawn* Tank = GetAssignedTank())
	{
		if (UTSTankCommanderComponent* Commander = Tank->FindComponentByClass<UTSTankCommanderComponent>())
		{
			Commander->TryRefreshIntel(GetTankPlayerState());
		}
	}
}

bool ATSTankPlayerController::ServerRequestCommanderIntelRefresh_Validate()
{
	return true;
}

void ATSTankPlayerController::ServerIssueCrewCommand_Implementation(ETSCrewCommand Command)
{
	if (APawn* Tank = GetAssignedTank())
	{
		if (UTSTankCommanderComponent* Commander = Tank->FindComponentByClass<UTSTankCommanderComponent>())
		{
			Commander->TryIssueCommand(GetTankPlayerState(), Command);
		}
	}
}

bool ATSTankPlayerController::ServerIssueCrewCommand_Validate(ETSCrewCommand Command)
{
	return Command != ETSCrewCommand::None;
}

void ATSTankPlayerController::TSVRDiag()
{
#if !UE_BUILD_SHIPPING
	UE_LOG(LogTankSim, Log, TEXT("===== TSVRDiag ====="));

	// --- 1. VR / XR state -----------------------------------------------------------------------
	UE_LOG(LogTankSim, Log, TEXT("[VR] HMDAvailable=%s VRModeActive=%s HeadTracking=%s"),
		UTSVRModeLibrary::IsHMDAvailable() ? TEXT("yes") : TEXT("NO"),
		UTSVRModeLibrary::IsVRModeActive() ? TEXT("yes") : TEXT("NO"),
		UTSVRModeLibrary::IsHeadTrackingActive() ? TEXT("yes") : TEXT("NO"));

	if (GEngine && GEngine->XRSystem.IsValid())
	{
		UE_LOG(LogTankSim, Log, TEXT("[VR] XRSystem='%s' hmdConnected=%s"),
			*GEngine->XRSystem->GetSystemName().ToString(),
			GEngine->XRSystem->IsHeadTrackingAllowed() ? TEXT("yes") : TEXT("NO"));
	}
	else
	{
		UE_LOG(LogTankSim, Warning, TEXT("[VR] no XRSystem - this instance does not own the headset."));
	}

	// --- 2. Who am I ----------------------------------------------------------------------------
	const ATSTankPlayerState* PS = GetPlayerState<ATSTankPlayerState>();
	UE_LOG(LogTankSim, Log, TEXT("[Who] pawn=%s local=%s host=%s team=%d role=%d"),
		*GetNameSafe(GetPawn()),
		IsLocalController() ? TEXT("yes") : TEXT("NO"),
		(PS && PS->IsHost()) ? TEXT("yes") : TEXT("no"),
		PS ? static_cast<int32>(PS->GetTeamId()) : -1,
		PS ? static_cast<int32>(PS->GetCrewRole()) : -1);

	// --- 3. Which mapping contexts are ACTUALLY applied ------------------------------------------
	// The asset can be perfect and still never be added. This distinguishes those two cases.
	const ULocalPlayer* LP = GetLocalPlayer();
	UEnhancedInputLocalPlayerSubsystem* EIS =
		LP ? LP->GetSubsystem<UEnhancedInputLocalPlayerSubsystem>() : nullptr;

	if (!EIS)
	{
		UE_LOG(LogTankSim, Error, TEXT("[IMC] no EnhancedInput subsystem - no input can work at all."));
	}
	else
	{
		static const TCHAR* ContextPaths[] = {
			TEXT("/Game/TankSimulation/Input/Contexts/IMC_Shared.IMC_Shared"),
			TEXT("/Game/TankSimulation/Input/Contexts/IMC_Driver.IMC_Driver"),
			TEXT("/Game/TankSimulation/Input/Contexts/IMC_Gunner.IMC_Gunner"),
			TEXT("/Game/TankSimulation/Input/Contexts/IMC_Commander.IMC_Commander"),
			TEXT("/Game/TankSimulation/Input/Contexts/IMC_VR_Widget.IMC_VR_Widget"),
		};
		for (const TCHAR* Path : ContextPaths)
		{
			const UInputMappingContext* Ctx = LoadObject<UInputMappingContext>(nullptr, Path);
			UE_LOG(LogTankSim, Log, TEXT("[IMC] %-16s applied=%s"),
				Ctx ? *Ctx->GetName() : TEXT("<load failed>"),
				(Ctx && EIS->HasMappingContext(Ctx)) ? TEXT("YES") : TEXT("no"));
		}

		// --- 4. Live action values ---------------------------------------------------------------
		// Hold a stick while running this. A non-zero value proves the whole key -> OpenXR ->
		// Enhanced Input chain works and the fault is downstream; all-zero proves the opposite.
		// NOT named 'PI': UE defines PI as a math macro, so the declaration expands to a constant and
		// fails with a bare "syntax error: 'constant'". Same family as the Role / Mesh traps.
		if (const UEnhancedPlayerInput* PlayerInputPtr = EIS->GetPlayerInput())
		{
			static const TCHAR* ActionPaths[] = {
				TEXT("/Game/TankSimulation/Input/Actions/IA_Drive.IA_Drive"),
				TEXT("/Game/TankSimulation/Input/Actions/IA_AimTurret.IA_AimTurret"),
				TEXT("/Game/TankSimulation/Input/Actions/IA_FireMainCannon.IA_FireMainCannon"),
				TEXT("/Game/TankSimulation/Input/Actions/IA_FireMachineGun.IA_FireMachineGun"),
			};
			for (const TCHAR* Path : ActionPaths)
			{
				const UInputAction* Action = LoadObject<UInputAction>(nullptr, Path);
				if (!Action)
				{
					continue;
				}
				const FVector V = PlayerInputPtr->GetActionValue(Action).Get<FVector>();
				UE_LOG(LogTankSim, Log, TEXT("[Action] %-18s value=(%.3f, %.3f, %.3f)"),
					*Action->GetName(), V.X, V.Y, V.Z);
			}
		}
	}

	// --- 5. What is on screen -------------------------------------------------------------------
	// "The UI is still in my face" needs to name the widget actually in the viewport, rather than
	// assuming it is the one we already disabled.
	TArray<UUserWidget*> Widgets;
	UWidgetBlueprintLibrary::GetAllWidgetsOfClass(this, Widgets, UUserWidget::StaticClass(), false);
	int32 InViewport = 0;
	for (const UUserWidget* W : Widgets)
	{
		if (W && W->IsInViewport())
		{
			++InViewport;
			UE_LOG(LogTankSim, Log, TEXT("[Widget] IN VIEWPORT: %s (class %s) visibility=%d"),
				*W->GetName(), *GetNameSafe(W->GetClass()), static_cast<int32>(W->GetVisibility()));
		}
	}
	UE_LOG(LogTankSim, Log, TEXT("[Widget] %d widget(s) in viewport, %d total"), InViewport, Widgets.Num());

	// World-space panels are a separate mechanism and do not appear above.
	if (const APawn* P = GetPawn())
	{
		TArray<UWidgetComponent*> Panels;
		P->GetComponents<UWidgetComponent>(Panels);
		for (const UWidgetComponent* Panel : Panels)
		{
			UE_LOG(LogTankSim, Log, TEXT("[Panel] %s widgetClass=%s visible=%s hiddenInGame=%s"),
				*Panel->GetName(), *GetNameSafe(Panel->GetWidgetClass()),
				Panel->IsVisible() ? TEXT("YES") : TEXT("no"),
				Panel->bHiddenInGame ? TEXT("yes") : TEXT("no"));
		}
	}

	UE_LOG(LogTankSim, Log, TEXT("===== end TSVRDiag ====="));
#endif
}

void ATSTankPlayerController::PlayerTick(float DeltaTime)
{
	Super::PlayerTick(DeltaTime);
	LogVRInputHeartbeat(DeltaTime);
	UpdateVoiceTransmitState(DeltaTime);

	CrewHUDSweepTimer -= DeltaTime;
	if (CrewHUDSweepTimer <= 0.f)
	{
		CrewHUDSweepTimer = 0.5f;
		UpdateScreenSpaceCrewHUDs();
	}
}

void ATSTankPlayerController::UpdateScreenSpaceCrewHUDs()
{
	if (!IsLocalController())
	{
		return;
	}

	// Polled, not event-driven: the HUDs are created by Blueprint graphs bound to the same assignment
	// delegate as everything else, in no guaranteed order, so a one-shot pass can run before they exist.
	TArray<UUserWidget*> Found;
	UWidgetBlueprintLibrary::GetAllWidgetsOfClass(this, Found, UTSHUDWidgetBase::StaticClass(), /*TopLevelOnly=*/true);

	// Viewport widgets owned by this player only. A UWidgetComponent's widget (the in-tank Commander
	// screen) is top-level too but never in the viewport, so it is left alone. The screen-space
	// Commander screen has its own VR gate (RefreshCommanderScreen) and is skipped here.
	TMap<UClass*, UUserWidget*> Newest;
	TArray<UUserWidget*> Mine;
	for (UUserWidget* W : Found)
	{
		if (!W || !W->IsInViewport() || W->GetOwningPlayer() != this || W->IsA<UTSCommanderScreenWidget>())
		{
			continue;
		}
		Mine.Add(W);
		UUserWidget*& NewestOfClass = Newest.FindOrAdd(W->GetClass());
		// Object serial order stands in for creation order: a later CreateWidget gets a higher index.
		if (!NewestOfClass || W->GetUniqueID() > NewestOfClass->GetUniqueID())
		{
			NewestOfClass = W;
		}
	}

	for (UUserWidget* W : Mine)
	{
		if (Newest.FindRef(W->GetClass()) != W)
		{
			W->RemoveFromParent();
		}
	}

	const bool bHide = WillPlayInVR() && !IsMatchHost();
	for (const TPair<UClass*, UUserWidget*>& Pair : Newest)
	{
		UUserWidget* W = Pair.Value;
		if (bHide && W->GetVisibility() != ESlateVisibility::Collapsed)
		{
			W->SetVisibility(ESlateVisibility::Collapsed);
			CrewHUDsHiddenForVR.AddUnique(W);
		}
	}
	if (!bHide && CrewHUDsHiddenForVR.Num() > 0)
	{
		for (const TWeakObjectPtr<UUserWidget>& Weak : CrewHUDsHiddenForVR)
		{
			if (UUserWidget* W = Weak.Get())
			{
				W->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
			}
		}
		CrewHUDsHiddenForVR.Reset();
	}
}

void ATSTankPlayerController::LogVRInputHeartbeat(float DeltaTime)
{
#if !UE_BUILD_SHIPPING
	if (!bLogVRInputDiagnostics || !IsLocalController())
	{
		return;
	}

	const ATSTankPlayerState* PS = GetPlayerState<ATSTankPlayerState>();
	if (!PS || PS->GetCrewRole() == ETSCrewRole::None)
	{
		// No role means no context is applied by design; logging here would just be noise.
		return;
	}

	const ULocalPlayer* LP = GetLocalPlayer();
	UEnhancedInputLocalPlayerSubsystem* EIS =
		LP ? LP->GetSubsystem<UEnhancedInputLocalPlayerSubsystem>() : nullptr;
	const UEnhancedPlayerInput* PlayerInputPtr = EIS ? EIS->GetPlayerInput() : nullptr;
	if (!PlayerInputPtr)
	{
		return;
	}

	static const UInputAction* DriveAction =
		LoadObject<UInputAction>(nullptr, TEXT("/Game/TankSimulation/Input/Actions/IA_Drive.IA_Drive"));
	static const UInputAction* AimAction =
		LoadObject<UInputAction>(nullptr, TEXT("/Game/TankSimulation/Input/Actions/IA_AimTurret.IA_AimTurret"));

	const FVector Drive = DriveAction ? PlayerInputPtr->GetActionValue(DriveAction).Get<FVector>() : FVector::ZeroVector;
	const FVector Aim = AimAction ? PlayerInputPtr->GetActionValue(AimAction).Get<FVector>() : FVector::ZeroVector;

	const bool bNonZero = !Drive.IsNearlyZero() || !Aim.IsNearlyZero();

	// Log promptly while a stick is actually deflected, and only occasionally when everything is
	// idle - so a session that is doing nothing does not bury the moment something arrives.
	VRInputLogTimer += DeltaTime;
	const float Interval = bNonZero ? 0.5f : 5.f;

	// An edge (idle -> deflected, or back) is the interesting event, so never let the timer swallow it.
	if (VRInputLogTimer < Interval && bNonZero == bVRInputWasNonZero)
	{
		return;
	}
	VRInputLogTimer = 0.f;
	bVRInputWasNonZero = bNonZero;

	// Report what the TANK is doing on the same line as the input, because "input arrives but the
	// tank does not move" and "no input arrives" look identical from the player's seat. Gear and RPM
	// are the assertions that actually distinguish driving from rolling downhill on a slope.
	FString TankState = TEXT("tank=<none>");
	if (APawn* Tank = PS->GetAssignedTank())
	{
		// Non-const: GetThrottleInput and friends are not const-qualified on the Chaos component.
		if (UChaosWheeledVehicleMovementComponent* Move =
				Tank->FindComponentByClass<UChaosWheeledVehicleMovementComponent>())
		{
			TankState = FString::Printf(
				TEXT("gear=%d rpm=%.0f throttle=%.2f speed=%.1f"),
				Move->GetCurrentGear(), Move->GetEngineRotationSpeed(),
				Move->GetThrottleInput(), Tank->GetVelocity().Size());
		}
		else
		{
			TankState = TEXT("tank=<no movement component>");
		}
	}

	UE_LOG(LogTankSim, Log,
		TEXT("[VRInput] role=%d vr=%s | IA_Drive=(%.3f, %.3f) IA_AimTurret=(%.3f, %.3f) | %s | %s"),
		static_cast<int32>(PS->GetCrewRole()),
		UTSVRModeLibrary::IsVRModeActive() ? TEXT("on") : TEXT("off"),
		Drive.X, Drive.Y, Aim.X, Aim.Y,
		bNonZero ? TEXT("INPUT ARRIVING") : TEXT("nothing arriving"),
		*TankState);
#endif
}

// ---------------------------------------------------------------------------------------------
// Voice
//
// The client end. Policy lives on the server in UTSVoiceRouterSubsystem; what happens here is
// deciding whether THIS machine's microphone is open, and telling the server about it.
// ---------------------------------------------------------------------------------------------

FString ATSTankPlayerController::PushToTalkKeyDisplayName() const
{
	return PushToTalkKey.IsValid() ? PushToTalkKey.GetDisplayName(false).ToString() : TEXT("(unbound)");
}

UTSVoiceRouterSubsystem* ATSTankPlayerController::GetVoiceRouter() const
{
	return UTSVoiceRouterSubsystem::Get(this);
}

UTSVoiceSubsystem* ATSTankPlayerController::GetVoiceSubsystem() const
{
	return GetGameInstance() ? GetGameInstance()->GetSubsystem<UTSVoiceSubsystem>() : nullptr;
}

ETSVoiceChannel ATSTankPlayerController::GetVoiceChannel() const
{
	const ATSTankPlayerState* PS = GetTankPlayerState();
	return PS ? PS->GetVoiceChannel() : ETSVoiceChannel::None;
}

bool ATSTankPlayerController::CanChooseVoiceChannel() const
{
	const ATSTankPlayerState* PS = GetTankPlayerState();
	return PS && UTSVoiceRouterSubsystem::CanChooseChannel(PS->IsHost(), PS->GetCrewRole());
}

bool ATSTankPlayerController::IsOpenMicSeat() const
{
	if (!bOpenMicForCrewSeats)
	{
		return false;
	}

	const ATSTankPlayerState* PS = GetTankPlayerState();
	if (!PS || PS->IsHost())
	{
		return false;
	}

	const ETSCrewRole Seat = PS->GetCrewRole();
	return Seat == ETSCrewRole::Driver || Seat == ETSCrewRole::Gunner;
}

void ATSTankPlayerController::SetVoiceChannel(ETSVoiceChannel NewChannel)
{
	// Sent up even when this client believes it is not allowed. The server is the authority on the
	// seat, and a client whose PlayerState has not caught up would otherwise refuse its own valid
	// request - a silent failure indistinguishable from a broken button.
	ServerSetVoiceChannel(NewChannel);
}

void ATSTankPlayerController::ToggleVoiceChannel()
{
	SetVoiceChannel(GetVoiceChannel() == ETSVoiceChannel::Command ? ETSVoiceChannel::Crew : ETSVoiceChannel::Command);
}

bool ATSTankPlayerController::ServerSetVoiceChannel_Validate(ETSVoiceChannel NewChannel)
{
	return true;
}

void ATSTankPlayerController::ServerSetVoiceChannel_Implementation(ETSVoiceChannel NewChannel)
{
	if (UTSVoiceRouterSubsystem* Router = GetVoiceRouter())
	{
		Router->TrySetVoiceChannel(this, NewChannel);
	}
}

bool ATSTankPlayerController::IsAddressingTeam(ETSTeamId Team) const
{
	const ATSTankPlayerState* PS = GetTankPlayerState();
	return PS && PS->IsAddressingTeam(Team);
}

void ATSTankPlayerController::ToggleCommandVoiceTarget(ETSTeamId Team)
{
	const ATSTankPlayerState* PS = GetTankPlayerState();
	if (!PS || Team == ETSTeamId::None)
	{
		return;
	}

	// Built from the replicated selection and sent whole, so the server ends up with a set rather
	// than applying a toggle to whatever it happens to be holding. If this client's view is stale
	// the worst case is one wrong set that the next replication corrects; a lost toggle would leave
	// the two permanently out of step with nothing to resynchronise them.
	TArray<ETSTeamId> Targets = PS->GetCommandVoiceTargets();
	if (Targets.Contains(Team))
	{
		Targets.Remove(Team);
	}
	else
	{
		Targets.AddUnique(Team);
	}
	SetCommandVoiceTargets(Targets);
}

void ATSTankPlayerController::SetCommandVoiceTargets(const TArray<ETSTeamId>& Teams)
{
	ServerSetCommandVoiceTargets(Teams);
}

bool ATSTankPlayerController::ServerSetCommandVoiceTargets_Validate(const TArray<ETSTeamId>& Teams)
{
	// There are at most four teams, so anything larger is a malformed or hostile call. Validation
	// failure disconnects the caller, which is the right response to a client sending a payload the
	// game could never produce.
	return Teams.Num() <= 8;
}

void ATSTankPlayerController::ServerSetCommandVoiceTargets_Implementation(const TArray<ETSTeamId>& Teams)
{
	if (UTSVoiceRouterSubsystem* Router = GetVoiceRouter())
	{
		Router->TrySetCommandVoiceTargets(this, Teams);
	}
}

// --- Keying the microphone --------------------------------------------------------------------

void ATSTankPlayerController::VoiceKeyPressed()
{
	StartVoiceTransmit();
}

void ATSTankPlayerController::VoiceKeyReleased()
{
	StopVoiceTransmit();
}

void ATSTankPlayerController::StartVoiceTransmit()
{
	bVoiceKeyHeld = true;

	// Applied immediately rather than waiting for the next PlayerTick. A key press is the one moment
	// where latency is audible - the first syllable is lost if the gate opens a frame late.
	UpdateVoiceTransmitState(0.f);
}

void ATSTankPlayerController::StopVoiceTransmit()
{
	if (!bVoiceKeyHeld)
	{
		return;
	}
	bVoiceKeyHeld = false;
	GetWorldTimerManager().ClearTimer(TimedVoiceTransmitHandle);
	UpdateVoiceTransmitState(0.f);
}

void ATSTankPlayerController::StopTimedVoiceTransmit()
{
	StopVoiceTransmit();
}

void ATSTankPlayerController::UpdateVoiceTransmitState(float DeltaTime)
{
	if (!IsLocalController())
	{
		return;
	}

	const ATSTankPlayerState* PS = GetTankPlayerState();
	const bool bHasNet = PS && PS->GetVoiceChannel() != ETSVoiceChannel::None;
	const bool bOpenMic = IsOpenMicSeat();

	// The LOCAL gate: whether this machine produces voice packets at all. Held key, or an open-mic
	// seat that currently has a net to talk on.
	UTSVoiceSubsystem* Voice = GetVoiceSubsystem();
	if (Voice)
	{
		Voice->SetLocalTransmitting(bHasNet && (bVoiceKeyHeld || bOpenMic));
	}

	// What the rest of the match is TOLD, which is a different question. A held key is an explicit
	// statement of intent and always counts. An open microphone counts only while the audio backend
	// reports sound actually arriving - otherwise a Driver's lamp would be lit from the moment they
	// sat down until they left, and the Commander's "your crew is talking" symbol with it, which
	// would make both useless.
	//
	// With no audio backend present IsLocalPlayerSpeaking is always false, so an open-mic seat
	// reports nothing and the push-to-talk key remains the way to demonstrate the whole chain. That
	// is a real limitation, not a design choice - see TSVoiceSubsystem.h.
	const bool bWantReport = bHasNet && (bVoiceKeyHeld || (bOpenMic && Voice && Voice->IsLocalPlayerSpeaking()));

	VoiceReportTimer += DeltaTime;

	if (bWantReport != bReportedTransmitting)
	{
		bReportedTransmitting = bWantReport;
		VoiceReportTimer = 0.f;
		ServerSetVoiceTransmitting(bWantReport);
		return;
	}

	// Refreshed while held, because the report rides an Unreliable RPC and the server releases a
	// microphone it has stopped hearing from. See UTSVoiceRouterSubsystem::NotifyTransmitting.
	if (bWantReport && VoiceReportTimer >= VoiceTransmitRefreshSeconds)
	{
		VoiceReportTimer = 0.f;
		ServerSetVoiceTransmitting(true);
	}
}

bool ATSTankPlayerController::ServerSetVoiceTransmitting_Validate(bool bTransmitting)
{
	return true;
}

void ATSTankPlayerController::ServerSetVoiceTransmitting_Implementation(bool bTransmitting)
{
	if (UTSVoiceRouterSubsystem* Router = GetVoiceRouter())
	{
		Router->NotifyTransmitting(this, bTransmitting);
	}
}

// --- The host's transmit panel ------------------------------------------------------------------

void ATSTankPlayerController::ShowHostVoicePanel(bool bShow)
{
	if (!bShow)
	{
		if (HostVoicePanelWidget)
		{
			UnmountFromHostVRPawn(HostVoicePanelWidget);
			HostVoicePanelWidget->RemoveFromParent();
			HostVoicePanelWidget = nullptr;
		}
		return;
	}

	if (!IsLocalController())
	{
		return;
	}

	// Same seamless-travel guard as the Commander screen: a reused PlayerController still points at
	// the widget built for the world just left.
	if (HostVoicePanelWidget && HostVoicePanelWidget->GetWorld() != GetWorld())
	{
		UnmountFromHostVRPawn(HostVoicePanelWidget);
		HostVoicePanelWidget->RemoveFromParent();
		HostVoicePanelWidget = nullptr;
	}

	if (!HostVoicePanelWidget)
	{
		TSubclassOf<UTSHostVoicePanelWidget> WidgetClass = HostVoicePanelWidgetClass;
		if (!WidgetClass)
		{
			WidgetClass = UTSHostVoicePanelWidget::StaticClass();
		}
		HostVoicePanelWidget = CreateWidget<UTSHostVoicePanelWidget>(this, WidgetClass);
	}

	if (HostVoicePanelWidget && !IsHostVoicePanelVisible())
	{
		PresentLobbyPanel(HostVoicePanelWidget, HostVoicePanelZOrder, ETSHostVRPanel::Voice);
	}
}

bool ATSTankPlayerController::IsHostVoicePanelVisible() const
{
	return HostVoicePanelWidget && (HostVoicePanelWidget->IsInViewport() || IsMountedOnHostVRPawn(HostVoicePanelWidget));
}

void ATSTankPlayerController::RefreshHostVoicePanel()
{
	if (!IsLocalController() || !bShowHostVoicePanelForHost)
	{
		return;
	}

	const UTSUISubsystem* UI = GetUISubsystem();
	if (UI && UI->IsCurrentMapMenuMap())
	{
		ShowHostVoicePanel(false);
		return;
	}

	// No VR guard: a host in VR gets this panel on ATSHostVRPawn's world-space panel instead of the
	// viewport (PresentLobbyPanel decides), so it never ends up plastered across a headset view.
	ShowHostVoicePanel(IsMatchHost());
}

// --- Console commands ---------------------------------------------------------------------------

void ATSTankPlayerController::TSVoiceChannel(const FString& Channel)
{
#if !UE_BUILD_SHIPPING
	const FString Wanted = Channel.TrimStartAndEnd().ToLower();

	if (Wanted == TEXT("toggle") || Wanted.IsEmpty())
	{
		ToggleVoiceChannel();
	}
	else if (Wanted == TEXT("crew") || Wanted == TEXT("team") || Wanted == TEXT("1"))
	{
		SetVoiceChannel(ETSVoiceChannel::Crew);
	}
	else if (Wanted == TEXT("host") || Wanted == TEXT("command") || Wanted == TEXT("2"))
	{
		SetVoiceChannel(ETSVoiceChannel::Command);
	}
	else
	{
		UE_LOG(LogTankSim, Warning, TEXT("TSVoiceChannel: expected crew|host|toggle, got '%s'."), *Channel);
		return;
	}

	UE_LOG(LogTankSim, Log, TEXT("TSVoiceChannel: requested '%s' (the server decides - a Driver or Gunner is refused)."), *Channel);
#endif
}

void ATSTankPlayerController::TSVoiceTarget(const FString& Team)
{
#if !UE_BUILD_SHIPPING
	const FString Wanted = Team.TrimStartAndEnd().ToLower();

	if (Wanted == TEXT("none") || Wanted == TEXT("clear"))
	{
		SetCommandVoiceTargets(TArray<ETSTeamId>());
		UE_LOG(LogTankSim, Log, TEXT("TSVoiceTarget: cleared the command net selection."));
		return;
	}

	if (Wanted == TEXT("all"))
	{
		SetCommandVoiceTargets({ ETSTeamId::TeamA, ETSTeamId::TeamB, ETSTeamId::TeamC, ETSTeamId::TeamD });
		UE_LOG(LogTankSim, Log, TEXT("TSVoiceTarget: addressing every team's commander."));
		return;
	}

	ETSTeamId Target = ETSTeamId::None;
	if (Wanted == TEXT("a") || Wanted == TEXT("0")) { Target = ETSTeamId::TeamA; }
	else if (Wanted == TEXT("b") || Wanted == TEXT("1")) { Target = ETSTeamId::TeamB; }
	else if (Wanted == TEXT("c") || Wanted == TEXT("2")) { Target = ETSTeamId::TeamC; }
	else if (Wanted == TEXT("d") || Wanted == TEXT("3")) { Target = ETSTeamId::TeamD; }

	if (Target == ETSTeamId::None)
	{
		UE_LOG(LogTankSim, Warning, TEXT("TSVoiceTarget: expected A|B|C|D|all|none, got '%s'."), *Team);
		return;
	}

	ToggleCommandVoiceTarget(Target);
	UE_LOG(LogTankSim, Log, TEXT("TSVoiceTarget: toggled %s (host only - the server refuses anyone else)."),
		*UTSTypeUtils::TeamIdToString(Target));
#endif
}

void ATSTankPlayerController::TSVoiceTalk(float Seconds)
{
#if !UE_BUILD_SHIPPING
	const float HoldFor = Seconds > 0.f ? Seconds : 3.f;

	StartVoiceTransmit();
	GetWorldTimerManager().SetTimer(TimedVoiceTransmitHandle, this,
		&ATSTankPlayerController::StopTimedVoiceTransmit, HoldFor, false);

	UE_LOG(LogTankSim, Log, TEXT("TSVoiceTalk: microphone keyed for %.1fs on the %s net."),
		HoldFor, *UTSTypeUtils::VoiceChannelToString(GetVoiceChannel()));
#endif
}

void ATSTankPlayerController::TSVoiceStatus()
{
#if !UE_BUILD_SHIPPING
	const UTSVoiceSubsystem* Voice = GetVoiceSubsystem();
	const ATSTankPlayerState* PS = GetTankPlayerState();

	UE_LOG(LogTankSim, Log, TEXT("===== TSVoiceStatus ====="));
	UE_LOG(LogTankSim, Log, TEXT("  engine VoIP available : %s   (false means nothing carries audio - the UI still works)"),
		Voice && Voice->IsEngineVoiceAvailable() ? TEXT("YES") : TEXT("no"));
	UE_LOG(LogTankSim, Log, TEXT("  IVoiceChat backend    : %s"),
		Voice && Voice->IsVoiceChatAvailable() ? TEXT("YES") : TEXT("no"));
	UE_LOG(LogTankSim, Log, TEXT("  local mic open        : %s   key held=%s  backend hears speech=%s"),
		Voice && Voice->IsLocalTransmitting() ? TEXT("YES") : TEXT("no"),
		bVoiceKeyHeld ? TEXT("yes") : TEXT("no"),
		Voice && Voice->IsLocalPlayerSpeaking() ? TEXT("yes") : TEXT("no"));
	UE_LOG(LogTankSim, Log, TEXT("  my seat               : %s on team %s, net %s, open-mic=%s"),
		PS ? *UTSTypeUtils::CrewRoleToString(PS->GetCrewRole()) : TEXT("<no playerstate>"),
		PS ? *UTSTypeUtils::TeamIdToString(PS->GetTeamId()) : TEXT("-"),
		*UTSTypeUtils::VoiceChannelToString(GetVoiceChannel()),
		IsOpenMicSeat() ? TEXT("yes") : TEXT("no"));

	if (const UTSVoiceRouterSubsystem* Router = GetVoiceRouter())
	{
		UE_LOG(LogTankSim, Log, TEXT("%s"), *Router->BuildVoiceDebugString());
	}
	UE_LOG(LogTankSim, Log, TEXT("===== end TSVoiceStatus ====="));
#endif
}

// ---------------------------------------------------------------------------------------------
// AI tank console commands
// ---------------------------------------------------------------------------------------------

void ATSTankPlayerController::TSSpawnAI(int32 Count, const FString& Formation, float DistanceMetres, const FString& Side, const FString& Difficulty, const FString& Tank)
{
#if !UE_BUILD_SHIPPING
	if (!HasAuthority())
	{
		UE_LOG(LogTankSim, Warning, TEXT("TSSpawnAI: run this on the host - AI tanks are spawned by the server."));
		return;
	}

	ETSAIFormation Form = ETSAIFormation::Wedge;
	if (!Formation.IsEmpty() && !UTSTankAIComponent::FormationFromString(Formation, Form))
	{
		UE_LOG(LogTankSim, Warning, TEXT("TSSpawnAI: unknown formation '%s' (column|line|wedge|echelonleft|echelonright)."), *Formation);
		return;
	}

	ETSTeamId Team = ETSTeamId::None;
	const FString SideUpper = Side.TrimStartAndEnd().ToUpper();
	if (SideUpper == TEXT("A")) { Team = ETSTeamId::TeamA; }
	else if (SideUpper == TEXT("B")) { Team = ETSTeamId::TeamB; }
	else if (SideUpper == TEXT("C")) { Team = ETSTeamId::TeamC; }
	else if (SideUpper == TEXT("D")) { Team = ETSTeamId::TeamD; }
	else if (!SideUpper.IsEmpty() && SideUpper != TEXT("OPFOR"))
	{
		UE_LOG(LogTankSim, Warning, TEXT("TSSpawnAI: unknown side '%s' (opfor|A|B|C|D)."), *Side);
		return;
	}

	UTSTankAIComponent* Settings = NewObject<UTSTankAIComponent>(this);
	ETSAIDifficulty Skill = ETSAIDifficulty::Adaptive;
	if (!Difficulty.IsEmpty() && !UTSTankAIComponent::DifficultyFromString(Difficulty, Skill))
	{
		UE_LOG(LogTankSim, Warning, TEXT("TSSpawnAI: unknown difficulty '%s' (basic|adaptive|elite)."), *Difficulty);
		return;
	}
	Settings->Difficulty = Skill;

	const TSubclassOf<APawn> TankClass = ATSAITankSpawner::ResolveAITankClass(Tank);
	if (!TankClass)
	{
		UE_LOG(LogTankSim, Warning, TEXT("TSSpawnAI: unknown tank '%s' (t90|t72|leopard2a7|m1a2|merkava|proxy|vk1602)."), *Tank);
		return;
	}

	FVector ViewLocation;
	FRotator ViewRotation;
	GetPlayerViewPoint(ViewLocation, ViewRotation);

	const float Distance = (DistanceMetres > 0.f ? DistanceMetres : 150.f) * 100.f;
	const FVector Flat = FRotator(0.f, ViewRotation.Yaw, 0.f).Vector();
	// Facing back at the viewer, so the troop drives towards the player.
	const FTransform Origin = bHasPendingAISpawnOrigin ? PendingAISpawnOrigin
		: FTransform(FRotator(0.f, ViewRotation.Yaw + 180.f, 0.f), ViewLocation + Flat * Distance);

	const TArray<APawn*> Tanks = ATSAITankSpawner::SpawnAITroop(GetWorld(), TankClass, Origin,
		Count > 0 ? Count : 3, Form, 1500.f, Team, {}, true, Settings);
	UE_LOG(LogTankSim, Log, TEXT("TSSpawnAI: %d tank(s) in %s at %s."), Tanks.Num(),
		*UTSTankAIComponent::FormationToString(Form), *Origin.GetLocation().ToCompactString());
#endif
}

void ATSTankPlayerController::TSAITakeCover()
{
#if !UE_BUILD_SHIPPING
	if (!HasAuthority())
	{
		return;
	}
	TArray<AActor*> Tanks;
	for (TActorIterator<ATSTankControllerBase> It(GetWorld()); It; ++It)
	{
		if (!UTSTankAIComponent::IsTankDestroyed(*It)) { Tanks.Add(*It); }
	}
	for (AActor* Tank : Tanks)
	{
		UTSTankAIComponent* AI = Tank->FindComponentByClass<UTSTankAIComponent>();
		if (!AI) { continue; }
		AActor* Nearest = nullptr;
		for (AActor* Other : Tanks)
		{
			if (Other != Tank && (!Nearest || FVector::DistSquared(Other->GetActorLocation(), Tank->GetActorLocation())
				< FVector::DistSquared(Nearest->GetActorLocation(), Tank->GetActorLocation())))
			{
				Nearest = Other;
			}
		}
		AI->OrderTakeCover(Nearest, TEXT("ordered"));
	}
#endif
}

void ATSTankPlayerController::TSAIMorale(float Value, const FString& Side)
{
#if !UE_BUILD_SHIPPING
	if (!HasAuthority())
	{
		return;
	}
	for (TActorIterator<ATSTankControllerBase> It(GetWorld()); It; ++It)
	{
		UTSTankAIComponent* AI = It->FindComponentByClass<UTSTankAIComponent>();
		if (!AI)
		{
			continue;
		}
		const int32 TeamIndex = UTSTankAIComponent::GetEffectiveTeam(*It);
		const bool bOpfor = AI->Team == ETSTeamId::None;
		const bool bMatch = Side.IsEmpty()
			|| (Side.Equals(TEXT("opfor"), ESearchCase::IgnoreCase) && bOpfor)
			|| (!bOpfor && Side.Len() == 1 && TeamIndex == static_cast<int32>(FChar::ToUpper(Side[0]) - TEXT('A')) + 1);
		if (bMatch)
		{
			AI->SetMorale(Value);
		}
	}
#endif
}

void ATSTankPlayerController::TSAIReposition()
{
#if !UE_BUILD_SHIPPING
	if (!HasAuthority())
	{
		return;
	}
	for (TActorIterator<ATSTankControllerBase> It(GetWorld()); It; ++It)
	{
		if (UTSTankAIComponent* AI = It->FindComponentByClass<UTSTankAIComponent>())
		{
			AI->OrderReposition(TEXT("ordered"), true);
		}
	}
#endif
}

void ATSTankPlayerController::TSSpawnAIAt(float X, float Y, float YawDegrees, int32 Count, const FString& Formation, const FString& Side, const FString& Difficulty, const FString& Tank)
{
#if !UE_BUILD_SHIPPING
	PendingAISpawnOrigin = FTransform(FRotator(0.f, YawDegrees, 0.f), FVector(X, Y, 0.f));
	bHasPendingAISpawnOrigin = true;
	TSSpawnAI(Count, Formation, 0.f, Side, Difficulty, Tank);
	bHasPendingAISpawnOrigin = false;
#endif
}

void ATSTankPlayerController::TSAIFormation(const FString& Formation)
{
#if !UE_BUILD_SHIPPING
	ETSAIFormation Form;
	if (!HasAuthority() || !UTSTankAIComponent::FormationFromString(Formation, Form))
	{
		UE_LOG(LogTankSim, Warning, TEXT("TSAIFormation <column|line|wedge|echelonleft|echelonright>, on the host."));
		return;
	}
	int32 Changed = 0;
	for (TActorIterator<APawn> It(GetWorld()); It; ++It)
	{
		if (UTSTankAIComponent* AI = It->FindComponentByClass<UTSTankAIComponent>())
		{
			AI->SetFormation(Form);
			++Changed;
		}
	}
	UE_LOG(LogTankSim, Log, TEXT("TSAIFormation: %d AI tank(s) now in %s."), Changed, *UTSTankAIComponent::FormationToString(Form));
#endif
}

void ATSTankPlayerController::TSAIStatus()
{
#if !UE_BUILD_SHIPPING
	if (!HasAuthority())
	{
		// The AI component is server-only, so a client cannot tell an AI tank from a crewed one by
		// component. List every tank by what replicates to THIS machine: position, turret, gun, drive
		// input, aim point, reload and the Blueprint's Destroyed flag. Shells in flight are counted too.
		int32 NumTanks = 0;
		for (TActorIterator<ATSTankControllerBase> It(GetWorld()); It; ++It)
		{
			++NumTanks;
			const UTSTankControlComponent* Control = It->FindComponentByClass<UTSTankControlComponent>();
			const UTSTankWeaponComponent* Weapon = It->FindComponentByClass<UTSTankWeaponComponent>();
			const FVector2D Drive = Control ? Control->GetCurrentDriveInput() : FVector2D::ZeroVector;
			UE_LOG(LogTankSim, Log, TEXT("TSAIStatus(client): %s loc=%s turretYaw=%.1f gunPitch=%.1f drive=(%.2f,%.2f) aim=%s reloading=%d destroyed=%d wrecked=%d hullVisible=%d"),
				*It->GetName(), *It->GetActorLocation().ToCompactString(),
				It->TurretsRot.Num() > 0 ? It->TurretsRot[0].Yaw : 0.f,
				It->GunsRot.Num() > 0 ? It->GunsRot[0].Pitch : 0.f,
				Drive.X, Drive.Y,
				Weapon ? *FVector(Weapon->GetCurrentAimPoint()).ToCompactString() : TEXT("-"),
				Weapon && Weapon->IsReloading() ? 1 : 0,
				UTSTankAIComponent::IsTankDestroyed(*It) ? 1 : 0,
				It->IsWrecked() ? 1 : 0,
				It->GetMesh() && It->GetMesh()->IsVisible() ? 1 : 0);
		}
		int32 NumShells = 0;
		for (TActorIterator<AActor> It(GetWorld()); It; ++It)
		{
			if (It->FindComponentByClass<UProjectileMovementComponent>()) { ++NumShells; }
		}
		UE_LOG(LogTankSim, Log, TEXT("TSAIStatus(client): %d tank(s), %d projectile(s) in flight on this client."), NumTanks, NumShells);
		return;
	}

	int32 Num = 0;
	for (TActorIterator<APawn> It(GetWorld()); It; ++It)
	{
		const UTSTankAIComponent* AI = It->FindComponentByClass<UTSTankAIComponent>();
		if (!AI)
		{
			continue;
		}
		++Num;
		UE_LOG(LogTankSim, Log, TEXT("TSAIStatus: %s state=%s target=%s leader=%s slot=%d [%s] loc=%s"),
			*It->GetName(), *StaticEnum<ETSAIState>()->GetNameStringByValue(static_cast<int64>(AI->GetState())),
			*GetNameSafe(AI->GetCurrentTarget()), *GetNameSafe(AI->FormationLeader), AI->FormationSlot,
			*AI->DescribeOdds(), *It->GetActorLocation().ToCompactString());
	}
	UE_LOG(LogTankSim, Log, TEXT("TSAIStatus: %d AI tank(s)%s."), Num, HasAuthority() ? TEXT("") : TEXT(" (client: run on the host for live state)"));
#endif
}

void ATSTankPlayerController::TSClearAI()
{
#if !UE_BUILD_SHIPPING
	if (!HasAuthority())
	{
		return;
	}
	TArray<APawn*> ToDestroy;
	for (TActorIterator<APawn> It(GetWorld()); It; ++It)
	{
		if (It->FindComponentByClass<UTSTankAIComponent>())
		{
			ToDestroy.Add(*It);
		}
	}
	for (APawn* P : ToDestroy)
	{
		P->Destroy();
	}
	UE_LOG(LogTankSim, Log, TEXT("TSClearAI: removed %d AI tank(s)."), ToDestroy.Num());
#endif
}

// ---------------------------------------------------------------------------------------------------
// Instructor AI troops
// ---------------------------------------------------------------------------------------------------

void ATSTankPlayerController::RefreshHostDock()
{
	if (!IsLocalController())
	{
		return;
	}

	const UTSUISubsystem* UI = GetUISubsystem();
	const bool bWant = bShowHostDockForHost && IsMatchHost() && !(UI && UI->IsCurrentMapMenuMap())
		&& !UTSVRModeLibrary::IsVRModeActive();

	if (HostDockWidget && (!bWant || HostDockWidget->GetWorld() != GetWorld()))
	{
		HostDockWidget->RemoveFromParent();
		HostDockWidget = nullptr;
	}
	if (bWant && !HostDockWidget)
	{
		HostDockWidget = CreateWidget<UTSHostDockWidget>(this, UTSHostDockWidget::StaticClass());
		if (HostDockWidget)
		{
			HostDockWidget->AddToViewport(HostDockZOrder);
		}
	}
}

void ATSTankPlayerController::HandleDockCrewKey()
{
	if (HostDockWidget) { HostDockWidget->TogglePanel(ETSHostPanel::Crew); }
}

void ATSTankPlayerController::HandleDockAITroopsKey()
{
	if (HostDockWidget) { HostDockWidget->TogglePanel(ETSHostPanel::AITroops); }
}

void ATSTankPlayerController::HandleDockCommandNetKey()
{
	if (HostDockWidget) { HostDockWidget->TogglePanel(ETSHostPanel::CommandNet); }
}

void ATSTankPlayerController::HandleDockCleanKey()
{
	if (HostDockWidget) { HostDockWidget->ToggleCleanHud(); }
}

void ATSTankPlayerController::HandleDockEnvironmentKey()
{
	if (HostDockWidget) { HostDockWidget->TogglePanel(ETSHostPanel::Environment); }
}

void ATSTankPlayerController::RefreshHostEnvironmentPanel()
{
	if (!IsLocalController())
	{
		return;
	}

	const UTSUISubsystem* UI = GetUISubsystem();
	const bool bWant = bShowHostEnvironmentPanelForHost && IsMatchHost() && !(UI && UI->IsCurrentMapMenuMap())
		&& !UTSVRModeLibrary::IsVRModeActive();

	// Seamless travel reuses this controller; a widget built for the world just left must go.
	if (HostEnvironmentPanelWidget && (!bWant || HostEnvironmentPanelWidget->GetWorld() != GetWorld()))
	{
		HostEnvironmentPanelWidget->RemoveFromParent();
		HostEnvironmentPanelWidget = nullptr;
	}
	if (bWant && !HostEnvironmentPanelWidget)
	{
		// The panel is all Blueprint layout (BindWidget), so there is no plain-C++ fallback.
		UClass* PanelClass = HostEnvironmentPanelClass.LoadSynchronous();
		if (!PanelClass)
		{
			static bool bWarned = false;
			if (!bWarned)
			{
				bWarned = true;
				UE_LOG(LogTankSim, Warning, TEXT("Environment panel: HostEnvironmentPanelClass is not set (DefaultGame.ini, [/Script/Tank_Sim_V2.TSTankPlayerController])."));
			}
			return;
		}
		HostEnvironmentPanelWidget = CreateWidget<UTSEnvironmentPanelWidget>(this, PanelClass);
		if (HostEnvironmentPanelWidget)
		{
			HostEnvironmentPanelWidget->AddToViewport(HostEnvironmentPanelZOrder);
		}
	}
}

void ATSTankPlayerController::ServerHostSetEnvironmentValue_Implementation(ETSEnvTarget Target, FName Property, const FString& Value)
{
	// Re-checked here, not just on the panel: a Server RPC's HasAuthority() is trivially true.
	if (!IsMatchHost())
	{
		return;
	}
	if (UTSEnvironmentComponent* Env = UTSEnvironmentComponent::Get(this))
	{
		Env->AuthSetValue(Target, Property, Value);
	}
}

bool ATSTankPlayerController::ServerHostSetEnvironmentValue_Validate(ETSEnvTarget Target, FName Property, const FString& Value)
{
	return !Property.IsNone() && Value.Len() <= 4096;
}

void ATSTankPlayerController::ServerHostChangeWeather_Implementation(UObject* Preset, bool bRandom, float TransitionSeconds)
{
	if (!IsMatchHost())
	{
		return;
	}
	if (UTSEnvironmentComponent* Env = UTSEnvironmentComponent::Get(this))
	{
		Env->AuthChangeWeather(Preset, bRandom, TransitionSeconds);
	}
}

bool ATSTankPlayerController::ServerHostChangeWeather_Validate(UObject* Preset, bool bRandom, float TransitionSeconds)
{
	return FMath::IsFinite(TransitionSeconds);
}

void ATSTankPlayerController::RefreshHostAIPanel()
{
	if (!IsLocalController())
	{
		return;
	}

	const UTSUISubsystem* UI = GetUISubsystem();
	const bool bWant = bShowHostAIPanelForHost && IsMatchHost() && !(UI && UI->IsCurrentMapMenuMap())
		&& !UTSVRModeLibrary::IsVRModeActive();

	// Seamless travel reuses this controller; a widget built for the world just left must go.
	if (HostAIPanelWidget && (!bWant || HostAIPanelWidget->GetWorld() != GetWorld()))
	{
		HostAIPanelWidget->RemoveFromParent();
		HostAIPanelWidget = nullptr;
	}
	if (bWant && !HostAIPanelWidget)
	{
		HostAIPanelWidget = CreateWidget<UTSHostAIPanelWidget>(this, UTSHostAIPanelWidget::StaticClass());
		if (HostAIPanelWidget)
		{
			HostAIPanelWidget->AddToViewport(HostAIPanelZOrder);
		}
	}
}

FTSLobbyConsoleStyle ATSTankPlayerController::GetLobbyConsoleStyle() const
{
	if (RoleDebugWidget)
	{
		return RoleDebugWidget->GetConsoleStyle();
	}
	// Loaded here if the console has not been shown yet (never in a constructor - RULE 2).
	if (const UClass* ConsoleClass = TSoftClassPtr<UTSRoleDebugWidget>(HostLobbyConsoleClass).LoadSynchronous())
	{
		return GetDefault<UTSRoleDebugWidget>(ConsoleClass)->GetConsoleStyle();
	}
	return FTSLobbyConsoleStyle();
}

bool ATSTankPlayerController::TraceWorldPoint(FHitResult& OutHit) const
{
	if (bShowMouseCursor)
	{
		return GetHitResultUnderCursor(ECC_Visibility, false, OutHit);
	}

	// No cursor: aim along the centre of the view.
	FVector ViewLocation;
	FRotator ViewRotation;
	GetPlayerViewPoint(ViewLocation, ViewRotation);
	FCollisionQueryParams Params(SCENE_QUERY_STAT(TSHostAIClick), false, GetPawn());
	return GetWorld()->LineTraceSingleByChannel(OutHit, ViewLocation, ViewLocation + ViewRotation.Vector() * 500000.f, ECC_Visibility, Params);
}

bool ATSTankPlayerController::IsCursorOverHostUI() const
{
	// No cursor: clicks land at the centre of the view, wherever the mouse happens to be.
	return bShowMouseCursor && HostDockWidget && HostDockWidget->IsCursorOverUI();
}

void ATSTankPlayerController::HandleWorldClick()
{
	if (!HostAIPanelWidget || !HostAIPanelWidget->WantsWorldClick() || IsCursorOverHostUI())
	{
		return;
	}
	FHitResult Hit;
	const bool bHit = TraceWorldPoint(Hit);
	HostAIPanelWidget->HandleWorldClick(Hit.ImpactPoint, bHit, Hit.GetActor());
}

void ATSTankPlayerController::HandleWorldRightClick()
{
	if (HostAIPanelWidget && !IsCursorOverHostUI())
	{
		HostAIPanelWidget->HandleUndo();
	}
}

void ATSTankPlayerController::HandleAIToolConfirmKey()
{
	if (HostAIPanelWidget)
	{
		HostAIPanelWidget->HandleConfirm();
	}
}

void ATSTankPlayerController::HandleAIToolCancelKey()
{
	if (HostAIPanelWidget)
	{
		HostAIPanelWidget->HandleCancel();
	}
}

void ATSTankPlayerController::ServerHostSpawnAITroop_Implementation(const FTSHostAITroopRequest& Request)
{
	// Re-checked here, not just on the panel: a Server RPC's HasAuthority() is trivially true.
	if (!IsMatchHost())
	{
		UE_LOG(LogTankSim, Warning, TEXT("ServerHostSpawnAITroop refused - %s is not the host."), *GetNameSafe(this));
		return;
	}
	ATSAITankSpawner::SpawnHostTroop(GetWorld(), Request);
}

bool ATSTankPlayerController::ServerHostSpawnAITroop_Validate(const FTSHostAITroopRequest& Request)
{
	return Request.Route.Num() <= 64;
}

void ATSTankPlayerController::ServerHostRemoveAITroop_Implementation(APawn* TroopTank)
{
	if (IsMatchHost())
	{
		ATSAITankSpawner::RemoveTroop(TroopTank);
	}
}

bool ATSTankPlayerController::ServerHostRemoveAITroop_Validate(APawn* TroopTank)
{
	return true;
}

void ATSTankPlayerController::ServerHostSetAITroopSkill_Implementation(APawn* TroopTank, ETSAIDifficulty NewDifficulty)
{
	if (IsMatchHost())
	{
		ATSAITankSpawner::SetTroopDifficulty(TroopTank, NewDifficulty);
	}
}

bool ATSTankPlayerController::ServerHostSetAITroopSkill_Validate(APawn* TroopTank, ETSAIDifficulty NewDifficulty)
{
	return NewDifficulty != ETSAIDifficulty::Custom;
}

void ATSTankPlayerController::ServerHostRemoveAllAI_Implementation()
{
	if (IsMatchHost())
	{
		ATSAITankSpawner::RemoveAllAI(GetWorld());
	}
}

bool ATSTankPlayerController::ServerHostRemoveAllAI_Validate()
{
	return true;
}
