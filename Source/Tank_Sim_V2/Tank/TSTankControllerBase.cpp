#include "Tank/TSTankControllerBase.h"
#include "Camera/PlayerCameraManager.h"
#include "Engine/GameViewportClient.h"
#include "EngineUtils.h"
#include "Tank/TSTankControlComponent.h"
#include "Tank/TSDriverControlsComponent.h"
#include "Tank/TSTankAIComponent.h"
#include "Tank/TSTankGroundComponent.h"
#include "Tank/TSTankWaterComponent.h"
#include "HAL/IConsoleManager.h"

#include "ChaosVehicleMovementComponent.h"
#include "ChaosWheeledVehicleMovementComponent.h"

#include "Components/LightComponent.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Components/SkeletalMeshComponent.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Materials/MaterialParameterCollection.h"
#include "Materials/MaterialParameterCollectionInstance.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Kismet/GameplayStatics.h"
#include "Kismet/KismetMathLibrary.h"
#include "Net/UnrealNetwork.h"
#include "GameFramework/PlayerController.h"
#include "Player/TSTankPlayerState.h"
#include "Tank_Sim_V2.h"
#include "Engine/World.h"
#include "TimerManager.h"

ATSTankControllerBase::ATSTankControllerBase()
{
	// Phase 8: restore the Blueprint's pre-sized array defaults.
	//
	// These are the ONLY statements this constructor is allowed to grow. The
	// Blueprint shipped these arrays already sized, and the graph indexes into
	// them directly, so leaving them empty would produce
	// "Attempted to access index N from array of length 0" at runtime.
	// Lengths verified identical across all six per-tank Blueprints.
	//
	// This does not weaken RULE 1 or RULE 2: no components are created and no
	// assets are loaded here.
	AntennaCurrentSpeed.Init(FVector::ZeroVector, 30);
	TurretsRotUnstabilized.Init(FRotator::ZeroRotator, 10);
	TurretsRotPrevFrame.Init(FRotator::ZeroRotator, 10);
	GunsRotUnstabilized.Init(FRotator::ZeroRotator, 10);
	GunsRotPrevFrame.Init(FRotator::ZeroRotator, 10);

	// Phase 9: the replicated rotator arrays are pre-sized to 10 in the Blueprint
	// exactly like their non-replicated counterparts above.
	TurretsRot.Init(FRotator::ZeroRotator, 10);
	GunsRot.Init(FRotator::ZeroRotator, 10);

	// Crew station views: seat -> capture component NAME. Names only, so this creates no components
	// and loads no assets - RULE 1 and RULE 2 both still hold. A tank that has not authored a
	// station simply fails the lookup and says so at BeginPlay.
	CrewViewCaptureComponents.Add(ETSCrewRole::Driver, TEXT("DriverSceneCaptureComponent"));
	CrewViewCaptureComponents.Add(ETSCrewRole::Gunner, TEXT("GunnerSceneCaptureComponent"));
	CrewViewCaptureComponents.Add(ETSCrewRole::Commander, TEXT("CommanderSceneCaptureComponent"));

	// Otherwise deliberately empty.
	//
	// The Blueprint (BP_TankController_Chaos) supplies every component and every
	// default value. Recreating them here would re-base the components and silently
	// drop any property not manually copied - the failure mode that sank the first
	// port attempt (see CLAUDE.md section 4).
	//
	// Likewise, no ConstructorHelpers asset loading: FClassFinder on a Blueprint class
	// deadlocks the editor during Blueprint compilation.
}

void ATSTankControllerBase::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);

	// Every property carrying the Replicated specifier MUST be registered here.
	// The Blueprint replicated all three with the default condition (no RepNotify,
	// no replication condition), so plain DOREPLIFETIME reproduces that exactly.
	//
	// If a future phase moves another replicated Blueprint variable, add it here in
	// the same commit. Forgetting is silent in single-player and only breaks over
	// the network.
	DOREPLIFETIME(ATSTankControllerBase, TurretsRot);
	DOREPLIFETIME(ATSTankControllerBase, GunsRot);

	// Interior dials: the engine is simulated on the server only.
	DOREPLIFETIME(ATSTankControllerBase, RepEngineRPMTens);
	DOREPLIFETIME(ATSTankControllerBase, RepEngineGear);

	// Host-set team alert level. RepNotify, because every machine drives its own lights from it.
	DOREPLIFETIME(ATSTankControllerBase, TeamAlertState);

	// Wreck state, so a client that joins after a kill still sees the wreck (see MarkWrecked).
	DOREPLIFETIME(ATSTankControllerBase, bWrecked);
	DOREPLIFETIME(ATSTankControllerBase, RepInteriorLamps);
}

void ATSTankControllerBase::MarkWrecked()
{
	if (!HasAuthority() || bWrecked)
	{
		return;
	}
	bWrecked = true;
	ForceNetUpdate();
}

void ATSTankControllerBase::OnRep_Wrecked()
{
	if (!bWrecked)
	{
		return;
	}

	// The Blueprint's own Destroyed flag is set by ReceiveApplyWreckState. Already set means MC_Explode
	// reached this machine and applied everything; not set means the multicast was missed (a late
	// joiner) or has not arrived yet. Applying it now is safe in the second case too: the state is
	// idempotent, and a multicast arriving afterwards only adds the explosion on top.
	static const FName DestroyedName(TEXT("Destroyed"));
	const FBoolProperty* DestroyedProp = FindFProperty<FBoolProperty>(GetClass(), DestroyedName);
	if (DestroyedProp && DestroyedProp->GetPropertyValue_InContainer(this))
	{
		return;
	}

	UE_LOG(LogTankSim, Log, TEXT("%s: wrecked before this machine saw the kill - applying the wreck state."), *GetName());
	ReceiveApplyWreckState();
}

void ATSTankControllerBase::VibrationCalculation(double VibrationAmplitude, double VibrationPhase, double& VibrationOffset)
{
	// 1:1 port of the Blueprint graph. Node order there was:
	//   GetTimeSeconds -> (* TrackFrequency) -> (+ VibrationPhase) -> DegSin
	//                  -> (* VibrationAmplitude) -> VibrationOffset
	//
	// UKismetMathLibrary::DegSin is Sin(PI/180 * A), so DegreesToRadians here is
	// the same operation, not a re-derivation.
	const double TimeSeconds = UGameplayStatics::GetTimeSeconds(this);
	const double Phase = VibrationPhase + TimeSeconds * TrackFrequency;

	VibrationOffset = VibrationAmplitude * FMath::Sin(FMath::DegreesToRadians(Phase));
}

void ATSTankControllerBase::HullAccelerationDefinition()
{
	// 1:1 port. Graph order was:
	//   Get Mesh -> GetPhysicsLinearVelocity
	//   -> Set HullAccelerationWorldInverted = (HullSpeedWorld - Velocity)
	//   -> Set HullSpeedWorld = Velocity
	//
	// The subtraction uses the PREVIOUS frame's HullSpeedWorld, so it must happen
	// before HullSpeedWorld is reassigned. Reordering these two lines would
	// silently make the result always zero.
	//
	// Mesh is null-checked: the Blueprint would emit "Accessed None" and carry on
	// with a zero vector, so falling back to ZeroVector matches that behaviour
	// rather than crashing.
	// Not const: UPrimitiveComponent::GetPhysicsLinearVelocity is a non-const method.
	USkeletalMeshComponent* MeshComp = GetMesh();
	const FVector CurrentVelocity = MeshComp ? MeshComp->GetPhysicsLinearVelocity(NAME_None) : FVector::ZeroVector;

	HullAccelerationWorldInverted = HullSpeedWorld - CurrentVelocity;
	HullSpeedWorld = CurrentVelocity;
}

void ATSTankControllerBase::UpdateTracksMID(UMaterialInstanceDynamic* MaterialInstance, double ChassisDistance)
{
	// 1:1 port. The whole body sits inside the graph's IsValid check, so an
	// invalid MID is a silent no-op exactly as before.
	if (!IsValid(MaterialInstance))
	{
		return;
	}

	// UKismetMathLibrary::Divide_DoubleDouble and Percent_FloatFloat both return 0
	// on a zero divisor instead of faulting; mirror that rather than dividing blind.
	const double Scaled = FMath::IsNearlyZero(TilingSegmentLength) ? 0.0 : (ChassisDistance / TilingSegmentLength);
	const double Wrapped = FMath::Fmod(Scaled, 1.0);

	// Graph used a Select on the bool: Option 0 (false) = Wrapped, Option 1 (true)
	// = Wrapped * -1.
	const double Value = InvertTrackDirection ? (Wrapped * -1.0) : Wrapped;

	MaterialInstance->SetScalarParameterValue(TEXT("OffsetV"), static_cast<float>(Value));
}

void ATSTankControllerBase::SaggingCalculation(double SaggingDegree, double InHullDeltaXLocation, double ChassisDeltaDistance, bool ChassisLocked, double& SaggingDegreeNew) const
{
	// 1:1 port. Graph order was:
	//   InHullDeltaXLocation * -1 -> SelectFloat(A, ChassisDeltaDistance, bPickA=ChassisLocked)
	//   -> / SaggingMaxDistance -> + SaggingDegree -> Clamp(0, 1)
	//
	// SelectFloat returns A when bPickA is true. The graph comment on the negate node
	// reads "HullDeltaXLocation is used when braking", i.e. the locked-chassis branch.
	const double Selected = ChassisLocked ? (InHullDeltaXLocation * -1.0) : ChassisDeltaDistance;

	// UKismetMathLibrary::Divide_DoubleDouble returns 0 rather than dividing by zero.
	// SaggingMaxDistance is 20 on every tank today but is designer-editable.
	const double Scaled = FMath::IsNearlyZero(SaggingMaxDistance) ? 0.0 : (Selected / SaggingMaxDistance);

	SaggingDegreeNew = FMath::Clamp(SaggingDegree + Scaled, 0.0, 1.0);
}

void ATSTankControllerBase::WheelRotationDefinition(double Distance, double WheelRadius, double TrackThickness, double WheelSpeedCorrectionUV, double WheelStartAngleLeftGeoTracks, double WheelStartAngleRightGeoTracks, double WheelStartAngleLeftUVTracks, double WheelStartAngleRightUVTracks, bool LeftWheel, double& Degrees)
{
	// 1:1 port. SelectFloat(A, B, bPickA) returns A when bPickA is true.

	// Graph comment: "Wheel speed correction (when using UV tracks)" - the A pin is
	// left unconnected, i.e. literal 0.0, and is chosen when UseGeometricTracks.
	const double SpeedCorr = UseGeometricTracks ? 0.0 : WheelSpeedCorrectionUV;

	// Graph comment: "Circumference". The multiply node is 2 * sum * PI.
	const double Circumference = 2.0 * (WheelRadius + TrackThickness + SpeedCorr) * UE_DOUBLE_PI;

	// Graph comment: "WheelStartingAngle" - side first, then track mode.
	const double StartAngleGeo = LeftWheel ? WheelStartAngleLeftGeoTracks : WheelStartAngleRightGeoTracks;
	const double StartAngleUV = LeftWheel ? WheelStartAngleLeftUVTracks : WheelStartAngleRightUVTracks;
	const double StartAngle = UseGeometricTracks ? StartAngleGeo : StartAngleUV;

	// Kismet's Divide_DoubleDouble returns 0 on a zero divisor rather than faulting.
	const double Revolutions = FMath::IsNearlyZero(Circumference) ? 0.0 : (Distance / Circumference);

	Degrees = (-360.0 * Revolutions) + StartAngle;
}

