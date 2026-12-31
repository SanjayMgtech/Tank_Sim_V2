// Tank <-> water, the only place water affects a tank: drag that grows with depth and speed, and splashes where the
// hull meets the surface. Water is a UIWS water body, or any actor tagged TSWater that blocks only Visibility.
//
// UIWS (Plugins/UIWS, gitignored) is reached by REFLECTION only - class path and names - so this module still
// compiles and runs on a machine without the plugin: only the splashes are missing then. Ripples are NOT done here:
// UIWS draws them from CustomDepth, which the plugin's own UIWSInteractor component turns on for the tank's meshes.
#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "TSTankWaterComponent.generated.h"

class UNiagaraSystem;

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FTSOnTankWaterStateChanged, bool, bInWater);

UCLASS(ClassGroup = (TankSimulation), meta = (BlueprintSpawnableComponent))
class UTSTankWaterComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UTSTankWaterComponent();

	virtual void BeginPlay() override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

	// Any actor with this tag is a water surface; it must block the Visibility channel and nothing else.
	static const FName WaterTag;

	// Drag of the hull and tracks pushed through water, for the submerged part of the front.
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Tank Simulation|Water", meta = (ClampMin = "0.0"))
	float WaterDragCoefficient = 1.1f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Tank Simulation|Water", meta = (ClampMin = "1.0"))
	float HullWidthCm = 340.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Tank Simulation|Water", meta = (ClampMin = "1.0"))
	float HullHeightCm = 220.f;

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
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank Simulation|Water|Splash", meta = (ClampMin = "0.0"))
	float SplashStrengthScale = 3.f;

	// Splash strength of the trailing pair of probes relative to the leading (bow) pair.
	UPROPERTY(EditAnywhere, Category = "Tank Simulation|Water|Splash", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float TrailingSplashFraction = 0.4f;

	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Water")
	bool IsInWater() const { return bInWater; }

	// Water above the bottom of the tracks, averaged over the four track corners.
	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Water")
	float GetWaterDepthCm() const { return WaterDepthCm; }

	// Force (N) against the movement. Static so the numbers can be tested without a tank.
	static float ComputeDragNewtons(float SpeedCmS, float DepthCm, float DragCoefficient, float WidthCm, float HeightCm);

	UPROPERTY(BlueprintAssignable, Category = "Tank Simulation|Water")
	FTSOnTankWaterStateChanged OnWaterStateChanged;

private:
	struct FProbeHit
	{
		// Null for a TSWater surface: only UIWS bodies have a splash function of their own.
		TWeakObjectPtr<AActor> WaterBody;
		FVector Location = FVector::ZeroVector;
		float DepthCm = 0.f;
		bool bLeading = false;
	};

	void ProbeWater(TArray<FProbeHit>& OutHits) const;
	void SetInWater(bool bNewInWater);
	void ApplyDrag(float DeltaTime) const;
	void SplashOnHits(float DeltaTime);
	void SplashOnSurface(const FVector& Location, const FVector& Velocity, float Strength) const;
	void Splash(AActor* WaterBody, const FVector& Location, const FVector& Velocity, float Strength) const;

	UPROPERTY(Transient)
	TObjectPtr<UClass> WaterBodyClass;

	UPROPERTY(Transient)
	TObjectPtr<UFunction> SplashFunction;

	// The plugin's own splash effect and sizes, for water that is not a UIWS body.
	UPROPERTY(Transient)
	TObjectPtr<UNiagaraSystem> SurfaceSplashEffect;

	FName SplashVelocityParameter;
	float SplashScaleMin = 0.f;
	float SplashScaleMax = 0.f;

	TArray<FProbeHit> LastHits;
	float WaterDepthCm = 0.f;
	float CheckCountdown = 0.f;
	bool bInWater = false;
	float SplashCooldown = 0.f;
};
