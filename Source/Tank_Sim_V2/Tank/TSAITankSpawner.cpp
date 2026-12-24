#include "Tank/TSAITankSpawner.h"

#include "Components/ArrowComponent.h"
#include "Core/TSGameMode.h"
#include "Engine/TargetPoint.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "TimerManager.h"
#include "Tank_Sim_V2.h"

ATSAITankSpawner::ATSAITankSpawner()
{
	PrimaryActorTick.bCanEverTick = false;
	bReplicates = false;

	Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	RootComponent = Root;

#if WITH_EDITORONLY_DATA
	Arrow = CreateEditorOnlyDefaultSubobject<UArrowComponent>(TEXT("Arrow"));
	if (Arrow)
	{
		Arrow->SetupAttachment(Root);
		Arrow->ArrowSize = 5.f;
		Arrow->ArrowColor = FColor::Red;
	}
#endif
}

void ATSAITankSpawner::BeginPlay()
{
	Super::BeginPlay();

	if (!HasAuthority())
	{
		return;
	}

	FTimerHandle Handle;
	GetWorldTimerManager().SetTimer(Handle, FTimerDelegate::CreateWeakLambda(this, [this]() { SpawnTroop(); }),
		FMath::Max(0.01f, SpawnDelaySeconds), false);
}

TArray<APawn*> ATSAITankSpawner::SpawnTroop()
{
	UTSTankAIComponent* Settings = NewObject<UTSTankAIComponent>(this);
	Settings->DetectionRange = DetectionRange;
	Settings->EngageRange = EngageRange;
	Settings->ReactionTimeSeconds = ReactionTimeSeconds;
	Settings->AimErrorDegrees = AimErrorDegrees;
	Settings->Difficulty = Difficulty;

	TArray<AActor*> Points;
	for (AActor* P : PatrolPoints)
	{
		Points.Add(P);
	}

	SpawnedTanks = SpawnAITroop(GetWorld(), TankClass, GetActorTransform(), TankCount, Formation, FormationSpacing,
		Team, Points, bLoopPatrol, Settings);
	SpawnedTanksStorage.Reset();
	for (APawn* Tank : SpawnedTanks)
	{
		SpawnedTanksStorage.Add(Tank);
	}
	return SpawnedTanks;
}

TSubclassOf<APawn> ATSAITankSpawner::ResolveAITankClass(const FString& ShortName)
{
	static const TCHAR* Root = TEXT("/Game/YI_TankCollection/Blueprint/");
	const FString Key = ShortName.TrimStartAndEnd().ToLower().Replace(TEXT("-"), TEXT(""));
	FString Path;
	if (Key.IsEmpty() || Key == TEXT("t90"))       { Path = TEXT("Tank_T90/Controller/BP_T90_Controller_Chaos.BP_T90_Controller_Chaos_C"); }
	else if (Key == TEXT("t72"))                   { Path = TEXT("Tank_T72/Controller/BP_T72_Controller_Chaos.BP_T72_Controller_Chaos_C"); }
	else if (Key == TEXT("leopard2a7") || Key == TEXT("leopard")) { Path = TEXT("Tank_Leopard2A7/Controller/BP_Leopard2A7_Controller_Chaos.BP_Leopard2A7_Controller_Chaos_C"); }
	else if (Key == TEXT("m1a2") || Key == TEXT("abrams")) { Path = TEXT("Tank_M1A2/Controller/BP_M1A2_Controller_Chaos.BP_M1A2_Controller_Chaos_C"); }
	else if (Key == TEXT("merkava"))               { Path = TEXT("Tank_Merkava/Controller/BP_Merkava_Controller_Chaos.BP_Merkava_Controller_Chaos_C"); }
	else if (Key == TEXT("proxy"))                 { Path = TEXT("Tank_Proxy/Controller/BP_Proxy_Controller_Chaos.BP_Proxy_Controller_Chaos_C"); }
	else if (Key == TEXT("vk1602") || Key == TEXT("vk")) { Path = TEXT("WW2_VK1602Leopard/Controller/BP_VK1602Leopard_Controller_Chaos.BP_VK1602Leopard_Controller_Chaos_C"); }
	else
	{
		return nullptr;
	}
	TSubclassOf<APawn> Class = TSoftClassPtr<APawn>(FSoftObjectPath(FString(Root) + Path)).LoadSynchronous();
	if (!Class)
	{
		UE_LOG(LogTankSim, Error, TEXT("[TankAI] could not load tank class '%s%s'."), Root, *Path);
	}
	return Class;
}