void ATSTankControllerBase::RecalculateGunAndTurretRotation()
{
	// 1:1 port. Both halves share the same Select Float: A=1.0, B=-1.0, bPickA=Stabilization,
	// and SelectFloat returns A when bPickA is true.
	const double Sign = Stabilization ? 1.0 : -1.0;

	// --- Turrets (graph comment "Turrets") ---
	// MakeRotator(Roll, Pitch, Yaw) is FRotator(Pitch, Yaw, Roll) - only Yaw is fed here.
	FRotator RotCorrector = UKismetMathLibrary::MakeRotator(0.0, 0.0, GetActorRotation().Yaw * Sign);

	// ComposeRotators(A, B) is FRotator(FQuat(B) * FQuat(A)) - NOT A + B. Called through
	// Kismet so the quaternion order and normalisation match the graph exactly.
	for (FRotator& TurretRot : TurretsRotUnstabilized)
	{
		TurretRot = UKismetMathLibrary::ComposeRotators(TurretRot, RotCorrector);
	}

	// --- Guns (graph comment "Guns") ---
	// This half reads the "turret" socket's PITCH off the mesh, not the actor rotation.
	// Mesh null-checked like HullAccelerationDefinition: the Blueprint would log
	// "Accessed None" and continue with zero, so falling back to a zero rotator matches.
	const USkeletalMeshComponent* MeshComp = GetMesh();
	const double SocketPitch = MeshComp ? MeshComp->GetSocketRotation(TEXT("turret")).Pitch : 0.0;

	RotCorrector = UKismetMathLibrary::MakeRotator(0.0, SocketPitch * Sign, 0.0);

	for (FRotator& GunRot : GunsRotUnstabilized)
	{
		GunRot = UKismetMathLibrary::ComposeRotators(GunRot, RotCorrector);
	}
}

ETSCrewRole ATSTankControllerBase::GetLocalCrewRoleOnThisTank() const
{
	const UWorld* World = GetWorld();
	if (!World)
	{
		return ETSCrewRole::None;
	}

	// Only local controllers matter - we are asking "is the person in front of THIS screen crewing
	// THIS tank", and a listen server holds PlayerControllers for remote clients too. A dedicated
	// server has no local controllers at all, so it falls through to None.
	for (FConstPlayerControllerIterator It = World->GetPlayerControllerIterator(); It; ++It)
	{
		const APlayerController* PC = It->Get();
		if (!PC || !PC->IsLocalController())
		{
			continue;
		}

		const ATSTankPlayerState* PS = PC->GetPlayerState<ATSTankPlayerState>();
		if (PS && PS->GetAssignedTank() == static_cast<const APawn*>(this))
		{
			return PS->GetCrewRole();
		}
	}

	return ETSCrewRole::None;
}

bool ATSTankControllerBase::IsLocalGunnerOfThisTank() const
{
	return GetLocalCrewRoleOnThisTank() == ETSCrewRole::Gunner;
}

bool ATSTankControllerBase::IsTurretSimulatedLocally() const
{
	// Authority always simulates. Beyond that there are two ways this machine can be the one
	// aiming, and BOTH must be honoured:
	//
	//   IsLocallyControlled()      - the LEGACY path, where a player possesses the tank directly
	//                                (the single-player demo map and the pre-framework multiplayer
	//                                setup). Dropping this would break the existing demo.
	//   IsLocalGunnerOfThisTank()  - the FRAMEWORK path, where nobody possesses the tank and the
	//                                Gunner is identified by crew role instead.
	//
	// Anyone else consumes the replicated TurretsRot/GunsRot.
	return HasAuthority() || IsLocallyControlled() || IsLocalGunnerOfThisTank();
}

bool ATSTankControllerBase::ShouldAddShellDrop(bool bCameraSeesTarget) const
{
	return IsLocallyControlled() ? bCameraSeesTarget
		: bHasBeenAimed && FVector::DistSquared(GetMainGunPivotLocation(), ReceivedAimPoint) < FMath::Square(MaxShellDropRange);
}

bool ATSTankControllerBase::ShouldSendAimToServer() const
{
	// Deliberately NOT extended with IsLocalGunnerOfThisTank(). This gates the tank's OWN
	// ServerSetAimPoint RPC, and a Server RPC is silently dropped unless the calling client owns
	// the actor. Under the crew model the Gunner owns their VR pawn, not the tank, so adding the
	// Gunner here would fire an RPC that never arrives and leave no trace at the call site.
	//
	// The framework path sends aim through ATSTankPlayerController::ServerAimTurret instead,
	// which the client does own. This predicate therefore covers only the legacy possessed-tank
	// case and stays exactly as it was when it was verified in the two-window listen-server test.
	return !HasAuthority() && IsLocallyControlled();
}

void ATSTankControllerBase::ServerSetAimPoint_Implementation(FVector NewAimPoint)
{
	// Runs on the server. TurretsAndGunsRotCalculation uses this instead of its own
	// camera trace for pawns this machine does not locally control.
	ReceivedAimPoint = NewAimPoint;
	bHasBeenAimed = true;
}

void ATSTankControllerBase::UpdateUnmannedAim()
{
	if (!bHasBeenAimed)
	{
		ReceivedAimPoint = GetMainGunPivotLocation() + GetActorForwardVector() * DefaultAimDistance;
	}
}

// =========================================================================
// ITSTankInterface defaults.
//
// Every one of these is meant to be overridden in BP_TankController_Chaos.
// The warning is the point: without it, a missing override presents as "the
// tank ignores the framework" with nothing in the log, which is exactly the
// class of silent failure that cost attempt 1 so much time.
//
// Logged as Warning (not Error) because an unoverridden event is a wiring gap
// during bring-up, not a crash, and Error would fail automated smoke runs that
// legitimately exercise a partially-wired tank.
// =========================================================================
namespace
{
	void WarnNotOverridden(const AActor* Tank, const TCHAR* EventName)
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[TSTankInterface] %s::%s has no Blueprint override - the framework authorised this ")
			TEXT("action but the tank did nothing. Override the event in the tank Blueprint."),
			Tank ? *Tank->GetName() : TEXT("<null>"), EventName);
	}
}

void ATSTankControllerBase::BP_SetDriveInput_Implementation(float Throttle, float Steering)
{
	// Intentionally does NOT touch the movement component. The Blueprint override must
	// route this into ThrottleControl / TurningControl, which carry the gearing, speed
	// limiting, MoveRightAxis state and PoliceTurn behaviour. Calling
	// SetThrottleInput/SetSteeringInput here would drive the tank in a smoke test while
	// silently discarding all of that.
	WarnNotOverridden(this, TEXT("BP_SetDriveInput"));
}

void ATSTankControllerBase::BeginPlay()
{
	Super::BeginPlay();

	// Aim straight ahead until a Gunner actually aims.
	//
	// TurretsAndGunsRotCalculation selects ReceivedAimPoint whenever the tank is not locally
	// controlled - which, under the crew model, is ALWAYS, because nobody possesses the tank. A
	// zero default is not "unset" to that maths, it is the world origin, so a tank spawned away
	// from the origin swung its turret round to point back at it the moment it appeared.
	UpdateUnmannedAim();

	ApplyVehicleSimulationAuthorityPolicy();
	if ((bTrackedSteering || bGradualBrake) && GetVehicleMovementComponent())
	{
		// UpdateTrackedSteering and UpdateGradualBrake must have the last word on the inputs before Chaos reads them.
		GetVehicleMovementComponent()->AddTickPrerequisiteActor(this);
	}
	AttachTurretCrewSeats();
	SyncInteriorMeshTickToPawn();
	InitialiseCrewViewCaptures();
	FindInteriorLamps();

	// Crew-only interior: decided per machine, so every machine runs it (a dedicated server has no
	// local player and simply hides the interior). Polled, because the local player's assigned tank
	// changes through several replicated paths and a poll cannot miss one.
	if (CrewOnlyInteriorComponents.Num() > 0)
	{
		UpdateCrewOnlyInterior();
		GetWorldTimerManager().SetTimer(CrewOnlyInteriorTimerHandle, this,
			&ATSTankControllerBase::UpdateCrewOnlyInterior, 0.25f, true);
	}
	ResolveCommanderCameraSocket();

	// Puts the warning lights into the state this tank spawned with - OFF unless the host had already
	// put this team in danger before the tank existed. Runs on every machine.
	ApplyTeamAlertState();
}

void ATSTankControllerBase::Tick(float InDeltaSeconds)
{
	// Before Super: the Blueprint's Event Tick reads this frame's aim point.
	UpdateUnmannedAim();

	// Super FIRST after that, deliberately. AActor::Tick is what dispatches the Blueprint's Event Tick, and
	// that is where TurretsAndGunsRotCalculation writes this frame's turret angle. Capturing before
	// it would put a sight riding the turret one frame behind the barrel it is bolted to.
	Super::Tick(InDeltaSeconds);

	UpdateTrackedSteering(InDeltaSeconds);
	UpdateGradualBrake();

	// Levers before the capture, for the same reason the capture goes after Super: whatever a crew
	// view renders should show this frame's state, not last frame's.
	UpdateInteriorControlState(InDeltaSeconds);
	UpdateInteriorGauges(InDeltaSeconds);
	UpdateEngineShake();
	UpdateInteriorLamps();
	UpdateHeadlightShadows();
	UpdateClosedCabinView();

	UpdateCrewViewCapture(InDeltaSeconds);

	UpdateCompassHeadings();

	UpdateWarningLights(InDeltaSeconds);
}

void ATSTankControllerBase::SetTeamAlertState(ETSTeamAlertState NewState)
{
	if (!HasAuthority() || TeamAlertState == NewState)
	{
		return;
	}

	TeamAlertState = NewState;
	UE_LOG(LogTankSim, Log, TEXT("[TeamAlert] %s -> %s"), *GetName(), *UTSTypeUtils::TeamAlertStateToString(NewState));

	// A listen server gets no RepNotify for its own write.
	OnRep_TeamAlertState();
}

void ATSTankControllerBase::OnRep_TeamAlertState()
{
	ApplyTeamAlertState();
	BP_OnTeamAlertStateChanged(TeamAlertState);
}

void ATSTankControllerBase::ResolveWarningLights()
{
	if (bWarningLightsResolved)
	{
		return;
	}
	bWarningLightsResolved = true;

	TArray<ULightComponent*> Lights;
	GetComponents<ULightComponent>(Lights);

	for (const FName& LightName : WarningLightComponentNames)
	{
		ULightComponent* const* Found = Lights.FindByPredicate(
			[&LightName](const ULightComponent* Light) { return Light && Light->GetFName() == LightName; });
		if (Found)
		{
			ResolvedWarningLights.Add(*Found);
			WarningLightRestRotations.Add((*Found)->GetRelativeRotation().Quaternion());
		}
	}
}

