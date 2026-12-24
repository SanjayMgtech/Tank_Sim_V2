// Motion cues for a 3-DoF motion platform: pitch, roll and heave of the tank THIS machine crews.
//
// Runs on the machine that owns the platform and reads
// only the local copy of the tank, so it works the same on the host and on a client and replicates nothing.
// Off until TSMotion is used or bAutoStart is set in DefaultGame.ini.
//
//     TSMotion on [ip] [port]     start sending (default 127.0.0.1:7755)
//     TSMotion off                return to level at the normal speed limit, then stop
//     TSMotion status
//
// One UDP text packet per frame:  TSM1,<seq>,<seconds>,<pitch deg>,<roll deg>,<heave cm>,<speed km/h>
// Pitch + = nose up, roll + = right side down, heave + = up.
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "TSMotionCueSubsystem.generated.h"

class APawn;
class FInternetAddr;
class FSocket;

// Platform position. Defaults are level.
struct FTSMotionCue
{
	float PitchDeg = 0.f;
	float RollDeg = 0.f;
	float HeaveCm = 0.f;
};

// What the platform can do and how strongly the tank drives it.
USTRUCT()
struct FTSMotionCueTuning
{
	GENERATED_BODY()

	// Travel limits.
	UPROPERTY(EditAnywhere, Category = "Motion") float MaxAngleDeg = 15.f;
	UPROPERTY(EditAnywhere, Category = "Motion") float MaxHeaveCm = 25.f;

	// Speed limits.
	UPROPERTY(EditAnywhere, Category = "Motion") float MaxAngleRateDeg = 30.f;
	UPROPERTY(EditAnywhere, Category = "Motion") float MaxHeaveRateCm = 50.f;

	// Share of the hull's real slope passed on.
	UPROPERTY(EditAnywhere, Category = "Motion") float SlopeGain = 0.6f;

	// Tilt that stands in for acceleration, braking and cornering: a 3-DoF platform cannot slide, so gravity
	// does the pushing. 1 = the full felt force.
	UPROPERTY(EditAnywhere, Category = "Motion") float AccelerationGain = 0.6f;

	// Share of the vertical bounce passed on, and how fast (s) heave drifts back to the middle.
	UPROPERTY(EditAnywhere, Category = "Motion") float HeaveGain = 1.f;
	UPROPERTY(EditAnywhere, Category = "Motion") float HeaveWashoutSeconds = 0.8f;

	// Smoothing (s) of the measured acceleration.
	UPROPERTY(EditAnywhere, Category = "Motion") float AccelerationSmoothingSeconds = 0.12f;
};

// The maths, with no world or socket, so it can be unit tested.
class FTSMotionCueFilter
{
public:
	// Forget the previous sample (new tank, teleport). The platform position is kept: it must never jump.
	void ResetInput();

	// One frame of tank movement in, platform position out.
	const FTSMotionCue& Step(const FTransform& Hull, const FVector& Velocity, float DeltaSeconds, const FTSMotionCueTuning& Tuning);

	// No tank, or switching off: move back to level at the speed limit.
	const FTSMotionCue& StepToLevel(float DeltaSeconds, const FTSMotionCueTuning& Tuning);

	const FTSMotionCue& GetCue() const { return Cue; }
	bool IsLevel() const;

private:
	void MoveTowards(const FTSMotionCue& Target, float DeltaSeconds, const FTSMotionCueTuning& Tuning);

	FTSMotionCue Cue;
	FVector LastLocation = FVector::ZeroVector;
	FVector LastVelocity = FVector::ZeroVector;
	FVector SmoothedAcceleration = FVector::ZeroVector; // world, cm/s2
	float HeaveStage1 = 0.f;
	float HeaveStage2 = 0.f;
	bool bHasSample = false;
};

UCLASS(Config = Game, DefaultConfig)
class UTSMotionCueSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

	bool StartSending(const FString& Ip, int32 Port);
	void StopSending();
	FString DescribeStatus() const;

	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Motion")
	bool IsSending() const { return Socket != nullptr && !bStopping; }

	// For an on-screen view of the platform. X = pitch (deg), Y = roll (deg), Z = heave (cm).
	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Motion")
	FVector GetPlatformPose() const;

	static FString FormatPacket(uint32 Sequence, double Seconds, const FTSMotionCue& Cue, float SpeedKmh);

protected:
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;

	UPROPERTY(Config) bool bAutoStart = false;
	UPROPERTY(Config) FString TargetIp = TEXT("127.0.0.1");
	UPROPERTY(Config) int32 TargetPort = 7755;
	UPROPERTY(Config) FTSMotionCueTuning Tuning;

private:
	const APawn* FindLocalTank() const;
	void CloseSocket();

	FTSMotionCueFilter Filter;
	TWeakObjectPtr<const APawn> LastTank;
	FSocket* Socket = nullptr;
	TSharedPtr<FInternetAddr> Target;
	uint32 Sequence = 0;
	uint32 FailedSends = 0;
	bool bStopping = false;
};
