#include "Tank/TSDriverControlsComponent.h"

#include "ChaosWheeledVehicleMovementComponent.h"
#include "Components/AudioComponent.h"
#include "Components/LightComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SceneComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Core/TSTypes.h"
#include "GameFramework/GameStateBase.h"
#include "Kismet/GameplayStatics.h"
#include "Net/UnrealNetwork.h"
#include "Particles/ParticleSystemComponent.h"
#include "Player/TSTankPlayerController.h"
#include "Player/TSTankPlayerState.h"
#include "Tank/TSTankControlComponent.h"
#include "Tank/TSTankControllerBase.h"
#include "Tank/TSTankCrewComponent.h"
#include "Tank_Sim_V2.h"

namespace
{
	const FName PartClutch(TEXT("Clutch"));
	const FName PartBrake(TEXT("Brake"));
	const FName PartFuel(TEXT("Fuel"));
	const FString PartPrefix(TEXT("DriverPart_"));
	const FString WorkedSuffix(TEXT("_Worked"));
	const FString GrabSuffix(TEXT("_Grab"));
	const FString NotchSuffix(TEXT("_Notch"));

	// A gear change by hand, seconds (estimated): out of the notch, along the plate, into the next notch.
	constexpr float LeverOutSeconds = 0.12f;
	constexpr float LeverTravelSeconds = 0.14f;
	constexpr float LeverSecondsPerNotch = 0.06f;
	constexpr float LeverInSeconds = 0.14f;

	// Reverse, neutral and seven forward gears.
	constexpr float SelectorSteps = 8.f;

	constexpr int32 MilsPerTurn = 6000;

	// The start, estimated: the starter's speed, then how long the engine jumps past idle and settles.
	constexpr float CrankRPM = 180.f;
	constexpr float CatchSeconds = 0.4f;
	constexpr float SettleSeconds = 1.f;
	constexpr float CatchOvershoot = 1.25f;
}

const FName UTSDriverControlsComponent::PartGearLever(TEXT("GearLever"));
const FName UTSDriverControlsComponent::PartBrakeLatch(TEXT("BrakeLatch"));
const FName UTSDriverControlsComponent::PartHorn(TEXT("Horn"));
const FName UTSDriverControlsComponent::PartTurnSwitch(TEXT("TurnSwitch"));
const FName UTSDriverControlsComponent::PartHandThrottle(TEXT("HandThrottle"));
const FName UTSDriverControlsComponent::PartDomeSwitch(TEXT("DomeSwitch"));
const FName UTSDriverControlsComponent::PartGyroKnob(TEXT("GyroKnob"));
const FName UTSDriverControlsComponent::PartStarter(TEXT("Starter"));

UTSDriverControlsComponent::UTSDriverControlsComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	SetIsReplicatedByDefault(true);
}

void UTSDriverControlsComponent::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);

	DOREPLIFETIME(UTSDriverControlsComponent, RepClutch);
	DOREPLIFETIME(UTSDriverControlsComponent, RepBrakePedal);
	DOREPLIFETIME(UTSDriverControlsComponent, GearLever);
	DOREPLIFETIME(UTSDriverControlsComponent, bManualGears);
	DOREPLIFETIME(UTSDriverControlsComponent, bParkingBrake);
	DOREPLIFETIME(UTSDriverControlsComponent, bHorn);
	DOREPLIFETIME(UTSDriverControlsComponent, TurnSignal);
	DOREPLIFETIME(UTSDriverControlsComponent, RepHandThrottle);
	DOREPLIFETIME(UTSDriverControlsComponent, bDomeLight);
	DOREPLIFETIME(UTSDriverControlsComponent, GyroSetMils);
	DOREPLIFETIME(UTSDriverControlsComponent, bEngineOn);
	DOREPLIFETIME(UTSDriverControlsComponent, EngineSwitchTime);
}

void UTSDriverControlsComponent::BeginPlay()
{
	Super::BeginPlay();
	if (GetOwner()->HasAuthority())
	{
		bEngineOn = bEngineOnAtStart;
	}
	FindParts();

	TInlineComponentArray<USkeletalMeshComponent*> Meshes(GetOwner());
	for (const FName& Bone : ReplacedInteriorBones)
	{
		bool bFound = false;
		for (USkeletalMeshComponent* MeshComp : Meshes)
		{
			if (MeshComp->GetBoneIndex(Bone) != INDEX_NONE)
			{
				MeshComp->HideBoneByName(Bone, PBO_None);
				bFound = true;
			}
		}
		if (!bFound)
		{
			UE_LOG(LogTankSim, Warning, TEXT("[DriverControls] %s: no interior bone '%s' to hide."), *GetNameSafe(GetOwner()), *Bone.ToString());
		}
	}
}

void UTSDriverControlsComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (HornAudio)
	{
		HornAudio->Stop();
	}
	Super::EndPlay(EndPlayReason);
}