TArray<APawn*> ATSAITankSpawner::SpawnAITroop(UWorld* World, TSubclassOf<APawn> InTankClass, const FTransform& Origin,
	int32 Count, ETSAIFormation InFormation, float Spacing, ETSTeamId InTeam,
	const TArray<AActor*>& InPatrolPoints, bool bInLoopPatrol, const UTSTankAIComponent* Settings)
{
	TArray<APawn*> Result;
	if (!World || World->GetNetMode() == NM_Client)
	{
		return Result;
	}

	if (!InTankClass)
	{
		InTankClass = ResolveAITankClass(FString());
	}
	if (!InTankClass)
	{
		if (const ATSGameMode* GM = World->GetAuthGameMode<ATSGameMode>())
		{
			InTankClass = GM->GetTankClassForTeam(ETSTeamId::TeamA);
		}
	}
	if (!InTankClass)
	{
		UE_LOG(LogTankSim, Error, TEXT("[TankAI] no tank class to spawn - set TankClass on the spawner, or a tank class on the GameMode."));
		return Result;
	}

	APawn* Leader = nullptr;
	for (int32 i = 0; i < FMath::Max(1, Count); ++i)
	{
		const FVector Wanted = (i == 0)
			? Origin.GetLocation()
			: UTSTankAIComponent::ComputeFormationSlot(Origin, InFormation, i, Spacing);

		// Put the tank on the ground under its slot, whatever the slot's height.
		FVector SpawnLocation = Wanted;
		FHitResult Hit;
		FCollisionQueryParams Params(SCENE_QUERY_STAT(TSAISpawnGround), false);
		// From high above (the landscape rises to ~70 m), on the Visibility channel, which ignores the
		// invisible WorldStatic ProceduralFoliageVolume that covers WarZone.
		if (World->LineTraceSingleByChannel(Hit, Wanted + FVector(0, 0, 20000), Wanted - FVector(0, 0, 50000), ECC_Visibility, Params))
		{
			SpawnLocation = Hit.ImpactPoint + FVector(0, 0, 150);
		}

		FActorSpawnParameters SpawnParams;
		SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AdjustIfPossibleButAlwaysSpawn;
		SpawnParams.bDeferConstruction = true;

		const FTransform SpawnTransform(FRotator(0.f, Origin.Rotator().Yaw, 0.f), SpawnLocation);
		APawn* Tank = World->SpawnActor<APawn>(InTankClass, SpawnTransform, SpawnParams);
		if (!Tank)
		{
			UE_LOG(LogTankSim, Error, TEXT("[TankAI] spawning tank %d of class %s failed."), i, *GetNameSafe(InTankClass));
			continue;
		}

		// The component goes on before BeginPlay so it starts thinking with the tank.
		UTSTankAIComponent* AI = NewObject<UTSTankAIComponent>(Tank, TEXT("TankAI"));
		if (Settings)
		{
			AI->DetectionRange = Settings->DetectionRange;
			AI->EngageRange = Settings->EngageRange;
			AI->ReactionTimeSeconds = Settings->ReactionTimeSeconds;
			AI->AimErrorDegrees = Settings->AimErrorDegrees;
			AI->Difficulty = Settings->Difficulty;	// a preset (not Custom) overrides the four above at BeginPlay
		}
		AI->Team = InTeam;
		AI->Formation = InFormation;
		AI->FormationSpacing = Spacing;
		if (i == 0)
		{
			AI->PatrolPoints.Append(InPatrolPoints);
			AI->bLoopPatrol = bInLoopPatrol;
		}
		else
		{
			AI->FormationLeader = Leader;
			AI->FormationSlot = i;
		}
		Tank->AddInstanceComponent(AI);
		AI->RegisterComponent();

		Tank->FinishSpawning(SpawnTransform);

		if (i == 0)
		{
			Leader = Tank;
		}
		Result.Add(Tank);
	}

	UE_LOG(LogTankSim, Log, TEXT("[TankAI] spawned a troop of %d %s in %s at %s (side %s)."), Result.Num(),
		*GetNameSafe(InTankClass), *UTSTankAIComponent::FormationToString(InFormation),
		*Origin.GetLocation().ToCompactString(), InTeam == ETSTeamId::None ? TEXT("OPFOR") : *UTSTypeUtils::TeamIdToString(InTeam));
	return Result;
}

