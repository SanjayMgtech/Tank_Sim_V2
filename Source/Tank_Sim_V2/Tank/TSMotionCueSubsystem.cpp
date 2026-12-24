#include "Tank/TSMotionCueSubsystem.h"

#include "Tank_Sim_V2.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "HAL/IConsoleManager.h"
#include "IPAddress.h"
#include "Player/TSTankPlayerController.h"
#include "SocketSubsystem.h"
#include "Sockets.h"

namespace
{
	constexpr float GravityCm = 980.f;

	// Further than this in one frame is a spawn or teleport, not driving.
	constexpr float TeleportCm = 500.f;

	float TiltForAcceleration(float AccelerationCm, float Gain)
	{
		return FMath::RadiansToDegrees(FMath::Atan(Gain * AccelerationCm / GravityCm));
	}
}

void FTSMotionCueFilter::ResetInput()
{
	bHasSample = false;
	SmoothedAcceleration = FVector::ZeroVector;
	HeaveStage1 = 0.f;
	HeaveStage2 = 0.f;
}

bool FTSMotionCueFilter::IsLevel() const
{
	return FMath::IsNearlyZero(Cue.PitchDeg, 0.01f) && FMath::IsNearlyZero(Cue.RollDeg, 0.01f) && FMath::IsNearlyZero(Cue.HeaveCm, 0.01f);
}

void FTSMotionCueFilter::MoveTowards(const FTSMotionCue& Wanted, float DeltaSeconds, const FTSMotionCueTuning& Tuning)
{
	const float AngleStep = Tuning.MaxAngleRateDeg * DeltaSeconds;
	const float HeaveStep = Tuning.MaxHeaveRateCm * DeltaSeconds;
	Cue.PitchDeg += FMath::Clamp(FMath::Clamp(Wanted.PitchDeg, -Tuning.MaxAngleDeg, Tuning.MaxAngleDeg) - Cue.PitchDeg, -AngleStep, AngleStep);
	Cue.RollDeg += FMath::Clamp(FMath::Clamp(Wanted.RollDeg, -Tuning.MaxAngleDeg, Tuning.MaxAngleDeg) - Cue.RollDeg, -AngleStep, AngleStep);
	Cue.HeaveCm += FMath::Clamp(FMath::Clamp(Wanted.HeaveCm, -Tuning.MaxHeaveCm, Tuning.MaxHeaveCm) - Cue.HeaveCm, -HeaveStep, HeaveStep);
}

const FTSMotionCue& FTSMotionCueFilter::StepToLevel(float DeltaSeconds, const FTSMotionCueTuning& Tuning)
{
	ResetInput();
	MoveTowards(FTSMotionCue(), DeltaSeconds, Tuning);
	return Cue;
}

const FTSMotionCue& FTSMotionCueFilter::Step(const FTransform& Hull, const FVector& Velocity, float DeltaSeconds, const FTSMotionCueTuning& Tuning)
{
	if (DeltaSeconds <= UE_KINDA_SMALL_NUMBER)
	{
		return Cue;
	}

	const FVector Location = Hull.GetLocation();
	if (bHasSample && FVector::DistSquared(Location, LastLocation) > FMath::Square(TeleportCm))
	{
		ResetInput();
	}
	if (bHasSample)
	{
		const FVector Acceleration = (Velocity - LastVelocity) / DeltaSeconds;
		SmoothedAcceleration += (Acceleration - SmoothedAcceleration) * (DeltaSeconds / (DeltaSeconds + Tuning.AccelerationSmoothingSeconds));

		// Two high-pass stages: one alone would hold the platform up for the whole of a steady climb.
		const float Keep = Tuning.HeaveWashoutSeconds / (Tuning.HeaveWashoutSeconds + DeltaSeconds);
		const float PreviousStage1 = HeaveStage1;
		HeaveStage1 = Keep * (HeaveStage1 + static_cast<float>(Location.Z - LastLocation.Z));
		HeaveStage2 = Keep * (HeaveStage2 + HeaveStage1 - PreviousStage1);
	}
	LastLocation = Location;
	LastVelocity = Velocity;
	bHasSample = true;

	// Heading only: gravity already comes in through the slope.
	const FRotator HullRotation = Hull.Rotator();
	const FVector Local = FRotator(0.f, HullRotation.Yaw, 0.f).UnrotateVector(SmoothedAcceleration);

	FTSMotionCue Wanted;
	// Speeding up pushes the driver back (nose up); a right turn pushes them left (left side down).
	Wanted.PitchDeg = HullRotation.Pitch * Tuning.SlopeGain + TiltForAcceleration(Local.X, Tuning.AccelerationGain);
	Wanted.RollDeg = HullRotation.Roll * Tuning.SlopeGain - TiltForAcceleration(Local.Y, Tuning.AccelerationGain);
	Wanted.HeaveCm = HeaveStage2 * Tuning.HeaveGain;
	MoveTowards(Wanted, DeltaSeconds, Tuning);
	return Cue;
}

bool UTSMotionCueSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

void UTSMotionCueSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	if (bAutoStart)
	{
		StartSending(TargetIp, TargetPort);
	}
}

void UTSMotionCueSubsystem::Deinitialize()
{
	// The world is going away, so there is no time to ease back. The platform must hold or settle by itself
	// when packets stop.
	CloseSocket();
	Super::Deinitialize();
}

TStatId UTSMotionCueSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UTSMotionCueSubsystem, STATGROUP_Tickables);
}