void UTSDriverControlsComponent::FindParts()
{
	TInlineComponentArray<USceneComponent*> Scenes(GetOwner());
	for (USceneComponent* Scene : Scenes)
	{
		FString Name = Scene->GetName();
		UPrimitiveComponent* Primitive = Cast<UPrimitiveComponent>(Scene);
		if (Primitive && Name.StartsWith(TEXT("TurnLamp_")))
		{
			TurnLamps.Add(Primitive, Name.StartsWith(TEXT("TurnLamp_Left")) ? -1 : Name.StartsWith(TEXT("TurnLamp_Right")) ? 1 : 0);
		}
		else if (Primitive && Name.StartsWith(TEXT("DomeLamp")))
		{
			DomeLamps.Add(Primitive);
		}
		else if (Name == TEXT("DriverDomeLight"))
		{
			DomeLight = Cast<ULightComponent>(Scene);
			DomeIntensity = DomeLight.IsValid() ? DomeLight->Intensity : 0.f;
		}
		else if (Name == TEXT("TankEngine"))
		{
			EngineAudio = Cast<UAudioComponent>(Scene);
			EngineVolume = EngineAudio.IsValid() ? EngineAudio->VolumeMultiplier : 1.f;
			EnginePitch = EngineAudio.IsValid() ? EngineAudio->PitchMultiplier : 1.f;
		}
		else if (Name.StartsWith(TEXT("P_Exhaust")))
		{
			if (UFXSystemComponent* Exhaust = Cast<UFXSystemComponent>(Scene))
			{
				Exhausts.Add(Exhaust);
			}
		}
		else if (Name == TEXT("GyroDrum"))
		{
			GyroDrum = Scene;
			GyroRest = Scene->GetRelativeRotation().Quaternion();
		}
		if (Name.RemoveFromStart(PartPrefix) && !Name.EndsWith(WorkedSuffix) && !Name.EndsWith(GrabSuffix) && !Name.EndsWith(NotchSuffix))
		{
			USceneComponent* const* Worked = Scenes.FindByPredicate(
				[&](const USceneComponent* Other) { return Other->GetName() == PartPrefix + Name + WorkedSuffix; });
			if (!Worked && Name != PartGyroKnob.ToString())
			{
				UE_LOG(LogTankSim, Warning, TEXT("[DriverControls] %s: %s has no %s%s%s beside it, so it will not move."),
					*GetNameSafe(GetOwner()), *Scene->GetName(), *PartPrefix, *Name, *WorkedSuffix);
			}
			FPart& Part = Parts.Add(FName(*Name));
			Part.Component = Scene;
			Part.Rest = Scene->GetRelativeTransform();
			Part.Worked = Worked ? (*Worked)->GetRelativeTransform() : Part.Rest;
		}
	}
	if (const FPart* Lever = Parts.Find(PartGearLever))
	{
		const FString NotchName = PartPrefix + PartGearLever.ToString() + NotchSuffix;
		if (USceneComponent* const* Notch = Scenes.FindByPredicate([&](const USceneComponent* Other) { return Other->GetName() == NotchName; }))
		{
			LeverSeatTurn = Lever->Rest.GetRotation().Inverse() * (*Notch)->GetRelativeRotation().Quaternion();
		}
		else
		{
			UE_LOG(LogTankSim, Warning, TEXT("[DriverControls] %s has no %s, so the gear lever slides along the plate without entering the notches."),
				*GetNameSafe(GetOwner()), *NotchName);
		}
	}
	if (Parts.IsEmpty())
	{
		UE_LOG(LogTankSim, Warning, TEXT("[DriverControls] %s has no DriverPart_* components: the controls work but cannot be seen."), *GetNameSafe(GetOwner()));
	}
}

USceneComponent* UTSDriverControlsComponent::GetPart(FName PartName) const
{
	const FPart* Part = Parts.Find(PartName);
	return Part ? Part->Component.Get() : nullptr;
}

bool UTSDriverControlsComponent::GetPartGrabLocation(FName PartName, FVector& OutLocation) const
{
	const USceneComponent* Scene = GetPart(PartName);
	if (!Scene)
	{
		return false;
	}
	OutLocation = Scene->GetComponentLocation();
	for (const USceneComponent* Child : Scene->GetAttachChildren())
	{
		if (Child && Child->GetName() == Scene->GetName() + GrabSuffix)
		{
			OutLocation = Child->GetComponentLocation();
		}
	}
	return true;
}

float UTSDriverControlsComponent::GetPartAlphaAtHand(FName PartName, const FVector& HandLocation, float Fallback) const
{
	const FPart* Part = Parts.Find(PartName);
	const USceneComponent* Scene = Part ? Part->Component.Get() : nullptr;
	FVector Knob;
	if (!Scene || !Scene->GetAttachParent() || !GetPartGrabLocation(PartName, Knob))
	{
		return Fallback;
	}
	const FVector KnobLocal = Scene->GetComponentTransform().InverseTransformPosition(Knob);
	const FTransform Base = Scene->GetAttachParent()->GetSocketTransform(Scene->GetAttachSocketName());
	const FVector First = (Part->Rest * Base).TransformPosition(KnobLocal);
	const FVector Travel = (Part->Worked * Base).TransformPosition(KnobLocal) - First;
	return Travel.IsNearlyZero() ? Fallback
		: static_cast<float>(FMath::Clamp(FVector::DotProduct(HandLocation - First, Travel) / Travel.SizeSquared(), 0.0, 1.0));
}

