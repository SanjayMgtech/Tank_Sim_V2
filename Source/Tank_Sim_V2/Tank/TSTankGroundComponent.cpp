#include "Tank/TSTankGroundComponent.h"

#include "ChaosWheeledVehicleMovementComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Engine/OverlapResult.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "PhysicalMaterials/PhysicalMaterial.h"

const FTSGroundSurface* UTSGroundSurfaceSet::Find(const UPhysicalMaterial* Material) const
{
	return Material ? Surfaces.FindByPredicate([Material](const FTSGroundSurface& S) { return S.PhysicalMaterial == Material; }) : nullptr;
}

UTSTankGroundComponent::UTSTankGroundComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.TickGroup = TG_PrePhysics;
}

float UTSTankGroundComponent::ComputeRollingNewtons(float MassKg, float RollingResistance, float SpeedCmS)
{
	// Fades in over the first 0.3 m/s, so a standing tank is not pushed about.
	return MassKg * 9.81f * RollingResistance * FMath::Min(FMath::Abs(SpeedCmS) * 0.01f / 0.3f, 1.f);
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
		ReadPlants();
	}

	// The server simulates the tank; everyone else is shown the result.
	if (!Tank->HasAuthority() || !Hull->IsSimulatingPhysics() || DeltaTime <= 0.f)
	{
		return;
	}
	const FVector Forward = Tank->GetActorForwardVector();
	const float Speed = FVector::DotProduct(Hull->GetPhysicsLinearVelocity(), Forward);
	const float Resistance = RollingResistance + FMath::Min(PlantsUnderHull * ResistancePerPlant, MaxPlantResistance);
	ResistMovement(*Hull, Forward, ComputeRollingNewtons(Hull->GetMass(), Resistance, Speed), DeltaTime);
}

void UTSTankGroundComponent::ResistMovement(UPrimitiveComponent& Hull, const FVector& Forward, float Newtons, float DeltaTime)
{
	const float Speed = FVector::DotProduct(Hull.GetPhysicsLinearVelocity(), Forward);
	// Never more than half of what would stop the tank this frame: ground and water together must not push it backwards.
	const float Allowed = FMath::Min(Newtons, Hull.GetMass() * FMath::Abs(Speed) * 0.01f / DeltaTime * 0.5f);
	if (Allowed > 1.f)
	{
		// Unreal's unit of force is kg cm/s2.
		Hull.AddForce(Forward * (-FMath::Sign(Speed) * Allowed * 100.f));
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