void ATSTankControllerBase::ApplyTeamAlertState()
{
	ResolveWarningLights();

	const bool bDanger = TeamAlertState == ETSTeamAlertState::InDanger;

	// Loud, but only when it matters: most tanks have no warning lights and are never put in danger,
	// so warning at BeginPlay would be noise. Being put in danger with nothing to show for it is the
	// case that reads as "the danger button is broken".
	if (bDanger && ResolvedWarningLights.Num() < WarningLightComponentNames.Num() && !bWarnedMissingWarningLights)
	{
		bWarnedMissingWarningLights = true;
		const FString Wanted = FString::JoinBy(WarningLightComponentNames, TEXT(", "),
			[](const FName& Name) { return FString::Printf(TEXT("'%s'"), *Name.ToString()); });
		UE_LOG(LogTankSim, Warning,
			TEXT("[TeamAlert] %s is IN DANGER but only %d of %d warning lights were found. Add light components named %s to its Blueprint, or edit WarningLightComponentNames."),
			*GetName(), ResolvedWarningLights.Num(), WarningLightComponentNames.Num(), *Wanted);
	}

	const bool bLit = bDanger || !bTurnWarningLightsOffWhenClear;
	for (ULightComponent* Light : ResolvedWarningLights)
	{
		if (Light)
		{
			Light->SetVisibility(bLit);
		}
	}

	if (!bDanger && bTurnWarningLightsOffWhenClear)
	{
		// Back to exactly how the tank spawned, so the next alarm starts from the authored aim.
		WarningLightSpinDegrees = 0.f;
		SetWarningLightSpin(0.f);
	}
}

void ATSTankControllerBase::UpdateWarningLights(float InDeltaSeconds)
{
	if (TeamAlertState != ETSTeamAlertState::InDanger || ResolvedWarningLights.Num() == 0)
	{
		return;
	}

	WarningLightSpinDegrees = FMath::Fmod(WarningLightSpinDegrees + WarningLightRotationSpeed * InDeltaSeconds, 360.f);
	SetWarningLightSpin(WarningLightSpinDegrees);
}

void ATSTankControllerBase::SetWarningLightSpin(float Degrees)
{
	// Spin about the PARENT's Z (pre-multiplied), not the light's own: the beams are authored tilted
	// down, and turning about their own axis would wobble them rather than sweep them round like a
	// siren.
	const FQuat Spin(FVector::UpVector, FMath::DegreesToRadians(Degrees));
	for (int32 Index = 0; Index < ResolvedWarningLights.Num(); ++Index)
	{
		if (ULightComponent* Light = ResolvedWarningLights[Index])
		{
			Light->SetRelativeRotation(Spin * WarningLightRestRotations[Index]);
		}
	}
}

void ATSTankControllerBase::InitialiseCrewViewCaptures()
{
	TArray<USceneCaptureComponent2D*> Captures;
	GetComponents<USceneCaptureComponent2D>(Captures);

	// Silence every one of them, on every machine, before resolving anything. The Blueprint ships
	// them with bCaptureEveryFrame and bCaptureOnMovement on, which is what made a tank nobody was
	// looking out of still render the world twice a frame. From here a view renders only because
	// UpdateCrewViewCapture asked it to.
	for (USceneCaptureComponent2D* Capture : Captures)
	{
		if (!Capture)
		{
			continue;
		}

		Capture->bCaptureEveryFrame = false;
		Capture->bCaptureOnMovement = false;
		Capture->SetComponentTickEnabled(false);
	}

	// Resolve the per-seat names once. C++ only looks these up; where the camera sits, what render
	// target it draws into and how the screen displays it are all Blueprint data.
	for (const TPair<ETSCrewRole, FName>& Entry : CrewViewCaptureComponents)
	{
		if (Entry.Key == ETSCrewRole::None || Entry.Value.IsNone())
		{
			continue;
		}

		USceneCaptureComponent2D** Found = Captures.FindByPredicate(
			[&Entry](const USceneCaptureComponent2D* Capture) { return Capture && Capture->GetFName() == Entry.Value; });

		if (Found && *Found)
		{
			ResolvedCrewViewCaptures.Add(Entry.Key, *Found);

			// Snapshot BEFORE anything touches it, so Normal can restore exactly what the Blueprint
			// authored rather than an engine default.
			AuthoredCrewViewPostProcess.Add(Entry.Key, (*Found)->PostProcessSettings);
			continue;
		}

		// Loud, not silent. A missing capture presents as "the periscope is black", which is easy to
		// mistake for a broken material or an unassigned render target.
		UE_LOG(LogTankSim, Warning,
			TEXT("[Tank] %s: no SceneCaptureComponent2D named '%s' for crew role %d - that station's ")
			TEXT("view will never render. Add the component to the tank Blueprint, or clear the row ")
			TEXT("in CrewViewCaptureComponents."),
			*GetName(), *Entry.Value.ToString(), static_cast<int32>(Entry.Key));
	}
}

void ATSTankControllerBase::ConfigureCrewViewCapture(USceneCaptureComponent2D* Capture) const
{
	if (!Capture || !bApplyCrewViewPerformanceDefaults)
	{
		return;
	}

	// Kept ON because the capture is intermittent: without persisted state the renderer throws away
	// the temporal history between captures, so anti-aliasing never converges and the image crawls.
	// Only one capture is ever live, so the history buffer it costs is paid once.
	Capture->bAlwaysPersistRenderingState = true;

	Capture->MaxViewDistanceOverride = CrewViewMaxDrawDistance;

	// Effects a periscope does not need, in rough order of what they cost.
	Capture->ShowFlags.SetMotionBlur(false);
	Capture->ShowFlags.SetScreenSpaceReflections(false);
	Capture->ShowFlags.SetAmbientOcclusion(false);
	Capture->ShowFlags.SetBloom(false);
	Capture->ShowFlags.SetLensFlares(false);

	// See the header: this one is as much about the image pumping as about frame time.
	Capture->ShowFlags.SetEyeAdaptation(false);
}

void ATSTankControllerBase::HideOwnTankFromCapture(ETSCrewRole InCrewRole, USceneCaptureComponent2D* Capture)
{
	if (!Capture)
	{
		return;
	}

	// Drop what the last refresh added, and only that - anything else in HiddenActors belongs to
	// whoever put it there.
	TArray<TWeakObjectPtr<AActor>>& Added = SelfHiddenCaptureActors.FindOrAdd(InCrewRole);
	Capture->HiddenActors.RemoveAll([&Added](const TObjectPtr<AActor>& Hidden)
	{
		return !Hidden || Added.Contains(Hidden.Get());
	});
	Added.Reset();

	// Per actor INSTANCE: hiding by mesh would hide every other tank using the same mesh too.
	TArray<AActor*> OwnActors;
	GetAttachedActors(OwnActors, /*bResetArray*/ true, /*bRecursivelyIncludeAttachedActors*/ true);
	if (InCrewRole == ETSCrewRole::Driver && bDriverViewShowsOwnHull && CrewOnlyInteriorComponents.Num() > 0)
	{
		// Own hull and gun stay in the picture; only the interior goes.
		TInlineComponentArray<UPrimitiveComponent*> OwnPrimitives(this);
		for (UPrimitiveComponent* Prim : OwnPrimitives)
		{
			if (IsInteriorComponent(Prim, CrewOnlyInteriorComponents))
			{
				Capture->HideComponent(Prim);
			}
		}
	}
	else
	{
		OwnActors.Add(this);
	}

	for (AActor* OwnActor : OwnActors)
	{
		if (OwnActor && !Capture->HiddenActors.Contains(OwnActor))
		{
			Capture->HiddenActors.Add(OwnActor);
			Added.Add(OwnActor);
		}
	}

	UE_LOG(LogTankSim, Log, TEXT("[Tank] %s: %s capture hides its own tank (%d actor(s))."),
		*GetName(), *Capture->GetName(), Added.Num());
}

void ATSTankControllerBase::SetCrewViewVisionMode(ETSVisionMode NewMode)
{
	if (CrewViewVisionMode == NewMode)
	{
		return;
	}

	CrewViewVisionMode = NewMode;
	ApplyVisionModeToActiveCapture();
}

void ATSTankControllerBase::SetCommanderViewVisionMode(ETSVisionMode NewMode)
{
	CommanderViewVisionMode = NewMode;
	ApplyViewMeshVisionMode(CommanderViewComponentName, NewMode, TEXT("SetCommanderViewVisionMode"));
}

void ATSTankControllerBase::SetDriverViewVisionMode(ETSVisionMode NewMode)
{
	DriverViewVisionMode = NewMode;
	ApplyViewMeshVisionMode(DriverViewComponentName, NewMode, TEXT("SetDriverViewVisionMode"));
}

void ATSTankControllerBase::ApplyViewMeshVisionMode(FName ComponentName, ETSVisionMode NewMode, const TCHAR* Caller)
{
	UPrimitiveComponent* ViewMesh = nullptr;
	TArray<UPrimitiveComponent*> Primitives;
	GetComponents<UPrimitiveComponent>(Primitives);
	for (UPrimitiveComponent* Primitive : Primitives)
	{
		if (Primitive && Primitive->GetFName() == ComponentName)
		{
			ViewMesh = Primitive;
			break;
		}
	}

	if (!ViewMesh)
	{
		UE_LOG(LogTankSim, Warning,
			TEXT("%s: %s has no component named '%s' - nothing to filter. Set the view component name ")
			TEXT("to the mesh wearing the view material."),
			Caller, *GetName(), *ComponentName.ToString());
		return;
	}

	// Enum order is the material's contract: Normal 0, NightVision 1, Thermal (heatmap) 2.
	const float ParameterValue = static_cast<float>(static_cast<uint8>(NewMode));

	int32 Applied = 0;
	for (int32 Index = 0; Index < ViewMesh->GetNumMaterials(); ++Index)
	{
		// Reuses the existing dynamic instance after the first call.
		if (UMaterialInstanceDynamic* MID = ViewMesh->CreateDynamicMaterialInstance(Index))
		{
			MID->SetScalarParameterValue(CommanderViewVisionParameter, ParameterValue);
			++Applied;
		}
	}

	UE_LOG(LogTankSim, Log, TEXT("%s: %s %s=%.0f on %d slot(s) of '%s'"),
		Caller, *GetName(), *CommanderViewVisionParameter.ToString(), ParameterValue, Applied, *ViewMesh->GetName());
}

void ATSTankControllerBase::ResolveCommanderCameraSocket()
{
	// Compare the PLAIN name, not the FName. A component renamed in the Components panel after it was
	// added keeps its original template name with a number on it - the VK1602's socket is stored as
	// 'CommanderCameraSocket_0', i.e. FName("CommanderCameraSocket", 1) - so an exact FName compare
	// never matches the name the designer actually sees.
	const FString WantedName = CommanderCameraSocketName.ToString();
	USceneComponent* Found = nullptr;

	TArray<USceneComponent*> SceneComponents;
	GetComponents<USceneComponent>(SceneComponents);
	for (USceneComponent* Component : SceneComponents)
	{
		if (Component && !CommanderCameraSocketName.IsNone()
			&& (Component->GetFName() == CommanderCameraSocketName || Component->GetFName().GetPlainNameString() == WantedName))
		{
			Found = Component;
			break;
		}
	}

	// Fallback: whatever the Commander's capture is parented to IS the socket by construction, so a
	// later rename cannot break rotation. Not when that parent is the root - turning the root would
	// turn the whole tank.
	if (!Found)
	{
		const TObjectPtr<USceneCaptureComponent2D>* Capture = ResolvedCrewViewCaptures.Find(ETSCrewRole::Commander);
		USceneComponent* Parent = (Capture && *Capture) ? (*Capture)->GetAttachParent() : nullptr;
		if (Parent && Parent != GetRootComponent())
		{
			Found = Parent;
		}
	}

	if (Found)
	{
		CommanderCameraSocket = Found;
		CommanderCameraSocketRestRotation = Found->GetRelativeRotation().Quaternion();
		UE_LOG(LogTankSim, Log, TEXT("[Tank] %s: Commander view rotates '%s'."), *GetName(), *Found->GetName());
		return;
	}

	// Only matters on a tank that has a Commander capture at all. Loud rather than silent: a view that
	// will not turn otherwise reads as "the key binding is broken".
	if (CrewViewCaptureComponents.Contains(ETSCrewRole::Commander) && ResolvedCrewViewCaptures.Contains(ETSCrewRole::Commander))
	{
		UE_LOG(LogTankSim, Warning,
			TEXT("[Tank] %s has no scene component named '%s' - the Commander's view cannot be rotated. ")
			TEXT("Parent the Commander's SceneCaptureComponent2D to a scene component with that name."),
			*GetName(), *CommanderCameraSocketName.ToString());
	}
}