int32 UTSDriverControlsComponent::GetGearAtHand(const FVector& HandLocation) const
{
	return FMath::RoundToInt(GetPartAlphaAtHand(PartGearLever, HandLocation, (GearLever + 1) / SelectorSteps) * SelectorSteps) - 1;
}

int32 UTSDriverControlsComponent::ComputeGyroReading(float HullYawDeg, int32 SetMils)
{
	const int32 Mils = FMath::RoundToInt(HullYawDeg / 360.f * MilsPerTurn) + SetMils;
	return ((Mils % MilsPerTurn) + MilsPerTurn) % MilsPerTurn;
}

int32 UTSDriverControlsComponent::GetGyroReading() const
{
	return ComputeGyroReading(GetOwner() ? GetOwner()->GetActorRotation().Yaw : 0.f, GyroSetMils);
}

double UTSDriverControlsComponent::GetServerTime() const
{
	const UWorld* World = GetWorld();
	const AGameStateBase* GameState = World ? World->GetGameState() : nullptr;
	return GameState ? GameState->GetServerWorldTimeSeconds() : World ? World->GetTimeSeconds() : 0.0;
}

float UTSDriverControlsComponent::GetSecondsSinceEngineSwitch() const
{
	// A client's idea of the server's time can be slightly behind.
	return static_cast<float>(FMath::Max(GetServerTime() - EngineSwitchTime, 0.0));
}

float UTSDriverControlsComponent::GetIdleRPM() const
{
	const UChaosWheeledVehicleMovementComponent* Move = GetOwner() ? GetOwner()->FindComponentByClass<UChaosWheeledVehicleMovementComponent>() : nullptr;
	return Move ? Move->EngineSetup.EngineIdleRPM : 800.f;
}

bool UTSDriverControlsComponent::IsEngineRunning() const
{
	return bEngineOn && GetSecondsSinceEngineSwitch() >= EngineCrankSeconds + CatchSeconds + SettleSeconds;
}

float UTSDriverControlsComponent::GetEngineShudder() const
{
	return ComputeEngineShudder(bEngineOn, GetSecondsSinceEngineSwitch(), EngineCrankSeconds, EngineStopSeconds);
}

float UTSDriverControlsComponent::GetShownEngineRPM(float RunningRPM) const
{
	return ComputeEngineRPM(bEngineOn, GetSecondsSinceEngineSwitch(), EngineCrankSeconds, EngineStopSeconds, GetIdleRPM(), RunningRPM);
}

float UTSDriverControlsComponent::ComputeEngineRPM(bool bOn, float Seconds, float CrankSeconds, float StopSeconds, float IdleRPM, float RunningRPM)
{
	if (!bOn)
	{
		return RunningRPM * FMath::Clamp(1.f - Seconds / StopSeconds, 0.f, 1.f);
	}
	if (Seconds < CrankSeconds)
	{
		// Uneven, because the starter fights the compression.
		return CrankRPM * FMath::Min(Seconds / 0.25f, 1.f) * (1.f + 0.15f * FMath::Sin(Seconds * 5.f * UE_TWO_PI));
	}
	const float Caught = Seconds - CrankSeconds;
	if (Caught < CatchSeconds)
	{
		return FMath::Lerp(CrankRPM, IdleRPM * CatchOvershoot, FMath::SmoothStep(0.f, CatchSeconds, Caught));
	}
	return Caught < CatchSeconds + SettleSeconds
		? FMath::Lerp(IdleRPM * CatchOvershoot, IdleRPM, FMath::SmoothStep(0.f, SettleSeconds, Caught - CatchSeconds)) : RunningRPM;
}

float UTSDriverControlsComponent::ComputeEngineShudder(bool bOn, float Seconds, float CrankSeconds, float StopSeconds)
{
	// One soft rock, up and back: as it catches, and over the last turns before it stands. Starts and ends without a jerk.
	const float X = (Seconds - (bOn ? CrankSeconds : StopSeconds * 0.75f)) / 0.8f;
	return X <= 0.f || X >= 1.f ? 0.f : FMath::Sin(X * UE_TWO_PI) * (1.f - FMath::Cos(X * UE_TWO_PI)) / 1.3f;
}

void UTSDriverControlsComponent::WarnEngineOff(const ATSTankControllerBase& Tank)
{
	const UTSTankCrewComponent* Crew = Tank.FindComponentByClass<UTSTankCrewComponent>();
	const ATSTankPlayerState* Driver = Crew ? Crew->GetOccupant(ETSCrewRole::Driver) : nullptr;
	ATSTankPlayerController* Controller = Driver ? Cast<ATSTankPlayerController>(Driver->GetOwner()) : nullptr;
	const double Now = GetServerTime();
	if (Controller && Now >= NextEngineOffWarning)
	{
		NextEngineOffWarning = Now + 3.0;
		Controller->ClientDriverControlRefused(ETSDriverControlResult::EngineOff);
	}
}

