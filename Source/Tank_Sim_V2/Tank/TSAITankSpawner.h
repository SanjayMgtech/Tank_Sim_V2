// Drop one of these in a level to get an AI tank troop: N tanks of TankClass in a formation, the
// leader driving the PatrolPoints and the rest keeping station on it. Spawns on the server at
// BeginPlay; the tanks replicate to clients like any other tank.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "Core/TSTypes.h"
#include "Tank/TSTankAIComponent.h"
#include "TSAITankSpawner.generated.h"

class UBillboardComponent;
class UArrowComponent;

// One troop the instructor placed from the host camera (UTSHostAIPanelWidget). Sent to the server in
// ATSTankPlayerController::ServerHostSpawnAITroop, which re-checks IsMatchHost().
USTRUCT(BlueprintType)
struct FTSHostAITroopRequest
{
	GENERATED_BODY()

	// Where the leader starts, on the ground.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "AI Troop")
	FVector Start = FVector::ZeroVector;

	// Facing when there is no route. With a route the troop faces its first point.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "AI Troop")
	float Yaw = 0.f;

	// Points after Start, driven in order and LOOPED (back to Start, then round again) until the
	// troop detects an enemy. Empty = the troop holds position until it detects one.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "AI Troop")
	TArray<FVector> Route;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "AI Troop")
	int32 Count = 3;

	// Short tank name for ResolveAITankClass: t90, t72, leopard2a7, m1a2, merkava, proxy, vk1602.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "AI Troop")
	FString Tank = TEXT("t90");

	// None = OPFOR (fights every player team).
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "AI Troop")
	ETSTeamId Team = ETSTeamId::None;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "AI Troop")
	ETSAIDifficulty Difficulty = ETSAIDifficulty::Adaptive;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "AI Troop")
	ETSAIFormation Formation = ETSAIFormation::Wedge;
};

UCLASS(Blueprintable)
class TANK_SIM_V2_API ATSAITankSpawner : public AActor
{
	GENERATED_BODY()

public:
	ATSAITankSpawner();

	virtual void BeginPlay() override;

	// Tank Blueprint to spawn. Empty = the T-90 (see ResolveAITankClass).
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "AI Troop")
	TSubclassOf<APawn> TankClass;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "AI Troop", meta = (ClampMin = "1", ClampMax = "12"))
	int32 TankCount = 3;

	// None = OPFOR (fights every player team).
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "AI Troop")
	ETSTeamId Team = ETSTeamId::None;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "AI Troop")
	ETSAIFormation Formation = ETSAIFormation::Wedge;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "AI Troop", meta = (ClampMin = "500"))
	float FormationSpacing = 1500.f;

	// Driven by the leader, in order. The spawner's own arrow sets the troop's starting heading.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "AI Troop")
	TArray<TObjectPtr<AActor>> PatrolPoints;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "AI Troop")
	bool bLoopPatrol = true;

	// --- Difficulty -------------------------------------------------------------------------
	// Crew skill preset. Custom = use the four values below as typed.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "AI Troop|Difficulty")
	ETSAIDifficulty Difficulty = ETSAIDifficulty::Adaptive;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "AI Troop|Difficulty", meta = (ClampMin = "1000", EditCondition = "Difficulty == ETSAIDifficulty::Custom"))
	float DetectionRange = 20000.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "AI Troop|Difficulty", meta = (ClampMin = "1000", EditCondition = "Difficulty == ETSAIDifficulty::Custom"))
	float EngageRange = 15000.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "AI Troop|Difficulty", meta = (ClampMin = "0", EditCondition = "Difficulty == ETSAIDifficulty::Custom"))
	float ReactionTimeSeconds = 2.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "AI Troop|Difficulty", meta = (ClampMin = "0", EditCondition = "Difficulty == ETSAIDifficulty::Custom"))
	float AimErrorDegrees = 1.0f;

	// Seconds after BeginPlay before spawning, so the level and GameMode are fully up.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "AI Troop", meta = (ClampMin = "0"))
	float SpawnDelaySeconds = 1.f;

	UFUNCTION(BlueprintCallable, Category = "AI Troop")
	TArray<APawn*> SpawnTroop();

	UFUNCTION(BlueprintPure, Category = "AI Troop")
	const TArray<APawn*>& GetSpawnedTanks() const { return SpawnedTanks; }

	// Server only. Spawns Count AI tanks at Origin in Formation and wires leader/followers. The leader
	// Tank class for a short name: t90 (default when empty), t72, leopard2a7, m1a2, merkava, proxy, vk1602.
	// Loaded at runtime by soft path (RULE 2 - never in a constructor). Null for an unknown name.
	static TSubclassOf<APawn> ResolveAITankClass(const FString& ShortName);

	// is element 0. Shared by the placed spawner and the TSSpawnAI console command.
	static TArray<APawn*> SpawnAITroop(UWorld* World, TSubclassOf<APawn> InTankClass, const FTransform& Origin,
		int32 Count, ETSAIFormation InFormation, float Spacing, ETSTeamId InTeam,
		const TArray<AActor*>& InPatrolPoints, bool bInLoopPatrol, const UTSTankAIComponent* Settings = nullptr);

	// --- Instructor placement (server only) ---------------------------------------------------
	// Route points are TargetPoints tagged HostRouteTag, so removal can find and delete them too.
	static const FName HostRouteTag;

	// Spawns the requested troop. A route becomes looping patrol points: Start, then Route in order.
	static TArray<APawn*> SpawnHostTroop(UWorld* World, const FTSHostAITroopRequest& Request);

	// Deletes the whole troop (leader, followers, wrecks, route) of the AI tank nearest Point, if one
	// is within Radius cm. Returns how many tanks were removed.
	static int32 RemoveTroopNear(UWorld* World, const FVector& Point, float Radius = 2500.f);

	// The AI tank nearest Point within Radius, or null. Server (or listen host) only - the AI
	// component does not exist on clients.
	static APawn* FindAITankNear(UWorld* World, const FVector& Point, float Radius = 2500.f);

	// The whole troop AnyMember belongs to: its leader first, then every tank keeping station on it.
	static TArray<APawn*> GetTroop(APawn* AnyMember);

	// Removes the whole troop of AnyMember, with its instructor route. Returns tanks removed.
	static int32 RemoveTroop(APawn* AnyMember);

	// Re-skills the whole troop of AnyMember (reaction, accuracy, spotting range). Returns tanks changed.
	static int32 SetTroopDifficulty(APawn* AnyMember, ETSAIDifficulty NewDifficulty);

	// Deletes every AI tank and every instructor route point. Returns how many tanks were removed.
	static int32 RemoveAllAI(UWorld* World);

private:
	UPROPERTY(VisibleAnywhere)
	TObjectPtr<USceneComponent> Root;

#if WITH_EDITORONLY_DATA
	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UArrowComponent> Arrow;
#endif

	UPROPERTY(Transient)
	TArray<TObjectPtr<APawn>> SpawnedTanksStorage;

	TArray<APawn*> SpawnedTanks;
};