void ATSTankControllerBase::AddCommanderViewYaw(float DeltaYawDegrees)
{
	if (FMath::IsNearlyZero(DeltaYawDegrees))
	{
		return;
	}

	SetCommanderViewYaw(CommanderViewYaw + DeltaYawDegrees);
}

void ATSTankControllerBase::SetCommanderViewYaw(float YawDegrees)
{
	CommanderViewYaw = CommanderViewYawLimit > 0.f
		? FMath::Clamp(YawDegrees, -CommanderViewYawLimit, CommanderViewYawLimit)
		: FRotator::NormalizeAxis(YawDegrees);

	if (!CommanderCameraSocket)
	{
		return;
	}

	// About the PARENT's vertical (pre-multiplied), not the socket's own axis: a cupola turns about
	// the hull's up, and an authored downward tilt on the socket must sweep round rather than wobble.
	const FQuat Spin(FVector::UpVector, FMath::DegreesToRadians(CommanderViewYaw));
	CommanderCameraSocket->SetRelativeRotation(Spin * CommanderCameraSocketRestRotation);
}

ETSVisionMode ATSTankControllerBase::CycleCrewViewVisionMode()
{
	switch (CrewViewVisionMode)
	{
	case ETSVisionMode::Normal:      SetCrewViewVisionMode(ETSVisionMode::NightVision); break;
	case ETSVisionMode::NightVision: SetCrewViewVisionMode(ETSVisionMode::Thermal);     break;
	default:                         SetCrewViewVisionMode(ETSVisionMode::Normal);      break;
	}

	return CrewViewVisionMode;
}

UTextureRenderTarget2D* ATSTankControllerBase::GetCrewViewRenderTarget(ETSCrewRole InCrewRole) const
{
	const TObjectPtr<USceneCaptureComponent2D>* Found = ResolvedCrewViewCaptures.Find(InCrewRole);
	return (Found && *Found) ? (*Found)->TextureTarget : nullptr;
}

void ATSTankControllerBase::ApplyVisionModeToActiveCapture()
{
	if (!ActiveCrewViewCapture)
	{
		return;
	}

	// Always start from what the designer authored. Layering one mode's grading on top of the
	// previous one's is how a filter chain ends up permanently green.
	if (const FPostProcessSettings* Authored = AuthoredCrewViewPostProcess.Find(ActiveCrewViewRole))
	{
		ActiveCrewViewCapture->PostProcessSettings = *Authored;
	}
	ActiveCrewViewCapture->PostProcessBlendWeight = 1.f;

	// Bloom is off by default for cost (ConfigureCrewViewCapture), but an image intensifier without
	// bloom does not read as one - the blooming of bright sources IS the look.
	ActiveCrewViewCapture->ShowFlags.SetBloom(CrewViewVisionMode == ETSVisionMode::NightVision);

	if (CrewViewVisionMode == ETSVisionMode::Normal)
	{
		return;
	}

	// An authored material wins: colour grading cannot express a thermal ramp (inverted luminance
	// through a gradient), so anyone who needs a real one supplies a post-process material.
	if (TObjectPtr<UMaterialInterface>* ModeMaterial = VisionModeMaterials.Find(CrewViewVisionMode))
	{
		if (*ModeMaterial)
		{
			ActiveCrewViewCapture->PostProcessSettings.AddBlendable(*ModeMaterial, 1.f);
			return;
		}
	}

	FPostProcessSettings& PP = ActiveCrewViewCapture->PostProcessSettings;

	// Both built-in looks are monochrome first. W is the luminance/overall channel of the colour
	// grading vectors and must stay at 1, or the whole image scales with it.
	PP.bOverride_ColorSaturation = true;
	PP.ColorSaturation = FVector4(0.f, 0.f, 0.f, 1.f);

	if (CrewViewVisionMode == ETSVisionMode::NightVision)
	{
		PP.bOverride_ColorGain = true;
		PP.ColorGain = FVector4(
			NightVisionTint.R * NightVisionGain,
			NightVisionTint.G * NightVisionGain,
			NightVisionTint.B * NightVisionGain,
			1.f);

		// Lift the shadows: an intensifier's whole job is that you can see into them.
		PP.bOverride_ColorGamma = true;
		PP.ColorGamma = FVector4(0.65f, 0.65f, 0.65f, 1.f);

		PP.bOverride_BloomIntensity = true;
		PP.BloomIntensity = 1.5f;

		PP.bOverride_VignetteIntensity = true;
		PP.VignetteIntensity = 1.2f;

		// Grain, so the image reads as amplified rather than merely tinted.
		PP.bOverride_FilmGrainIntensity = true;
		PP.FilmGrainIntensity = 0.6f;
	}
	else // Thermal - white hot.
	{
		PP.bOverride_ColorContrast = true;
		PP.ColorContrast = FVector4(ThermalContrast, ThermalContrast, ThermalContrast, 1.f);

		PP.bOverride_ColorGain = true;
		PP.ColorGain = FVector4(1.4f, 1.4f, 1.4f, 1.f);

		PP.bOverride_ColorOffset = true;
		PP.ColorOffset = FVector4(-0.05f, -0.05f, -0.05f, 0.f);

		PP.bOverride_VignetteIntensity = true;
		PP.VignetteIntensity = 0.4f;
	}
}

static TAutoConsoleVariable<float> CVarCrewViewHz(TEXT("TSCrewViewHz"), -1.f,
	TEXT("Crew view redraws per second, for all tanks. 0 = every frame, -1 = each tank's own CrewViewCaptureHz."));

static FAutoConsoleCommandWithWorldAndArgs GCrewViewFlagCommand(
	TEXT("TSCrewView"),
	TEXT("TSCrewView <show flag> 0|1 - one drawing effect of the periscope or sight in use, e.g. TSCrewView VolumetricFog 0."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		if (Args.Num() < 2 || !World)
		{
			return;
		}
		for (TActorIterator<ATSTankControllerBase> It(World); It; ++It)
		{
			It->SetCrewViewShowFlag(Args[0], Args[1] != TEXT("0"));
		}
	}));

void ATSTankControllerBase::SetCrewViewShowFlag(const FString& FlagName, bool bOn)
{
	const int32 FlagIndex = FEngineShowFlags::FindIndexByName(*FlagName);
	if (FlagIndex != INDEX_NONE && ActiveCrewViewCapture)
	{
		ActiveCrewViewCapture->ShowFlags.SetSingleFlag(FlagIndex, bOn);
		UE_LOG(LogTankSim, Log, TEXT("[Tank] %s: crew view %s = %d"), *GetName(), *FlagName, bOn ? 1 : 0);
	}
}

void ATSTankControllerBase::UpdateCrewViewCapture(float InDeltaSeconds)
{
	// A dedicated server draws nothing for anybody. Checked explicitly rather than left to fall out
	// of "no local crew role", so the per-tank work really is zero there.
	if (GetNetMode() == NM_DedicatedServer || ResolvedCrewViewCaptures.Num() == 0)
	{
		return;
	}

	// Re-check which seat the local player holds only occasionally. Crew assignments change on the
	// order of seconds; walking the PlayerController list every frame for every tank in the level
	// would cost more than the answer is worth.
	CrewViewRoleRefreshAccumulator += InDeltaSeconds;
	if (CrewViewRoleRefreshAccumulator >= CrewViewRoleRefreshSeconds)
	{
		CrewViewRoleRefreshAccumulator = 0.f;

		const ETSCrewRole LocalRole = GetLocalCrewRoleOnThisTank();
		if (LocalRole != ActiveCrewViewRole)
		{
			ActiveCrewViewRole = LocalRole;

			// The outgoing station keeps whatever it last drew. Clearing it would flash the screen
			// black on every seat change for no gain - the player is not looking at it any more.
			TObjectPtr<USceneCaptureComponent2D>* Found = ResolvedCrewViewCaptures.Find(LocalRole);
			ActiveCrewViewCapture = Found ? *Found : nullptr;

			if (ActiveCrewViewCapture)
			{
				ConfigureCrewViewCapture(ActiveCrewViewCapture);
				HideOwnTankFromCapture(LocalRole, ActiveCrewViewCapture);
				ApplyVisionModeToActiveCapture();

				// Draw one immediately rather than waiting out the interval, so sitting down does
				// not start with a stale or empty screen.
				CrewViewCaptureAccumulator = 0.f;
				ActiveCrewViewCapture->CaptureScene();
			}
		}
	}

	if (!ActiveCrewViewCapture)
	{
		return;
	}

	const float TestHz = CVarCrewViewHz.GetValueOnGameThread();
	const float CaptureHz = TestHz >= 0.f ? TestHz : CrewViewCaptureHz;

	// 0 Hz means every frame - the lowest latency and the highest cost.
	if (CaptureHz <= 0.f)
	{
		ActiveCrewViewCapture->CaptureScene();
		return;
	}

	CrewViewCaptureAccumulator += InDeltaSeconds;

	const float CaptureInterval = 1.f / CaptureHz;
	if (CrewViewCaptureAccumulator >= CaptureInterval)
	{
		// Subtract rather than zero, so the capture rate does not drift below the requested one on
		// frames that overshoot the interval.
		CrewViewCaptureAccumulator = FMath::Fmod(CrewViewCaptureAccumulator, CaptureInterval);
		ActiveCrewViewCapture->CaptureScene();
	}
}

void ATSTankControllerBase::SyncInteriorMeshTickToPawn()
{
	const USkeletalMeshComponent* RootMesh = GetMesh();

	TArray<USkeletalMeshComponent*> Meshes;
	GetComponents<USkeletalMeshComponent>(Meshes);

	// NOT named 'Mesh': AWheeledVehiclePawn declares a member of that name, and UHT builds with
	// -WarningsAsErrors so C4458 shadowing is fatal. Same trap as 'Role' (see CLAUDE.md).
	for (USkeletalMeshComponent* MeshComp : Meshes)
	{
		if (!MeshComp || MeshComp == RootMesh)
		{
			continue;
		}

		// The anim evaluation happens in the component's tick, so making that tick depend on the
		// pawn guarantees it sees THIS frame's TurretsRot rather than last frame's.
		MeshComp->AddTickPrerequisiteActor(this);

		UE_LOG(LogTankSim, Log, TEXT("[Tank] %s: '%s' now ticks after the pawn (removes the interior anim frame lag)."),
			*GetName(), *MeshComp->GetName());
	}
}

bool ATSTankControllerBase::IsInteriorComponent(const USceneComponent* Component, const TArray<FName>& InteriorNames)
{
	for (const USceneComponent* It = Component; It; It = It->GetAttachParent())
	{
		if (InteriorNames.Contains(It->GetFName()))
		{
			return true;
		}
	}
	return false;
}