// ---------------------------------------------------------------------------------------------------
// Instructor placement
// ---------------------------------------------------------------------------------------------------

const FName ATSAITankSpawner::HostRouteTag(TEXT("TSHostAIRoute"));

TArray<APawn*> ATSAITankSpawner::SpawnHostTroop(UWorld* World, const FTSHostAITroopRequest& Request)
{
	TArray<APawn*> Result;
	if (!World || World->GetNetMode() == NM_Client)
	{
		return Result;
	}

	const TSubclassOf<APawn> TankClass = ResolveAITankClass(Request.Tank);
	if (!TankClass)
	{
		UE_LOG(LogTankSim, Warning, TEXT("[TankAI] instructor troop: unknown tank %s."), *Request.Tank);
		return Result;
	}

	// The route loops through the start point too, so the troop drives a closed circuit and keeps
	// moving until it detects an enemy (Engage/Search take over, then it returns to the circuit).
	TArray<AActor*> RoutePoints;
	if (Request.Route.Num() > 0)
	{
		TArray<FVector> Points;
		Points.Add(Request.Start);
		Points.Append(Request.Route);
		for (const FVector& Point : Points)
		{
			FActorSpawnParameters Params;
			Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			if (ATargetPoint* Marker = World->SpawnActor<ATargetPoint>(ATargetPoint::StaticClass(), FTransform(Point), Params))
			{
				Marker->Tags.Add(HostRouteTag);
				RoutePoints.Add(Marker);
			}
		}
	}

	float Yaw = Request.Yaw;
	if (Request.Route.Num() > 0)
	{
		const FVector ToFirst = Request.Route[0] - Request.Start;
		if (!FVector(ToFirst.X, ToFirst.Y, 0.f).IsNearlyZero())
		{
			Yaw = ToFirst.Rotation().Yaw;
		}
	}

	UTSTankAIComponent* Settings = NewObject<UTSTankAIComponent>(GetTransientPackage());
	Settings->Difficulty = Request.Difficulty;

	Result = SpawnAITroop(World, TankClass, FTransform(FRotator(0.f, Yaw, 0.f), Request.Start),
		FMath::Clamp(Request.Count, 1, 12), Request.Formation, 1500.f, Request.Team, RoutePoints, true, Settings);

	if (Result.Num() == 0)
	{
		for (AActor* Marker : RoutePoints)
		{
			Marker->Destroy();
		}
	}
	UE_LOG(LogTankSim, Log, TEXT("[TankAI] instructor placed %d tank(s) with a %d-point looping route."),
		Result.Num(), RoutePoints.Num());
	return Result;
}

namespace TSHostAIPlacement
{
	void DestroyTroopTanks(const TArray<APawn*>& Tanks)
	{
		for (APawn* Tank : Tanks)
		{
			if (const UTSTankAIComponent* AI = Tank->FindComponentByClass<UTSTankAIComponent>())
			{
				for (AActor* Point : AI->PatrolPoints)
				{
					if (IsValid(Point) && Point->ActorHasTag(ATSAITankSpawner::HostRouteTag))
					{
						Point->Destroy();
					}
				}
			}
		}
		for (APawn* Tank : Tanks)
		{
			Tank->Destroy();
		}
	}
}

