#include "Tank/TSTankWaterComponent.h"

#include "Misc/App.h"
#include "Components/PrimitiveComponent.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "UObject/UnrealType.h"

DEFINE_LOG_CATEGORY_STATIC(LogTSTankWater, Log, All);

namespace
{
	// UIWS is an optional, gitignored plugin, so it is named here and never linked.
	const TCHAR* UIWSWaterBodyClassPath = TEXT("/Script/UIWS.UIWSWaterBody");
	const FName UIWSSplashFunctionName(TEXT("SplashAtlocation"));
}

UTSTankWaterComponent::UTSTankWaterComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = true;
}

void UTSTankWaterComponent::BeginPlay()
{
	Super::BeginPlay();

	WaterBodyClass = FindObject<UClass>(nullptr, UIWSWaterBodyClassPath);
	if (!WaterBodyClass)
	{
		UE_LOG(LogTSTankWater, Log, TEXT("%s: UIWS plugin not loaded - tank water effects disabled."), *GetNameSafe(GetOwner()));
		SetComponentTickEnabled(false);
		return;
	}

	SplashFunction = WaterBodyClass->FindFunctionByName(UIWSSplashFunctionName);
	if (!SplashFunction)
	{
		UE_LOG(LogTSTankWater, Warning, TEXT("UIWSWaterBody has no %s - splashes disabled, the speed cap still works."),
			*UIWSSplashFunctionName.ToString());
	}

	// The speed cap lives in the Blueprint (ThrottleControl reads it), so it is reached by name.
	if (const FNumericProperty* Prop = FindFProperty<FNumericProperty>(GetOwner()->GetClass(), MaxSpeedVariableName))
	{
		BaseMaxSpeed = Prop->GetFloatingPointPropertyValue(Prop->ContainerPtrToValuePtr<void>(GetOwner()));
		bHaveBaseMaxSpeed = true;
	}
	else
	{
		UE_LOG(LogTSTankWater, Warning, TEXT("%s has no numeric variable '%s' - the tank will not slow down in water."),
			*GetNameSafe(GetOwner()), *MaxSpeedVariableName.ToString());
	}

	SetComponentTickInterval(CheckInterval);
}

void UTSTankWaterComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	ApplySpeedCap(false);
	Super::EndPlay(EndPlayReason);
}

void UTSTankWaterComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);

	TArray<FProbeHit> Hits;
	ProbeWater(Hits);
	SetInWater(Hits.Num() > 0);

	SplashCooldown -= DeltaTime;
	// UIWS uses the spawned effect without a null check, and nothing spawns under -nullrhi.
	if (Hits.Num() == 0 || !SplashFunction || SplashCooldown > 0.f || !FApp::CanEverRender())
	{
		return;
	}

	const FVector Velocity = GetOwner()->GetVelocity();
	const float Speed = Velocity.Size2D();
	if (Speed < MinSplashSpeed)
	{
		return;
	}

	SplashCooldown = FMath::FRandRange(SplashIntervalRange.X, FMath::Max(SplashIntervalRange.X, SplashIntervalRange.Y));
	const float SpeedAlpha = FMath::Clamp((Speed - MinSplashSpeed) / FMath::Max(1.f, FullSplashSpeed - MinSplashSpeed), 0.15f, 1.f);

	// UIWS's own overlap splash flips Z so the spray goes up; do the same.
	const FVector SplashVelocity(Velocity.X, Velocity.Y, FMath::Abs(Velocity.Z) + Speed * 0.25f);
	for (const FProbeHit& Hit : Hits)
	{
		const float Strength = SpeedAlpha * SplashStrengthScale * (Hit.bLeading ? 1.f : TrailingSplashFraction);
		if (Strength > 0.f && Hit.WaterBody.IsValid())
		{
			Splash(Hit.WaterBody.Get(), Hit.Location, SplashVelocity, Strength);
		}
	}
}