void ATSTankControllerBase::UpdateCrewOnlyInterior()
{
	APlayerController* LocalPC = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr;
	if (LocalPC && !LocalPC->IsLocalController())
	{
		LocalPC = nullptr;
	}
	const ATSTankPlayerState* PS = LocalPC ? LocalPC->GetPlayerState<ATSTankPlayerState>() : nullptr;
	const bool bLocalCrew = PS && PS->GetAssignedTank() == this;

	if (bCrewOnlyInteriorApplied && bLocalCrew == bLocalCrewInteriorShown && LocalPC == HullHiddenForPC.Get())
	{
		return;
	}
	if (bCrewOnlyInteriorApplied && !bLocalCrew && bLocalCrew == bLocalCrewInteriorShown)
	{
		return; // not crew before or now: only the PC changed, and nothing is hidden from it
	}
	ApplyCrewOnlyInterior(bLocalCrew, LocalPC);
}

void ATSTankControllerBase::ApplyCrewOnlyInterior(bool bLocalCrew, APlayerController* LocalPC)
{
	// Undo the previous hull hiding first, whoever it was applied to.
	if (APlayerController* OldPC = HullHiddenForPC.Get())
	{
		for (const TWeakObjectPtr<UPrimitiveComponent>& Weak : HullHiddenComponents)
		{
			OldPC->HiddenPrimitiveComponents.Remove(Weak);
		}
	}
	HullHiddenComponents.Reset();
	HullHiddenForPC = nullptr;

	TArray<UPrimitiveComponent*> Primitives;
	GetComponents<UPrimitiveComponent>(Primitives);

	int32 NumInterior = 0;
	for (UPrimitiveComponent* Prim : Primitives)
	{
		if (!Prim)
		{
			continue;
		}
		if (IsInteriorComponent(Prim, CrewOnlyInteriorComponents))
		{
			// Local (non-replicated) visibility: this machine only.
			Prim->SetVisibility(bLocalCrew, /*bPropagateToChildren*/ false);
			++NumInterior;
		}
		else if (bLocalCrew && LocalPC)
		{
			// Hidden in THIS player's eye view only. Sight / periscope captures still draw it. The
			// shadow is kept by bCastHiddenShadow.
			Prim->SetCastHiddenShadow(true);
			LocalPC->HiddenPrimitiveComponents.AddUnique(Prim);
			HullHiddenComponents.Add(Prim);
		}
	}

	if (NumInterior == 0)
	{
		UE_LOG(LogTankSim, Warning,
			TEXT("[Interior] %s: CrewOnlyInteriorComponents names no component on this tank (%d names) - ")
			TEXT("nothing is treated as interior. Check the names in the tank Blueprint."),
			*GetName(), CrewOnlyInteriorComponents.Num());
	}

	if (bLocalCrew && LocalPC)
	{
		HullHiddenForPC = LocalPC;
	}
	bLocalCrewInteriorShown = bLocalCrew;
	bCrewOnlyInteriorApplied = true;

	UE_LOG(LogTankSim, Log, TEXT("[Interior] %s: local crew=%s - interior %s (%d parts), hull hidden from own view: %d parts."),
		*GetName(), bLocalCrew ? TEXT("yes") : TEXT("no"), bLocalCrew ? TEXT("shown") : TEXT("hidden"),
		NumInterior, HullHiddenComponents.Num());
}

void ATSTankControllerBase::AttachTurretCrewSeats()
{
	USkeletalMeshComponent* MeshComp = GetMesh();
	if (!MeshComp || TurretSocketName.IsNone())
	{
		return;
	}

	if (!MeshComp->DoesSocketExist(TurretSocketName))
	{
		UE_LOG(LogTankSim, Warning,
			TEXT("[Tank] %s: no socket/bone '%s' on %s - the Gunner and Commander seats will stay ")
			TEXT("bolted to the hull and will not traverse with the turret. Set TurretSocketName to ")
			TEXT("this mesh's turret bone."),
			*GetName(), *TurretSocketName.ToString(), *MeshComp->GetName());
		return;
	}

	TArray<USceneComponent*> SceneComponents;
	GetComponents<USceneComponent>(SceneComponents);

	for (const FName& SeatName : TurretMountedSeatComponents)
	{
		USceneComponent** Found = SceneComponents.FindByPredicate(
			[&SeatName](const USceneComponent* Component) { return Component && Component->GetFName() == SeatName; });

		if (!Found || !*Found)
		{
			UE_LOG(LogTankSim, Warning, TEXT("[Tank] %s: turret seat '%s' not found."), *GetName(), *SeatName.ToString());
			continue;
		}

		// KeepWorldTransform: the seat stays exactly where it was placed, it just rides the turret now.
		(*Found)->AttachToComponent(MeshComp, FAttachmentTransformRules::KeepWorldTransform, TurretSocketName);

		UE_LOG(LogTankSim, Log, TEXT("[Tank] %s: seat '%s' now rides socket '%s'."),
			*GetName(), *SeatName.ToString(), *TurretSocketName.ToString());
	}
}

void ATSTankControllerBase::ApplyVehicleSimulationAuthorityPolicy()
{
	if (!bSimulateVehicleOnAuthorityOnly)
	{
		return;
	}

	UChaosVehicleMovementComponent* Move = Cast<UChaosVehicleMovementComponent>(GetVehicleMovementComponent());
	if (!Move)
	{
		return;
	}

	// True on a client makes Chaos require a controller; nothing possesses the tank, so bProcessLocally
	// is false there and the client stops running its own sim. The server keeps False and remains the
	// single simulator. See the header for why this cannot just be one value in the Blueprint.
	const bool bRequiresController = !HasAuthority();
	Move->SetRequiresControllerForInputs(bRequiresController);

	UE_LOG(LogTankSim, Log, TEXT("[Tank] %s: vehicle sim %s (bRequiresControllerForInputs=%s)"),
		*GetName(),
		HasAuthority() ? TEXT("ENABLED (authority)") : TEXT("disabled (client - motion comes from replication)"),
		bRequiresController ? TEXT("true") : TEXT("false"));
}

void ATSTankControllerBase::BP_AimTurret_Implementation(FVector_NetQuantize AimPoint)
{
	// Ignore the zero default. UTSTankWeaponComponent::CurrentAimPoint starts at zero and its
	// OnRep fires on first replication, which would otherwise hand the turret the world origin as
	// a target before any Gunner has aimed.
	if (FVector(AimPoint).IsNearlyZero())
	{
		return;
	}

	// Now that the contract carries a world-space POINT, this is implementable in C++ and needs
	// no Blueprint override: ReceivedAimPoint is exactly what TurretsAndGunsRotCalculation already
	// consumes (it selects between its own camera trace and this value, then writes TargetPoint).
	//
	// So the framework's aim request lands in the same variable the verified multiplayer aim fix
	// uses, and the turret maths downstream is untouched.
	ReceivedAimPoint = AimPoint;
	bHasBeenAimed = true;
}

void ATSTankControllerBase::BP_FireMainCannon_Implementation()
{
	// One trigger pull. The weapon is a hold-to-fire pair (StartShooting/StopShooting) but
	// ServerFireMainCannon is a single discrete request, so hold the trigger briefly and release it.
	// Without the release the gun would stay held down after one press.
	UE_LOG(LogTankSim, Log, TEXT("[Tank] %s: MAIN CANNON - trigger held %.2fs"), *GetName(), MainCannonTriggerHoldSeconds);
	BP_WeaponStartShooting();
	bWeaponFiring = true;

	GetWorldTimerManager().SetTimer(WeaponStopTimerHandle, this,
		&ATSTankControllerBase::ReleaseWeaponTrigger, MainCannonTriggerHoldSeconds, false);
}

void ATSTankControllerBase::BP_FireMachineGun_Implementation()
{
	// Hold-to-fire. ServerFireMachineGun arrives once per frame while the key is held, so start on
	// the first request and keep pushing the release out; the gun stops once requests stop arriving.
	// Re-sending StartShooting every frame would restart the weapon's own firing cycle.
	if (!bWeaponFiring)
	{
		UE_LOG(LogTankSim, Log, TEXT("[Tank] %s: MACHINE GUN - opening fire"), *GetName());
		bWeaponFiring = true;
		BP_WeaponStartShooting();
	}

	GetWorldTimerManager().SetTimer(WeaponStopTimerHandle, this,
		&ATSTankControllerBase::ReleaseWeaponTrigger, MachineGunReleaseDelaySeconds, false);
}

void ATSTankControllerBase::BP_SelectWeapon_Implementation(int32 WeaponIndex)
{
	UE_LOG(LogTankSim, Log, TEXT("[Tank] %s: SELECT WEAPON index %d"), *GetName(), WeaponIndex);
	BP_WeaponSelect(WeaponIndex);
}

FRotator ATSTankControllerBase::GetInteriorTurretRotation() const
{
	// TurretsRot is the same array the exterior AnimBP reads, so the interior cannot drift out of
	// step with the gun. Index 0 is the main turret; the array is pre-sized to 10 in the constructor,
	// but guard anyway - this runs every frame from an AnimBP, including before BeginPlay.
	if (TurretsRot.Num() == 0)
	{
		return FRotator::ZeroRotator;
	}

	const double Yaw = TurretsRot[0].Yaw * (bInvertInteriorTurretYaw ? -1.0 : 1.0) + InteriorTurretYawOffset;

	// Yaw only. Pitch would tilt the whole crew compartment with the gun.
	return FRotator(0.0, Yaw, 0.0);
}

void ATSTankControllerBase::UpdateInteriorControlState(float DeltaTime)
{
	// CurrentDriveInput is REPLICATED, so this runs correctly on every machine - the server, the
	// driver's client, and a passenger watching from another seat all smooth the same source and
	// therefore see the same lever positions.
	FVector2D Input = FVector2D::ZeroVector;
	const UTSTankControlComponent* Control = FindComponentByClass<UTSTankControlComponent>();
	if (Control)
	{
		Input = Control->GetCurrentDriveInput();
	}

	// Rate-limited diagnostic: this is the one place that can silently leave every interior control
	// at its rest pose, and a missing component looks identical to zero input from outside.
	if (bLogInteriorControlState)
	{
		// A MEMBER, not a static local. A static is shared by every tank AND survives PIE teardown,
		// so world time - which restarts at 0 each session - never exceeds the value left over from
		// the last run and the log goes silent for the rest of the editor's life. That is exactly
		// what happened here, and it made a working diagnostic look like dead code.
		const double Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
		if (Now - LastInteriorLogTime > 1.0 || Now < LastInteriorLogTime)
		{
			LastInteriorLogTime = Now;
			UE_LOG(LogTankSim, Log,
				TEXT("[InteriorCtl] %s ctrl=%s input=(%.2f, %.2f) -> thr=%.3f brk=%.3f steer=%.3f"),
				*GetName(), Control ? TEXT("YES") : TEXT("*** NULL ***"),
				Input.X, Input.Y, DisplayThrottle, DisplayBrake, DisplaySteering);
		}
	}

	// X is throttle, Y is steering - the same convention Input_Drive and BP_SetDriveInput use.
	const float TargetThrottle = FMath::Max(Input.X, 0.f);
	const float TargetBrake = FMath::Max(-Input.X, 0.f);
	const float TargetSteering = FMath::Clamp(Input.Y, -1.f, 1.f);
	const float TargetLeftLever = bLocalLeverOverride ? LocalLeftLeverPull : FMath::Max(-TargetSteering, 0.f);
	const float TargetRightLever = bLocalLeverOverride ? LocalRightLeverPull : FMath::Max(TargetSteering, 0.f);

	if (InteriorControlInterpSpeed <= 0.f)
	{
		DisplayThrottle = TargetThrottle;
		DisplayBrake = TargetBrake;
		DisplaySteering = TargetSteering;
		DisplayLeftLever = TargetLeftLever;
		DisplayRightLever = TargetRightLever;
		return;
	}

	DisplayThrottle = FMath::FInterpTo(DisplayThrottle, TargetThrottle, DeltaTime, InteriorControlInterpSpeed);
	DisplayBrake = FMath::FInterpTo(DisplayBrake, TargetBrake, DeltaTime, InteriorControlInterpSpeed);
	DisplaySteering = FMath::FInterpTo(DisplaySteering, TargetSteering, DeltaTime, InteriorControlInterpSpeed);

	// A lever held in the local Driver's hand is NOT smoothed: it has to stay under the hand holding
	// it, and smoothing is exactly what would make the handle trail behind.
	if (bLocalLeverOverride)
	{
		DisplayLeftLever = TargetLeftLever;
		DisplayRightLever = TargetRightLever;
	}
	else
	{
		DisplayLeftLever = FMath::FInterpTo(DisplayLeftLever, TargetLeftLever, DeltaTime, InteriorControlInterpSpeed);
		DisplayRightLever = FMath::FInterpTo(DisplayRightLever, TargetRightLever, DeltaTime, InteriorControlInterpSpeed);
	}
}