APawn* ATSAITankSpawner::FindAITankNear(UWorld* World, const FVector& Point, float Radius)
{
	if (!World || World->GetNetMode() == NM_Client)
	{
		return nullptr;
	}

	APawn* Nearest = nullptr;
	float NearestDistSq = FMath::Square(Radius);
	for (TActorIterator<APawn> It(World); It; ++It)
	{
		if (It->FindComponentByClass<UTSTankAIComponent>())
		{
			const float DistSq = FVector::DistSquared(It->GetActorLocation(), Point);
			if (DistSq <= NearestDistSq)
			{
				NearestDistSq = DistSq;
				Nearest = *It;
			}
		}
	}
	return Nearest;
}

TArray<APawn*> ATSAITankSpawner::GetTroop(APawn* AnyMember)
{
	TArray<APawn*> Troop;
	const UTSTankAIComponent* MemberAI = AnyMember ? AnyMember->FindComponentByClass<UTSTankAIComponent>() : nullptr;
	if (!MemberAI)
	{
		return Troop;
	}

	// The troop is the leader plus every tank keeping station on it.
	AActor* Leader = IsValid(MemberAI->FormationLeader) ? MemberAI->FormationLeader.Get() : AnyMember;
	if (APawn* LeaderPawn = Cast<APawn>(Leader))
	{
		Troop.Add(LeaderPawn);
	}
	for (TActorIterator<APawn> It(AnyMember->GetWorld()); It; ++It)
	{
		const UTSTankAIComponent* AI = It->FindComponentByClass<UTSTankAIComponent>();
		if (AI && AI->FormationLeader == Leader)
		{
			Troop.AddUnique(*It);
		}
	}
	Troop.AddUnique(AnyMember);
	return Troop;
}

int32 ATSAITankSpawner::RemoveTroop(APawn* AnyMember)
{
	if (!AnyMember || AnyMember->GetNetMode() == NM_Client)
	{
		return 0;
	}
	const TArray<APawn*> Troop = GetTroop(AnyMember);
	TSHostAIPlacement::DestroyTroopTanks(Troop);
	UE_LOG(LogTankSim, Log, TEXT("[TankAI] instructor removed a troop of %d tank(s)."), Troop.Num());
	return Troop.Num();
}

int32 ATSAITankSpawner::RemoveTroopNear(UWorld* World, const FVector& Point, float Radius)
{
	return RemoveTroop(FindAITankNear(World, Point, Radius));
}

int32 ATSAITankSpawner::SetTroopDifficulty(APawn* AnyMember, ETSAIDifficulty NewDifficulty)
{
	if (!AnyMember || AnyMember->GetNetMode() == NM_Client)
	{
		return 0;
	}
	const TArray<APawn*> Troop = GetTroop(AnyMember);
	for (APawn* Tank : Troop)
	{
		if (UTSTankAIComponent* AI = Tank->FindComponentByClass<UTSTankAIComponent>())
		{
			AI->ApplyDifficulty(NewDifficulty);
		}
	}
	UE_LOG(LogTankSim, Log, TEXT("[TankAI] instructor set a troop of %d tank(s) to %s."), Troop.Num(),
		*UEnum::GetDisplayValueAsText(NewDifficulty).ToString());
	return Troop.Num();
}

int32 ATSAITankSpawner::RemoveAllAI(UWorld* World)
{
	if (!World || World->GetNetMode() == NM_Client)
	{
		return 0;
	}

	TArray<APawn*> Tanks;
	for (TActorIterator<APawn> It(World); It; ++It)
	{
		if (It->FindComponentByClass<UTSTankAIComponent>())
		{
			Tanks.Add(*It);
		}
	}
	TSHostAIPlacement::DestroyTroopTanks(Tanks);

	// Route points left behind by a troop whose tanks are already gone.
	for (TActorIterator<ATargetPoint> It(World); It; ++It)
	{
		if (It->ActorHasTag(HostRouteTag))
		{
			It->Destroy();
		}
	}
	UE_LOG(LogTankSim, Log, TEXT("[TankAI] instructor removed all AI: %d tank(s)."), Tanks.Num());
	return Tanks.Num();
}
