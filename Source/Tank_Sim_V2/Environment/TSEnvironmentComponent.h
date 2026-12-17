// The match's environment: the instructor's sky and weather changes, applied on every machine.
//
// Lives on ATSGameState so it exists everywhere and late joiners get the full state. It never owns the sky:
// Ultra Dynamic Sky (UDS) and Ultra Dynamic Weather (UDW) stay placed in the level, and this component
// finds them by class (from the catalog) and writes their variables by name.
//
//   * Variables: the server keeps a replicated list of (actor, variable, value-as-text). Each machine
//     writes the values onto its own UDS/UDW and calls the UDS functions that make the change visible.
//     UDS replicates only a handful of its own variables, so without this a client would never see,
//     say, a fog colour change.
//   * Weather: UDW's own "Change Weather" is a server event that replicates its result, so the server
//     just calls it.
//
// Writes go through ATSTankPlayerController's host-checked server RPCs; nothing here checks who asked.
#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "Environment/TSEnvironmentCatalog.h"
#include "TSEnvironmentComponent.generated.h"

USTRUCT()
struct FTSEnvSetting
{
	GENERATED_BODY()

	UPROPERTY()
	ETSEnvTarget Target = ETSEnvTarget::Sky;

	UPROPERTY()
	FName Property;

	// The value as the property exports it to text ("True", "3.500000", "NewEnumerator2", "(R=...)").
	UPROPERTY()
	FString Value;
};

UCLASS(Config = Game, ClassGroup = (TankSim))
class UTSEnvironmentComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UTSEnvironmentComponent();

	// The match's component (on the GameState), or null before the GameState has replicated.
	static UTSEnvironmentComponent* Get(const UObject* WorldContext);

	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

	// The catalog (DA_EnvironmentCatalog, set in DefaultGame.ini), loaded on first use.
	const UTSEnvironmentCatalog* GetCatalog() const;

	// The level's UDS / UDW, or null if this map has none.
	AActor* FindTargetActor(ETSEnvTarget Target) const;

	// The live value on this machine's actor, as text. False if there is no actor or no such variable.
	bool ReadValue(ETSEnvTarget Target, FName Property, FString& OutValue) const;

	// UDW's current preset object, or null.
	UObject* ReadWeatherPreset() const;

	// Server only. Records the value for everyone and applies it here.
	void AuthSetValue(ETSEnvTarget Target, FName Property, const FString& Value);

	// Server only. Preset null with bRandom true hands the weather back to Random Weather Variation.
	void AuthChangeWeather(UObject* Preset, bool bRandom, float TransitionSeconds);

	// The catalog asset. Config so the C++ holds no asset path (RULE 2); see DefaultGame.ini.
	UPROPERTY(Config, EditAnywhere, Category = "Environment")
	TSoftObjectPtr<UTSEnvironmentCatalog> Catalog;

	// After joining, how often and how many times to re-apply everything, because the level's UDS may
	// run its own BeginPlay after our first values arrived and overwrite them.
	UPROPERTY(EditAnywhere, Category = "Environment", meta = (ClampMin = "0.1"))
	float ReapplyInterval = 2.f;

	UPROPERTY(EditAnywhere, Category = "Environment", meta = (ClampMin = "0"))
	int32 ReapplyCount = 3;

private:
	UPROPERTY(ReplicatedUsing = OnRep_Settings)
	TArray<FTSEnvSetting> Settings;

	UFUNCTION()
	void OnRep_Settings();

	// Applies every setting that differs from what this machine last applied (all of them if bForce).
	void ApplySettings(bool bForce);
	// Writes one value. Adds the refresh functions it needs to OutRefresh. False if the actor is missing.
	bool ApplyOne(const FTSEnvSetting& Setting, TSet<FName> (&OutRefresh)[2]);
	void RunRefresh(const TSet<FName> (&Refresh)[2]);

	void HandleReapplyTimer();

	static FString MakeKey(ETSEnvTarget Target, FName Property);

	// What this machine has written, so a replicated update only touches what changed.
	TMap<FString, FString> Applied;

	mutable TWeakObjectPtr<AActor> CachedTargets[2];
	mutable bool bWarnedMissing[2] = { false, false };

	UPROPERTY(Transient)
	mutable TObjectPtr<UTSEnvironmentCatalog> LoadedCatalog;

	FTimerHandle ReapplyTimer;
	int32 ReapplyRuns = 0;
};

namespace TSEnvironment
{
	// Calls a Blueprint function or event by name. Arg (text) goes into the first input; otherwise
	// ObjectArg fills the first object input and NumberArg the first numeric one. False if no such function.
	bool CallActorFunction(AActor* Actor, FName FunctionName, const FString* Arg = nullptr, UObject* ObjectArg = nullptr, const double* NumberArg = nullptr);
}