void ATSTankControllerBase::SetLocalLeverPullOverride(bool bActive, float LeftPull, float RightPull)
{
	bLocalLeverOverride = bActive;
	LocalLeftLeverPull = bActive ? FMath::Clamp(LeftPull, 0.f, 1.f) : 0.f;
	LocalRightLeverPull = bActive ? FMath::Clamp(RightPull, 0.f, 1.f) : 0.f;
}

namespace
{
	// SLERP, not a per-component Lerp. These are measured bone rotations and can carry large values
	// on all three axes (the VK1602's gas pedal rests near roll -104, pitch -83, yaw 76); lerping
	// Euler components independently takes the long way round on at least one axis and the control
	// visibly swings through the geometry. Quaternions take the short arc by construction.
	FRotator SlerpPose(const FRotator& Rest, const FRotator& Worked, float Alpha)
	{
		return FQuat::Slerp(Rest.Quaternion(), Worked.Quaternion(), FMath::Clamp(Alpha, 0.f, 1.f)).Rotator();
	}
}

void ATSTankControllerBase::UpdateInteriorGauges(float DeltaTime)
{
	// Also for tanks without gauges: the bass shaker (UTSShakerSubsystem) reads both.
	if (HasAuthority())
	{
		UChaosWheeledVehicleMovementComponent* Move = Cast<UChaosWheeledVehicleMovementComponent>(GetVehicleMovementComponent());
		const bool bEngineRuns = Move && !bWrecked;
		const UTSDriverControlsComponent* Controls = GetDriverControls();
		if (!bEngineRuns)
		{
			RepEngineRPMTens = 0;
		}
		else if (!Controls || Controls->IsEngineOn())	// otherwise keep what it was switched off at: the run-down starts there
		{
			RepEngineRPMTens = static_cast<uint8>(FMath::Clamp(FMath::RoundToInt(Move->GetEngineRotationSpeed() / 10.f), 0, 255));
		}
		const int32 Gear = !bEngineRuns ? 0 : Controls && Controls->IsManualGears() ? Controls->GetSelectedGear() : Move->GetCurrentGear();
		RepEngineGear = static_cast<int8>(FMath::Clamp(Gear, -127, 127));
	}
	if (InteriorGauges.Num() == 0)
	{
		return;
	}

	const bool bFirst = DisplayGaugeAngles.Num() != InteriorGauges.Num();
	DisplayGaugeAngles.SetNumZeroed(InteriorGauges.Num());
	for (int32 Index = 0; Index < InteriorGauges.Num(); ++Index)
	{
		const FTSInteriorGauge& Gauge = InteriorGauges[Index];
		const float Target = ComputeGaugeAngle(Gauge, GetInteriorGaugeValue(Gauge.Source));
		// Plain FInterpTo on purpose: the needle must travel along the scale, never the short way round.
		DisplayGaugeAngles[Index] = (bFirst || InteriorGaugeInterpSpeed <= 0.f)
			? Target : FMath::FInterpTo(DisplayGaugeAngles[Index], Target, DeltaTime, InteriorGaugeInterpSpeed);
	}
}

static TAutoConsoleVariable<bool> CVarInteriorLampTest(TEXT("TSInteriorLampTest"), false,
	TEXT("Light every interior warning lamp, on this machine only."));

uint16 ATSTankControllerBase::ComputeInteriorLamps(const FTSInteriorLampInputs& In)
{
	constexpr float StoppedSpeedCm = 50.f;
	constexpr float MaxPitchDeg = 30.f;	// commonly quoted T-72 limits: 30 deg up, 25 deg sideways
	constexpr float MaxRollDeg = 25.f;

	const bool bEngine = !In.bWrecked && In.EngineRPM > 0.f;
	const bool bStopped = FMath::Abs(In.ForwardSpeedCm) < StoppedSpeedCm;

	uint16 Mask = 0;
	const auto Set = [&Mask](ETSInteriorLamp Lamp, bool bOn) { Mask |= bOn ? (1 << static_cast<uint8>(Lamp)) : 0; };
	Set(ETSInteriorLamp::Engine, bEngine);
	Set(ETSInteriorLamp::Neutral, bEngine && (In.bManualGears ? In.Gear == 0 : bStopped && FMath::Abs(In.Throttle) < 0.01f));
	// The automatic gearbox drops into reverse when braked to a stop: not reverse until the driver asks for it.
	Set(ETSInteriorLamp::Reverse, bEngine && In.Gear < 0 && (In.bManualGears || !bStopped || FMath::Abs(In.Throttle) >= 0.01f));
	const bool bBraking = In.bManualGears ? In.Throttle < -0.01f : FMath::Abs(In.Throttle) > 0.01f && In.Throttle * In.ForwardSpeedCm < 0.f;
	Set(ETSInteriorLamp::Brake, In.bParkingBrake || (!bStopped && bBraking));
	Set(ETSInteriorLamp::GearLock, bEngine && In.bGearLocked);
	Set(ETSInteriorLamp::Lights, In.bHeadlights);
	Set(ETSInteriorLamp::HighRpm, bEngine && In.MaxRPM > 0.f && In.EngineRPM >= In.MaxRPM * 0.97f);
	Set(ETSInteriorLamp::Gun, FMath::Abs(FRotator::NormalizeAxis(In.TurretYawDeg)) > In.GunWarningYawDeg);
	Set(ETSInteriorLamp::Tilt, FMath::Abs(In.PitchDeg) > MaxPitchDeg || FMath::Abs(In.RollDeg) > MaxRollDeg);
	Set(ETSInteriorLamp::Water, In.bInWater);
	Set(ETSInteriorLamp::Damage, In.bWrecked || In.Health < 0.5f);
	return Mask;
}

void ATSTankControllerBase::FindInteriorLamps()
{
	const UEnum* LampEnum = StaticEnum<ETSInteriorLamp>();
	TInlineComponentArray<UPrimitiveComponent*> Primitives(this);
	for (UPrimitiveComponent* Prim : Primitives)
	{
		FString LampName = Prim->GetName();
		if (!LampName.RemoveFromStart(TEXT("Lamp_")))
		{
			continue;
		}
		while (!LampName.IsEmpty() && FChar::IsDigit(LampName[LampName.Len() - 1]))
		{
			LampName.LeftChopInline(1);
		}
		const int64 Value = LampEnum->GetValueByNameString(LampName);
		if (Value == INDEX_NONE)
		{
			UE_LOG(LogTankSim, Warning, TEXT("[Interior] %s: no warning lamp is called '%s' (see ETSInteriorLamp)."), *GetName(), *LampName);
			continue;
		}
		InteriorLamps.Add(Prim, static_cast<ETSInteriorLamp>(Value));
	}
}

static TAutoConsoleVariable<bool> CVarHeadlightShadows(TEXT("TSHeadlightShadows"), true,
	TEXT("Do tank headlights cast shadows? Lamps set to cast none in the Blueprint never do."));

void ATSTankControllerBase::UpdateClosedCabinView()
{
	bool bInside = false;
	if (bDriverCabinIsClosed && ActiveCrewViewRole == ETSCrewRole::Driver && ActiveCrewViewCapture)
	{
		// Only while the picture really is taken from the seat, not from a camera outside the tank.
		const APlayerController* LocalPlayer = GetWorld()->GetFirstPlayerController();
		bInside = LocalPlayer && LocalPlayer->PlayerCameraManager
			&& FVector::Dist(LocalPlayer->PlayerCameraManager->GetCameraLocation(), ActiveCrewViewCapture->GetComponentLocation()) < 250.0;
	}
	if (bInside != bSkyHiddenFromPlayer)
	{
		SetSkyHiddenFromPlayer(bInside);
	}
}

void ATSTankControllerBase::SetSkyHiddenFromPlayer(bool bHide)
{
	UGameViewportClient* Viewport = GetWorld() ? GetWorld()->GetGameViewport() : nullptr;
	if (!Viewport)
	{
		return;
	}
	// Scene captures have show flags of their own, so the periscope is not affected.
	Viewport->EngineShowFlags.SetCloud(!bHide);
	Viewport->EngineShowFlags.SetFog(!bHide);
	Viewport->EngineShowFlags.SetVolumetricFog(!bHide);
	bSkyHiddenFromPlayer = bHide;
	UE_LOG(LogTankSim, Log, TEXT("[Tank] %s: clouds and fog %s for the player's own view."), *GetName(), bHide ? TEXT("off") : TEXT("on"));
}

void ATSTankControllerBase::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (bSkyHiddenFromPlayer)
	{
		SetSkyHiddenFromPlayer(false);
	}
	Super::EndPlay(EndPlayReason);
}

void ATSTankControllerBase::UpdateHeadlightShadows()
{
	const bool bWanted = CVarHeadlightShadows.GetValueOnGameThread();
	if (bWanted == bHeadlightShadowsShown)
	{
		return;
	}
	bHeadlightShadowsShown = bWanted;
	for (const TCHAR* LampName : { TEXT("Light_L"), TEXT("Light_R") })
	{
		if (ULightComponent* Lamp = FindObjectFast<ULightComponent>(this, LampName))
		{
			const ULightComponent* Authored = Cast<ULightComponent>(Lamp->GetArchetype());
			Lamp->SetCastShadows(bWanted && (!Authored || Authored->CastShadows));
		}
	}
}

