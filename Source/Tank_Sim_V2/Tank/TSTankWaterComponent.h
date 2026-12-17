// Tank <-> UIWS water: splashes where the hull meets the water, and a lower speed cap while wading.
//
// UIWS (Plugins/UIWS, gitignored) is reached by REFLECTION only - class path and function name - so this
// module still compiles and runs on a machine without the plugin; the component just logs once and
// switches itself off. Ripples are NOT done here: UIWS draws them from CustomDepth, which the plugin's own
// UIWSInteractor component turns on for the tank's meshes. Add both components to the tank Blueprint.
#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "TSTankWaterComponent.generated.h"

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FTSOnTankWaterStateChanged, bool, bInWater);

UCLASS(ClassGroup = (TankSimulation), meta = (BlueprintSpawnableComponent))
class UTSTankWaterComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UTSTankWaterComponent();

	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

	// Top speed while in water, as a fraction of the tank's own MaxSpeedKMH (0.6 = 60%).
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank Simulation|Water", meta = (ClampMin = "0.05", ClampMax = "1.0"))
	float WaterSpeedMultiplier = 0.6f;

	// Name of the Blueprint speed-cap variable ThrottleControl reads.
	UPROPERTY(EditAnywhere, Category = "Tank Simulation|Water")
	FName MaxSpeedVariableName = TEXT("MaxSpeedKMH");

	// How often (seconds) the hull probes for water.
	UPROPERTY(EditAnywhere, Category = "Tank Simulation|Water", meta = (ClampMin = "0.02"))
	float CheckInterval = 0.1f;

	// Probe points sit at this fraction of the hull's half-length / half-width (the four track corners).
	UPROPERTY(EditAnywhere, Category = "Tank Simulation|Water", meta = (ClampMin = "0.1", ClampMax = "1.0"))
	float ProbeFootprint = 0.8f;

	// No splashes below this speed (cm/s).
	UPROPERTY(EditAnywhere, Category = "Tank Simulation|Water|Splash")
	float MinSplashSpeed = 100.f;

	// Speed (cm/s) at which splashes reach full strength.
	UPROPERTY(EditAnywhere, Category = "Tank Simulation|Water|Splash")
	float FullSplashSpeed = 900.f;

	// Random delay between splash bursts (seconds), like the UIWS demo character.
	UPROPERTY(EditAnywhere, Category = "Tank Simulation|Water|Splash")
	FVector2D SplashIntervalRange = FVector2D(0.12f, 0.3f);

	// Multiplies the strength passed to UIWS. UIWS lerps its effect scale by strength and the lerp
	// extrapolates, so values above 1 make tank-sized splashes from a character-sized effect.
	UPROPERTY(EditAnywhere, Category = "Tank Simulation|Water|Splash", meta = (ClampMin = "0.0"))
	float SplashStrengthScale = 3.f;

	// Splash strength of the trailing pair of probes relative to the leading (bow) pair.
	UPROPERTY(EditAnywhere, Category = "Tank Simulation|Water|Splash", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float TrailingSplashFraction = 0.4f;

	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Water")
	bool IsInWater() const { return bInWater; }

	UPROPERTY(BlueprintAssignable, Category = "Tank Simulation|Water")
	FTSOnTankWaterStateChanged OnWaterStateChanged;

private:
	struct FProbeHit
	{
		TWeakObjectPtr<AActor> WaterBody;
		FVector Location = FVector::ZeroVector;
		bool bLeading = false;
	};

	void ProbeWater(TArray<FProbeHit>& OutHits) const;
	void SetInWater(bool bNewInWater);
	void ApplySpeedCap(bool bWet);
	void Splash(AActor* WaterBody, const FVector& Location, const FVector& Velocity, float Strength) const;

	UPROPERTY(Transient)
	TObjectPtr<UClass> WaterBodyClass;

	UPROPERTY(Transient)
	TObjectPtr<UFunction> SplashFunction;

	bool bInWater = false;
	bool bHaveBaseMaxSpeed = false;
	double BaseMaxSpeed = 0.0;
	float SplashCooldown = 0.f;
};
