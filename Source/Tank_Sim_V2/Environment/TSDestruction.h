// Buildings that break where a main gun shell hits them.
//
// A building on the map is a foliage instance, which cannot fracture. On a hit that one instance is removed
// and a Geometry Collection of the same mesh takes its place, broken only around the impact point.
// Which buildings can break, and how hard, is set in Project Settings > Game > Destructible Buildings.
//
// Multiplayer: the shell only exists on the machine that controls the firing tank (BP_TankWeapon), so that
// machine reports the hit to the server. The server keeps the list of hits on ATSDestructionReplicator and
// every machine, late joiners included, breaks its own copy of the house. Debris is not replicated.

#pragma once

#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"
#include "Engine/NetSerialization.h"
#include "GameFramework/Info.h"
#include "Subsystems/WorldSubsystem.h"
#include "TSDestruction.generated.h"

class UGeometryCollection;
class UGeometryCollectionComponent;
class UStaticMesh;

UCLASS(Config = Game, DefaultConfig, meta = (DisplayName = "Destructible Buildings"))
class UTSDestructionSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	virtual FName GetCategoryName() const override { return TEXT("Game"); }

	// Only this projectile (and its children) breaks buildings.
	UPROPERTY(Config, EditAnywhere, Category = "Destruction")
	TSoftClassPtr<AActor> ShellClass;

	// Building mesh -> its fractured version. A mesh not listed here never breaks.
	UPROPERTY(Config, EditAnywhere, Category = "Destruction")
	TMap<TSoftObjectPtr<UStaticMesh>, TSoftObjectPtr<UGeometryCollection>> Buildings;

	// Pieces within this distance of the impact are knocked loose.
	UPROPERTY(Config, EditAnywhere, Category = "Destruction", meta = (ClampMin = 10, Units = "cm"))
	float BreakRadiusCm = 220.f;

	// Must exceed the Geometry Collection's damage threshold.
	UPROPERTY(Config, EditAnywhere, Category = "Destruction", meta = (ClampMin = 0))
	float Strain = 5000000.f;

	// Speed given to the loose pieces, along the shell's flight.
	UPROPERTY(Config, EditAnywhere, Category = "Destruction", meta = (ClampMin = 0, Units = "CentimetersPerSecond"))
	float DebrisSpeed = 700.f;

	// Pieces below this height above the building's base never move, so the house does not topple as one.
	UPROPERTY(Config, EditAnywhere, Category = "Destruction", meta = (ClampMin = 0, Units = "cm"))
	float AnchorHeightCm = 40.f;
};

// One shell striking one building.
USTRUCT()
struct FTSBuildingHit
{
	GENERATED_BODY()

	UPROPERTY()
	TObjectPtr<UStaticMesh> Mesh;

	// Where the building stands: how each machine finds its own copy of it.
	UPROPERTY()
	FVector_NetQuantize10 Building = FVector::ZeroVector;

	UPROPERTY()
	FVector_NetQuantize Point = FVector::ZeroVector;

	UPROPERTY()
	FVector_NetQuantizeNormal Direction = FVector::ForwardVector;
};

UCLASS()
class ATSDestructionReplicator : public AInfo
{
	GENERATED_BODY()

public:
	ATSDestructionReplicator();
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

	// Server only.
	void Add(const FTSBuildingHit& Hit);

private:
	UPROPERTY(ReplicatedUsing = OnRep_Hits)
	TArray<FTSBuildingHit> Hits;

	int32 NumApplied = 0;

	UFUNCTION()
	void OnRep_Hits();
};

UCLASS()
class UTSDestructionSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Deinitialize() override;

	// Server: a shell hit a building, here or on the client that fired it.
	void ReportHit(const FTSBuildingHit& Hit);

	// Every machine: break this machine's copy of the building.
	void ApplyHit(const FTSBuildingHit& Hit);

private:
	void HandleActorSpawned(AActor* Spawned);

	UFUNCTION()
	void HandleShellStop(const FHitResult& Hit);

	UFUNCTION()
	void HandleShellBounce(const FHitResult& Hit, const FVector& ImpactVelocity);

	// Swaps the building for its fractured version, or finds the one already swapped. Null if there is neither.
	UGeometryCollectionComponent* FindOrSwap(const FTSBuildingHit& Hit);
	void Break(UGeometryCollectionComponent* Fractured, FVector Point, FVector Direction);

	FDelegateHandle SpawnedHandle;

	UPROPERTY()
	TObjectPtr<ATSDestructionReplicator> Replicator;

	// Buildings this machine has already swapped, and where they stood.
	UPROPERTY()
	TArray<TObjectPtr<UGeometryCollectionComponent>> Broken;
	TArray<FTSBuildingHit> BrokenAt;
};