float UTSDriverControlsComponent::ComputeDriveWithHandThrottle(float Drive, float HandThrottle)
{
	return Drive < -0.01f ? Drive : FMath::Max(Drive, HandThrottle);
}

float UTSDriverControlsComponent::ComputeClutchGrip(float Clutch)
{
	return FMath::Clamp(1.f - Clutch / ClutchReleasePoint, 0.f, 1.f);
}

bool UTSDriverControlsComponent::IsDownshiftLocked(int32 Gear, float EngineRpmInGear, float LockRpm)
{
	return Gear >= 5 && EngineRpmInGear > LockRpm;
}

ETSDriverControlResult UTSDriverControlsComponent::ComputeShift(int32 Gear, int32 Wanted, int32 NumForwardGears, float Clutch, bool bLocked)
{
	if (Wanted == Gear)
	{
		return ETSDriverControlResult::Done;
	}
	if (Wanted < -1 || Wanted > NumForwardGears)
	{
		return ETSDriverControlResult::EndOfTravel;
	}
	if (Clutch < ClutchReleasePoint)
	{
		return ETSDriverControlResult::NeedsClutch;
	}
	return Wanted < Gear && bLocked ? ETSDriverControlResult::TooFast : ETSDriverControlResult::Done;
}

ETSDriverControlResult UTSDriverControlsComponent::TryControl(const ATSTankPlayerState* Requester, ETSDriverControl Control, float Value)
{
	const UTSTankCrewComponent* Crew = GetOwner() ? GetOwner()->FindComponentByClass<UTSTankCrewComponent>() : nullptr;
	if (!Requester || !Crew || !GetOwner()->HasAuthority()
		|| !FTSPermissions::HasFullAccess(Requester->GetCrewRole(), ETSCapability::Drive) || !Crew->HasAccess(Requester, ETSCrewRole::Driver))
	{
		return ETSDriverControlResult::Denied;
	}
	return ApplyControl(Control, Value);
}

ETSDriverControlResult UTSDriverControlsComponent::ApplyControl(ETSDriverControl Control, float Value)
{
	const ATSTankControllerBase* Tank = Cast<ATSTankControllerBase>(GetOwner());
	const UChaosWheeledVehicleMovementComponent* Move = Tank ? Cast<UChaosWheeledVehicleMovementComponent>(Tank->GetVehicleMovementComponent()) : nullptr;

	switch (Control)
	{
	case ETSDriverControl::Clutch:
		RepClutch = static_cast<uint8>(FMath::RoundToInt(FMath::Clamp(Value, 0.f, 1.f) * 255.f));
		return ETSDriverControlResult::Done;

	case ETSDriverControl::BrakePedal:
		RepBrakePedal = static_cast<uint8>(FMath::RoundToInt(FMath::Clamp(Value, 0.f, 1.f) * 255.f));
		return ETSDriverControlResult::Done;

	case ETSDriverControl::Horn:
		bHorn = Value > 0.5f;
		OnRep_Horn();
		return ETSDriverControlResult::Done;

	case ETSDriverControl::HandThrottle:
		RepHandThrottle = static_cast<uint8>(FMath::RoundToInt(FMath::Clamp(GetHandThrottle() + Value, 0.f, 1.f) * 255.f));
		return ETSDriverControlResult::Done;

	case ETSDriverControl::GyroSet:
		GyroSetMils = static_cast<int16>(ComputeGyroReading(0.f, GyroSetMils + FMath::RoundToInt(FMath::Clamp(Value, -3000.f, 3000.f))));
		return ETSDriverControlResult::Done;

	case ETSDriverControl::TurnSignal:
		TurnSignal = static_cast<int8>(FMath::Clamp(TurnSignal + (Value < 0.f ? -1 : 1), -1, 1));
		return ETSDriverControlResult::Done;

	case ETSDriverControl::DomeLight:
		bDomeLight = !bDomeLight;
		return ETSDriverControlResult::Done;

	case ETSDriverControl::Engine:
	{
		// Let a start or a stop finish first.
		const float Seconds = GetSecondsSinceEngineSwitch();
		if (bEngineOn ? !IsEngineRunning() : Seconds < EngineStopSeconds)
		{
			return ETSDriverControlResult::Done;
		}
		if (!bEngineOn && bManualGears && GearLever != 0 && !IsClutchDown())
		{
			return ETSDriverControlResult::NeedsNeutral;
		}
		bEngineOn = !bEngineOn;
		EngineSwitchTime = GetServerTime();
		UE_LOG(LogTankSim, Log, TEXT("[DriverControls] %s: engine %s"), *GetNameSafe(GetOwner()), bEngineOn ? TEXT("starting") : TEXT("stopping"));
		return ETSDriverControlResult::Done;
	}

	case ETSDriverControl::ParkingBrake:
		bParkingBrake = !bParkingBrake;
		break;

	case ETSDriverControl::ManualGears:
		SetManualGears(!bManualGears, Move);
		break;

	case ETSDriverControl::GearUp:
	case ETSDriverControl::GearDown:
	case ETSDriverControl::SelectGear:
	{
		if (!bManualGears)
		{
			if (Control != ETSDriverControl::SelectGear)
			{
				return ETSDriverControlResult::NeedsManual;
			}
			SetManualGears(true, Move);
		}
		const int32 Wanted = Control == ETSDriverControl::SelectGear ? FMath::RoundToInt(FMath::Clamp(Value, -2.f, 100.f))
			: GearLever + (Control == ETSDriverControl::GearUp ? 1 : -1);
		// The real selector passes every gear on its way, so any locked one stops it.
		bool bLocked = false;
		for (int32 Gear = GearLever; Move && Gear > Wanted; --Gear)
		{
			bLocked |= IsLockedInGear(*Move, Gear);
		}
		const ETSDriverControlResult Result = ComputeShift(GearLever, Wanted, Move ? Move->TransmissionSetup.ForwardGearRatios.Num() : 7, GetClutch(), bLocked);
		if (Result != ETSDriverControlResult::Done)
		{
			return Result;
		}
		GearLever = static_cast<int8>(Wanted);
		break;
	}
	}

	UE_LOG(LogTankSim, Log, TEXT("[DriverControls] %s: %s gears, selector %d, parking brake %s"), *GetNameSafe(GetOwner()),
		bManualGears ? TEXT("manual") : TEXT("automatic"), GearLever, bParkingBrake ? TEXT("ON") : TEXT("off"));
	return ETSDriverControlResult::Done;
}