void ATSTankControllerBase::UpdateInteriorLamps()
{
	if (InteriorLamps.IsEmpty())
	{
		return;
	}

	if (HasAuthority())
	{
		FTSInteriorLampInputs In;
		if (const UChaosWheeledVehicleMovementComponent* Move = Cast<UChaosWheeledVehicleMovementComponent>(GetVehicleMovementComponent()))
		{
			In.EngineRPM = GetInteriorGaugeValue(ETSInteriorGaugeSource::EngineRPM);
			In.MaxRPM = Move->EngineSetup.MaxRPM;
			In.Gear = Move->GetCurrentGear();
			In.ForwardSpeedCm = Move->GetForwardSpeed();
		}
		if (const UTSTankControlComponent* DriveControl = FindComponentByClass<UTSTankControlComponent>())
		{
			In.Throttle = DriveControl->GetCurrentDriveInput().X;
		}
		if (const UTSDriverControlsComponent* Controls = GetDriverControls())
		{
			In.bManualGears = Controls->IsManualGears();
			In.Gear = In.bManualGears ? Controls->GetSelectedGear() : In.Gear;
			In.bParkingBrake = Controls->IsParkingBrakeOn();
			In.bGearLocked = Controls->IsGearLocked();
		}
		if (const UTSTankWaterComponent* Water = FindComponentByClass<UTSTankWaterComponent>())
		{
			In.bInWater = Water->IsInWater();
		}
		if (const ULightComponent* Headlight = FindObjectFast<ULightComponent>(this, TEXT("Light_R")))
		{
			In.bHeadlights = Headlight->IsVisible() && Headlight->Intensity > 0.f;
		}
		const FRotator Hull = GetActorRotation();
		In.PitchDeg = Hull.Pitch;
		In.RollDeg = Hull.Roll;
		In.TurretYawDeg = TurretsRot.Num() > 0 ? TurretsRot[0].Yaw : 0.f;
		In.GunWarningYawDeg = GunWarningYawDeg;
		In.Health = UTSTankAIComponent::GetHealthFraction(this);
		In.bWrecked = bWrecked;
		RepInteriorLamps = ComputeInteriorLamps(In);
	}

	const int32 Wanted = CVarInteriorLampTest.GetValueOnGameThread() ? MAX_uint16 : RepInteriorLamps;
	if (Wanted == ShownInteriorLamps)
	{
		return;
	}
	ShownInteriorLamps = Wanted;
	if (UE_LOG_ACTIVE(LogTankSim, Verbose))
	{
		FString Lit;
		for (const TPair<TObjectPtr<UPrimitiveComponent>, ETSInteriorLamp>& Lamp : InteriorLamps)
		{
			if ((Wanted & (1 << static_cast<uint8>(Lamp.Value))) != 0)
			{
				Lit += TEXT(" ") + StaticEnum<ETSInteriorLamp>()->GetNameStringByValue(static_cast<int64>(Lamp.Value));
			}
		}
		UE_LOG(LogTankSim, Verbose, TEXT("[Interior] %s lamps:%s"), *GetName(), *Lit);
	}
	for (const TPair<TObjectPtr<UPrimitiveComponent>, ETSInteriorLamp>& Lamp : InteriorLamps)
	{
		if (Lamp.Key)
		{
			Lamp.Key->SetCustomPrimitiveDataFloat(0, (Wanted & (1 << static_cast<uint8>(Lamp.Value))) != 0 ? 1.f : 0.f);
		}
	}
}

float ATSTankControllerBase::GetInteriorGaugeValue(ETSInteriorGaugeSource Source) const
{
	switch (Source)
	{
	case ETSInteriorGaugeSource::SpeedKmh:
		return FMath::Abs(FVector::DotProduct(GetVelocity(), GetActorForwardVector())) * 0.036f;
	case ETSInteriorGaugeSource::EngineRPM:
	{
		const UTSDriverControlsComponent* Controls = bWrecked ? nullptr : GetDriverControls();
		return Controls ? Controls->GetShownEngineRPM(RepEngineRPMTens * 10.f) : RepEngineRPMTens * 10.f;
	}
	case ETSInteriorGaugeSource::Gear:
		return FMath::Max<float>(RepEngineGear, 0.f);
	default:
		return 0.f;
	}
}

float ATSTankControllerBase::ComputeGaugeAngle(const FTSInteriorGauge& Gauge, float Value)
{
	const float Alpha = FMath::Clamp(Value / FMath::Max(Gauge.FullScaleValue, 0.01f), 0.f, 1.f);
	return FMath::Lerp(Gauge.ZeroMarkAngle, Gauge.FullMarkAngle, Alpha);
}

FRotator ATSTankControllerBase::GetInteriorGaugeRotation(int32 GaugeIndex) const
{
	if (!InteriorGauges.IsValidIndex(GaugeIndex) || !DisplayGaugeAngles.IsValidIndex(GaugeIndex)
		|| InteriorGauges[GaugeIndex].Source == ETSInteriorGaugeSource::None)
	{
		return FRotator::ZeroRotator;
	}
	return FRotator(DisplayGaugeAngles[GaugeIndex] - InteriorGauges[GaugeIndex].RestAngle, 0.f, 0.f);
}

FRotator ATSTankControllerBase::GetInteriorGasPedalRotation() const
{
	return SlerpPose(GasPedalRestRotation, GasPedalPressedRotation, DisplayThrottle);
}

FRotator ATSTankControllerBase::GetInteriorBrakePedalRotation() const
{
	return SlerpPose(BrakePedalRestRotation, BrakePedalPressedRotation, DisplayBrake);
}

FRotator ATSTankControllerBase::GetInteriorLeverRotation(bool bLeft) const
{
	return bLeft
		? SlerpPose(LeftLeverRestRotation, LeftLeverPulledRotation, GetInteriorLeftLeverAlpha())
		: SlerpPose(RightLeverRestRotation, RightLeverPulledRotation, GetInteriorRightLeverAlpha());
}

FVector ATSTankControllerBase::GetInteriorGasPedalLocation() const
{
	return FMath::Lerp(GasPedalRestLocation, GasPedalPressedLocation, FMath::Clamp(DisplayThrottle, 0.f, 1.f));
}

FVector ATSTankControllerBase::GetInteriorBrakePedalLocation() const
{
	return FMath::Lerp(BrakePedalRestLocation, BrakePedalPressedLocation, FMath::Clamp(DisplayBrake, 0.f, 1.f));
}

FVector ATSTankControllerBase::GetInteriorLeverLocation(bool bLeft) const
{
	return bLeft
		? FMath::Lerp(LeftLeverRestLocation, LeftLeverPulledLocation, GetInteriorLeftLeverAlpha())
		: FMath::Lerp(RightLeverRestLocation, RightLeverPulledLocation, GetInteriorRightLeverAlpha());
}

bool ATSTankControllerBase::GetLeverGrabLocation(bool bLeft, FVector& OutLocation) const
{
	if (const USkeletalMeshComponent* MeshComp = FindLeverGrabMesh(bLeft))
	{
		OutLocation = MeshComp->GetSocketLocation(bLeft ? LeftLeverGrabSocket : RightLeverGrabSocket);
		return true;
	}
	return false;
}

USkeletalMeshComponent* ATSTankControllerBase::FindLeverGrabMesh(bool bLeft) const
{
	const FName GrabSocket = bLeft ? LeftLeverGrabSocket : RightLeverGrabSocket;
	if (GrabSocket.IsNone())
	{
		return nullptr;
	}

	// Searched rather than naming the interior component: the lever lives on whichever skeletal mesh
	// the rigger put it on, and GetSocketLocation accepts a bone name as readily as a socket.
	TArray<USkeletalMeshComponent*> Meshes;
	GetComponents<USkeletalMeshComponent>(Meshes);
	for (USkeletalMeshComponent* MeshComp : Meshes)
	{
		if (MeshComp && MeshComp->DoesSocketExist(GrabSocket))
		{
			return MeshComp;
		}
	}
	return nullptr;
}

FRotator ATSTankControllerBase::GetMainGunAimRotation() const
{
	// Index 0 is the main turret / main gun. Both arrays are pre-sized to 10 in the constructor, but
	// guard anyway - this is read from another actor's tick, which can run before ours ever has.
	const double Yaw = TurretsRot.Num() > 0 ? TurretsRot[0].Yaw : 0.0;
	const double Pitch = GunsRot.Num() > 0 ? GunsRot[0].Pitch : 0.0;

	// No roll: the gun elevates and the turret traverses, neither of them banks.
	return FRotator(Pitch, Yaw, 0.0);
}

float ATSTankControllerBase::GetHullCompassHeading() const
{
	return static_cast<float>(FRotator::ClampAxis(GetActorRotation().Yaw));
}

float ATSTankControllerBase::GetTurretCompassHeading() const
{
	// TurretsRot is in the tank's own space, so the world heading is the hull's plus the traverse.
	const double Traverse = TurretsRot.Num() > 0 ? TurretsRot[0].Yaw : 0.0;
	return static_cast<float>(FRotator::ClampAxis(GetActorRotation().Yaw + Traverse));
}

float ATSTankControllerBase::GetCommanderViewCompassHeading() const
{
	if (!CommanderCameraSocket)
	{
		return GetTurretCompassHeading();
	}

	return static_cast<float>(FRotator::ClampAxis(CommanderCameraSocket->GetComponentRotation().Yaw));
}

void ATSTankControllerBase::UpdateCompassHeadings()
{
	// Only the tank the person at THIS machine is crewing may write: the collection is global to
	// the world, so every other tank writing too would make the compass show whichever tank ticked
	// last. Remote copies and a dedicated server get None here and do nothing.
	if (GetLocalCrewRoleOnThisTank() == ETSCrewRole::None)
	{
		return;
	}

	if (!CompassParameterCollection)
	{
		if (!bWarnedCompassCollectionMissing)
		{
			bWarnedCompassCollectionMissing = true;
			UE_LOG(LogTankSim, Warning,
				TEXT("[Compass] %s has no CompassParameterCollection set, so the periscope compasses will not turn. Set it to MPC_Compass in the tank Blueprint's Class Defaults."),
				*GetName());
		}
		return;
	}

	UMaterialParameterCollectionInstance* Instance = GetWorld()->GetParameterCollectionInstance(CompassParameterCollection);
	if (!Instance)
	{
		return;
	}

	const bool bHull = Instance->SetScalarParameterValue(HullHeadingParameterName, GetHullCompassHeading());
	const bool bTurret = Instance->SetScalarParameterValue(TurretHeadingParameterName, GetTurretCompassHeading());
	// Optional: a collection without this scalar just leaves M_Commander_View on whatever it reads.
	if (!CommanderHeadingParameterName.IsNone()
		&& !Instance->SetScalarParameterValue(CommanderHeadingParameterName, GetCommanderViewCompassHeading())
		&& !bWarnedCommanderHeadingParameterMissing)
	{
		bWarnedCommanderHeadingParameterMissing = true;
		UE_LOG(LogTankSim, Warning,
			TEXT("[Compass] %s: '%s' has no scalar named '%s' - the Commander view's compass will not follow the view."),
			*GetName(), *CompassParameterCollection->GetName(), *CommanderHeadingParameterName.ToString());
	}

	if ((!bHull || !bTurret) && !bWarnedCompassParameterMissing)
	{
		bWarnedCompassParameterMissing = true;
		UE_LOG(LogTankSim, Warning,
			TEXT("[Compass] %s: '%s' has no scalar named '%s' - that compass will not turn."),
			*GetName(), *CompassParameterCollection->GetName(),
			*(!bHull ? HullHeadingParameterName : TurretHeadingParameterName).ToString());
	}
}