const APawn* UTSMotionCueSubsystem::FindLocalTank() const
{
	const UWorld* World = GetWorld();
	const ATSTankPlayerController* Controller = World ? Cast<ATSTankPlayerController>(World->GetFirstPlayerController()) : nullptr;
	return Controller && Controller->IsLocalController() ? Controller->GetAssignedTank() : nullptr;
}

bool UTSMotionCueSubsystem::StartSending(const FString& Ip, int32 Port)
{
	CloseSocket();
	bStopping = false;

	ISocketSubsystem* Sockets = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM);
	if (!Sockets || Port <= 0 || Port > 65535)
	{
		UE_LOG(LogTankSim, Warning, TEXT("TSMotion: cannot start on %s:%d."), *Ip, Port);
		return false;
	}
	TSharedRef<FInternetAddr> Address = Sockets->CreateInternetAddr();
	bool bValidIp = false;
	Address->SetIp(*Ip, bValidIp);
	Address->SetPort(Port);
	if (!bValidIp)
	{
		UE_LOG(LogTankSim, Warning, TEXT("TSMotion: '%s' is not an IP address."), *Ip);
		return false;
	}
	Socket = Sockets->CreateSocket(NAME_DGram, TEXT("TSMotionCue"), Address->GetProtocolType());
	if (!Socket)
	{
		UE_LOG(LogTankSim, Warning, TEXT("TSMotion: could not open a UDP socket."));
		return false;
	}
	Socket->SetNonBlocking(true);
	Target = Address;
	Sequence = 0;
	FailedSends = 0;
	UE_LOG(LogTankSim, Log, TEXT("TSMotion: sending to %s."), *Address->ToString(true));
	return true;
}

void UTSMotionCueSubsystem::StopSending()
{
	bStopping = Socket != nullptr;
}

void UTSMotionCueSubsystem::CloseSocket()
{
	if (Socket)
	{
		Socket->Close();
		if (ISocketSubsystem* Sockets = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM))
		{
			Sockets->DestroySocket(Socket);
		}
		Socket = nullptr;
	}
	Target.Reset();
	bStopping = false;
}

void UTSMotionCueSubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (!Socket || !Target.IsValid())
	{
		return;
	}

	const APawn* Tank = bStopping ? nullptr : FindLocalTank();
	if (Tank != LastTank.Get())
	{
		Filter.ResetInput();
		LastTank = Tank;
	}
	const FTSMotionCue& Cue = Tank
		? Filter.Step(Tank->GetActorTransform(), Tank->GetVelocity(), DeltaTime, Tuning)
		: Filter.StepToLevel(DeltaTime, Tuning);

	const float SpeedKmh = Tank ? static_cast<float>(Tank->GetVelocity().Size()) * 0.036f : 0.f;
	const FTCHARToUTF8 Packet(*FormatPacket(Sequence++, GetWorld()->GetTimeSeconds(), Cue, SpeedKmh));
	int32 Sent = 0;
	if (!Socket->SendTo(reinterpret_cast<const uint8*>(Packet.Get()), Packet.Length(), Sent, *Target) || Sent != Packet.Length())
	{
		++FailedSends;
	}

	if (bStopping && Filter.IsLevel())
	{
		CloseSocket();
		UE_LOG(LogTankSim, Log, TEXT("TSMotion: platform level, stopped."));
	}
}

FVector UTSMotionCueSubsystem::GetPlatformPose() const
{
	const FTSMotionCue& Cue = Filter.GetCue();
	return FVector(Cue.PitchDeg, Cue.RollDeg, Cue.HeaveCm);
}

FString UTSMotionCueSubsystem::FormatPacket(uint32 InSequence, double Seconds, const FTSMotionCue& Cue, float SpeedKmh)
{
	return FString::Printf(TEXT("TSM1,%u,%.3f,%.3f,%.3f,%.3f,%.1f\n"), InSequence, Seconds, Cue.PitchDeg, Cue.RollDeg, Cue.HeaveCm, SpeedKmh);
}

FString UTSMotionCueSubsystem::DescribeStatus() const
{
	const FTSMotionCue& Cue = Filter.GetCue();
	return FString::Printf(TEXT("%s to %s, tank %s, pitch %.2f deg, roll %.2f deg, heave %.1f cm, %u packets, %u failed"),
		!Socket ? TEXT("off") : bStopping ? TEXT("stopping") : TEXT("sending"), Target.IsValid() ? *Target->ToString(true) : TEXT("-"),
		LastTank.IsValid() ? *LastTank->GetName() : TEXT("none"), Cue.PitchDeg, Cue.RollDeg, Cue.HeaveCm, Sequence, FailedSends);
}

static FAutoConsoleCommandWithWorldAndArgs GTSMotionCommand(
	TEXT("TSMotion"),
	TEXT("Motion platform output: TSMotion on [ip] [port] | off | status"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		UTSMotionCueSubsystem* Motion = World ? World->GetSubsystem<UTSMotionCueSubsystem>() : nullptr;
		if (!Motion)
		{
			UE_LOG(LogTankSim, Warning, TEXT("TSMotion: only works while playing."));
			return;
		}
		const FString Verb = Args.Num() > 0 ? Args[0] : TEXT("status");
		if (Verb.Equals(TEXT("on"), ESearchCase::IgnoreCase))
		{
			Motion->StartSending(Args.Num() > 1 ? Args[1] : TEXT("127.0.0.1"), Args.Num() > 2 ? FCString::Atoi(*Args[2]) : 7755);
		}
		else if (Verb.Equals(TEXT("off"), ESearchCase::IgnoreCase))
		{
			Motion->StopSending();
		}
		UE_LOG(LogTankSim, Log, TEXT("TSMotion: %s."), *Motion->DescribeStatus());
	}));