void UTSTankWaterComponent::ProbeWater(TArray<FProbeHit>& OutHits) const
{
	AActor* Owner = GetOwner();
	const UPrimitiveComponent* Hull = Cast<UPrimitiveComponent>(Owner->GetRootComponent());
	UWorld* World = GetWorld();
	if (!Hull || !World)
	{
		return;
	}

	// Four probes at the track corners, in the hull's own frame so they turn with it.
	const FBoxSphereBounds Local = Hull->CalcLocalBounds();
	const FTransform& HullXf = Hull->GetComponentTransform();
	const FVector Ext = Local.BoxExtent;
	const float ForwardSpeed = FVector::DotProduct(Owner->GetVelocity(), Owner->GetActorForwardVector());
	const float LeadingSign = ForwardSpeed >= 0.f ? 1.f : -1.f;

	FCollisionQueryParams Params(SCENE_QUERY_STAT(TSTankWaterProbe), false, Owner);
	TArray<AActor*> Attached;
	Owner->GetAttachedActors(Attached, true, true);
	Params.AddIgnoredActors(Attached);

	for (const float XSign : {1.f, -1.f})
	{
		for (const float YSign : {1.f, -1.f})
		{
			const FVector LocalPoint = Local.Origin + FVector(XSign * Ext.X * ProbeFootprint, YSign * Ext.Y * ProbeFootprint, 0.f);
			const FVector Point = HullXf.TransformPosition(LocalPoint);
			// Start well above the hull: a trace starting INSIDE the water volume would not see its surface,
			// and the hull can sit fully under water in a deep pond.
			const FVector Start(Point.X, Point.Y, Point.Z + Ext.Z * HullXf.GetScale3D().Z + 1000.f);
			const FVector End(Point.X, Point.Y, Point.Z - Ext.Z * HullXf.GetScale3D().Z - 100.f);

			// Visibility, as everywhere in this project (WarZone's foliage volume is WorldStatic). The UIWS
			// surface and volume both block Visibility, so the first hit is water if the water is above ground.
			FHitResult Hit;
			if (World->LineTraceSingleByChannel(Hit, Start, End, ECC_Visibility, Params)
				&& Hit.GetActor() && Hit.GetActor()->IsA(WaterBodyClass))
			{
				FProbeHit& Out = OutHits.AddDefaulted_GetRef();
				Out.WaterBody = Hit.GetActor();
				Out.Location = Hit.ImpactPoint;
				Out.bLeading = (XSign == LeadingSign);
			}
		}
	}
}

void UTSTankWaterComponent::SetInWater(bool bNewInWater)
{
	if (bNewInWater == bInWater)
	{
		return;
	}
	bInWater = bNewInWater;
	ApplySpeedCap(bInWater);
	UE_LOG(LogTSTankWater, Verbose, TEXT("%s %s water"), *GetNameSafe(GetOwner()), bInWater ? TEXT("entered") : TEXT("left"));
	OnWaterStateChanged.Broadcast(bInWater);
}

void UTSTankWaterComponent::ApplySpeedCap(bool bWet)
{
	AActor* Owner = GetOwner();
	if (!bHaveBaseMaxSpeed || !Owner)
	{
		return;
	}
	if (const FNumericProperty* Prop = FindFProperty<FNumericProperty>(Owner->GetClass(), MaxSpeedVariableName))
	{
		Prop->SetFloatingPointPropertyValue(Prop->ContainerPtrToValuePtr<void>(Owner),
			bWet ? BaseMaxSpeed * WaterSpeedMultiplier : BaseMaxSpeed);
	}
}

void UTSTankWaterComponent::Splash(AActor* WaterBody, const FVector& Location, const FVector& Velocity, float Strength) const
{
	// SplashAtlocation(FVector SplashLoc, FVector SplashVelocity, float SplashStrengthPercent). Filled by
	// position, not name, so a renamed parameter in a plugin update does not silently break it.
	uint8* ParamBuffer = static_cast<uint8*>(FMemory_Alloca(SplashFunction->ParmsSize));
	FMemory::Memzero(ParamBuffer, SplashFunction->ParmsSize);

	int32 VectorIndex = 0;
	bool bStrengthSet = false;
	for (TFieldIterator<FProperty> It(SplashFunction); It && It->HasAnyPropertyFlags(CPF_Parm); ++It)
	{
		FProperty* Param = *It;
		Param->InitializeValue_InContainer(ParamBuffer);
		if (const FStructProperty* StructParam = CastField<FStructProperty>(Param);
			StructParam && StructParam->Struct == TBaseStructure<FVector>::Get())
		{
			*StructParam->ContainerPtrToValuePtr<FVector>(ParamBuffer) = (VectorIndex++ == 0) ? Location : Velocity;
		}
		else if (const FNumericProperty* NumParam = CastField<FNumericProperty>(Param);
			NumParam && NumParam->IsFloatingPoint() && !bStrengthSet)
		{
			NumParam->SetFloatingPointPropertyValue(NumParam->ContainerPtrToValuePtr<void>(ParamBuffer), Strength);
			bStrengthSet = true;
		}
	}

	WaterBody->ProcessEvent(SplashFunction, ParamBuffer);

	for (TFieldIterator<FProperty> It(SplashFunction); It && It->HasAnyPropertyFlags(CPF_Parm); ++It)
	{
		It->DestroyValue_InContainer(ParamBuffer);
	}
}
