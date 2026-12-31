#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "Engine/DataAsset.h"
#include "TSTankGroundComponent.generated.h"

class UChaosWheeledVehicleMovementComponent;
class UPhysicalMaterial;

// How one kind of ground treats a tank. Grip itself is the physical material's Friction: Chaos reads that for every wheel.
USTRUCT(BlueprintType)
struct FTSGroundSurface
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Ground")
	FName Name;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Ground")
	TObjectPtr<UPhysicalMaterial> PhysicalMaterial;

	// Extra rolling resistance as a share of the tank's weight. 0 = tarmac, which the engine efficiency already covers.
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Ground", meta = (ClampMin = "0.0", ClampMax = "0.6"))
	float RollingResistance = 0.f;

	// How hard the tank can turn at speed, as a share of what tarmac allows.
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Ground", meta = (ClampMin = "0.1", ClampMax = "1.5"))
	float TurnGrip = 1.f;
};

UCLASS(BlueprintType)
class UTSGroundSurfaceSet : public UDataAsset
{
	GENERATED_BODY()

public:
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Ground")
	TArray<FTSGroundSurface> Surfaces;

	const FTSGroundSurface* Find(const UPhysicalMaterial* Material) const;
};

// Makes soft ground and plants slow the tank. Reads what each road wheel stands on, then pushes back against the
// movement on the server. Ground that is not in SurfaceSet changes nothing. Water is UTSTankWaterComponent's job.
// Notes: docs/claude/terrain.md.
UCLASS(ClassGroup = (TankSimulation), meta = (BlueprintSpawnableComponent))
class UTSTankGroundComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UTSTankGroundComponent();

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Tank Simulation|Ground")
	TObjectPtr<UTSGroundSurfaceSet> SurfaceSet;

	// How wide a strip under the tank is searched for plants.
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Tank Simulation|Ground", meta = (ClampMin = "1.0"))
	float HullWidthCm = 340.f;

	// Extra resistance, as a share of the weight, for each bush or small tree under the hull.
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Tank Simulation|Ground", meta = (ClampMin = "0.0"))
	float ResistancePerPlant = 0.02f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Tank Simulation|Ground", meta = (ClampMin = "0.0"))
	float MaxPlantResistance = 0.1f;

	// The surface most wheels stand on; None off the ground or on ground that is not in SurfaceSet.
	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Ground")
	FName GetSurfaceName() const { return SurfaceName; }

	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Ground")
	float GetRollingResistance() const { return RollingResistance; }

	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Ground")
	float GetTurnGrip() const { return TurnGrip; }

	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Ground")
	int32 GetPlantsUnderHull() const { return PlantsUnderHull; }

	// Force (N) against the movement. Static so the numbers can be tested without a tank.
	static float ComputeRollingNewtons(float MassKg, float RollingResistance, float SpeedCmS);

	// Pushes the hull against its own forward or backward movement for one frame. Used for ground and for water.
	static void ResistMovement(UPrimitiveComponent& Hull, const FVector& Forward, float Newtons, float DeltaTime);

	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

private:
	void ReadGround(const UChaosWheeledVehicleMovementComponent& Move);
	void ReadPlants();

	FName SurfaceName;
	float RollingResistance = 0.f;
	float TurnGrip = 1.f;
	int32 PlantsUnderHull = 0;
	float CheckCountdown = 0.f;
};