float ATSTankControllerBase::ComputeTrackedTurnRadius(float GaugeCm, float OuterRatio, float InnerRatio, float Steer)
{
	// Track speed goes with 1/ratio. Radius to the outer track = gauge / (1 - inner speed / outer speed).
	const float SpeedShare = InnerRatio > OuterRatio ? OuterRatio / InnerRatio : 0.f;
	const float FullLock = GaugeCm / (1.f - SpeedShare) - GaugeCm * 0.5f;
	return FullLock / FMath::Clamp(Steer, 0.05f, 1.f);
}

FVector ATSTankControllerBase::GetEngineShakeOffset(const ATSTankControllerBase* Tank)
{
	return Tank ? Tank->EngineShakeOffset : FVector::ZeroVector;
}

void ATSTankControllerBase::UpdateEngineShake()
{
	const UTSDriverControlsComponent* Controls = EngineShudder > 0.f ? GetDriverControls() : nullptr;
	const bool bSeenFromOutside = !bWrecked && GetLocalCrewRoleOnThisTank() == ETSCrewRole::None;
	// Mostly up and down with some fore and aft: the T-72's engine lies across the hull.
	EngineShakeOffset = Controls && bSeenFromOutside
		? FVector(0.5f, 0.f, 0.85f) * (EngineShudder * Controls->GetEngineShudder()) : FVector::ZeroVector;
}

float ATSTankControllerBase::StepTurnRate(float Current, float Wanted, float BuildUpRate, float DeltaTime)
{
	return BuildUpRate > 0.f ? FMath::FInterpConstantTo(Current, Wanted, DeltaTime, BuildUpRate) : Wanted;
}

UTSDriverControlsComponent* ATSTankControllerBase::GetDriverControls() const
{
	return FindComponentByClass<UTSDriverControlsComponent>();
}

float ATSTankControllerBase::GetIdleBrakeInput(const UChaosVehicleMovementComponent& Move)
{
	static const FFloatProperty* Property = FindFProperty<FFloatProperty>(UChaosVehicleMovementComponent::StaticClass(), TEXT("IdleBrakeInput"));
	return Property ? Property->GetPropertyValue_InContainer(&Move) : 0.f;
}

void ATSTankControllerBase::UpdateTrackedSteering(float DeltaTime)
{
	TrackedThrottleCap = 1.f;
	if (!bTrackedSteering || !HasAuthority() || IsWrecked())
	{
		return;
	}
	UChaosWheeledVehicleMovementComponent* Move = Cast<UChaosWheeledVehicleMovementComponent>(GetVehicleMovementComponent());
	const UTSTankControlComponent* DriveControl = FindComponentByClass<UTSTankControlComponent>();
	const USkeletalMeshComponent* MeshComp = GetMesh();
	if (!Move || !DriveControl || !MeshComp || Move->Wheels.IsEmpty() || !Move->Wheels[0]
		|| Move->TransmissionSetup.ForwardGearRatios.IsEmpty() || Move->TransmissionSetup.ReverseGearRatios.IsEmpty())
	{
		return;
	}

	const UTSDriverControlsComponent* Controls = GetDriverControls();
	const bool bDriverHasGearbox = Controls && Controls->OwnsGearbox();
	const FVector2D Drive = DriveControl->GetCurrentDriveInput();
	const float Steer = FMath::Abs(Drive.Y);
	const bool bNoSteering = Controls && !Controls->IsEngineRunning();	// it is the engine that steers a tank
	const auto HoldYawRate = [&](float WantedYaw)
	{
		TrackedYawTarget = StepTurnRate(TrackedYawTarget, WantedYaw, FMath::DegreesToRadians(TurnBuildUpRate), DeltaTime);
		const float Error = TrackedYawTarget - FVector::DotProduct(MeshComp->GetPhysicsAngularVelocityInRadians(), GetActorUpVector());
		TrackedYawIntegral = FMath::Clamp(TrackedYawIntegral + Error * DeltaTime * 4.f, -1.f, 1.f);
		Move->SetYawInput(Error * 1.5f + TrackedYawIntegral);
	};

	if (Steer < 0.05f || bNoSteering)
	{
		if (bNoSteering)
		{
			Move->SetYawInput(0.f);	// TurningControl has set it
		}
		if (bTrackedTurnActive)
		{
			bTrackedTurnActive = false;
			if (!bDriverHasGearbox)
			{
				Move->SetUseAutomaticGears(true);
			}
		}
		if (TrackedYawTarget != 0.f)
		{
			HoldYawRate(0.f);
			if (TrackedYawTarget == 0.f)
			{
				TrackedYawIntegral = 0.f;
				Move->SetYawInput(0.f);
			}
		}
		return;
	}
	bTrackedTurnActive = true;

	const FVehicleTransmissionConfig& Gearbox = Move->TransmissionSetup;
	const float Speed = Move->GetForwardSpeed();
	const float Radius = Move->Wheels[0]->WheelRadius;
	const auto SpeedAtRpm = [&](float Rpm, float Ratio) { return Rpm / 60.f * UE_TWO_PI * Radius / (Ratio * Gearbox.FinalRatio); };

	// Nobody changes up in the middle of a hard turn: hold the gear, and change down only when the engine would
	// labour. A light correction leaves the gearbox alone, or a stick slightly off centre would pin it in 1st.
	const bool bHoldGear = Steer >= 0.5f;
	const int32 Gear = FMath::Min(Move->GetCurrentGear() != 0 ? Move->GetCurrentGear() : Move->GetTargetGear(), Gearbox.ForwardGearRatios.Num());

	// Changing down is left to the automatic gearbox: SetTargetGear(Gear - 1) in manual mode was measured to do
	// nothing (cause not found). The revs are too low for it to change up here.
	const bool bLabouring = Gear > 1 && FMath::Abs(Speed) < SpeedAtRpm(Gearbox.ChangeDownRPM * 1.05f, Gearbox.ForwardGearRatios[Gear - 1]);
	if (!bDriverHasGearbox)
	{
		Move->SetUseAutomaticGears(!bHoldGear || bLabouring);
	}

	const bool bReverse = Gear < 0;
	const float OuterRatio = bReverse ? Gearbox.ReverseGearRatios[0] : Gearbox.ForwardGearRatios[FMath::Max(Gear, 1) - 1];
	const float InnerRatio = Gear > 1 ? Gearbox.ForwardGearRatios[Gear - 2] : 0.f;
	const float TurnRadius = ComputeTrackedTurnRadius(TrackGaugeCm, OuterRatio, InnerRatio, Steer);

	// The outer track keeps the engine's speed, so the middle of the hull is slower than that.
	const float CentreShare = TurnRadius / (TurnRadius + TrackGaugeCm * 0.5f);
	const float TopSpeed = SpeedAtRpm(Move->EngineSetup.MaxRPM, OuterRatio) * CentreShare;
	TrackedThrottleCap = bHoldGear ? FMath::Clamp((TopSpeed - FMath::Abs(Speed)) / 30.f, 0.f, 1.f) : 1.f;
	if (Drive.X > 0.05f)
	{
		// TurningControl zeroes the throttle, so it has to be put back in both cases.
		Move->SetThrottleInput(bHoldGear ? Drive.X * FMath::Clamp((TopSpeed - Speed) / 30.f, 0.f, 1.f) : Drive.X);
	}
	else if (Drive.X < -0.05f)
	{
		// SetBrakeInput is also the reverse pedal (bReverseAsBrake).
		if (Speed < 0.f)
		{
			Move->SetBrakeInput(-Drive.X * FMath::Clamp((TopSpeed + Speed) / 30.f, 0.05f, 1.f));
		}
	}
	else if (Gear <= 1)
	{
		// Steering alone: the engine idles in 1st and walks the outer track round the stopped one.
		const float IdleSpeed = SpeedAtRpm(Move->EngineSetup.EngineIdleRPM, Gearbox.ForwardGearRatios[0]) * CentreShare;
		Move->SetThrottleInput(FMath::Clamp((IdleSpeed - Speed) / 30.f, 0.001f, 1.f));
	}

	// Yaw rate that puts the hull on that radius, no faster than the ground can hold it.
	const UTSTankGroundComponent* Ground = FindComponentByClass<UTSTankGroundComponent>();
	const float GripLimit = MaxTurnLateralG * (Ground ? Ground->GetTurnGrip() : 1.f) * 980.f / FMath::Max(FMath::Abs(Speed), 1.f);
	HoldYawRate(FMath::Clamp(Speed / TurnRadius, -GripLimit, GripLimit) * FMath::Sign(Drive.Y));
}

void ATSTankControllerBase::UpdateGradualBrake()
{
	if (!HasAuthority())
	{
		return;
	}
	UChaosWheeledVehicleMovementComponent* Move = Cast<UChaosWheeledVehicleMovementComponent>(GetVehicleMovementComponent());
	const UTSTankControlComponent* DriveControl = FindComponentByClass<UTSTankControlComponent>();
	if (!Move || !DriveControl)
	{
		return;
	}

	const float Pedal = DriveControl->GetCurrentDriveInput().X;
	UTSDriverControlsComponent* Controls = GetDriverControls();
	if (Controls && Controls->ApplyToVehicle(*this, *Move, Pedal, TrackedThrottleCap))
	{
		bGradualBrakeActive = false;
		return;
	}
	if (!bGradualBrake)
	{
		return;
	}

	const float Speed = Move->GetForwardSpeed();
	constexpr float StoppedSpeedCm = 50.f;
	const bool bBraking = !IsWrecked() && FMath::Abs(Pedal) > 0.01f && FMath::Abs(Speed) > StoppedSpeedCm && Pedal * Speed < 0.f;

	if (bBraking)
	{
		// With bReverseAsBrake on, Chaos turns any brake input into full brake and selects reverse while still rolling.
		Move->bReverseAsBrake = false;
		Move->SetThrottleInput(0.f);
		Move->SetBrakeInput(FMath::Lerp(GetIdleBrakeInput(*Move), 1.f, FMath::Abs(Pedal)));
	}
	else if (bGradualBrakeActive)
	{
		Move->bReverseAsBrake = true;
		Move->SetBrakeInput(FMath::Max(-Pedal, 0.f));
	}
	bGradualBrakeActive = bBraking;
}

FVector ATSTankControllerBase::GetTurretPivotLocation() const
{
	const USkeletalMeshComponent* MeshComp = GetMesh();
	if (MeshComp && !TurretSocketName.IsNone() && MeshComp->DoesSocketExist(TurretSocketName))
	{
		return MeshComp->GetSocketLocation(TurretSocketName);
	}

	return GetActorLocation();
}

FVector ATSTankControllerBase::GetMainGunPivotLocation() const
{
	const USkeletalMeshComponent* MeshComp = GetMesh();
	if (MeshComp && !MainGunBoneName.IsNone() && MeshComp->DoesSocketExist(MainGunBoneName))
	{
		return MeshComp->GetSocketLocation(MainGunBoneName);
	}

	// The turret ring is lower than the gun but far closer to it than the actor origin.
	return GetTurretPivotLocation();
}

void ATSTankControllerBase::ReleaseWeaponTrigger()
{
	if (!bWeaponFiring)
	{
		return;
	}

	UE_LOG(LogTankSim, Log, TEXT("[Tank] %s: weapon trigger released"), *GetName());
	bWeaponFiring = false;
	BP_WeaponStopShooting();
}

void ATSTankControllerBase::BP_UpdateCommanderIntel_Implementation(const FTSCommanderIntel& Intel)
{
	// Commander UI is a Blueprint widget type (W_MainHUD_C); C++ cannot reach it.
	WarnNotOverridden(this, TEXT("BP_UpdateCommanderIntel"));
}
