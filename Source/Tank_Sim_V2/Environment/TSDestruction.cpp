#include "Environment/TSDestruction.h"

#include "Components/InstancedStaticMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "DrawDebugHelpers.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Field/FieldSystemObjects.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/ProjectileMovementComponent.h"
#include "GeometryCollection/GeometryCollectionActor.h"
#include "GeometryCollection/GeometryCollectionComponent.h"
#include "GeometryCollection/GeometryCollectionObject.h"
#include "HAL/IConsoleManager.h"
#include "Net/UnrealNetwork.h"
#include "Player/TSTankPlayerController.h"
#include "Tank_Sim_V2.h"
#include "TimerManager.h"

void UTSDestructionSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	if (InWorld.IsGameWorld())
	{
		SpawnedHandle = InWorld.AddOnActorSpawnedHandler(
			FOnActorSpawned::FDelegate::CreateUObject(this, &UTSDestructionSubsystem::HandleActorSpawned));
		if (InWorld.GetNetMode() != NM_Client)
		{
			Replicator = InWorld.SpawnActor<ATSDestructionReplicator>();
		}
	}
}

void UTSDestructionSubsystem::Deinitialize()
{
	if (SpawnedHandle.IsValid() && GetWorld())
	{
		GetWorld()->RemoveOnActorSpawnedHandler(SpawnedHandle);
	}
	SpawnedHandle.Reset();
	Super::Deinitialize();
}

void UTSDestructionSubsystem::HandleActorSpawned(AActor* Spawned)
{
	const UClass* ShellClass = GetDefault<UTSDestructionSettings>()->ShellClass.Get();
	UProjectileMovementComponent* Move = (ShellClass && Spawned && Spawned->IsA(ShellClass))
		? Spawned->FindComponentByClass<UProjectileMovementComponent>() : nullptr;
	if (Move)
	{
		Move->OnProjectileStop.AddUniqueDynamic(this, &UTSDestructionSubsystem::HandleShellStop);
		Move->OnProjectileBounce.AddUniqueDynamic(this, &UTSDestructionSubsystem::HandleShellBounce);
	}
}

void UTSDestructionSubsystem::HandleShellBounce(const FHitResult& Hit, const FVector& ImpactVelocity)
{
	HandleShellStop(Hit);
}

void UTSDestructionSubsystem::HandleShellStop(const FHitResult& Hit)
{
	FTSBuildingHit Report;
	Report.Point = Hit.ImpactPoint;
	// The trace runs along the shell's flight, so it is also the direction the debris is thrown.
	Report.Direction = (Hit.TraceEnd - Hit.TraceStart).GetSafeNormal();

	const int32 Already = Broken.IndexOfByKey(Cast<UGeometryCollectionComponent>(Hit.GetComponent()));
	const UStaticMeshComponent* MeshComp = Cast<UStaticMeshComponent>(Hit.GetComponent());
	if (Already != INDEX_NONE)
	{
		Report.Mesh = BrokenAt[Already].Mesh;
		Report.Building = BrokenAt[Already].Building;
	}
	else if (MeshComp && MeshComp->GetStaticMesh()
		&& GetDefault<UTSDestructionSettings>()->Buildings.Contains(TSoftObjectPtr<UStaticMesh>(MeshComp->GetStaticMesh())))
	{
		FTransform Transform = MeshComp->GetComponentTransform();
		const UInstancedStaticMeshComponent* Instances = Cast<UInstancedStaticMeshComponent>(MeshComp);
		if (Instances && !Instances->GetInstanceTransform(Hit.Item, Transform, /*bWorldSpace*/ true))
		{
			return;
		}
		Report.Mesh = MeshComp->GetStaticMesh();
		Report.Building = Transform.GetLocation();
	}
	else
	{
		return;
	}

	if (GetWorld()->GetNetMode() != NM_Client)
	{
		ReportHit(Report);
	}
	else if (ATSTankPlayerController* PC = Cast<ATSTankPlayerController>(GetWorld()->GetFirstPlayerController()))
	{
		PC->ServerReportBuildingHit(Report);
	}
}

