#include "Tank/TSTankWaterComponent.h"

#include "Tank/TSTankGroundComponent.h"
#include "Misc/App.h"
#include "Components/PrimitiveComponent.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "NiagaraComponent.h"
#include "NiagaraFunctionLibrary.h"
#include "NiagaraSystem.h"
#include "UObject/UnrealType.h"

DEFINE_LOG_CATEGORY_STATIC(LogTSTankWater, Log, All);

namespace
{
	// UIWS is an optional, gitignored plugin, so it is named here and never linked.
	const TCHAR* UIWSWaterBodyClassPath = TEXT("/Script/UIWS.UIWSWaterBody");
	const FName UIWSSplashFunctionName(TEXT("SplashAtlocation"));

	float ReadFloat(const UObject& Object, const TCHAR* Name, float Fallback)
	{
		const FNumericProperty* Prop = FindFProperty<FNumericProperty>(Object.GetClass(), Name);
		return Prop ? Prop->GetFloatingPointPropertyValue(Prop->ContainerPtrToValuePtr<void>(&Object)) : Fallback;
	}
}

const FName UTSTankWaterComponent::WaterTag(TEXT("TSWater"));

UTSTankWaterComponent::UTSTankWaterComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = true;
	PrimaryComponentTick.TickGroup = TG_PrePhysics;
}

void UTSTankWaterComponent::BeginPlay()
{
	Super::BeginPlay();

	WaterBodyClass = FindObject<UClass>(nullptr, UIWSWaterBodyClassPath);
	if (!WaterBodyClass)
	{
		UE_LOG(LogTSTankWater, Log, TEXT("%s: UIWS plugin not loaded - water slows the tank but makes no splashes."), *GetNameSafe(GetOwner()));
		return;
	}

	SplashFunction = WaterBodyClass->FindFunctionByName(UIWSSplashFunctionName);
	if (!SplashFunction)
	{
		UE_LOG(LogTSTankWater, Warning, TEXT("UIWSWaterBody has no %s - UIWS water makes no splashes."),
			*UIWSSplashFunctionName.ToString());
	}

	const UObject* Defaults = WaterBodyClass->GetDefaultObject();
	if (const FObjectProperty* Effect = FindFProperty<FObjectProperty>(WaterBodyClass, TEXT("DefaultNiagaraSplashEffect")))
	{
		SurfaceSplashEffect = Cast<UNiagaraSystem>(Effect->GetObjectPropertyValue_InContainer(Defaults));
	}
	if (const FNameProperty* Parameter = FindFProperty<FNameProperty>(WaterBodyClass, TEXT("SplashVelocityNiagaraParamName")))
	{
		SplashVelocityParameter = Parameter->GetPropertyValue_InContainer(Defaults);
	}
	SplashScaleMin = ReadFloat(*Defaults, TEXT("InteractionEffectScaleMin"), 0.3f);
	SplashScaleMax = ReadFloat(*Defaults, TEXT("InteractionEffectScaleMax"), 0.8f);
	if (!SurfaceSplashEffect)
	{
		UE_LOG(LogTSTankWater, Warning, TEXT("UIWSWaterBody has no default splash effect - %s water makes no splashes."), *WaterTag.ToString());
	}
}

float UTSTankWaterComponent::ComputeDragNewtons(float SpeedCmS, float DepthCm, float DragCoefficient, float WidthCm, float HeightCm)
{
	const float Speed = SpeedCmS * 0.01f;
	const float WetArea = WidthCm * FMath::Clamp(DepthCm, 0.f, HeightCm) * 0.0001f;
	return 0.5f * 1000.f * DragCoefficient * WetArea * Speed * Speed;
}

void UTSTankWaterComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);

	CheckCountdown -= DeltaTime;
	if (CheckCountdown <= 0.f)
	{
		CheckCountdown = CheckInterval;
		LastHits.Reset();
		ProbeWater(LastHits);
		// Every corner counts a quarter, so a tank half in is half held.
		WaterDepthCm = 0.f;
		for (const FProbeHit& Hit : LastHits)
		{
			WaterDepthCm += Hit.DepthCm * 0.25f;
		}
		SetInWater(LastHits.Num() > 0);
	}

	ApplyDrag(DeltaTime);
	SplashOnHits(DeltaTime);
}