void UTSDriverControlsComponent::SetManualGears(bool bManual, const UChaosWheeledVehicleMovementComponent* Move)
{
	bManualGears = bManual;
	if (bManual)
	{
		// Take over in the gear the tank is in; a standing tank starts in neutral.
		GearLever = Move && FMath::Abs(Move->GetForwardSpeed()) > 50.f ? static_cast<int8>(Move->GetCurrentGear()) : 0;
	}
}

void UTSDriverControlsComponent::ResetControls()
{
	RepClutch = 0;
	RepBrakePedal = 0;
	GearLever = 0;
	bManualGears = false;
	bParkingBrake = false;
	TurnSignal = 0;
	RepHandThrottle = 0;
	bDomeLight = false;
	if (!bEngineOn)
	{
		bEngineOn = true;
		EngineSwitchTime = -1000.0;
	}
	if (bHorn)
	{
		bHorn = false;
		OnRep_Horn();
	}
}

bool UTSDriverControlsComponent::IsLockedInGear(const UChaosWheeledVehicleMovementComponent& Move, int32 Gear) const
{
	const TArray<float>& Ratios = Move.TransmissionSetup.ForwardGearRatios;
	if (!bManualGears || !Ratios.IsValidIndex(Gear - 1) || Move.Wheels.IsEmpty() || !Move.Wheels[0])
	{
		return false;
	}
	// From the road speed, because the clutch is down while the lever moves.
	const float WheelRpm = FMath::Abs(Move.GetForwardSpeed()) / (UE_TWO_PI * Move.Wheels[0]->WheelRadius) * 60.f;
	return IsDownshiftLocked(Gear, WheelRpm * Ratios[Gear - 1] * Move.TransmissionSetup.FinalRatio, DownshiftLockRpm);
}

