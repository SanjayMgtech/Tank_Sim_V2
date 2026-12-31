#include "Tank/TSTankGroundComponent.h"

#include "ChaosWheeledVehicleMovementComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Engine/OverlapResult.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "PhysicalMaterials/PhysicalMaterial.h"

const FName UTSTankGroundComponent::WaterTag(TEXT("TSWater"));

const FTSGroundSurface* UTSGroundSurfaceSet::Find(const UPhysicalMaterial* Material) const
{
	return Material ? Surfaces.FindByPredicate([Material](const FTSGroundSurface& S) { return S.PhysicalMaterial == Material; }) : nullptr;
}

UTSTankGroundComponent::UTSTankGroundComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.TickGroup = TG_PrePhysics;
}

float UTSTankGroundComponent::ComputeResistanceNewtons(float MassKg, float RollingResistance, float SpeedCmS, float WaterDepthCm,
	float DragCoefficient, float HullWidthCm, float HullHeightCm)
{
	const float Speed = FMath::Abs(SpeedCmS) * 0.01f;
	// Fades in over the first 0.3 m/s, so a standing tank is not pushed about.
	const float Rolling = MassKg * 9.81f * RollingResistance * FMath::Min(Speed / 0.3f, 1.f);
	const float WetArea = HullWidthCm * FMath::Clamp(WaterDepthCm, 0.f, HullHeightCm) * 0.0001f;
	return Rolling + 0.5f * 1000.f * DragCoefficient * WetArea * Speed * Speed;
}

void UTSTankGroundComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);

	AActor* Tank = GetOwner();
	const UChaosWheeledVehicleMovementComponent* Move = Tank ? Tank->FindComponentByClass<UChaosWheeledVehicleMovementComponent>() : nullptr;
	UPrimitiveComponent* Hull = Tank ? Cast<UPrimitiveComponent>(Tank->GetRootComponent()) : nullptr;
	if (!Move || !Hull)
	{
		return;
	}

	ReadGround(*Move);
	CheckCountdown -= DeltaTime;
	if (CheckCountdown <= 0.f)
	{
		CheckCountdown = 0.1f;
		ReadWater();
		ReadPlants();
	}

	// The server simulates the tank; everyone else is shown the result.
	if (!Tank->HasAuthority() || !Hull->IsSimulatingPhysics() || DeltaTime <= 0.f)
	{
		return;
	}
	const FVector Forward = Tank->GetActorForwardVector();
	const float Speed = FVector::DotProduct(Hull->GetPhysicsLinearVelocity(), Forward);
	const float Mass = Hull->GetMass();
	float Newtons = ComputeResistanceNewtons(Mass, RollingResistance + FMath::Min(PlantsUnderHull * ResistancePerPlant, MaxPlantResistance), Speed, WaterDepthCm, WaterDragCoefficient, HullWidthCm, HullHeightCm);
	// Never more than would stop the tank this frame, or it would push it backwards.
	Newtons = FMath::Min(Newtons, Mass * FMath::Abs(Speed) * 0.01f / DeltaTime * 0.5f);
	if (Newtons > 1.f)
	{
		// Unreal's unit of force is kg cm/s2.
		Hull->AddForce(Forward * (-FMath::Sign(Speed) * Newtons * 100.f));
	}
}

void UTSTankGroundComponent::ReadGround(const UChaosWheeledVehicleMovementComponent& Move)
{
	float Resistance = 0.f;
	float Grip = 0.f;
	int32 InContact = 0;
	TMap<FName, int32, TInlineSetAllocator<8>> Votes;
	const int32 NumWheels = Move.GetNumWheels();
	for (int32 Index = 0; Index < NumWheels; ++Index)
	{
		const FWheelStatus& Wheel = Move.GetWheelState(Index);
		if (!Wheel.bIsValid || !Wheel.bInContact)
		{
			continue;
		}
		++InContact;
		const FTSGroundSurface* Surface = SurfaceSet ? SurfaceSet->Find(Wheel.PhysMaterial.Get()) : nullptr;
		Resistance += Surface ? Surface->RollingResistance : 0.f;
		Grip += Surface ? Surface->TurnGrip : 1.f;
		if (Surface)
		{
			++Votes.FindOrAdd(Surface->Name);
		}
	}

	RollingResistance = NumWheels > 0 ? Resistance / NumWheels : 0.f;
	TurnGrip = InContact > 0 ? Grip / InContact : 1.f;
	SurfaceName = NAME_None;
	int32 Most = 0;
	for (const TPair<FName, int32>& Vote : Votes)
	{
		if (Vote.Value > Most)
		{
			Most = Vote.Value;
			SurfaceName = Vote.Key;
		}
	}
}

void UTSTankGroundComponent::ReadWater()
{
	WaterDepthCm = 0.f;
	const AActor* Tank = GetOwner();
	const UPrimitiveComponent* Hull = Cast<UPrimitiveComponent>(Tank->GetRootComponent());
	const UWorld* World = GetWorld();

	FCollisionQueryParams Params(SCENE_QUERY_STAT(TSTankGroundWater), false, Tank);
	TArray<AActor*> Attached;
	Tank->GetAttachedActors(Attached, true, true);
	Params.AddIgnoredActors(Attached);

	// The tracks' underside is the bottom of the hull bounds; two probes, bow and stern, so a tank half in is half held.
	const FBoxSphereBounds Local = Hull->CalcLocalBounds();
	for (const float End : {0.6f, -0.6f})
	{
		const FVector Track = Hull->GetComponentTransform().TransformPosition(Local.Origin + FVector(Local.BoxExtent.X * End, 0.f, -Local.BoxExtent.Z));
		FHitResult Hit;
		if (World->LineTraceSingleByChannel(Hit, Track + FVector(0.f, 0.f, 1500.f), Track - FVector(0.f, 0.f, 50.f), ECC_Visibility, Params)
			&& Hit.GetActor() && Hit.GetActor()->ActorHasTag(WaterTag))
		{
			WaterDepthCm += FMath::Max(Hit.ImpactPoint.Z - Track.Z, 0.f) * 0.5f;
		}
	}
}

void UTSTankGroundComponent::ReadPlants()
{
	PlantsUnderHull = 0;
	const UPrimitiveComponent* Hull = Cast<UPrimitiveComponent>(GetOwner()->GetRootComponent());
	const FBoxSphereBounds Local = Hull->CalcLocalBounds();
	const FTransform& HullXf = Hull->GetComponentTransform();
	FCollisionQueryParams Params(SCENE_QUERY_STAT(TSTankGroundPlants), false, GetOwner());

	// Bushes and small trees are foliage instances that only OVERLAP: the tank drives over them. Whatever blocks it
	// (big trees, boulders) is left to the physics.
	TArray<FOverlapResult> Hits;
	GetWorld()->OverlapMultiByObjectType(Hits, HullXf.TransformPosition(Local.Origin), HullXf.GetRotation(),
		FCollisionObjectQueryParams(ECC_WorldDynamic), FCollisionShape::MakeBox(FVector(Local.BoxExtent.X * 0.8f, HullWidthCm * 0.5f, Local.BoxExtent.Z)), Params);
	for (const FOverlapResult& Hit : Hits)
	{
		const UInstancedStaticMeshComponent* Plants = Cast<UInstancedStaticMeshComponent>(Hit.GetComponent());
		PlantsUnderHull += Plants && Plants->GetCollisionEnabled() == ECollisionEnabled::QueryOnly ? 1 : 0;
	}
}