void UTSTankWaterComponent::ApplyDrag(float DeltaTime) const
{
	// The server simulates the tank; everyone else is shown the result.
	const AActor* Tank = GetOwner();
	UPrimitiveComponent* Hull = Cast<UPrimitiveComponent>(Tank->GetRootComponent());
	if (!bInWater || DeltaTime <= 0.f || !Tank->HasAuthority() || !Hull || !Hull->IsSimulatingPhysics())
	{
		return;
	}
	const FVector Forward = Tank->GetActorForwardVector();
	const float Speed = FVector::DotProduct(Hull->GetPhysicsLinearVelocity(), Forward);
	UTSTankGroundComponent::ResistMovement(*Hull, Forward,
		ComputeDragNewtons(Speed, WaterDepthCm, WaterDragCoefficient, HullWidthCm, HullHeightCm), DeltaTime);
}

void UTSTankWaterComponent::SplashOnHits(float DeltaTime)
{
	SplashCooldown -= DeltaTime;
	// UIWS uses the spawned effect without a null check, and nothing spawns under -nullrhi.
	if (LastHits.Num() == 0 || SplashCooldown > 0.f || !FApp::CanEverRender())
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
	for (const FProbeHit& Hit : LastHits)
	{
		const float Strength = SpeedAlpha * SplashStrengthScale * (Hit.bLeading ? 1.f : TrailingSplashFraction);
		if (Strength <= 0.f)
		{
			continue;
		}
		if (AActor* WaterBody = Hit.WaterBody.Get())
		{
			if (SplashFunction)
			{
				Splash(WaterBody, Hit.Location, SplashVelocity, Strength);
			}
		}
		else
		{
			SplashOnSurface(Hit.Location, SplashVelocity, Strength);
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
	const float HullHeight = 2.f * Ext.Z * HullXf.GetScale3D().Z;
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
			const FVector LocalPoint = Local.Origin + FVector(XSign * Ext.X * ProbeFootprint, YSign * Ext.Y * ProbeFootprint, -Ext.Z);
			// The underside of the track.
			const FVector Point = HullXf.TransformPosition(LocalPoint);
			// Start well above the hull: a trace starting INSIDE the water volume would not see its surface,
			// and the hull can sit fully under water in a deep pond.
			const FVector Start(Point.X, Point.Y, Point.Z + HullHeight + 1000.f);
			const FVector End(Point.X, Point.Y, Point.Z);

			// Visibility, as everywhere in this project (WarZone's foliage volume is WorldStatic). The UIWS
			// surface and volume both block Visibility, so the first hit is water if the water is above ground.
			FHitResult Hit;
			if (World->LineTraceSingleByChannel(Hit, Start, End, ECC_Visibility, Params)
				&& Hit.GetActor())
			{
				const bool bUIWSBody = WaterBodyClass && Hit.GetActor()->IsA(WaterBodyClass);
				if (!bUIWSBody && !Hit.GetActor()->ActorHasTag(WaterTag))
				{
					continue;
				}
				FProbeHit& Out = OutHits.AddDefaulted_GetRef();
				Out.WaterBody = bUIWSBody ? Hit.GetActor() : nullptr;
				Out.DepthCm = Hit.ImpactPoint.Z - Point.Z;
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
	UE_LOG(LogTSTankWater, Verbose, TEXT("%s %s water"), *GetNameSafe(GetOwner()), bInWater ? TEXT("entered") : TEXT("left"));
	OnWaterStateChanged.Broadcast(bInWater);
}

void UTSTankWaterComponent::SplashOnSurface(const FVector& Location, const FVector& Velocity, float Strength) const
{
	// The same effect, size and speed UIWS gives a splash on its own water.
	if (UNiagaraComponent* Effect = SurfaceSplashEffect ? UNiagaraFunctionLibrary::SpawnSystemAtLocation(this, SurfaceSplashEffect, Location,
		FRotator::ZeroRotator, FVector(FMath::Lerp(SplashScaleMin, SplashScaleMax, Strength))) : nullptr)
	{
		Effect->SetVariableVec3(SplashVelocityParameter, Velocity);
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