bool UTSDriverControlsComponent::ApplyToVehicle(ATSTankControllerBase& Tank, UChaosWheeledVehicleMovementComponent& Move, float Drive, float ThrottleCap)
{
	bGearLocked = IsLockedInGear(Move, GearLever);

	const bool bRunning = IsEngineRunning();
	const float Grip = ComputeClutchGrip(GetClutch());
	if (Tank.IsWrecked() || (bRunning && !bManualGears && !bParkingBrake && RepHandThrottle == 0 && Grip >= 1.f))
	{
		if (bOverriding)
		{
			bOverriding = false;
			Move.bReverseAsBrake = true;
			Move.SetUseAutomaticGears(true);
			// Pedal up: back into the gear it was in, not into 1st.
			const int32 Forward = Move.GetCurrentGear() > 0 ? Move.GetCurrentGear() : AutoGearBeforeClutch;
			Move.SetTargetGear(Drive < 0.f && Move.GetForwardSpeed() < 50.f ? -1 : Forward, true);
			Move.SetThrottleInput(FMath::Max(Drive, 0.f));
			Move.SetBrakeInput(FMath::Max(-Drive, 0.f));
		}
		return false;
	}

	if (!bOverriding)
	{
		bOverriding = true;
		AutoGearBeforeClutch = FMath::Max(Move.GetCurrentGear(), 1);
	}

	if (!bRunning)
	{
		if (!bEngineOn && Drive > 0.3f)
		{
			WarnEngineOff(Tank);
		}
		Drive = FMath::Min(Drive, 0.f);
	}
	else
	{
		Drive = ComputeDriveWithHandThrottle(Drive, GetHandThrottle());
	}

	// The brake pedal must never select reverse here.
	Move.bReverseAsBrake = false;

	// With automatic gears a negative input is brake first and reverse once stopped; by hand it is only the brake.
	const bool bAutoReverse = bRunning && !bManualGears && Drive < -0.01f && Move.GetForwardSpeed() < 50.f;
	int32 Gear = GearLever;
	if (!bManualGears)
	{
		if (Grip > 0.f && Move.GetCurrentGear() > 0)
		{
			AutoGearBeforeClutch = Move.GetCurrentGear();
		}
		Gear = bAutoReverse ? -1 : AutoGearBeforeClutch;
	}
	const bool bEngaged = bRunning && Grip > 0.f && Gear != 0;
	Move.SetUseAutomaticGears(!bManualGears && bEngaged);
	if (bManualGears || !bEngaged || Move.GetTargetGear() == 0 || (Move.GetTargetGear() < 0) != (Gear < 0))
	{
		Move.SetTargetGear(bEngaged ? Gear : 0, true);
	}

	const float Speed = FMath::Abs(Move.GetForwardSpeed());
	// With automatic gears nobody can leave it in gear, so a dead engine holds the stopped tank.
	const bool bHeld = bParkingBrake || (!bRunning && !bManualGears && Speed < 30.f);
	const float Brake = bHeld ? 1.f : bAutoReverse ? 0.f : FMath::Clamp(-Drive, 0.f, 1.f);
	float Throttle = FMath::Clamp(bAutoReverse ? -Drive : Drive, 0.f, 1.f);
	if (bEngaged)
	{
		if (Brake > 0.f)
		{
			Throttle = 0.f;
		}
		else if (bManualGears && Throttle < 0.05f && !Move.Wheels.IsEmpty() && Move.Wheels[0])
		{
			// In gear with the foot off the pedal, the idling engine walks the tank.
			const FVehicleTransmissionConfig& Box = Move.TransmissionSetup;
			const float Ratio = Gear < 0 ? Box.ReverseGearRatios[0] : Box.ForwardGearRatios[FMath::Min(Gear, Box.ForwardGearRatios.Num()) - 1];
			const float IdleSpeed = Move.EngineSetup.EngineIdleRPM / 60.f * UE_TWO_PI * Move.Wheels[0]->WheelRadius / (Ratio * Box.FinalRatio);
			Throttle = FMath::Clamp((IdleSpeed - Speed) / 30.f, 0.f, 1.f);
		}
		Throttle *= Grip * ThrottleCap;
	}
	Move.SetThrottleInput(Throttle);

	// Never exactly zero: Chaos then holds a stopped tank by itself, and it should roll in neutral.
	const float Rolling = FMath::Max(ATSTankControllerBase::GetIdleBrakeInput(Move), 0.001f);
	Move.SetBrakeInput(Brake > 0.f ? FMath::Lerp(Rolling, 1.f, Brake) : (bEngaged && Throttle > 0.f ? 0.f : Rolling));
	return true;
}

void UTSDriverControlsComponent::MovePart(FName PartName, float Alpha, float DeltaTime)
{
	FPart* Part = Parts.Find(PartName);
	USceneComponent* Scene = Part ? Part->Component.Get() : nullptr;
	if (!Scene)
	{
		return;
	}
	const float Next = Part->Shown < 0.f ? Alpha : FMath::FInterpTo(Part->Shown, Alpha, DeltaTime, 14.f);
	if (FMath::IsNearlyEqual(Next, Part->Shown, 1.e-4f))
	{
		return;
	}
	Part->Shown = Next;
	FTransform Pose;
	Pose.Blend(Part->Rest, Part->Worked, Next);
	Scene->SetRelativeTransform(Pose);
}

void UTSDriverControlsComponent::ComputeLeverPose(float FromNotch, float FromSeat, float ToNotch, float Seconds, float& OutNotch, float& OutSeat)
{
	const float Distance = FMath::Abs(ToNotch - FromNotch);
	const bool bTravels = Distance > KINDA_SMALL_NUMBER;
	const float Out = bTravels ? LeverOutSeconds * FromSeat : 0.f;
	const float Travel = bTravels ? LeverTravelSeconds + LeverSecondsPerNotch * Distance : 0.f;
	if (Seconds < Out)
	{
		OutNotch = FromNotch;
		OutSeat = FromSeat * (1.f - FMath::SmoothStep(0.f, Out, Seconds));
	}
	else if (Seconds < Out + Travel)
	{
		OutNotch = FMath::Lerp(FromNotch, ToNotch, FMath::SmoothStep(0.f, Travel, Seconds - Out));
		OutSeat = 0.f;
	}
	else
	{
		OutNotch = ToNotch;
		OutSeat = FMath::Lerp(bTravels ? 0.f : FromSeat, 1.f, FMath::SmoothStep(0.f, LeverInSeconds, Seconds - Out - Travel));
	}
}

void UTSDriverControlsComponent::ComputeShownPedals(float DriveForward, float DriveBack, float BrakeFoot, bool bAutoReverse, bool bParked, float& OutFuel, float& OutBrake)
{
	// With automatic gears "backwards" is the brake input, but the driver's foot is on the fuel pedal.
	// With a foot on the brake pedal, the drive input is that pedal's work, whichever way it pushes.
	OutFuel = BrakeFoot > 0.f ? 0.f : bAutoReverse ? DriveBack : DriveForward;
	OutBrake = bParked ? 1.f : FMath::Max(bAutoReverse ? 0.f : DriveBack, BrakeFoot);
}

