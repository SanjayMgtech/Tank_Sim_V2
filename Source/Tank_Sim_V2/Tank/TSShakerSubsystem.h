// Bass shaker under the seat: turns what the tank THIS machine crews is doing into a 20-80 Hz signal on its own
// Windows sound output (USB sound adapter -> amplifier -> shaker). No SDK: any sound output and any shaker works.
//
// Reads only the local copy of the tank, so it works the same on the host and on a client. Off until TSShaker on;
// the choice is remembered on this PC (GameUserSettings.ini) and starts by itself next time.
//
//     TSShaker list               sound outputs of this PC
//     TSShaker on [part of name]  start on that output ("wav" = no hardware, writes Saved/Shaker.wav)
//     TSShaker off | status
//     TSShaker strength 0..1
//     TSShaker test               slow 20-80 Hz sweep, then one jolt
#pragma once

#include "CoreMinimal.h"
#include "HAL/CriticalSection.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "Tickable.h"
#include "TSShakerSubsystem.generated.h"

class ATSTankControllerBase;
class FTSShakerOutput;

// How strongly each thing shakes the seat (0..1) and at what pitch. [/Script/Tank_Sim_V2.TSShakerSubsystem] in DefaultGame.ini.
USTRUCT()
struct FTSShakerTuning
{
	GENERATED_BODY()

	// Everything stays inside this band: lower is wasted on a small shaker, higher is heard rather than felt.
	UPROPERTY(EditAnywhere, Category = "Shaker") float MinHz = 20.f;
	UPROPERTY(EditAnywhere, Category = "Shaker") float MaxHz = 80.f;

	// Shakes per engine turn. A V12 fires 6 times a turn, too fast to feel (80-200 Hz), so this is a lower one.
	UPROPERTY(EditAnywhere, Category = "Shaker") float EngineShakesPerTurn = 2.f;
	UPROPERTY(EditAnywhere, Category = "Shaker") float EngineIdleLevel = 0.15f;
	UPROPERTY(EditAnywhere, Category = "Shaker") float EngineFullLevel = 0.3f;
	UPROPERTY(EditAnywhere, Category = "Shaker") float EngineFullRPM = 2000.f;

	// The engine catching, or coming to rest.
	UPROPERTY(EditAnywhere, Category = "Shaker") float EngineJolt = 0.5f;

	// One shake per track link over the sprocket.
	UPROPERTY(EditAnywhere, Category = "Shaker") float TrackLinkCm = 13.7f;
	UPROPERTY(EditAnywhere, Category = "Shaker") float TrackFullLevel = 0.35f;
	UPROPERTY(EditAnywhere, Category = "Shaker") float TrackFullSpeedKmh = 40.f;

	// Rough ground: vertical acceleration (cm/s2) where it starts and where it is strongest.
	UPROPERTY(EditAnywhere, Category = "Shaker") float RoughStart = 100.f;
	UPROPERTY(EditAnywhere, Category = "Shaker") float RoughFull = 800.f;
	UPROPERTY(EditAnywhere, Category = "Shaker") float RoughFullLevel = 0.6f;

	// Hard braking, same way.
	UPROPERTY(EditAnywhere, Category = "Shaker") float BrakeStart = 150.f;
	UPROPERTY(EditAnywhere, Category = "Shaker") float BrakeFull = 500.f;
	UPROPERTY(EditAnywhere, Category = "Shaker") float BrakeFullLevel = 0.3f;

	// One-off jolts.
	UPROPERTY(EditAnywhere, Category = "Shaker") float GearJolt = 0.4f;
	UPROPERTY(EditAnywhere, Category = "Shaker") float CannonJolt = 1.5f;
	UPROPERTY(EditAnywhere, Category = "Shaker") float MachineGunJolt = 0.3f;
};

// What is shaking right now.
struct FTSShakerLevels
{
	float EngineHz = 0.f;
	float EngineLevel = 0.f;
	float TrackHz = 0.f;
	float TrackLevel = 0.f;
	float RoughLevel = 0.f;
};

// Makes the signal. No world and no device, so it can be unit tested. Set* from the game, Render from the sound thread.
class FTSShakerSynth
{
public:
	static constexpr int32 SampleRate = 48000;

	void SetLevels(const FTSShakerLevels& InLevels);
	void SetStrength(float InStrength);
	void AddJolt(float Level, float Hz, float Seconds);
	void StartSweep(float Seconds);

	// Mono, -1..1. Fades to silence by itself when SetLevels stops coming (loading, a hang).
	void Render(TArrayView<float> Out);

	// Loudest sample since the last call, for the status line.
	float TakePeak();

private:
	struct FJolt
	{
		float Level = 0.f;
		float Hz = 0.f;
		float Fade = 0.f;
		double Phase = 0.0;
	};

	FCriticalSection Lock;
	FTSShakerLevels Wanted;
	FTSShakerLevels Now;
	float WantedStrength = 1.f;
	float Strength = 0.f;
	TArray<FJolt, TInlineAllocator<8>> Jolts;
	int32 SamplesSinceLevels = 0;
	int32 SweepSample = 0;
	int32 SweepSamples = 0;
	double EnginePhase = 0.0;
	double TrackPhase = 0.0;
	double SweepPhase = 0.0;
	float NoiseA = 0.f;
	float NoiseB = 0.f;
	float NoiseLow = 0.f;
	float Peak = 0.f;
	FRandomStream Random{ 72 };
};

UCLASS(Config = Game, DefaultConfig)
class UTSShakerSubsystem : public UGameInstanceSubsystem, public FTickableGameObject
{
	GENERATED_BODY()

public:
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

	virtual void Tick(float DeltaTime) override;
	virtual bool IsTickable() const override { return Output.IsValid(); }
	virtual bool IsTickableWhenPaused() const override { return true; }
	virtual ETickableTickType GetTickableTickType() const override;
	virtual UWorld* GetTickableGameObjectWorld() const override { return GetWorld(); }
	virtual TStatId GetStatId() const override;

	// Part of the output's name, or "wav". False when no such output is plugged in now (it keeps looking for it).
	bool StartShaker(const FString& Device);
	void StopShaker();
	void SetStrength(float InStrength);
	void PlayTest();
	void SaveChoice() const;
	FString GetSavedDevice() const { return SavedDevice; }

	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Shaker")
	FString DescribeStatus() const;

	static TArray<FString> ListOutputs();
	static int32 FindOutput(const TArray<FString>& Outputs, const FString& PartOfName);
	static FTSShakerLevels ComputeLevels(float EngineRPM, float SpeedKmh, float VerticalAcceleration, float BrakeAcceleration,
		const FTSShakerTuning& Tuning);

protected:
	UPROPERTY(Config) FTSShakerTuning Tuning;

private:
	const ATSTankControllerBase* FindLocalTank() const;
	void ReadTank(const ATSTankControllerBase& Tank, float DeltaTime);

	TSharedPtr<FTSShakerOutput> Output;
	FString SavedDevice;
	float Strength = 0.7f;

	TWeakObjectPtr<const ATSTankControllerBase> LastTank;
	FTSShakerLevels Levels;
	FVector LastVelocity = FVector::ZeroVector;
	FVector SmoothedAcceleration = FVector::ZeroVector;
	float SmoothedRPM = 0.f;
	float RoughAcceleration = 0.f;
	int32 LastGear = 0;
	bool bLastShudder = false;
	int32 LastCannonAmmo = 0;
	int32 LastMachineGunAmmo = 0;
	int32 GearJolts = 0;
	int32 CannonJolts = 0;
};