void UTSDestructionSubsystem::ReportHit(const FTSBuildingHit& Hit)
{
	if (Replicator && Hit.Mesh && GetDefault<UTSDestructionSettings>()->Buildings.Contains(TSoftObjectPtr<UStaticMesh>(Hit.Mesh.Get())))
	{
		Replicator->Add(Hit);
	}
}

void UTSDestructionSubsystem::ApplyHit(const FTSBuildingHit& Hit)
{
	UGeometryCollectionComponent* Fractured = FindOrSwap(Hit);
	if (!Fractured)
	{
		return;
	}
	// A strain applied before the new physics body exists is lost.
	FTimerHandle Handle;
	GetWorld()->GetTimerManager().SetTimer(Handle, FTimerDelegate::CreateWeakLambda(Fractured,
		[this, Fractured, Point = FVector(Hit.Point), Direction = FVector(Hit.Direction)] { Break(Fractured, Point, Direction); }), 0.05f, false);
}

UGeometryCollectionComponent* UTSDestructionSubsystem::FindOrSwap(const FTSBuildingHit& Hit)
{
	// Network rounding moves the reported position by under a centimetre or so.
	constexpr float SameBuildingCm = 20.f;
	for (int32 Index = 0; Index < BrokenAt.Num(); ++Index)
	{
		if (BrokenAt[Index].Mesh == Hit.Mesh && FVector::DistSquared(BrokenAt[Index].Building, Hit.Building) < FMath::Square(SameBuildingCm))
		{
			return Broken[Index];
		}
	}

	const TSoftObjectPtr<UGeometryCollection>* Found = Hit.Mesh
		? GetDefault<UTSDestructionSettings>()->Buildings.Find(TSoftObjectPtr<UStaticMesh>(Hit.Mesh.Get())) : nullptr;
	UGeometryCollection* Collection = Found ? Found->LoadSynchronous() : nullptr;
	if (!Collection)
	{
		return nullptr;
	}

	// This machine's copy of the building: a foliage instance, or a placed static mesh.
	UStaticMeshComponent* MeshComp = nullptr;
	int32 Instance = INDEX_NONE;
	FTransform Transform;
	for (TActorIterator<AActor> It(GetWorld()); It && !MeshComp; ++It)
	{
		It->ForEachComponent<UStaticMeshComponent>(false, [&](UStaticMeshComponent* Comp)
		{
			if (MeshComp || Comp->GetStaticMesh() != Hit.Mesh)
			{
				return;
			}
			if (const UInstancedStaticMeshComponent* Instances = Cast<UInstancedStaticMeshComponent>(Comp))
			{
				for (int32 Index = 0; Index < Instances->GetInstanceCount(); ++Index)
				{
					FTransform Candidate;
					Instances->GetInstanceTransform(Index, Candidate, true);
					if (FVector::DistSquared(Candidate.GetLocation(), Hit.Building) < FMath::Square(SameBuildingCm))
					{
						MeshComp = Comp;
						Instance = Index;
						Transform = Candidate;
						return;
					}
				}
			}
			else if (FVector::DistSquared(Comp->GetComponentLocation(), Hit.Building) < FMath::Square(SameBuildingCm))
			{
				MeshComp = Comp;
				Transform = Comp->GetComponentTransform();
			}
		});
	}
	if (!MeshComp)
	{
		UE_LOG(LogTankSim, Warning, TEXT("Destruction: no %s at %s on this machine"), *GetNameSafe(Hit.Mesh.Get()), *Hit.Building.ToCompactString());
		return nullptr;
	}

	AGeometryCollectionActor* Actor = GetWorld()->SpawnActorDeferred<AGeometryCollectionActor>(AGeometryCollectionActor::StaticClass(), Transform);
	if (!Actor)
	{
		return nullptr;
	}
	UGeometryCollectionComponent* Fractured = Actor->GetGeometryCollectionComponent();
	Fractured->SetRestCollection(Collection);
	Actor->FinishSpawning(Transform);

	const FBox Bounds = Hit.Mesh->GetBoundingBox().TransformBy(Transform);
	const float AnchorTop = Bounds.Min.Z + GetDefault<UTSDestructionSettings>()->AnchorHeightCm;
	Fractured->SetAnchoredByBox(FBox(Bounds.Min, FVector(Bounds.Max.X, Bounds.Max.Y, AnchorTop)), true);

	if (UInstancedStaticMeshComponent* Instances = Cast<UInstancedStaticMeshComponent>(MeshComp))
	{
		Instances->RemoveInstance(Instance);
	}
	else
	{
		MeshComp->SetVisibility(false);
		MeshComp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	}
	Broken.Add(Fractured);
	BrokenAt.Add(Hit);
	UE_LOG(LogTankSim, Log, TEXT("Destruction: %s hit at %s"), *GetNameSafe(Collection), *Hit.Point.ToCompactString());
	return Fractured;
}