int32 UTSDriverControlsComponent::ComputeShownAutoGear(int32 EngineGear, float ForwardSpeedCm, float Drive, int32 Shown)
{
	if (FMath::Abs(ForwardSpeedCm) < 50.f && FMath::Abs(Drive) < 0.01f)
	{
		return 0;
	}
	// In this gear because of where the tank goes or is asked to go, not because it is being braked out of the other direction.
	const float Along = EngineGear < 0 ? -ForwardSpeedCm : ForwardSpeedCm;
	const bool bAsked = (EngineGear < 0 ? -Drive : Drive) > 0.01f && Along > -10.f;
	// Neutral in the middle of a change is not worth a trip of the lever.
	return EngineGear != 0 && (bAsked || Along >= 50.f) ? EngineGear : Shown;
}

void UTSDriverControlsComponent::MoveGearLever(int32 Gear, float DeltaTime)
{
	const FPart* Part = Parts.Find(PartGearLever);
	USceneComponent* Scene = Part ? Part->Component.Get() : nullptr;
	if (!Scene)
	{
		return;
	}
	const int32 Target = FMath::Clamp(Gear + 1, 0, static_cast<int32>(SelectorSteps));
	const bool bFirst = LeverTarget == INDEX_NONE;
	if (Target != LeverTarget)
	{
		LeverFromNotch = bFirst ? Target : LeverNotch;
		LeverFromSeat = bFirst ? 1.f : LeverSeat;
		LeverSeconds = 0.f;
		LeverTarget = Target;
	}
	else if (LeverSeat >= 1.f)
	{
		return;
	}
	LeverSeconds += bGearLeverHeld ? DeltaTime * 2.5f : DeltaTime;
	ComputeLeverPose(LeverFromNotch, LeverFromSeat, LeverTarget, LeverSeconds, LeverNotch, LeverSeat);

	FTransform Pose;
	Pose.Blend(Part->Rest, Part->Worked, LeverNotch / SelectorSteps);
	Pose.SetRotation(Pose.GetRotation() * FQuat::Slerp(FQuat::Identity, LeverSeatTurn, LeverSeat));
	Scene->SetRelativeTransform(Pose);
}

void UTSDriverControlsComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);

	const ATSTankControllerBase* Tank = Cast<ATSTankControllerBase>(GetOwner());
	if (!Tank)
	{
		return;
	}

	if (Tank->HasAuthority() && (RepClutch != 0 || RepBrakePedal != 0 || bHorn || RepHandThrottle != 0))
	{
		// The driver left the seat, or the game, with a foot or a finger still down. The real hand throttle would stay
		// where it is; here the tank must not drive off empty.
		const UTSTankCrewComponent* Crew = Tank->FindComponentByClass<UTSTankCrewComponent>();
		if (Crew && !Crew->IsRoleOccupied(ETSCrewRole::Driver))
		{
			ApplyControl(ETSDriverControl::Clutch, 0.f);
			ApplyControl(ETSDriverControl::BrakePedal, 0.f);
			ApplyControl(ETSDriverControl::Horn, 0.f);
			ApplyControl(ETSDriverControl::HandThrottle, -1.f);
		}
	}

	UpdateTurnLamps();
	UpdateDomeLight();
	UpdateEngineEffects();
	if (USceneComponent* Drum = GyroDrum.Get())
	{
		// The drum keeps its direction while the hull turns round it.
		const float Turn = FMath::Fmod(Tank->GetActorRotation().Yaw + GyroSetMils * 360.f / MilsPerTurn, 360.f);
		Drum->SetRelativeRotation(GyroRest * FQuat(FVector::UpVector, FMath::DegreesToRadians(-Turn)));
	}

	if (Parts.IsEmpty())
	{
		return;
	}

	const int32 EngineGear = Tank->GetEngineGear();
	const UTSTankControlComponent* Control = Tank->FindComponentByClass<UTSTankControlComponent>();
	if (RepClutch == 0)	// the pedal disconnects the gearbox, but nobody moves the lever
	{
		// With a foot on the brake, the drive input is that brake and asks for no gear.
		const float Pedal = Control ? static_cast<float>(Control->GetCurrentDriveInput().X) : 0.f;
		ShownAutoGear = ComputeShownAutoGear(EngineGear, static_cast<float>(FVector::DotProduct(Tank->GetVelocity(), Tank->GetActorForwardVector())),
			RepBrakePedal == 0 ? ComputeDriveWithHandThrottle(Pedal, GetHandThrottle()) : 0.f, ShownAutoGear);
	}

	float Fuel = 0.f;
	float Brake = 0.f;
	ComputeShownPedals(Tank->GetInteriorThrottleAlpha(), Tank->GetInteriorBrakeAlpha(), RepBrakePedal / 255.f,
		!bManualGears && ShownAutoGear < 0, bParkingBrake, Fuel, Brake);

	MovePart(PartClutch, GetClutch(), DeltaTime);
	MovePart(PartBrake, Brake, DeltaTime);
	MovePart(PartFuel, Fuel, DeltaTime);
	MoveGearLever(bManualGears ? GearLever : ShownAutoGear, DeltaTime);
	MovePart(PartBrakeLatch, bParkingBrake ? 1.f : 0.f, DeltaTime);
	MovePart(PartHorn, bHorn ? 1.f : 0.f, DeltaTime);
	MovePart(PartStarter, bEngineOn && GetSecondsSinceEngineSwitch() < EngineCrankSeconds ? 1.f : 0.f, DeltaTime);
	MovePart(PartTurnSwitch, (TurnSignal + 1) * 0.5f, DeltaTime);
	MovePart(PartHandThrottle, GetHandThrottle(), DeltaTime);
	MovePart(PartDomeSwitch, bDomeLight ? 1.f : 0.f, DeltaTime);
}

void UTSDriverControlsComponent::UpdateTurnLamps()
{
	bool bLit = false;
	if (TurnSignal != 0)
	{
		// One clock for everybody, so all lamps on all machines blink together.
		const AGameStateBase* GameState = GetWorld()->GetGameState();
		const double Now = GameState ? GameState->GetServerWorldTimeSeconds() : GetWorld()->GetTimeSeconds();
		bLit = FMath::Frac(Now * TurnSignalHz) < 0.5;
	}
	const uint8 Wanted = !bLit ? 0 : TurnSignal < 0 ? 1 : 2;
	if (Wanted == ShownTurnLamps)
	{
		return;
	}
	ShownTurnLamps = Wanted;
	for (const TPair<TWeakObjectPtr<UPrimitiveComponent>, int32>& Lamp : TurnLamps)
	{
		if (UPrimitiveComponent* Primitive = Lamp.Key.Get())
		{
			Primitive->SetCustomPrimitiveDataFloat(0, bLit && (Lamp.Value == 0 || Lamp.Value == TurnSignal) ? 1.f : 0.f);
		}
	}
}

void UTSDriverControlsComponent::UpdateDomeLight()
{
	if (ShownDomeLight == (bDomeLight ? 1 : 0))
	{
		return;
	}
	ShownDomeLight = bDomeLight ? 1 : 0;
	for (const TWeakObjectPtr<UPrimitiveComponent>& Lamp : DomeLamps)
	{
		if (Lamp.IsValid())
		{
			Lamp->SetCustomPrimitiveDataFloat(0, bDomeLight ? 1.f : 0.f);
		}
	}
	if (DomeLight.IsValid())
	{
		// Not SetVisibility: the crew-only rule for the interior owns that.
		DomeLight->SetIntensity(bDomeLight ? DomeIntensity : 0.f);
	}
}

void UTSDriverControlsComponent::UpdateEngineEffects()
{
	// The Blueprint plays the idling engine all the time. Below idle, slow that sound down and turn it off.
	const float Idle = GetIdleRPM();
	const float Sound = FMath::Clamp(GetShownEngineRPM(Idle) / Idle, 0.f, 1.f);
	if (Sound != ShownEngineSound)
	{
		ShownEngineSound = Sound;
		if (UAudioComponent* Audio = EngineAudio.Get())
		{
			Audio->SetVolumeMultiplier(EngineVolume * FMath::Sqrt(Sound));
			Audio->SetPitchMultiplier(EnginePitch * FMath::Lerp(0.4f, 1.f, Sound));
		}
	}
	const bool bSmoke = bEngineOn && GetSecondsSinceEngineSwitch() >= EngineCrankSeconds;
	if (bSmoke != bExhaustsOn)
	{
		bExhaustsOn = bSmoke;
		for (const TWeakObjectPtr<UFXSystemComponent>& Exhaust : Exhausts)
		{
			if (Exhaust.IsValid())
			{
				bSmoke ? Exhaust->Activate(true) : Exhaust->Deactivate();
			}
		}
	}
}

void UTSDriverControlsComponent::OnRep_Horn()
{
	UE_LOG(LogTankSim, Verbose, TEXT("[DriverControls] %s: horn %s"), *GetNameSafe(GetOwner()), bHorn ? TEXT("on") : TEXT("off"));
	if (!HornSound || !GetWorld() || GetWorld()->GetNetMode() == NM_DedicatedServer)
	{
		return;
	}
	if (bHorn)
	{
		if (!HornAudio)
		{
			TInlineComponentArray<USceneComponent*> Scenes(GetOwner());
			USceneComponent* const* Emitter = Scenes.FindByPredicate([this](const USceneComponent* Scene) { return Scene->GetFName() == HornEmitterName; });
			HornAudio = UGameplayStatics::SpawnSoundAttached(HornSound, Emitter ? *Emitter : GetOwner()->GetRootComponent(), NAME_None,
				FVector::ZeroVector, EAttachLocation::KeepRelativeOffset, true, 1.f, 1.f, 0.f, nullptr, nullptr, false);
		}
		if (HornAudio)
		{
			HornAudio->Play();
		}
	}
	else if (HornAudio)
	{
		HornAudio->FadeOut(0.05f, 0.f);
	}
}