ATSDestructionReplicator::ATSDestructionReplicator()
{
	bReplicates = true;
	bAlwaysRelevant = true;
}

void ATSDestructionReplicator::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(ATSDestructionReplicator, Hits);
}

void ATSDestructionReplicator::Add(const FTSBuildingHit& Hit)
{
	Hits.Add(Hit);
	ForceNetUpdate();
	OnRep_Hits();
}

void ATSDestructionReplicator::OnRep_Hits()
{
	if (UTSDestructionSubsystem* Destruction = GetWorld()->GetSubsystem<UTSDestructionSubsystem>())
	{
		while (NumApplied < Hits.Num())
		{
			Destruction->ApplyHit(Hits[NumApplied++]);
		}
	}
}

void UTSDestructionSubsystem::Break(UGeometryCollectionComponent* Fractured, FVector Point, FVector Direction)
{
	const UTSDestructionSettings* Settings = GetDefault<UTSDestructionSettings>();

	URadialFalloff* Strain = NewObject<URadialFalloff>(this);
	Strain->SetRadialFalloff(Settings->Strain, 0.f, 1.f, 0.f, Settings->BreakRadiusCm, Point, EFieldFalloffType::Field_FallOff_None);
	Fractured->ApplyPhysicsField(true, EGeometryCollectionPhysicsTypeEnum::Chaos_ExternalClusterStrain, nullptr, Strain);

	Fractured->AddRadialImpulse(Point - Direction * 50.f, Settings->BreakRadiusCm, Settings->DebrisSpeed,
		ERadialImpulseFalloff::RIF_Linear, /*bVelChange*/ true);
}

// TSFindBuildings: a red line above each of the nearest buildings that can break, for 30 seconds.
static FAutoConsoleCommandWithWorld GTSFindBuildingsCommand(
	TEXT("TSFindBuildings"),
	TEXT("Marks the 5 nearest buildings that a main gun shell can break."),
	FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* World)
	{
		const APlayerController* PC = World ? World->GetFirstPlayerController() : nullptr;
		if (!PC)
		{
			return;
		}
		FVector View;
		FRotator Rotation;
		PC->GetPlayerViewPoint(View, Rotation);

		const UTSDestructionSettings* Settings = GetDefault<UTSDestructionSettings>();
		TArray<FVector> Places;
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			It->ForEachComponent<UInstancedStaticMeshComponent>(false, [&](const UInstancedStaticMeshComponent* Comp)
			{
				if (!Settings->Buildings.Contains(TSoftObjectPtr<UStaticMesh>(Comp->GetStaticMesh())))
				{
					return;
				}
				for (int32 Index = 0; Index < Comp->GetInstanceCount(); ++Index)
				{
					FTransform Transform;
					Comp->GetInstanceTransform(Index, Transform, true);
					Places.Add(Transform.GetLocation());
				}
			});
		}
		Places.Sort([&](const FVector& A, const FVector& B) { return FVector::DistSquared(A, View) < FVector::DistSquared(B, View); });
		for (int32 Index = 0; Index < FMath::Min(5, Places.Num()); ++Index)
		{
			DrawDebugLine(World, Places[Index], Places[Index] + FVector(0, 0, 3000), FColor::Red, false, 30.f, 0, 20.f);
		}
		UE_LOG(LogTankSim, Log, TEXT("TSFindBuildings: %d breakable buildings; nearest is %.0f m away"),
			Places.Num(), Places.Num() ? FVector::Dist(Places[0], View) / 100.f : 0.f);
	}));
