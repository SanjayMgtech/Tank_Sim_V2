#include "Tank/TSTankAIComponent.h"

#include "ChaosVehicleMovementComponent.h"
#include "CollisionQueryParams.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "NavigationPath.h"
#include "NavigationSystem.h"
#include "GameFramework/ProjectileMovementComponent.h"
#include "Tank/TSTankControlComponent.h"
#include "Tank/TSTankControllerBase.h"
#include "Tank/TSTankCrewComponent.h"
#include "Tank/TSTankWeaponComponent.h"
#include "Tank_Sim_V2.h"

namespace
{
	// How often the expensive part (finding targets, line-of-sight traces) runs.
	constexpr double PerceptionIntervalSeconds = 0.5;

	// Commanded throttle with the tank going nowhere for this long means it is stuck.
	constexpr double StuckAfterSeconds = 3.0;
	constexpr double RecoverForSeconds = 2.0;
	constexpr float StuckSpeedCmPerSec = 30.f;

	// A halted tank for bHaltToFire.
	constexpr float HaltedSpeedCmPerSec = 150.f;

	// Followers look this far ahead of their slot when steering, so they line up with the leader's
	// heading instead of weaving onto the exact point.
	constexpr float FormationLookAheadCm = 1500.f;
}

UTSTankAIComponent::UTSTankAIComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = true;
	// Ten decisions a second is plenty for a tank, and comfortably refreshes the control
	// component's 0.5s dead-man timeout.
	PrimaryComponentTick.TickInterval = 0.1f;
	SetIsReplicatedByDefault(false);
}

void UTSTankAIComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (ActorSpawnedHandle.IsValid() && GetWorld())
	{
		GetWorld()->RemoveOnActorSpawnedHandler(ActorSpawnedHandle);
	}
	ActorSpawnedHandle.Reset();
	Super::EndPlay(EndPlayReason);
}

void UTSTankAIComponent::HandleActorSpawned(AActor* Spawned)
{
	AActor* Owner = GetOwner();
	APawn* Shooter = Spawned ? Spawned->GetInstigator() : nullptr;
	UProjectileMovementComponent* Move = Shooter ? Spawned->FindComponentByClass<UProjectileMovementComponent>() : nullptr;
	if (!Move || !Owner)
	{
		return;
	}

	if (Shooter != Owner)
	{
		// Someone else's round: is it coming at us? Straight-line closest approach is enough - over a
		// few hundred metres the drop is a metre or two against a 15 m radius.
		if (bUseCover && AreHostile(Owner, Shooter) && !IsTankDestroyed(Owner))
		{
			const FVector Dir = (!Move->Velocity.IsNearlyZero() ? Move->Velocity : Spawned->GetActorForwardVector()).GetSafeNormal();
			const FVector ToMe = Owner->GetActorLocation() - Spawned->GetActorLocation();
			const float Along = FVector::DotProduct(ToMe, Dir);
			const float Miss = (ToMe - Dir * Along).Size();
			if (Along > 0.f && Along < DetectionRange * 1.5f && Miss < IncomingFireRadiusCm)
			{
				RegisterIncomingFire(Shooter, Miss);
			}
		}
		return;
	}

	// Our own round: watch where it lands, while we are shooting at someone.
	if (!CurrentTarget.IsValid())
	{
		return;
	}
	ShellWatchers.RemoveAll([](const UTSAIShellWatcher* W) { return !W || W->bDone; });

	UTSAIShellWatcher* Watcher = NewObject<UTSAIShellWatcher>(this);
	Watcher->AI = this;
	Watcher->Target = CurrentTarget;
	Move->OnProjectileStop.AddDynamic(Watcher, &UTSAIShellWatcher::HandleStop);
	Move->OnProjectileBounce.AddDynamic(Watcher, &UTSAIShellWatcher::HandleBounce);
	ShellWatchers.Add(Watcher);
}

void UTSTankAIComponent::RegisterIncomingFire(AActor* Shooter, float MissDistance)
{
	const double Now = GetWorld()->GetTimeSeconds();
	IncomingFireTimes.Add(Now);
	if (MissDistance < IncomingFireRadiusCm)
	{
		LastCloseRoundTime = Now;
		AdjustMorale(-0.05f * (1.f - MissDistance / IncomingFireRadiusCm) - 0.02f, FString::Printf(TEXT("round %.0fm wide"), MissDistance / 100.f));
	}
	IncomingFireTimes.RemoveAll([&](double T) { return Now - T > IncomingFireWindowSeconds; });
	if (!CoverThreat.IsValid() || !bTakingCover)
	{
		CoverThreat = Shooter;
	}
	UE_LOG(LogTankSim, Log, TEXT("[TankAI] %s: incoming round from %s, %.0fm wide (%d in %.0fs)."),
		*GetOwner()->GetName(), *Shooter->GetName(), MissDistance / 100.f, IncomingFireTimes.Num(), IncomingFireWindowSeconds);
}

float UTSTankAIComponent::GetHealthFraction(const AActor* Tank)
{
	if (!IsValid(Tank))
	{
		return 0.f;
	}
	auto ReadNumber = [Tank](const TCHAR* Name, double& Out) -> bool
	{
		const FProperty* Prop = Tank->GetClass()->FindPropertyByName(FName(Name));
		if (const FDoubleProperty* D = CastField<FDoubleProperty>(Prop)) { Out = D->GetPropertyValue_InContainer(Tank); return true; }
		if (const FFloatProperty* F = CastField<FFloatProperty>(Prop)) { Out = F->GetPropertyValue_InContainer(Tank); return true; }
		return false;
	};
	double Health = 0.0, HealthMax = 0.0;
	if (!ReadNumber(TEXT("Health"), Health) || !ReadNumber(TEXT("HealthMax"), HealthMax) || HealthMax <= 0.0)
	{
		return 1.f;
	}
	return static_cast<float>(FMath::Clamp(Health / HealthMax, 0.0, 1.0));
}

bool UTSTankAIComponent::IsHiddenFrom(const AActor* Threat, const FVector& GroundPoint) const
{
	// The Visibility channel, NOT a WorldStatic object query: WarZone has a ProceduralFoliageVolume, an
	// invisible WorldStatic box over the whole map, that an object query hits everywhere. Only the world
	// counts as cover - a line that stops on another tank is treated as NOT hidden.
	const FVector ThreatGun = Threat->GetActorLocation() + FVector(0.f, 0.f, 300.f);
	const FVector TurretTop = GroundPoint + FVector(0.f, 0.f, 250.f);
	FCollisionQueryParams Params(SCENE_QUERY_STAT(TSTankAICover), false);
	Params.AddIgnoredActor(GetOwner());
	Params.AddIgnoredActor(Threat);
	FHitResult Hit;
	return GetWorld()->LineTraceSingleByChannel(Hit, ThreatGun, TurretTop, ECC_Visibility, Params)
		&& !Cast<APawn>(Hit.GetActor());
}

bool UTSTankAIComponent::FindCoverPoint(const AActor* Threat, FVector& OutPoint) const
{
	const AActor* Owner = GetOwner();
	const FVector MyLocation = Owner->GetActorLocation();
	const FVector ThreatLocation = Threat->GetActorLocation();
	const float MyThreatDist = FVector::Dist2D(MyLocation, ThreatLocation);
	const FVector Away = (MyLocation - ThreatLocation).GetSafeNormal2D();
	float BestScore = -BIG_NUMBER;
	int32 Tested = 0, Hidden = 0, Forward = 0, NoGround = 0, Steep = 0, NoNav = 0;
	static const float RingFractions[] = { 0.3f, 0.6f, 1.f };
	for (const float Fraction : RingFractions)
	{
		const float Radius = CoverSearchRadius * Fraction;
		for (int32 Step = 0; Step < 16; ++Step)
		{
			FVector Candidate = MyLocation + Away.RotateAngleAxis(Step * 22.5f, FVector::UpVector) * Radius;

			// Never "take cover" by driving towards the shooter.
			if (FVector::Dist2D(Candidate, ThreatLocation) < MyThreatDist - 1000.f)
			{
				++Forward;
				continue;
			}

			const int32 GroundResult = ProjectToDrivableGround(Candidate);
			if (GroundResult != 0)
			{
				++(GroundResult == 1 ? NoGround : GroundResult == 2 ? Steep : NoNav);
				continue;
			}

			++Tested;
			if (!IsHiddenFrom(Threat, Candidate))
			{
				continue;
			}
			++Hidden;
			// Nearest hidden point wins; a little extra distance from the threat breaks ties.
			const float Score = -FVector::Dist2D(MyLocation, Candidate) + 0.3f * FVector::Dist2D(Candidate, ThreatLocation);
			if (Score > BestScore)
			{
				BestScore = Score;
				OutPoint = Candidate;
			}
		}
	}
	UE_LOG(LogTankSim, Log, TEXT("[TankAI] %s: cover search from %s - %d points tested, %d hidden (rejected: %d forward, %d no ground, %d steep, %d off navmesh)%s."),
		*Owner->GetName(), *Threat->GetName(), Tested, Hidden, Forward, NoGround, Steep, NoNav, Hidden > 0 ? TEXT("") : TEXT(" - no cover nearby"));
	return Hidden > 0;
}

bool UTSTankAIComponent::EvaluateTakeCover(double Now)
{
	if (!bUseCover || bTakingCover || Now < CoverCooldownUntil)
	{
		return false;
	}
	IncomingFireTimes.RemoveAll([&](double T) { return Now - T > IncomingFireWindowSeconds; });

	AActor* Threat = CoverThreat.IsValid() && !IsTankDestroyed(CoverThreat.Get()) ? CoverThreat.Get() : CurrentTarget.Get();
	if (!Threat)
	{
		return false;
	}

	FString Reason;
	if (IncomingFireTimes.Num() >= IncomingRoundsToTakeCover)
	{
		Reason = FString::Printf(TEXT("bracketed - %d rounds in %.0fs"), IncomingFireTimes.Num(), IncomingFireWindowSeconds);
	}
	else if (Weapon && Weapon->IsReloading())
	{
		Reason = TEXT("reloading");
	}
	else if (GetHealthFraction(GetOwner()) < WoundedHealthFraction)
	{
		Reason = FString::Printf(TEXT("wounded - %.0f%% health"), GetHealthFraction(GetOwner()) * 100.f);
	}
	if (Reason.IsEmpty())
	{
		return false;
	}

	IncomingFireTimes.Reset();
	return OrderTakeCover(Threat, Reason);
}

bool UTSTankAIComponent::OrderTakeCover(AActor* Threat, const FString& Reason)
{
	const double Now = GetWorld()->GetTimeSeconds();
	if (!Threat || bTakingCover)
	{
		return false;
	}
	bCoverHasPoint = FindCoverPoint(Threat, CoverPoint);
	if (!bCoverHasPoint)
	{
		// Nothing within reach: turning away to run across open ground gets the tank killed, so stand
		// and fight. Look again in a few seconds - the fight may have moved.
		CoverCooldownUntil = Now + 4.0;
		UE_LOG(LogTankSim, Log, TEXT("[TankAI] %s: %s, but no cover within %.0fm - fighting it out."),
			*GetOwner()->GetName(), *Reason, CoverSearchRadius / 100.f);
		return false;
	}
	CoverThreat = Threat;
	CoverReason = Reason;
	bTakingCover = true;
	bRepositioning = false;
	CoverStartTime = Now;
	CoverProgressTime = Now;
	NextCoverRecheckTime = Now + 2.0;
	CoverRepicks = 0;
	CoverBestHeadingError = 180.f;
	CoverBestDistance = FVector::Dist2D(GetOwner()->GetActorLocation(), CoverPoint);
	CoverHoldUntil = -1.0;
	UE_LOG(LogTankSim, Log, TEXT("[TankAI] %s: TAKING COVER from %s (%s) - cover %.0fm away."), *GetOwner()->GetName(),
		*Threat->GetName(), *Reason, FVector::Dist2D(GetOwner()->GetActorLocation(), CoverPoint) / 100.f);
	return true;
}

FVector2D UTSTankAIComponent::TickTakeCover(double Now)
{
	AActor* Owner = GetOwner();
	AActor* Threat = CoverThreat.Get();
	auto Finish = [&](const TCHAR* Why)
	{
		UE_LOG(LogTankSim, Log, TEXT("[TankAI] %s: leaving cover (%s)."), *Owner->GetName(), Why);
		bTakingCover = false;
		CoverCooldownUntil = Now + CoverCooldownSeconds;
		IncomingFireTimes.Reset();
	};

	if (!Threat || IsTankDestroyed(Threat))
	{
		Finish(TEXT("threat gone"));
		return FVector2D::ZeroVector;
	}

	// Keep the gun on the threat while relocating, so coming back out costs no time.
	if (Weapon)
	{
		Weapon->AimTurretAuthority(Threat->GetActorLocation() + FVector(0.f, 0.f, AimHeight));
	}

	// The threat moves: cover chosen against where it WAS may no longer hide us. Re-check now and then,
	// and pick again (a few times at most) when the spot has become exposed.
	if (Now >= NextCoverRecheckTime)
	{
		NextCoverRecheckTime = Now + 2.0;
		if (!IsHiddenFrom(Threat, CoverPoint))
		{
			FVector NewPoint;
			if (CoverRepicks < 3 && FindCoverPoint(Threat, NewPoint))
			{
				++CoverRepicks;
				CoverPoint = NewPoint;
				CoverHoldUntil = -1.0;
				CoverBestDistance = FVector::Dist2D(Owner->GetActorLocation(), CoverPoint);
				CoverBestHeadingError = 180.f;
				CoverProgressTime = Now;
				UE_LOG(LogTankSim, Log, TEXT("[TankAI] %s: cover exposed by %s moving - new cover %.0fm away."),
					*Owner->GetName(), *Threat->GetName(), CoverBestDistance / 100.f);
			}
			else
			{
				Finish(TEXT("cover exposed, nothing better"));
				return FVector2D::ZeroVector;
			}
		}
	}

	const float ToCover = FVector::Dist2D(Owner->GetActorLocation(), CoverPoint);
	if (CoverHoldUntil < 0.0)
	{
		if (ToCover > 500.f)
		{
			// Give up only when no progress is being made - a fixed time limit depends on the slope, the
			// tank and the frame rate (the physics falls behind game time at low FPS). The first seconds
			// go to braking and turning, so they do not count.
			bool bReverse = false;
			float HeadingError = 0.f;
			const FVector2D MoveCommand = DriveToPoint(CoverPoint, Now, 0.9f, bReverse, HeadingError);

			// Progress is getting closer OR turning towards it: a tank pivoting to face cover off to its
			// side covers no ground for several seconds and is not stuck.
			if (ToCover < CoverBestDistance - 100.f || HeadingError < CoverBestHeadingError - 10.f)
			{
				CoverBestDistance = FMath::Min(CoverBestDistance, ToCover);
				CoverBestHeadingError = HeadingError;
				CoverProgressTime = Now;
			}
			else if (Now - CoverStartTime > 12.0 && Now - CoverProgressTime > 10.0)
			{
				Finish(TEXT("could not reach cover - no progress"));
				return FVector2D::ZeroVector;
			}
			if (Now >= NextCoverLogTime)
			{
				NextCoverLogTime = Now + 1.0;
				const float OffDeg = HeadingError;
				UE_LOG(LogTankSim, Log, TEXT("[TankAI] %s: moving to cover - %.0fm to go, %s, speed %.1f m/s, %s %.0f deg off the line."), *Owner->GetName(),
					ToCover / 100.f, bReverse ? TEXT("reversing") : TEXT("forward"), GetForwardSpeed() / 100.f,
					bReverse ? TEXT("rear") : TEXT("nose"), OffDeg);
			}
			return MoveCommand;
		}
		CoverHoldUntil = Now + CoverHoldSeconds;
		UE_LOG(LogTankSim, Log, TEXT("[TankAI] %s: in cover after %.0fs - hidden from %s: %s."), *Owner->GetName(),
			Now - CoverStartTime, *Threat->GetName(), IsHiddenFrom(Threat, CoverPoint) ? TEXT("yes") : TEXT("NO"));
	}

	// Holding. Stay while reloading, or while wounded and the threat is still about.
	const bool bStay = (Weapon && Weapon->IsReloading()) || GetHealthFraction(Owner) < WoundedHealthFraction;
	if (Now >= CoverHoldUntil && !bStay)
	{
		Finish(TEXT("hold time over"));
	}
	return FVector2D::ZeroVector;
}

void UTSAIShellWatcher::HandleStop(const FHitResult& Hit)
{
	if (!bDone)
	{
		bDone = true;
		if (UTSTankAIComponent* Owner = AI.Get())
		{
			Owner->ReportShellImpact(Target.Get(), Hit);
		}
	}
}

void UTSAIShellWatcher::HandleBounce(const FHitResult& Hit, const FVector& ImpactVelocity)
{
	HandleStop(Hit); // The first strike is what counts; a ricochet afterwards says nothing about aim.
}

void UTSTankAIComponent::ReportShellImpact(const AActor* Target, const FHitResult& Hit)
{
	if (!Target || Target != CurrentTarget.Get())
	{
		return; // Target dead or switched since the round left the barrel: the correction belongs to it.
	}
	const AActor* HitActor = Hit.GetActor();
	if (HitActor && (HitActor == Target || HitActor->IsAttachedTo(Target) || HitActor->GetOwner() == Target))
	{
		++HitsOnTarget;
		UE_LOG(LogTankSim, Log, TEXT("[TankAI] %s: HIT %s (hit #%d)."), *GetOwner()->GetName(), *Target->GetName(), HitsOnTarget);
		return; // Keep the correction that put it there.
	}

	// The sweep that struck gives the flight direction at impact. Carry that line on (or back) to the
	// point of closest approach to where we aimed, and read the miss there: a strike in the ground short
	// of the target reads as "low", a round sailing past and landing beyond as "high".
	const FVector Dir = (Hit.TraceEnd - Hit.TraceStart).GetSafeNormal();
	if (Dir.IsNearlyZero())
	{
		return;
	}
	const FVector Impact = Hit.ImpactPoint;
	const FVector Aimed = Target->GetActorLocation() + FVector(0.f, 0.f, AimHeight * 0.5f);

	// A strike well SHORT of the target says nothing about where the round would have passed it: the
	// last segment before a crest is often still climbing, and carrying it on reads as "high", which
	// pushed the aim down into the crest again - shot after shot, to the correction cap (measured: six
	// rounds in a row into the same ridge 70 m short). Read it as an angle off the gun's line of sight
	// instead, and if the round was ON that line, the ground is simply in the way: the shot is masked.
	const FVector Muzzle = GetOwner()->GetActorLocation() + FVector(0.f, 0.f, GunHeight);
	const FVector Los = Aimed - Muzzle;
	const float LosLength = Los.Size();
	const float Along = FVector::DotProduct(Impact - Muzzle, Los.GetSafeNormal());
	if (LosLength > KINDA_SMALL_NUMBER && Along > 100.f && Along < LosLength - MaskedImpactShortOfTargetCm)
	{
		const FVector OnLos = Muzzle + Los.GetSafeNormal() * Along;
		const FVector LosRight = FVector::CrossProduct(FVector::UpVector, FVector(Los.X, Los.Y, 0.f).GetSafeNormal());
		const float Scale = LosLength / Along; // Angular deviation carried out to the target's range.
		const float LowAtTarget = (OnLos.Z - Impact.Z) * Scale;
		const float LeftAtTarget = FVector::DotProduct(OnLos - Impact, LosRight) * Scale;
		if (LowAtTarget < MaskedLowToleranceCm)
		{
			// The round flew the sight line (or above it) and still hit the ground: terrain masks the target.
			FiringLineMaskedUntil = GetWorld()->GetTimeSeconds() + MaskedHoldSeconds;
			bMaskedRepositionPending = true;
			UE_LOG(LogTankSim, Log,
				TEXT("[TankAI] %s: round on %s struck %s %.0fm short, on the sight line (%.1fm off at the target) - firing line MASKED, no aim correction."),
				*GetOwner()->GetName(), *Target->GetName(), *GetNameSafe(HitActor), (LosLength - Along) / 100.f, LowAtTarget / 100.f);
			return;
		}
		const FVector ShortStep = ((FVector(0.f, 0.f, LowAtTarget) + LosRight * LeftAtTarget) * FallOfShotGain).GetClampedToMaxSize(MaxCorrectionStepCm);
		AimCorrection = (AimCorrection + ShortStep).GetClampedToMaxSize(MaxAimCorrectionCm);
		UE_LOG(LogTankSim, Log,
			TEXT("[TankAI] %s: short round on %s (struck %s %.0fm short) - %.1fm low, %.1fm %s at the target; correction now (%.1f up, %.1f right) m."),
			*GetOwner()->GetName(), *Target->GetName(), *GetNameSafe(HitActor), (LosLength - Along) / 100.f, LowAtTarget / 100.f,
			FMath::Abs(LeftAtTarget) / 100.f, LeftAtTarget > 0.f ? TEXT("left") : TEXT("right"),
			AimCorrection.Z / 100.f, FVector::DotProduct(AimCorrection, LosRight) / 100.f);
		return;
	}
	const FVector Pass = Impact + Dir * FVector::DotProduct(Aimed - Impact, Dir);
	const FVector Right = FVector::CrossProduct(FVector::UpVector, FVector(Dir.X, Dir.Y, 0.f).GetSafeNormal());
	const float MissUp = Aimed.Z - Pass.Z;
	const float MissSide = FVector::DotProduct(Aimed - Pass, Right);

	// Runaway check: the correction is already near its cap and the round STILL missed the same way up
	// or down. No aim change explains that - the target has gone behind a crest (the round sails over
	// where it was) or the gun is at its elevation limit. Measured: six rounds in a row over a crest
	// while the correction walked to -10 m. Drop the correction and treat the line as masked instead.
	if (FMath::Abs(AimCorrection.Z) >= 0.8f * MaxAimCorrectionCm && FMath::Sign(MissUp) == FMath::Sign(AimCorrection.Z)
		&& FMath::Abs(MissUp) > 100.f)
	{
		AimCorrection = FVector::ZeroVector;
		FiringLineMaskedUntil = GetWorld()->GetTimeSeconds() + MaskedHoldSeconds;
		bMaskedRepositionPending = true;
		UE_LOG(LogTankSim, Log,
			TEXT("[TankAI] %s: miss on %s still %.1fm %s with the correction at its limit - reading unreliable, correction reset, firing line MASKED."),
			*GetOwner()->GetName(), *Target->GetName(), FMath::Abs(MissUp) / 100.f, MissUp > 0.f ? TEXT("low") : TEXT("high"));
		return;
	}
	const FVector Step = ((FVector(0.f, 0.f, MissUp) + Right * MissSide) * FallOfShotGain).GetClampedToMaxSize(MaxCorrectionStepCm);
	AimCorrection = (AimCorrection + Step).GetClampedToMaxSize(MaxAimCorrectionCm);
	UE_LOG(LogTankSim, Log,
		TEXT("[TankAI] %s: miss on %s (struck %s %.0fm from it) - %.1fm %s, %.1fm %s; correction now (%.1f up, %.1f right) m."),
		*GetOwner()->GetName(), *Target->GetName(), *GetNameSafe(HitActor), FVector::Dist(Impact, Aimed) / 100.f,
		FMath::Abs(MissUp) / 100.f, MissUp > 0.f ? TEXT("low") : TEXT("high"),
		FMath::Abs(MissSide) / 100.f, MissSide > 0.f ? TEXT("left") : TEXT("right"),
		AimCorrection.Z / 100.f, FVector::DotProduct(AimCorrection, Right) / 100.f);
}

void UTSTankAIComponent::BeginPlay()
{
	Super::BeginPlay();

	AActor* Owner = GetOwner();
	if (!Owner || !Owner->HasAuthority())
	{
		// Clients see the result through the tank's normal replication; there is nothing to think about.
		SetComponentTickEnabled(false);
		return;
	}

	Control = Owner->FindComponentByClass<UTSTankControlComponent>();
	Weapon = Owner->FindComponentByClass<UTSTankWeaponComponent>();

	if (!Control || !Weapon)
	{
		UE_LOG(LogTankSim, Error,
			TEXT("[TankAI] %s has no %s - the AI cannot %s. Add it in the tank Blueprint's Components panel."),
			*Owner->GetName(),
			!Control ? TEXT("UTSTankControlComponent") : TEXT("UTSTankWeaponComponent"),
			!Control ? TEXT("drive") : TEXT("shoot"));
	}

	if (Difficulty != ETSAIDifficulty::Custom)
	{
		ApplyDifficulty(Difficulty);
	}
	Morale = BaseMorale;
	LastHealthFraction = GetHealthFraction(GetOwner());

	RollAimError();
	ActorSpawnedHandle = GetWorld()->AddOnActorSpawnedHandler(
		FOnActorSpawned::FDelegate::CreateUObject(this, &UTSTankAIComponent::HandleActorSpawned));
	UE_LOG(LogTankSim, Log, TEXT("[TankAI] %s online: side=%d leader=%s slot=%d patrol points=%d"),
		*Owner->GetName(), GetEffectiveTeam(Owner), *GetNameSafe(FormationLeader), FormationSlot, PatrolPoints.Num());
}

// ---------------------------------------------------------------------------------------------
// Pure helpers
// ---------------------------------------------------------------------------------------------

FVector2D UTSTankAIComponent::ComputeDriveTowards(const FTransform& TankTransform, const FVector& Goal, float MaxThrottle, float InArriveRadius)
{
	// Flatten: a tank on a slope must not read "uphill" as "off the nose".
	const FVector Local = TankTransform.InverseTransformPositionNoScale(Goal);
	const float Distance = FVector2D(Local.X, Local.Y).Size();
	if (Distance <= InArriveRadius)
	{
		return FVector2D::ZeroVector;
	}

	const float AngleDeg = FMath::RadiansToDegrees(FMath::Atan2(Local.Y, Local.X));
	const float AbsAngle = FMath::Abs(AngleDeg);

	// Full lock at 45 degrees off the nose and beyond.
	const float Steering = FMath::Clamp(AngleDeg / 45.f, -1.f, 1.f);

	float Throttle;
	if (AbsAngle > 70.f)
	{
		// Goal is beside or behind: pivot (tracks can turn on the spot) rather than drive a wide arc.
		Throttle = 0.f;
	}
	else
	{
		// Ease off while turning and near the goal so the tank does not overshoot.
		const float TurnFactor = FMath::Lerp(1.f, 0.35f, AbsAngle / 70.f);
		// Slow down only over the last 20 m before the arrive radius, whatever that radius is - a
		// tank closing to a 150 m firing range must not crawl the whole way in.
		const float ArriveFactor = FMath::Clamp(0.35f + (Distance - InArriveRadius) / 2000.f, 0.35f, 1.f);
		Throttle = MaxThrottle * TurnFactor * ArriveFactor;
	}

	return FVector2D(Throttle, Steering);
}

FVector UTSTankAIComponent::ComputeFormationSlot(const FTransform& LeaderTransform, ETSAIFormation InFormation, int32 Slot, float Spacing)
{
	Slot = FMath::Max(1, Slot);

	// Slots alternate right/left for the symmetric formations: 1 right, 2 left, 3 right...
	const float Side = (Slot % 2 == 1) ? 1.f : -1.f;
	const float Rank = static_cast<float>((Slot + 1) / 2);

	FVector Local = FVector::ZeroVector;
	switch (InFormation)
	{
	case ETSAIFormation::Column:			Local = FVector(-Spacing * Slot, 0.f, 0.f); break;
	case ETSAIFormation::Line:				Local = FVector(0.f, Side * Rank * Spacing, 0.f); break;
	case ETSAIFormation::Wedge:				Local = FVector(-Rank * Spacing, Side * Rank * Spacing, 0.f); break;
	case ETSAIFormation::EchelonLeft:		Local = FVector(-Spacing * Slot, -Spacing * Slot, 0.f); break;
	case ETSAIFormation::EchelonRight:		Local = FVector(-Spacing * Slot, Spacing * Slot, 0.f); break;
	}

	// Yaw only: a leader cresting a hill must not tip the whole formation into the ground.
	const FTransform Flat(FRotator(0.f, LeaderTransform.Rotator().Yaw, 0.f), LeaderTransform.GetLocation());
	return Flat.TransformPositionNoScale(Local);
}

int32 UTSTankAIComponent::GetEffectiveTeam(const AActor* Tank)
{
	if (!Tank)
	{
		return INDEX_NONE;
	}

	if (const UTSTankAIComponent* AI = Tank->FindComponentByClass<UTSTankAIComponent>())
	{
		// OPFOR gets its own side, above every ETSTeamId value.
		return AI->Team == ETSTeamId::None ? 100 : static_cast<int32>(AI->Team);
	}

	if (const UTSTankCrewComponent* Crew = Tank->FindComponentByClass<UTSTankCrewComponent>())
	{
		// A tank no team has claimed (an empty demo tank) is on nobody's side and is left alone.
		return Crew->GetTeamId() == ETSTeamId::None ? INDEX_NONE : static_cast<int32>(Crew->GetTeamId());
	}

	return INDEX_NONE;
}

bool UTSTankAIComponent::AreHostile(const AActor* A, const AActor* B)
{
	const int32 TeamA = GetEffectiveTeam(A);
	const int32 TeamB = GetEffectiveTeam(B);
	return A != B && TeamA != INDEX_NONE && TeamB != INDEX_NONE && TeamA != TeamB;
}

bool UTSTankAIComponent::IsTankDestroyed(const AActor* Tank)
{
	if (!IsValid(Tank))
	{
		return true;
	}

	// "Destroyed" is a variable of the tank Blueprint (set by its own AnyDamage/health graph), so it
	// can only be read by name. A tank class without it simply never counts as destroyed.
	static const FName DestroyedName(TEXT("Destroyed"));
	if (const FBoolProperty* Prop = FindFProperty<FBoolProperty>(Tank->GetClass(), DestroyedName))
	{
		return Prop->GetPropertyValue_InContainer(Tank);
	}
	return false;
}

float UTSTankAIComponent::DetectionRangeFor(ETSAIDifficulty InDifficulty)
{
	switch (InDifficulty)
	{
	case ETSAIDifficulty::Basic:	return 15000.f;
	case ETSAIDifficulty::Adaptive:	return 20000.f;
	case ETSAIDifficulty::Elite:	return 25000.f;
	default:						return GetDefault<UTSTankAIComponent>()->DetectionRange;
	}
}

float UTSTankAIComponent::EngageRangeFor(ETSAIDifficulty InDifficulty)
{
	return FMath::Min(GetDefault<UTSTankAIComponent>()->EngageRange, DetectionRangeFor(InDifficulty));
}

void UTSTankAIComponent::ApplyDifficulty(ETSAIDifficulty NewDifficulty)
{
	Difficulty = NewDifficulty;
	switch (NewDifficulty)
	{
	case ETSAIDifficulty::Basic:
		ReactionTimeSeconds = 4.f;	AimErrorDegrees = 3.f;	ErrorCorrectionPerShot = 0.8f;
		DetectionRange = DetectionRangeFor(NewDifficulty);	bLeadMovingTargets = false;	MaxFireScatterHardDegrees = 10.f;
		bSeekHullDown = false;		bShootAndScoot = false;		// Recruits fight from where they stopped.
		bAssessOdds = false;		// ...and do not count the enemy before they fight.
		BaseMorale = 0.8f;			MoraleLossScale = 1.4f;	// ...but they break easily.
		break;
	case ETSAIDifficulty::Adaptive:
		ReactionTimeSeconds = 2.5f;	AimErrorDegrees = 2.f;	ErrorCorrectionPerShot = 0.55f;
		DetectionRange = DetectionRangeFor(NewDifficulty);	bLeadMovingTargets = true;	MaxFireScatterHardDegrees = 6.f;
		bSeekHullDown = true;		bShootAndScoot = false;
		bAssessOdds = true;		WithdrawOdds = 0.5f;		// Withdraws at worse than 1 v 2.
		BaseMorale = 0.9f;			MoraleLossScale = 1.f;
		break;
	case ETSAIDifficulty::Elite:
		ReactionTimeSeconds = 1.5f;	AimErrorDegrees = 1.2f;	ErrorCorrectionPerShot = 0.4f;
		DetectionRange = DetectionRangeFor(NewDifficulty);	bLeadMovingTargets = true;	MaxFireScatterHardDegrees = 4.f;
		bSeekHullDown = true;		bShootAndScoot = true;
		bAssessOdds = true;		WithdrawOdds = 0.6f;		// Withdraws at 1 v 2; holds ground at 2 v 3.
		BaseMorale = 1.f;			MoraleLossScale = 0.6f;
		break;
	case ETSAIDifficulty::Custom:
		break;
	}
	EngageRange = FMath::Min(EngageRange, DetectionRange);
	Morale = BaseMorale;
}

FVector UTSTankAIComponent::ComputeLeadPoint(const FVector& Shooter, const FVector& TargetPoint, const FVector& TargetVelocity, float ShellSpeed)
{
	if (ShellSpeed <= KINDA_SMALL_NUMBER)
	{
		return TargetPoint;
	}
	FVector Aim = TargetPoint;
	for (int32 i = 0; i < 2; ++i)
	{
		const float TimeOfFlight = FVector::Dist(Shooter, Aim) / ShellSpeed;
		Aim = TargetPoint + TargetVelocity * TimeOfFlight;
	}
	return Aim;
}

FVector2D UTSTankAIComponent::ComputeAvoidance(float LeftClear, float CentreClear, float RightClear)
{
	LeftClear = FMath::Clamp(LeftClear, 0.f, 1.f);
	CentreClear = FMath::Clamp(CentreClear, 0.f, 1.f);
	RightClear = FMath::Clamp(RightClear, 0.f, 1.f);

	// Push away from whichever side is more blocked; if the way ahead is blocked, commit to the
	// freer side (right on a tie) so the tank does not dither between two equal gaps.
	float Steer = (RightClear - LeftClear) * 1.2f;
	if (CentreClear < 1.f)
	{
		Steer += (RightClear >= LeftClear ? 1.f : -1.f) * (1.f - CentreClear) * 1.5f;
	}

	// Slow down as the way ahead closes, but never to zero - a tank needs some speed to turn away
	// on a slope.
	const float ThrottleScale = FMath::Clamp(0.3f + 0.7f * CentreClear, 0.3f, 1.f);
	return FVector2D(ThrottleScale, FMath::Clamp(Steer, -1.5f, 1.5f));
}

bool UTSTankAIComponent::DifficultyFromString(const FString& Text, ETSAIDifficulty& OutDifficulty)
{
	const FString T = Text.TrimStartAndEnd().ToLower();
	if (T == TEXT("basic") || T == TEXT("easy"))			{ OutDifficulty = ETSAIDifficulty::Basic; return true; }
	if (T == TEXT("adaptive") || T == TEXT("normal"))		{ OutDifficulty = ETSAIDifficulty::Adaptive; return true; }
	if (T == TEXT("elite") || T == TEXT("hard"))			{ OutDifficulty = ETSAIDifficulty::Elite; return true; }
	return false;
}

FString UTSTankAIComponent::FormationToString(ETSAIFormation InFormation)
{
	switch (InFormation)
	{
	case ETSAIFormation::Column:		return TEXT("column");
	case ETSAIFormation::Line:			return TEXT("line");
	case ETSAIFormation::Wedge:			return TEXT("wedge");
	case ETSAIFormation::EchelonLeft:	return TEXT("echelonleft");
	case ETSAIFormation::EchelonRight:	return TEXT("echelonright");
	}
	return TEXT("?");
}

bool UTSTankAIComponent::FormationFromString(const FString& Text, ETSAIFormation& OutFormation)
{
	const FString T = Text.TrimStartAndEnd().ToLower();
	if (T == TEXT("column"))								{ OutFormation = ETSAIFormation::Column; return true; }
	if (T == TEXT("line"))									{ OutFormation = ETSAIFormation::Line; return true; }
	if (T == TEXT("wedge"))									{ OutFormation = ETSAIFormation::Wedge; return true; }
	if (T == TEXT("echelonleft") || T == TEXT("echl"))		{ OutFormation = ETSAIFormation::EchelonLeft; return true; }
	if (T == TEXT("echelonright") || T == TEXT("echr") || T == TEXT("echelon")) { OutFormation = ETSAIFormation::EchelonRight; return true; }
	return false;
}

// ---------------------------------------------------------------------------------------------
// Behaviour
// ---------------------------------------------------------------------------------------------

void UTSTankAIComponent::SetState(ETSAIState NewState)
{
	if (State != NewState)
	{
		UE_LOG(LogTankSim, Log, TEXT("[TankAI] %s: %s -> %s%s"), *GetNameSafe(GetOwner()),
			*StaticEnum<ETSAIState>()->GetNameStringByValue(static_cast<int64>(State)),
			*StaticEnum<ETSAIState>()->GetNameStringByValue(static_cast<int64>(NewState)),
			NewState == ETSAIState::Engage ? *FString::Printf(TEXT(" (target %s)"), *GetNameSafe(CurrentTarget.Get())) : TEXT(""));
		State = NewState;
	}
}

void UTSTankAIComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);

	AActor* Owner = GetOwner();
	UWorld* World = GetWorld();
	if (!Owner || !World || !Owner->HasAuthority() || !Control)
	{
		return;
	}

	if (IsTankDestroyed(Owner))
	{
		Drive(FVector2D::ZeroVector, World->GetTimeSeconds());
		SetState(ETSAIState::Dead);
		SetComponentTickEnabled(false);
		if (WreckLifetimeSeconds > 0.f)
		{
			// The wreck stays long enough to be seen burning, then goes, so a long session does not
			// fill up with physics-simulating hulks.
			Owner->SetLifeSpan(WreckLifetimeSeconds);
		}
		return;
	}

	const double Now = World->GetTimeSeconds();

	if (Now >= NextPerceptionTime)
	{
		NextPerceptionTime = Now + PerceptionIntervalSeconds;
		UpdatePerception(Now);
	}

	// Unsticking overrides everything, including a fight: a tank wedged on a rock cannot shoot
	// anything worth hitting anyway.
	if (Now < RecoverUntilTime)
	{
		SetState(ETSAIState::Recover);
		Drive(FVector2D(-0.6f, RecoverSteering), Now);
		return;
	}

	FVector2D Command = FVector2D::ZeroVector;

	if (Now >= NextOddsTime)
	{
		NextOddsTime = Now + 1.0;
		AssessOdds(Now);
	}

	UpdateBoundingLeader(Now);

	if (bWithdrawing)
	{
		SetState(ETSAIState::Withdraw);
		Command = TickWithdraw(Now);
	}
	else if (bTakingCover || EvaluateTakeCover(Now))
	{
		SetState(ETSAIState::TakeCover);
		Command = TickTakeCover(Now);
	}
	else if (AActor* Target = CurrentTarget.Get())
	{
		SetState(ETSAIState::Engage);
		Command = TickEngage(Target, Now);
	}
	else if (GetBoundingLeader())
	{
		SetState(ETSAIState::Bounding);
		Command = TickBounding(Now);
	}
	else if (Now < SearchUntilTime
		&& FVector::Dist2D(Owner->GetActorLocation(), LastKnownTargetLocation) > ArriveRadius)
	{
		SetState(ETSAIState::Search);
		Command = ComputeDriveTowards(Owner->GetActorTransform(), ResolveWaypoint(LastKnownTargetLocation, Now), 0.8f, ArriveRadius);
		// Stronger side: keep pressing to the last known position rather than giving up on a timer
		// (a 1 v 3 enemy that broke contact is worth hunting down; capped so it never hunts for ever).
		if (bAssessOdds && LastOdds >= 1.5f && SearchUntilTime - Now < 2.0 && Now - SearchStartTime < SearchSeconds * 3.f)
		{
			SearchUntilTime = Now + 2.0;
		}
		if (Now >= NextSearchLogTime)
		{
			NextSearchLogTime = Now + 3.0;
			UE_LOG(LogTankSim, Log, TEXT("[TankAI] %s: searching - %.0fm to the last known position, speed %.1f m/s, command (%.2f, %.2f), %s."),
				*Owner->GetName(), FVector::Dist2D(Owner->GetActorLocation(), LastKnownTargetLocation) / 100.f, GetForwardSpeed() / 100.f,
				Command.X, Command.Y, *DescribeOdds());
		}
	}
	else if (FormationLeader && !IsTankDestroyed(FormationLeader))
	{
		SearchUntilTime = 0.0;
		SetState(ETSAIState::Formation);
		Command = TickFormation(FormationLeader);
	}
	else
	{
		if (FormationLeader)
		{
			// The leader is gone. The next tank in line takes over and the rest close up on it -
			// otherwise every survivor would drive off on its own.
			UTSTankAIComponent* Successor = nullptr;
			TArray<UTSTankAIComponent*> Troop;
			for (TActorIterator<AActor> It(World); It; ++It)
			{
				UTSTankAIComponent* Other = It->FindComponentByClass<UTSTankAIComponent>();
				if (Other && Other->FormationLeader == FormationLeader && !IsTankDestroyed(*It))
				{
					Troop.Add(Other);
					if (!Successor || Other->FormationSlot < Successor->FormationSlot)
					{
						Successor = Other;
					}
				}
			}

			const UTSTankAIComponent* OldLeaderAI = FormationLeader->FindComponentByClass<UTSTankAIComponent>();
			if (Successor)
			{
				if (OldLeaderAI)
				{
					Successor->PatrolPoints = OldLeaderAI->PatrolPoints;
					Successor->PatrolIndex = OldLeaderAI->PatrolIndex;
					Successor->bLoopPatrol = OldLeaderAI->bLoopPatrol;
					Successor->Formation = OldLeaderAI->Formation;
				}
				const int32 PromotedSlot = Successor->FormationSlot;
				for (UTSTankAIComponent* Member : Troop)
				{
					if (Member == Successor)
					{
						continue;
					}
					Member->FormationLeader = Successor->GetOwner();
					if (Member->FormationSlot > PromotedSlot)
					{
						--Member->FormationSlot;
					}
				}
				UE_LOG(LogTankSim, Log, TEXT("[TankAI] leader %s lost - %s takes command of %d tank(s)."),
					*GetNameSafe(FormationLeader), *GetNameSafe(Successor->GetOwner()), Troop.Num() - 1);
				Successor->FormationLeader = nullptr;
			}
		}

		if (FormationLeader)
		{
			// We became a follower of the successor this tick; pick it up next tick.
			Command = FVector2D::ZeroVector;
		}
		else if (PatrolPoints.Num() > 0)
		{
			SetState(ETSAIState::Patrol);
			Command = TickPatrol();
		}
		else
		{
			SetState(ETSAIState::Idle);
		}
	}

	Drive(Command, Now);
}

float UTSTankAIComponent::ComputeOddsRatio(float FriendlyStrength, float HostileStrength)
{
	if (HostileStrength <= KINDA_SMALL_NUMBER)
	{
		return 10.f;
	}
	return FMath::Min(10.f, FMath::Max(0.f, FriendlyStrength) / HostileStrength);
}

bool UTSTankAIComponent::ShouldWithdraw(float Odds, bool bCurrentlyWithdrawing, float InWithdrawOdds, float InRegroupOdds)
{
	// Start below WithdrawOdds; once going, keep going until RegroupOdds. Between the two, stay as we are.
	return bCurrentlyWithdrawing ? Odds < InRegroupOdds : Odds < InWithdrawOdds;
}

FString UTSTankAIComponent::DescribeOdds() const
{
	return bUseMorale
		? FString::Printf(TEXT("%d v %d, odds %.2f, morale %.2f"), LastFriendlyCount, LastHostileCount, LastOdds, Morale)
		: FString::Printf(TEXT("%d v %d, odds %.2f"), LastFriendlyCount, LastHostileCount, LastOdds);
}

void UTSTankAIComponent::ResumeHuntAfterKill(double Now)
{
	// After a kill, an enemy still known to us or our troop is hunted next. Measured: a leader that
	// broke off a search to kill a second tank went idle afterwards with the third one 130 m away.
	AActor* Owner = GetOwner();
	const UTSTankAIComponent* Leader = this;
	if (FormationLeader && !IsTankDestroyed(FormationLeader))
	{
		if (const UTSTankAIComponent* LeaderAI = FormationLeader->FindComponentByClass<UTSTankAIComponent>())
		{
			Leader = LeaderAI;
		}
	}
	TArray<UTSTankAIComponent*> Troop;
	Leader->GetTroop(Troop);
	Troop.AddUnique(this);

	const FKnownHostile* Freshest = nullptr;
	const AActor* FreshestActor = nullptr;
	for (const UTSTankAIComponent* Member : Troop)
	{
		for (const auto& Pair : Member->KnownHostiles)
		{
			if (Pair.Key.IsValid() && !IsTankDestroyed(Pair.Key.Get()) && (!Freshest || Pair.Value.LastSeen > Freshest->LastSeen))
			{
				Freshest = &Pair.Value;
				FreshestActor = Pair.Key.Get();
			}
		}
	}
	FVector Where;
	FString Source;
	if (Freshest)
	{
		Where = Freshest->Location;
		Source = FString::Printf(TEXT("%s, seen %.0fs ago"), *FreshestActor->GetName(), Now - Freshest->LastSeen);
	}
	else if (Now - PendingSearchTime < 60.0)
	{
		Where = PendingSearchLocation;
		Source = TEXT("the search it broke off");
	}
	else
	{
		return;
	}
	PendingSearchTime = -1000.0;
	LastKnownTargetLocation = Where;
	SearchUntilTime = Now + SearchSeconds;
	SearchStartTime = Now;
	UE_LOG(LogTankSim, Log, TEXT("[TankAI] %s: target down - hunting the next one (%s), %.0fm away."), *Owner->GetName(),
		*Source, FVector::Dist2D(Owner->GetActorLocation(), Where) / 100.f);
}

void UTSTankAIComponent::RefreshKnownHostiles(double Now)
{
	AActor* Owner = GetOwner();
	const FVector MyLocation = Owner->GetActorLocation();
	for (TActorIterator<ATSTankControllerBase> It(GetWorld()); It; ++It)
	{
		ATSTankControllerBase* Candidate = *It;
		if (!AreHostile(Owner, Candidate) || IsTankDestroyed(Candidate)
			|| FVector::DistSquared(MyLocation, Candidate->GetActorLocation()) > FMath::Square(DetectionRange))
		{
			continue;
		}
		if (HasLineOfSight(Candidate))
		{
			FKnownHostile& Known = KnownHostiles.FindOrAdd(Candidate);
			Known.Location = Candidate->GetActorLocation();
			Known.LastSeen = Now;
		}
	}
	// Forget the dead and the long unseen.
	for (auto It = KnownHostiles.CreateIterator(); It; ++It)
	{
		// While withdrawing, an enemy we hid from is still there: forgetting it would make the odds
		// "improve" the moment we got out of sight, and send us straight back (measured, 23 s after
		// breaking contact). Only a confirmed kill removes it then.
		const bool bExpired = !bWithdrawing && Now - It->Value.LastSeen > KnownHostileMemorySeconds;
		if (!It->Key.IsValid() || IsTankDestroyed(It->Key.Get()) || bExpired)
		{
			It.RemoveCurrent();
		}
	}
}

void UTSTankAIComponent::AssessOdds(double Now)
{
	AActor* Owner = GetOwner();
	const FVector MyLocation = Owner->GetActorLocation();

	// Our side, and what the friendlies near us have seen: a troop shares its contacts.
	float Friendly = 0.f;
	int32 FriendlyCount = 0;
	TMap<AActor*, FVector> Hostiles;
	for (TActorIterator<ATSTankControllerBase> It(GetWorld()); It; ++It)
	{
		ATSTankControllerBase* Tank = *It;
		if (IsTankDestroyed(Tank) || GetEffectiveTeam(Tank) == INDEX_NONE || AreHostile(Owner, Tank)
			|| FVector::DistSquared(MyLocation, Tank->GetActorLocation()) > FMath::Square(SupportRadius))
		{
			continue;
		}
		Friendly += FMath::Clamp(GetHealthFraction(Tank), 0.05f, 1.f);
		++FriendlyCount;
		// Contacts reported by a friend are copied into OUR memory, not just looked up: otherwise what a
		// tank knew died with it, and the last survivor of a troop sat idle at "1 v 0" while the three
		// tanks that had just killed its friends were 150 m away (measured).
		const UTSTankAIComponent* FriendAI = Tank->FindComponentByClass<UTSTankAIComponent>();
		if (FriendAI && FriendAI != this)
		{
			for (const auto& Pair : FriendAI->KnownHostiles)
			{
				if (Pair.Key.IsValid() && !IsTankDestroyed(Pair.Key.Get()))
				{
					FKnownHostile& Mine = KnownHostiles.FindOrAdd(Pair.Key);
					if (Pair.Value.LastSeen > Mine.LastSeen)
					{
						Mine = Pair.Value;
					}
				}
			}
		}
	}
	for (const auto& Pair : KnownHostiles)
	{
		if (Pair.Key.IsValid() && !IsTankDestroyed(Pair.Key.Get())
			&& (bWithdrawing || Now - Pair.Value.LastSeen <= KnownHostileMemorySeconds))
		{
			Hostiles.FindOrAdd(Pair.Key.Get()) = Pair.Value.Location;
		}
	}

	float Hostile = 0.f;
	FVector Centroid = FVector::ZeroVector;
	for (const auto& Pair : Hostiles)
	{
		Hostile += FMath::Clamp(GetHealthFraction(Pair.Key), 0.05f, 1.f);
		Centroid += Pair.Value;
	}
	if (Hostiles.Num() > 0)
	{
		HostileCentroid = Centroid / Hostiles.Num();
	}

	const float PrevOdds = LastOdds;
	LastFriendlyStrength = Friendly;
	LastHostileStrength = Hostile;
	LastFriendlyCount = FriendlyCount;
	LastHostileCount = Hostiles.Num();
	LastOdds = ComputeOddsRatio(Friendly, Hostile);
	if (Hostiles.Num() > 0 && !FMath::IsNearlyEqual(PrevOdds, LastOdds, 0.05f))
	{
		UE_LOG(LogTankSim, Log, TEXT("[TankAI] %s: odds now %s (strength %.1f v %.1f)."), *Owner->GetName(), *DescribeOdds(),
			Friendly, Hostile);
	}

	UpdateMorale(Now);

	// Broken: fall back whatever the odds, alone if need be - a broken crew does not wait for orders.
	if (bUseMorale && Morale < BrokenMorale && !bWithdrawing && Hostiles.Num() > 0)
	{
		bWithdrawForMorale = true;
		StartWithdraw(Now);
		bWithdrawForMorale = bWithdrawing;
		return;
	}
	if (bWithdrawing && bWithdrawForMorale)
	{
		if (Morale >= RallyMorale && !ShouldWithdraw(LastOdds, true, ComputeEffectiveWithdrawOdds(WithdrawOdds, Morale, ShakenMorale), RegroupOdds))
		{
			EndWithdraw(*FString::Printf(TEXT("crew rallied, %s"), *DescribeOdds()), Now);
			bWithdrawForMorale = false;
		}
		return;
	}

	if (!bAssessOdds)
	{
		return;
	}
	const float EffectiveWithdrawOdds = bUseMorale ? ComputeEffectiveWithdrawOdds(WithdrawOdds, Morale, ShakenMorale) : WithdrawOdds;
	// A troop withdraws together: the leader decides, followers go with it. Each follower deciding for
	// itself split a troop in two (measured: one tank 60 m one way, the other 120 m up a hill, alone).
	if (FormationLeader && !IsTankDestroyed(FormationLeader))
	{
		if (const UTSTankAIComponent* LeaderAI = FormationLeader->FindComponentByClass<UTSTankAIComponent>())
		{
			if (LeaderAI->bWithdrawing && !bWithdrawing)
			{
				StartWithdraw(Now);
			}
			else if (!LeaderAI->bWithdrawing && bWithdrawing)
			{
				EndWithdraw(TEXT("troop leader is back in the fight"), Now);
			}
			return;
		}
	}
	if (bWithdrawing)
	{
		if (!ShouldWithdraw(LastOdds, true, EffectiveWithdrawOdds, RegroupOdds))
		{
			EndWithdraw(*FString::Printf(TEXT("odds back to %s"), *DescribeOdds()), Now);
		}
	}
	else if (Hostiles.Num() > 0 && Now >= WithdrawCooldownUntil && ShouldWithdraw(LastOdds, false, EffectiveWithdrawOdds, RegroupOdds))
	{
		StartWithdraw(Now);
	}
}

bool UTSTankAIComponent::IsHiddenFromKnownHostiles(const FVector& GroundPoint, double Now) const
{
	for (const auto& Pair : KnownHostiles)
	{
		if (AActor* Hostile = Pair.Key.Get())
		{
			if ((bWithdrawing || Now - Pair.Value.LastSeen <= KnownHostileMemorySeconds) && !IsHiddenFrom(Hostile, GroundPoint))
			{
				return false;
			}
		}
	}
	return true;
}

bool UTSTankAIComponent::FindWithdrawPoint(FVector& OutPoint) const
{
	const AActor* Owner = GetOwner();
	const FVector MyLocation = Owner->GetActorLocation();
	const double Now = GetWorld()->GetTimeSeconds();
	const FVector Away = (MyLocation - HostileCentroid).GetSafeNormal2D();
	if (Away.IsNearlyZero())
	{
		return false;
	}

	// The nearest friend that is further from the enemy than we are: falling back means falling back ON
	// someone. With none, straight away from the enemy.
	const FVector* RallyTo = nullptr;
	FVector Rally;
	float BestRally = BIG_NUMBER;
	const float MyEnemyDist = FVector::Dist2D(MyLocation, HostileCentroid);
	for (TActorIterator<ATSTankControllerBase> It(GetWorld()); It; ++It)
	{
		if (*It == Owner || IsTankDestroyed(*It) || GetEffectiveTeam(*It) == INDEX_NONE || AreHostile(Owner, *It))
		{
			continue;
		}
		const FVector L = It->GetActorLocation();
		const float D = FVector::Dist2D(MyLocation, L);
		if (FVector::Dist2D(L, HostileCentroid) > MyEnemyDist + 2000.f && D < BestRally)
		{
			BestRally = D;
			Rally = L;
			RallyTo = &Rally;
		}
	}

	float BestScore = -BIG_NUMBER;
	int32 Tested = 0, Hidden = 0;
	static const float Fractions[] = { 0.5f, 1.f };
	for (const float Fraction : Fractions)
	{
		for (int32 Step = -4; Step <= 4; ++Step) // +-80 degrees either side of straight away
		{
			FVector Candidate = MyLocation + Away.RotateAngleAxis(Step * 20.f, FVector::UpVector) * WithdrawDistance * Fraction;
			if (FVector::Dist2D(Candidate, HostileCentroid) < MyEnemyDist + 2000.f)
			{
				continue; // Must actually open the range.
			}
			if (ProjectToDrivableGround(Candidate) != 0)
			{
				continue;
			}
			++Tested;
			const bool bHidden = IsHiddenFromKnownHostiles(Candidate, Now);
			Hidden += bHidden ? 1 : 0;
			// Climbing is slow for a 30-tonne tank and skylines it on the way up (measured: a fallback 9 m up
			// a hill stalled for 44 s and the tank died alone). Downhill and level ground win.
			const float Climb = FMath::Max(0.f, static_cast<float>(Candidate.Z - (MyLocation.Z - GetPivotHeightAboveGround())));
			float Score = (bHidden ? 20000.f : 0.f) + 0.3f * FVector::Dist2D(Candidate, HostileCentroid) - 0.2f * FVector::Dist2D(MyLocation, Candidate)
				- 8.f * Climb;
			if (RallyTo)
			{
				Score -= 0.5f * FVector::Dist2D(Candidate, *RallyTo);
			}
			if (Score > BestScore)
			{
				BestScore = Score;
				OutPoint = Candidate;
			}
		}
	}
	UE_LOG(LogTankSim, Log, TEXT("[TankAI] %s: withdraw search - %d tested, %d hidden from every known enemy%s."),
		*Owner->GetName(), Tested, Hidden, RallyTo ? *FString::Printf(TEXT(", rallying on a friend %.0fm away"), BestRally / 100.f) : TEXT(""));
	return Tested > 0;
}

void UTSTankAIComponent::StartWithdraw(double Now)
{
	FVector Point = FVector::ZeroVector;
	bool bFound = false;
	// A follower falls back to a spot beside its leader's fallback point, in formation order.
	if (FormationLeader && !IsTankDestroyed(FormationLeader))
	{
		const UTSTankAIComponent* LeaderAI = FormationLeader->FindComponentByClass<UTSTankAIComponent>();
		if (LeaderAI && LeaderAI->bWithdrawing)
		{
			const FVector Away = (LeaderAI->WithdrawPoint - HostileCentroid).GetSafeNormal2D();
			const FVector Side = FVector::CrossProduct(FVector::UpVector, Away);
			const float Spacing = LeaderAI->FormationSpacing;
			const float Offset = ((FormationSlot % 2 == 1) ? 1.f : -1.f) * ((FormationSlot + 1) / 2) * Spacing;
			for (const float Scale : { 1.f, 0.5f, 0.f })
			{
				Point = LeaderAI->WithdrawPoint + Side * Offset * Scale;
				if (ProjectToDrivableGround(Point) == 0)
				{
					bFound = true;
					break;
				}
			}
		}
	}
	if (!bFound)
	{
		bFound = FindWithdrawPoint(Point);
	}
	if (!bFound)
	{
		// Nowhere to go: stand and fight, and look again later.
		WithdrawCooldownUntil = Now + 10.0;
		UE_LOG(LogTankSim, Log, TEXT("[TankAI] %s: outnumbered (%s) but nowhere to fall back to - fighting."),
			*GetOwner()->GetName(), *DescribeOdds());
		return;
	}
	bWithdrawing = true;
	bWithdrawHasPoint = true;
	WithdrawPoint = Point;
	WithdrawStartTime = Now;
	WithdrawProgressTime = Now;
	WithdrawHoldUntil = -1.0;
	WithdrawBestDistance = FVector::Dist2D(GetOwner()->GetActorLocation(), Point);
	WithdrawBestHeadingError = 180.f;
	bWithdrawTurnedAway = false;
	WithdrawLegs = 0;
	bTakingCover = false;
	bRepositioning = false;
	UE_LOG(LogTankSim, Log, TEXT("[TankAI] %s: WITHDRAWING - %s (%s), falling back %.0fm."),
		*GetOwner()->GetName(), bWithdrawForMorale ? TEXT("crew broken") : TEXT("outnumbered"),
		*DescribeOdds(), WithdrawBestDistance / 100.f);
}

void UTSTankAIComponent::EndWithdraw(const TCHAR* Why, double Now)
{
	UE_LOG(LogTankSim, Log, TEXT("[TankAI] %s: withdrawal over (%s) after %.0fs."), *GetOwner()->GetName(), Why, Now - WithdrawStartTime);
	bWithdrawing = false;
	bWithdrawForMorale = false;
	WithdrawCooldownUntil = Now + 15.0;
}

FVector2D UTSTankAIComponent::TickWithdraw(double Now)
{
	AActor* Owner = GetOwner();

	// Keep the gun on the nearest threat on the way out, and shoot if one closes right in.
	if (AActor* Target = CurrentTarget.Get())
	{
		if (Weapon)
		{
			Weapon->AimTurretAuthority(Target->GetActorLocation() + FVector(0.f, 0.f, AimHeight));
		}
	}

	if (WithdrawHoldUntil >= 0.0)
	{
		// At the fallback point: wait for friends. An enemy that finds us here is fought from here -
		// a cornered tank shoots back (TickEngage also lets it shift to a firing position nearby).
		AActor* Seen = CurrentTarget.Get();
		const bool bSpotted = Seen && HasLineOfSight(Seen);
		if (Now >= WithdrawHoldUntil)
		{
			if (bSpotted && WithdrawLegs < 3)
			{
				// Found and still outnumbered: fall back again rather than fight a losing fight.
				++WithdrawLegs;
				UE_LOG(LogTankSim, Log, TEXT("[TankAI] %s: found at the fallback point (%s) - falling back again (leg %d)."),
					*Owner->GetName(), *DescribeOdds(), WithdrawLegs + 1);
				FVector Point;
				if (FindWithdrawPoint(Point))
				{
					WithdrawPoint = Point;
					WithdrawHoldUntil = -1.0;
					WithdrawStartTime = Now;
					WithdrawProgressTime = Now;
					WithdrawBestDistance = FVector::Dist2D(Owner->GetActorLocation(), Point);
					WithdrawBestHeadingError = 180.f;
					bWithdrawTurnedAway = false;
					return FVector2D::ZeroVector;
				}
			}
			else if (!bSpotted)
			{
				// Still outnumbered but unseen: stay hidden, the enemy has to come to us.
				WithdrawHoldUntil = Now + WithdrawHoldSeconds;
				UE_LOG(LogTankSim, Log, TEXT("[TankAI] %s: still outnumbered (%s) and unseen - staying hidden."),
					*Owner->GetName(), *DescribeOdds());
				return FVector2D::ZeroVector;
			}
			EndWithdraw(*FString::Printf(TEXT("cornered at %s - fighting"), *DescribeOdds()), Now);
			return FVector2D::ZeroVector;
		}
		if (bSpotted && FVector::Dist(Owner->GetActorLocation(), Seen->GetActorLocation()) <= EngageRange)
		{
			// Cornered: shoot from here. Driving off to look for a hull-down spot first got both tanks of a
			// troop killed on the move, 10-20 m from where they could already have fired (measured).
			// With no shot from here, TickEngage's hold-ground rule still lets it shift to one nearby.
			bCheckedHullDownForTarget = true;
			return TickEngage(Seen, Now);
		}
		return FVector2D::ZeroVector;
	}

	const float ToPoint = FVector::Dist2D(Owner->GetActorLocation(), WithdrawPoint);
	if (ToPoint <= 600.f)
	{
		WithdrawHoldUntil = Now + WithdrawHoldSeconds;
		const FVector MyGround = Owner->GetActorLocation() - FVector(0.f, 0.f, GetPivotHeightAboveGround());
		UE_LOG(LogTankSim, Log, TEXT("[TankAI] %s: fell back after %.0fs - hidden from the enemy: %s. Waiting for friends (%s)."),
			*Owner->GetName(), Now - WithdrawStartTime, IsHiddenFromKnownHostiles(MyGround, Now) ? TEXT("yes") : TEXT("no"), *DescribeOdds());
		return FVector2D::ZeroVector;
	}

	// Back out while the enemy can see us (front armour towards it); once out of sight, turn and drive.
	// Latched: once out of sight, turn round for good. Flipping between reverse and forward each time a
	// crest blinks the line of sight left the tank pivoting on the spot (measured: 13 s, no ground made).
	if (!bWithdrawTurnedAway && !(CurrentTarget.IsValid() && HasLineOfSight(CurrentTarget.Get())))
	{
		bWithdrawTurnedAway = true;
		WithdrawProgressTime = Now; // The turn itself takes time and is not "stuck".
		WithdrawBestHeadingError = 180.f;
		UE_LOG(LogTankSim, Log, TEXT("[TankAI] %s: out of the enemy's sight - turning round to drive out."), *Owner->GetName());
	}
	bool bReverse = false;
	float HeadingError = 0.f;
	FVector2D Command = DriveToPoint(WithdrawPoint, Now, 1.f, bReverse, HeadingError, /*bForwardOnly*/ bWithdrawTurnedAway);
	if (ToPoint > 600.f && HeadingError < 30.f && FMath::Abs(Command.X) > KINDA_SMALL_NUMBER)
	{
		Command.X = FMath::Sign(Command.X) * FMath::Max(FMath::Abs(Command.X), 0.9f);
	}

	if (ToPoint < WithdrawBestDistance - 100.f || HeadingError < WithdrawBestHeadingError - 10.f)
	{
		WithdrawBestDistance = FMath::Min(WithdrawBestDistance, ToPoint);
		WithdrawBestHeadingError = HeadingError;
		WithdrawProgressTime = Now;
	}
	else if (Now - WithdrawStartTime > 12.0 && Now - WithdrawProgressTime > 10.0)
	{
		EndWithdraw(TEXT("no progress - fighting where it stands"), Now);
		return FVector2D::ZeroVector;
	}
	if (Now - WithdrawStartTime > 90.0)
	{
		EndWithdraw(TEXT("took too long"), Now);
		return FVector2D::ZeroVector;
	}
	if (Now >= NextWithdrawLogTime)
	{
		NextWithdrawLogTime = Now + 3.0;
		UE_LOG(LogTankSim, Log, TEXT("[TankAI] %s: withdrawing - %.0fm to go, %s, speed %.1f m/s, %.0f deg off the line, %s."), *Owner->GetName(),
			ToPoint / 100.f, bReverse ? TEXT("reversing") : TEXT("forward"), GetForwardSpeed() / 100.f, HeadingError, *DescribeOdds());
	}
	return Command;
}

// --- Morale -----------------------------------------------------------------------------------------

float UTSTankAIComponent::ComputeEffectiveWithdrawOdds(float BaseWithdrawOdds, float InMorale, float InShakenMorale)
{
	return BaseWithdrawOdds + FMath::Max(0.f, InShakenMorale - InMorale);
}

float UTSTankAIComponent::ComputeMoralePenalty(float InMorale, float InShakenMorale)
{
	if (InShakenMorale <= KINDA_SMALL_NUMBER || InMorale >= InShakenMorale)
	{
		return 1.f;
	}
	return 1.f + FMath::Clamp((InShakenMorale - InMorale) / InShakenMorale, 0.f, 1.f);
}

void UTSTankAIComponent::SetMorale(float NewMorale)
{
	const float Old = Morale;
	Morale = FMath::Clamp(NewMorale, 0.f, 1.f);
	UE_LOG(LogTankSim, Log, TEXT("[TankAI] %s: morale set %.2f -> %.2f."), *GetNameSafe(GetOwner()), Old, Morale);
}

void UTSTankAIComponent::AdjustMorale(float Delta, const FString& Why)
{
	if (!bUseMorale || FMath::IsNearlyZero(Delta))
	{
		return;
	}
	const float Old = Morale;
	Morale = FMath::Clamp(Morale + (Delta < 0.f ? Delta * MoraleLossScale : Delta), 0.f, 1.f);
	auto Band = [this](float M) { return M < BrokenMorale ? TEXT("BROKEN") : M < ShakenMorale ? TEXT("SHAKEN") : TEXT("steady"); };
	if (FMath::Abs(Morale - Old) >= 0.04f || FCString::Strcmp(Band(Old), Band(Morale)) != 0)
	{
		UE_LOG(LogTankSim, Log, TEXT("[TankAI] %s: morale %.2f -> %.2f (%s) - %s."), *GetOwner()->GetName(), Old, Morale, *Why, Band(Morale));
	}
}

void UTSTankAIComponent::UpdateMorale(double Now)
{
	if (!bUseMorale)
	{
		return;
	}
	AActor* Owner = GetOwner();

	// Hit: health lost since the last check.
	const float Health = GetHealthFraction(Owner);
	if (Health < LastHealthFraction - 0.01f)
	{
		AdjustMorale(-(LastHealthFraction - Health) * 0.8f, FString::Printf(TEXT("hit, %.0f%% health"), Health * 100.f));
		LastCloseRoundTime = Now;
	}
	LastHealthFraction = Health;

	// Friends lost: anyone we counted as nearby last time who is now destroyed.
	for (auto It = KnownFriends.CreateIterator(); It; ++It)
	{
		AActor* Friend = It->Get();
		if (!Friend)
		{
			It.RemoveCurrent();
			continue;
		}
		if (IsTankDestroyed(Friend))
		{
			const bool bWasLeader = Friend == FormationLeader;
			AdjustMorale(bWasLeader ? -0.35f : -0.2f, FString::Printf(TEXT("%s %s destroyed"),
				bWasLeader ? TEXT("troop leader") : TEXT("friend"), *Friend->GetName()));
			LastCloseRoundTime = Now;
			It.RemoveCurrent();
		}
		else if (FVector::DistSquared(Owner->GetActorLocation(), Friend->GetActorLocation()) > FMath::Square(SupportRadius))
		{
			It.RemoveCurrent();
		}
	}
	for (TActorIterator<ATSTankControllerBase> It(GetWorld()); It; ++It)
	{
		if (*It != Owner && !IsTankDestroyed(*It) && GetEffectiveTeam(*It) != INDEX_NONE && !AreHostile(Owner, *It)
			&& FVector::DistSquared(Owner->GetActorLocation(), It->GetActorLocation()) <= FMath::Square(SupportRadius))
		{
			KnownFriends.Add(*It);
		}
	}

	// Quiet time restores the crew, up to its base.
	if (Now - LastCloseRoundTime > 10.0 && Morale < BaseMorale)
	{
		Morale = FMath::Min(BaseMorale, Morale + MoraleRecoveryPerSecond);
		if (FMath::IsNearlyEqual(Morale, RallyMorale, MoraleRecoveryPerSecond * 0.5f) || FMath::IsNearlyEqual(Morale, ShakenMorale, MoraleRecoveryPerSecond * 0.5f))
		{
			UE_LOG(LogTankSim, Log, TEXT("[TankAI] %s: morale recovering - %.2f."), *Owner->GetName(), Morale);
		}
	}
}

// --- Bounding overwatch ---------------------------------------------------------------------------

void UTSTankAIComponent::GetTroop(TArray<UTSTankAIComponent*>& OutMembers) const
{
	OutMembers.Reset();
	OutMembers.Add(const_cast<UTSTankAIComponent*>(this));
	for (TActorIterator<ATSTankControllerBase> It(GetWorld()); It; ++It)
	{
		UTSTankAIComponent* Other = It->FindComponentByClass<UTSTankAIComponent>();
		if (Other && Other != this && Other->FormationLeader == GetOwner() && !IsTankDestroyed(*It))
		{
			OutMembers.Add(Other);
		}
	}
}

const UTSTankAIComponent* UTSTankAIComponent::GetBoundingLeader() const
{
	if (!FormationLeader)
	{
		return bBoundingActive ? this : nullptr;
	}
	if (IsTankDestroyed(FormationLeader))
	{
		return nullptr;
	}
	const UTSTankAIComponent* LeaderAI = FormationLeader->FindComponentByClass<UTSTankAIComponent>();
	return LeaderAI && LeaderAI->bBoundingActive ? LeaderAI : nullptr;
}

void UTSTankAIComponent::UpdateBoundingLeader(double Now)
{
	if (FormationLeader)
	{
		return; // Only a leader plans.
	}
	AActor* Owner = GetOwner();
	TArray<UTSTankAIComponent*> Troop;
	GetTroop(Troop);

	// Advancing on a known enemy position with at least one other tank, and not in a fight or retreat.
	const bool bAdvancing = Now < SearchUntilTime && !CurrentTarget.IsValid() && !bWithdrawing && !bTakingCover;
	const float ToObjective = FVector::Dist2D(Owner->GetActorLocation(), LastKnownTargetLocation);
	const bool bWant = bBoundingOverwatch && bAdvancing && Troop.Num() >= 2 && ToObjective > BoundEndRadius
		&& (!bBoundingActive || Now - BoundingStartTime < BoundingMaxSeconds);

	if (!bWant)
	{
		if (bBoundingActive)
		{
			bBoundingActive = false;
			UE_LOG(LogTankSim, Log, TEXT("[TankAI] %s: bounding overwatch over after %d bound(s), %.0fs (%s)."), *Owner->GetName(),
				BoundNumber, Now - BoundingStartTime,
				CurrentTarget.IsValid() ? TEXT("contact") : ToObjective <= BoundEndRadius ? TEXT("objective reached")
				: Troop.Num() < 2 ? TEXT("troop lost") : bWithdrawing || bTakingCover ? TEXT("falling back") : TEXT("search over"));
		}
		return;
	}

	if (!bBoundingActive)
	{
		bBoundingActive = true;
		BoundingObjective = LastKnownTargetLocation;
		BoundingStartTime = Now;
		BoundStartTime = Now;
		BoundNumber = 0;
		BoundingMovingElement = 0;
		bBoundingPaused = false;
		UE_LOG(LogTankSim, Log, TEXT("[TankAI] %s: BOUNDING OVERWATCH on the last known position %.0fm away, %d tanks - bound 1: element 0 moves."),
			*Owner->GetName(), ToObjective / 100.f, Troop.Num());
	}
	// A slow advance would otherwise time the search out half way.
	SearchUntilTime = FMath::Max(SearchUntilTime, Now + 2.0);
	BoundingObjective = LastKnownTargetLocation;

	// Contact anywhere in the troop: nobody moves, everybody covers.
	bool bContact = false;
	for (const UTSTankAIComponent* Member : Troop)
	{
		bContact |= Member->CurrentTarget.IsValid() || Member->bWithdrawing || Member->bTakingCover;
	}
	if (bContact != bBoundingPaused)
	{
		bBoundingPaused = bContact;
		UE_LOG(LogTankSim, Log, TEXT("[TankAI] %s: bounding %s."), *Owner->GetName(), bContact ? TEXT("PAUSED - troop in contact") : TEXT("resumed"));
		BoundStartTime = Now;
	}
	if (bBoundingPaused)
	{
		return;
	}

	// Swap once every member of the moving element has finished its bound (or the bound timed out).
	bool bAnyMover = false, bAllDone = true;
	for (const UTSTankAIComponent* Member : Troop)
	{
		if (Member->GetBoundingElement() == BoundingMovingElement)
		{
			bAnyMover = true;
			bAllDone &= Member->MyBoundNumber == BoundNumber && Member->bMyBoundDone;
		}
	}
	if (!bAnyMover || bAllDone || Now - BoundStartTime > BoundTimeoutSeconds)
	{
		const bool bTimedOut = bAnyMover && !bAllDone;
		BoundingMovingElement ^= 1;
		++BoundNumber;
		BoundStartTime = Now;
		UE_LOG(LogTankSim, Log, TEXT("[TankAI] %s: bound %d%s - element %d now moves, element %d covers (%.0fm to the objective)."),
			*Owner->GetName(), BoundNumber + 1, bTimedOut ? TEXT(" (last bound timed out)") : TEXT(""),
			BoundingMovingElement, BoundingMovingElement ^ 1, ToObjective / 100.f);
	}
}

FVector2D UTSTankAIComponent::TickBounding(double Now)
{
	AActor* Owner = GetOwner();
	const UTSTankAIComponent* Leader = GetBoundingLeader();
	if (!Leader)
	{
		return FVector2D::ZeroVector;
	}
	const FVector Objective = Leader->BoundingObjective;

	// Every gun in the troop covers the objective, mover and overwatch alike.
	if (Weapon)
	{
		Weapon->AimTurretAuthority(Objective + FVector(0.f, 0.f, AimHeight));
	}

	if (Leader->bBoundingPaused || GetBoundingElement() != Leader->BoundingMovingElement)
	{
		return FVector2D::ZeroVector; // Overwatch: halted, gun on the objective.
	}

	// Moving element: plan this bound once.
	if (MyBoundNumber != Leader->BoundNumber)
	{
		MyBoundNumber = Leader->BoundNumber;
		bMyBoundDone = false;
		MyBoundStartTime = Now;
		const FVector MyLocation = Owner->GetActorLocation();
		const FVector ToObjective = (Objective - MyLocation).GetSafeNormal2D();
		const float Remaining = FVector::Dist2D(MyLocation, Objective) - BoundEndRadius * 0.5f;
		bool bPlanned = false;
		for (const float Scale : { 1.f, 0.6f, 0.3f })
		{
			FVector Point = MyLocation + ToObjective * FMath::Min(BoundDistance * Scale, FMath::Max(Remaining, 0.f));
			if (FVector::Dist2D(Point, MyLocation) > 500.f && ProjectToDrivableGround(Point) == 0)
			{
				MyBoundPoint = Point;
				bPlanned = true;
				break;
			}
		}
		if (!bPlanned)
		{
			bMyBoundDone = true;
			UE_LOG(LogTankSim, Log, TEXT("[TankAI] %s: bound %d - no ground to move to, covering instead."), *Owner->GetName(), MyBoundNumber + 1);
			return FVector2D::ZeroVector;
		}
		MyBoundProgressTime = Now;
		MyBoundBestDistance = FVector::Dist2D(MyLocation, MyBoundPoint);
		UE_LOG(LogTankSim, Log, TEXT("[TankAI] %s: bound %d - moving %.0fm while element %d covers."), *Owner->GetName(),
			MyBoundNumber + 1, FVector::Dist2D(MyLocation, MyBoundPoint) / 100.f, Leader->BoundingMovingElement ^ 1);
	}
	if (bMyBoundDone)
	{
		return FVector2D::ZeroVector;
	}

	const float ToPoint = FVector::Dist2D(Owner->GetActorLocation(), MyBoundPoint);
	if (ToPoint < MyBoundBestDistance - 100.f)
	{
		MyBoundBestDistance = ToPoint;
		MyBoundProgressTime = Now;
	}
	const bool bArrived = ToPoint <= 600.f;
	const bool bStalled = Now - MyBoundProgressTime > BoundStallSeconds + 4.0 * (Now - MyBoundStartTime < 10.0); // pivoting first is not a stall
	if (bArrived || bStalled || Now - MyBoundStartTime > BoundTimeoutSeconds - 1.0)
	{
		bMyBoundDone = true;
		UE_LOG(LogTankSim, Log, TEXT("[TankAI] %s: bound %d %s after %.0fs (%.0fm short)."), *Owner->GetName(), MyBoundNumber + 1,
			bArrived ? TEXT("complete") : bStalled ? TEXT("stalled") : TEXT("timed out"), Now - MyBoundStartTime, ToPoint / 100.f);
		return FVector2D::ZeroVector;
	}
	bool bReverse = false;
	float HeadingError = 0.f;
	FVector2D Command = DriveToPoint(MyBoundPoint, Now, 1.f, bReverse, HeadingError, /*bForwardOnly*/ true);
	if (ToPoint > 600.f && HeadingError < 30.f && Command.X > KINDA_SMALL_NUMBER)
	{
		Command.X = FMath::Max(Command.X, 0.9f);
	}
	if (Now >= NextBoundLogTime)
	{
		NextBoundLogTime = Now + 3.0;
		UE_LOG(LogTankSim, Log, TEXT("[TankAI] %s: bounding - %.0fm to go, speed %.1f m/s."), *Owner->GetName(), ToPoint / 100.f, GetForwardSpeed() / 100.f);
	}
	return Command;
}

void UTSTankAIComponent::UpdatePerception(double Now)
{
	AActor* Owner = GetOwner();
	const FVector MyLocation = Owner->GetActorLocation();
	RefreshKnownHostiles(Now);

	// Keep the current target while it is alive, in range and visible - swapping targets every half
	// second would make the turret dither between them.
	if (AActor* Existing = CurrentTarget.Get())
	{
		const bool bKeep = !IsTankDestroyed(Existing)
			&& FVector::Dist(MyLocation, Existing->GetActorLocation()) <= DetectionRange * 1.1f
			&& HasLineOfSight(Existing);
		if (bKeep)
		{
			return;
		}
		const bool bKilled = IsTankDestroyed(Existing);
		if (bKilled && HitsOnTarget > 0)
		{
			AdjustMorale(0.15f, FString::Printf(TEXT("killed %s"), *Existing->GetName()));
		}
		UE_LOG(LogTankSim, Log, TEXT("[TankAI] %s: lost target %s (%s)."), *Owner->GetName(), *Existing->GetName(),
			bKilled ? TEXT("destroyed") : TEXT("out of sight or range - searching"));
		CurrentTarget.Reset();
		if (!bKilled)
		{
			LastKnownTargetLocation = Existing->GetActorLocation();
			SearchUntilTime = Now + SearchSeconds;
			SearchStartTime = Now;
		}
		else
		{
			ResumeHuntAfterKill(Now);
		}
	}

	AActor* Best = nullptr;
	float BestDistSq = FMath::Square(DetectionRange);
	for (TActorIterator<ATSTankControllerBase> It(GetWorld()); It; ++It)
	{
		ATSTankControllerBase* Candidate = *It;
		if (!AreHostile(Owner, Candidate) || IsTankDestroyed(Candidate))
		{
			continue;
		}
		const float DistSq = FVector::DistSquared(MyLocation, Candidate->GetActorLocation());
		if (DistSq < BestDistSq && HasLineOfSight(Candidate))
		{
			Best = Candidate;
			BestDistSq = DistSq;
		}
	}

	if (Best)
	{
		if (Now < SearchUntilTime)
		{
			// Do not forget who we were hunting: once this contact is dead, go back to it.
			PendingSearchLocation = LastKnownTargetLocation;
			PendingSearchTime = Now;
		}
		CurrentTarget = Best;
		TargetAcquiredTime = Now;
		SearchUntilTime = 0.0;
		ShotsAtTarget = 0;
		FiringLineMaskedUntil = 0.0;
		bMaskedRepositionPending = false;
		HitsOnTarget = 0;
		bCheckedHullDownForTarget = false;
		bRepositioning = false;
		AimCorrection = FVector::ZeroVector;
		RollAimError(Best);
		UE_LOG(LogTankSim, Log, TEXT("[TankAI] %s: CONTACT %s at %.0fm."), *Owner->GetName(), *Best->GetName(),
			FMath::Sqrt(BestDistSq) / 100.f);
	}
}

bool UTSTankAIComponent::HasLineOfSight(const AActor* Target) const
{
	const AActor* Owner = GetOwner();
	if (!Owner || !Target)
	{
		return false;
	}

	// From roughly the commander's hatch to the target's turret ring.
	const FVector From = Owner->GetActorLocation() + FVector(0.f, 0.f, 300.f);
	const FVector To = Target->GetActorLocation() + FVector(0.f, 0.f, AimHeight);

	FCollisionQueryParams Params(SCENE_QUERY_STAT(TSTankAILineOfSight), false, Owner);
	FHitResult Hit;
	if (!GetWorld()->LineTraceSingleByChannel(Hit, From, To, ECC_Visibility, Params))
	{
		return true;
	}

	// Hitting the target itself, or anything attached to it, is a clear view of it.
	const AActor* HitActor = Hit.GetActor();
	return HitActor && (HitActor == Target || HitActor->IsAttachedTo(Target) || HitActor->GetOwner() == Target);
}

bool UTSTankAIComponent::HasClearShot(const AActor* Target, const FVector& AimPoint) const
{
	const AActor* Owner = GetOwner();
	const FVector Muzzle = Owner->GetActorLocation() + FVector(0.f, 0.f, GunHeight);

	FCollisionQueryParams Params(SCENE_QUERY_STAT(TSTankAIFiringLine), false, Owner);
	FHitResult Hit;
	if (!GetWorld()->LineTraceSingleByChannel(Hit, Muzzle, AimPoint, ECC_Visibility, Params))
	{
		return true;
	}
	const AActor* HitActor = Hit.GetActor();
	if (HitActor && (HitActor == Target || HitActor->IsAttachedTo(Target) || HitActor->GetOwner() == Target))
	{
		return true;
	}
	// Something in the way, but only a few metres short of the target (its own cover, the ground at
	// its tracks) still counts as a shot worth taking.
	return Hit.Distance >= FVector::Dist(Muzzle, AimPoint) - 500.f;
}

FVector2D UTSTankAIComponent::TickPatrol()
{
	const AActor* Owner = GetOwner();

	// Skip any point that has been deleted from the level.
	PatrolPoints.RemoveAll([](const TObjectPtr<AActor>& P) { return !IsValid(P); });
	if (PatrolPoints.Num() == 0)
	{
		return FVector2D::ZeroVector;
	}
	PatrolIndex = FMath::Clamp(PatrolIndex, 0, PatrolPoints.Num() - 1);

	const FVector Goal = PatrolPoints[PatrolIndex]->GetActorLocation();
	const bool bArrived = FVector::Dist2D(Owner->GetActorLocation(), Goal) <= ArriveRadius;
	const FVector2D Command = bArrived ? FVector2D::ZeroVector
		: ComputeDriveTowards(Owner->GetActorTransform(), ResolveWaypoint(Goal, GetWorld()->GetTimeSeconds()), PatrolThrottle, ArriveRadius * 0.5f);

	if (bArrived)
	{
		// Reached: next point.
		if (PatrolPoints.Num() > 1)
		{
			if (bLoopPatrol)
			{
				PatrolIndex = (PatrolIndex + 1) % PatrolPoints.Num();
			}
			else
			{
				if (PatrolIndex + PatrolDirection < 0 || PatrolIndex + PatrolDirection >= PatrolPoints.Num())
				{
					PatrolDirection = -PatrolDirection;
				}
				PatrolIndex += PatrolDirection;
			}
		}
	}
	return Command;
}

FVector2D UTSTankAIComponent::TickFormation(const AActor* Leader)
{
	const AActor* Owner = GetOwner();

	const UTSTankAIComponent* LeaderAI = Leader->FindComponentByClass<UTSTankAIComponent>();
	const ETSAIFormation TroopFormation = LeaderAI ? LeaderAI->Formation : Formation;
	const float Spacing = LeaderAI ? LeaderAI->FormationSpacing : FormationSpacing;

	const FVector Slot = ComputeFormationSlot(Leader->GetActorTransform(), TroopFormation, FormationSlot, Spacing);
	const FVector LeaderForward = FRotator(0.f, Leader->GetActorRotation().Yaw, 0.f).Vector();

	// Match the leader's speed, plus a correction for being ahead of or behind the slot.
	float LeaderThrottle = 0.f;
	if (const UTSTankControlComponent* LeaderControl = Leader->FindComponentByClass<UTSTankControlComponent>())
	{
		LeaderThrottle = LeaderControl->GetCurrentDriveInput().X;
	}

	const FVector ToSlot = Slot - Owner->GetActorLocation();
	const float AlongError = FVector::DotProduct(ToSlot, LeaderForward);
	const float SlotDistance = FVector2D(ToSlot.X, ToSlot.Y).Size();

	// Leader halted and we keep getting stuck on the way to the slot (a rock, a ditch, a slope the
	// tank cannot climb): the slot is not reachable from here. Hold where we are until the leader moves
	// on, instead of backing up and ramming the same obstacle every few seconds (measured: 4 cycles in 25 s).
	const double Now = GetWorld()->GetTimeSeconds();
	RecentRecoverTimes.RemoveAll([Now](double T) { return Now - T > 30.0; });
	if (FMath::IsNearlyZero(LeaderThrottle) && RecentRecoverTimes.Num() >= 2)
	{
		if (!bHoldingOffSlot)
		{
			bHoldingOffSlot = true;
			UE_LOG(LogTankSim, Log, TEXT("[TankAI] %s: cannot reach formation slot (%.0fm off) - holding until %s moves."),
				*Owner->GetName(), SlotDistance / 100.f, *Leader->GetName());
		}
		return FVector2D::ZeroVector;
	}
	if (bHoldingOffSlot && !FMath::IsNearlyZero(LeaderThrottle))
	{
		bHoldingOffSlot = false;
		RecentRecoverTimes.Reset();
	}

	if (SlotDistance > Spacing * 2.f)
	{
		// Well out of position (just spawned, or left behind): drive straight to the slot.
		return ComputeDriveTowards(Owner->GetActorTransform(), ResolveWaypoint(Slot, GetWorld()->GetTimeSeconds()), 1.f, ArriveRadius * 0.5f);
	}

	if (FMath::IsNearlyZero(LeaderThrottle) && SlotDistance < ArriveRadius)
	{
		// Leader halted and we are on station: halt too. Without this the follower circles its slot.
		return FVector2D::ZeroVector;
	}

	// Steer at a point ahead of the slot so we settle onto the leader's heading.
	const FVector2D Steer = ComputeDriveTowards(Owner->GetActorTransform(), Slot + LeaderForward * FormationLookAheadCm, 1.f, 0.f);
	const float Throttle = FMath::Clamp(LeaderThrottle + AlongError / Spacing, -0.4f, 1.f);
	return FVector2D(Throttle, Steer.Y);
}

int32 UTSTankAIComponent::ProjectToDrivableGround(FVector& InOutPoint) const
{
	UWorld* World = GetWorld();
	// Visibility channel: see IsHiddenFrom for why a WorldStatic query cannot be used on WarZone.
	FCollisionQueryParams Params(SCENE_QUERY_STAT(TSTankAIGround), false, GetOwner());
	FHitResult Ground;
	if (!World->LineTraceSingleByChannel(Ground, InOutPoint + FVector(0.f, 0.f, 10000.f), InOutPoint - FVector(0.f, 0.f, 20000.f),
		ECC_Visibility, Params) || Cast<APawn>(Ground.GetActor()))
	{
		return 1; // Off the map, or another tank is standing there.
	}
	if (Ground.ImpactNormal.Z < 0.8f)
	{
		return 2; // Too steep to stop on.
	}
	InOutPoint = Ground.ImpactPoint;
	UNavigationSystemV1* NavSys = bUseNavMesh ? FNavigationSystem::GetCurrent<UNavigationSystemV1>(World) : nullptr;
	if (NavSys && NavSys->GetDefaultNavDataInstance(FNavigationSystem::DontCreate))
	{
		FNavLocation OnNav;
		if (!NavSys->ProjectPointToNavigation(InOutPoint, OnNav, FVector(400.f, 400.f, 600.f)))
		{
			return 3; // A tank cannot get there.
		}
	}
	return 0;
}

float UTSTankAIComponent::GetPivotHeightAboveGround() const
{
	const AActor* Owner = GetOwner();
	FCollisionQueryParams Params(SCENE_QUERY_STAT(TSTankAIPivot), false, Owner);
	FHitResult Ground;
	const FVector From = Owner->GetActorLocation();
	if (GetWorld()->LineTraceSingleByChannel(Ground, From + FVector(0.f, 0.f, 50.f), From - FVector(0.f, 0.f, 2000.f), ECC_Visibility, Params)
		&& !Cast<APawn>(Ground.GetActor()))
	{
		return FMath::Max(0.f, static_cast<float>(From.Z - Ground.ImpactPoint.Z));
	}
	return 100.f;
}

bool UTSTankAIComponent::HasClearShotFrom(const FVector& GroundPoint, const AActor* Target, float MuzzleDrop) const
{
	const FVector Muzzle = GroundPoint + FVector(0.f, 0.f, GetPivotHeightAboveGround() + GunHeight - MuzzleDrop);
	const FVector Aim = Target->GetActorLocation() + FVector(0.f, 0.f, AimHeight);
	FCollisionQueryParams Params(SCENE_QUERY_STAT(TSTankAIFiringPosition), false, GetOwner());
	FHitResult Hit;
	if (!GetWorld()->LineTraceSingleByChannel(Hit, Muzzle, Aim, ECC_Visibility, Params))
	{
		return true;
	}
	const AActor* HitActor = Hit.GetActor();
	if (HitActor && (HitActor == Target || HitActor->IsAttachedTo(Target) || HitActor->GetOwner() == Target))
	{
		return true;
	}
	return Hit.Distance >= FVector::Dist(Muzzle, Aim) - 500.f; // Same allowance as HasClearShot.
}

bool UTSTankAIComponent::IsHullHiddenFrom(const AActor* Threat, const FVector& GroundPoint, float HullRaise) const
{
	// From the threat's gun to a point on our upper hull. Only the world counts, as for cover.
	const FVector ThreatGun = Threat->GetActorLocation() + FVector(0.f, 0.f, GunHeight);
	const FVector Hull = GroundPoint + FVector(0.f, 0.f, HullCheckHeight + HullRaise);
	FCollisionQueryParams Params(SCENE_QUERY_STAT(TSTankAIHullDown), false);
	Params.AddIgnoredActor(GetOwner());
	Params.AddIgnoredActor(Threat);
	FHitResult Hit;
	return GetWorld()->LineTraceSingleByChannel(Hit, ThreatGun, Hull, ECC_Visibility, Params) && !Cast<APawn>(Hit.GetActor());
}

bool UTSTankAIComponent::FindFiringPosition(const AActor* Target, const FVector& AvoidPoint, float MinMove, FVector& OutPoint, bool& bOutHullDown) const
{
	const AActor* Owner = GetOwner();
	const FVector MyLocation = Owner->GetActorLocation();
	const FVector TargetLocation = Target->GetActorLocation();
	const float MyRange = FVector::Dist2D(MyLocation, TargetLocation);
	const FVector Away = (MyLocation - TargetLocation).GetSafeNormal2D();

	float BestScore = -BIG_NUMBER;
	int32 Tested = 0, Usable = 0, HullDown = 0;
	bOutHullDown = false;
	static const float RingFractions[] = { 0.35f, 0.7f, 1.f };
	for (const float Fraction : RingFractions)
	{
		const float Radius = FiringPositionSearchRadius * Fraction;
		for (int32 Step = 0; Step < 16; ++Step)
		{
			FVector Candidate = MyLocation + Away.RotateAngleAxis(Step * 22.5f, FVector::UpVector) * Radius;
			const float Range = FVector::Dist2D(Candidate, TargetLocation);
			if (Range > EngageRange || Range < MinStandoffRange * 1.2f || FVector::Dist2D(Candidate, AvoidPoint) < MinMove)
			{
				continue;
			}
			if (ProjectToDrivableGround(Candidate) != 0)
			{
				continue;
			}
			++Tested;
			if (!HasClearShotFrom(Candidate, Target, 40.f))
			{
				continue;
			}
			++Usable;
			const bool bHull = IsHullHiddenFrom(Target, Candidate, 40.f);
			HullDown += bHull ? 1 : 0;
			// How far the hull must turn to drive at it, nose first or tail first, whichever is less.
			const FVector ToCandidate = (Candidate - MyLocation).GetSafeNormal2D();
			const float Cos = FMath::Abs(FVector::DotProduct(ToCandidate, Owner->GetActorForwardVector().GetSafeNormal2D()));
			const float TurnDeg = FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(Cos, 0.f, 1.f)));
			// Hull-down is worth a 30 m detour; turning costs time in the open; then the shortest drive;
			// a little extra range breaks ties.
			const float Score = (bHull ? 3000.f : 0.f) - FiringPositionTurnCost * TurnDeg
				- FVector::Dist2D(MyLocation, Candidate) + 0.2f * (Range - MyRange);
			if (Score > BestScore)
			{
				BestScore = Score;
				OutPoint = Candidate;
				bOutHullDown = bHull;
			}
		}
	}
	UE_LOG(LogTankSim, Log, TEXT("[TankAI] %s: firing-position search vs %s - %d tested, %d with a clear shot, %d hull-down."),
		*Owner->GetName(), *Target->GetName(), Tested, Usable, HullDown);
	return Usable > 0;
}

FVector2D UTSTankAIComponent::DriveToPoint(const FVector& Point, double Now, float MaxThrottle, bool& bOutReverse, float& OutHeadingError, bool bForwardOnly)
{
	const AActor* Owner = GetOwner();
	const FVector Waypoint = ResolveWaypoint(Point, Now);
	const FVector ToWaypoint = (Waypoint - Owner->GetActorLocation()).GetSafeNormal2D();
	bOutReverse = !bForwardOnly && FVector::DotProduct(ToWaypoint, Owner->GetActorForwardVector().GetSafeNormal2D()) < -0.3f;
	const FVector Facing = (bOutReverse ? -Owner->GetActorForwardVector() : Owner->GetActorForwardVector()).GetSafeNormal2D();
	OutHeadingError = FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(Facing, ToWaypoint), -1.f, 1.f)));
	if (bOutReverse)
	{
		// The point is behind us: back up to it, front armour still towards the enemy, instead of
		// pivoting 180 degrees and showing side and rear. Steer by aiming the REAR at the waypoint.
		FTransform Back = Owner->GetActorTransform();
		Back.SetRotation((Back.Rotator() + FRotator(0.f, 180.f, 0.f)).Quaternion());
		const FVector2D Rear = ComputeDriveTowards(Back, Waypoint, 1.f, 300.f);
		return FVector2D(-FMath::Abs(Rear.X), Rear.Y);
	}
	return ComputeDriveTowards(Owner->GetActorTransform(), Waypoint, MaxThrottle, 300.f);
}

bool UTSTankAIComponent::StartReposition(AActor* Target, const FVector& AvoidPoint, float MinMove, const FString& Reason, double Now, bool bRequireHullDown)
{
	FVector Point;
	bool bHull = false;
	if (!FindFiringPosition(Target, AvoidPoint, MinMove, Point, bHull) || (bRequireHullDown && !bHull))
	{
		UE_LOG(LogTankSim, Log, TEXT("[TankAI] %s: %s - no %sfiring position in reach, fighting from here."),
			*GetOwner()->GetName(), *Reason, bRequireHullDown ? TEXT("hull-down ") : TEXT(""));
		return false;
	}
	const float Dist = FVector::Dist2D(GetOwner()->GetActorLocation(), Point);
	bRepositioning = true;
	bRepositionHullDown = bHull;
	bRepositionIsScoot = MinMove > 0.f;
	RepositionPoint = Point;
	RepositionReason = Reason;
	RepositionTarget = Target;
	RepositionStartTime = Now;
	RepositionProgressTime = Now;
	NextRepositionRecheckTime = Now + 2.0;
	NextRepositionLogTime = Now + 2.0;
	RepositionBestDistance = Dist;
	RepositionBestHeadingError = 180.f;
	RepositionRepicks = 0;
	UE_LOG(LogTankSim, Log, TEXT("[TankAI] %s: %s - moving to a %s firing position %.0fm away."), *GetOwner()->GetName(),
		*Reason, bHull ? TEXT("HULL-DOWN") : TEXT("new (open)"), Dist / 100.f);
	return true;
}

bool UTSTankAIComponent::OrderReposition(const FString& Reason, bool bForceMove)
{
	AActor* Target = CurrentTarget.Get();
	if (!Target || bTakingCover)
	{
		return false;
	}
	return StartReposition(Target, GetOwner()->GetActorLocation(), bForceMove ? ScootMinDistance : 0.f, Reason,
		GetWorld()->GetTimeSeconds(), false);
}

FVector2D UTSTankAIComponent::TickReposition(AActor* Target, double Now)
{
	AActor* Owner = GetOwner();
	auto Finish = [&](const TCHAR* Why)
	{
		UE_LOG(LogTankSim, Log, TEXT("[TankAI] %s: firing-position move ended (%s)."), *Owner->GetName(), Why);
		bRepositioning = false;
	};

	// The target moves too: a spot chosen against where it was may have lost its firing line.
	if (Now >= NextRepositionRecheckTime)
	{
		NextRepositionRecheckTime = Now + 2.0;
		if (!HasClearShotFrom(RepositionPoint, Target))
		{
			FVector NewPoint;
			bool bHull = false;
			if (RepositionRepicks < 2 && FindFiringPosition(Target, Owner->GetActorLocation(), 0.f, NewPoint, bHull))
			{
				++RepositionRepicks;
				RepositionPoint = NewPoint;
				bRepositionHullDown = bHull;
				RepositionBestDistance = FVector::Dist2D(Owner->GetActorLocation(), NewPoint);
				RepositionBestHeadingError = 180.f;
				RepositionProgressTime = Now;
				UE_LOG(LogTankSim, Log, TEXT("[TankAI] %s: firing position lost its line to %s - new %s position %.0fm away."),
					*Owner->GetName(), *Target->GetName(), bHull ? TEXT("hull-down") : TEXT("open"), RepositionBestDistance / 100.f);
			}
			else
			{
				Finish(TEXT("position no longer has a shot"));
				return FVector2D::ZeroVector;
			}
		}
	}

	const float ToPoint = FVector::Dist2D(Owner->GetActorLocation(), RepositionPoint);
	if (ToPoint <= 400.f)
	{
		const FVector MyGround = Owner->GetActorLocation() - FVector(0.f, 0.f, GetPivotHeightAboveGround());
		UE_LOG(LogTankSim, Log, TEXT("[TankAI] %s: in firing position after %.0fs (%s) - hull hidden from %s: %s, clear shot: %s."),
			*Owner->GetName(), Now - RepositionStartTime, *RepositionReason, *Target->GetName(),
			IsHullHiddenFrom(Target, MyGround) ? TEXT("yes") : TEXT("no"),
			HasClearShot(Target, Target->GetActorLocation() + FVector(0.f, 0.f, AimHeight)) ? TEXT("yes") : TEXT("NO"));
		bRepositioning = false;
		return FVector2D::ZeroVector;
	}

	bool bReverse = false;
	float HeadingError = 0.f;
	FVector2D Command = DriveToPoint(RepositionPoint, Now, 1.f, bReverse, HeadingError);
	// These moves are short (10-30 m) and start from a halt, so the usual slow-down near the goal kept a
	// 30-tonne tank crawling: measured ~15 s for 10 m. Hold the throttle up until the last few metres,
	// once the hull is roughly lined up (a pivot must stay slow).
	if (ToPoint > 600.f && HeadingError < 30.f && FMath::Abs(Command.X) > KINDA_SMALL_NUMBER)
	{
		Command.X = FMath::Sign(Command.X) * FMath::Max(FMath::Abs(Command.X), 0.9f);
	}
	// Progress is getting closer OR turning towards the spot (a pivot covers no ground).
	if (ToPoint < RepositionBestDistance - 100.f || HeadingError < RepositionBestHeadingError - 10.f)
	{
		RepositionBestDistance = FMath::Min(RepositionBestDistance, ToPoint);
		RepositionBestHeadingError = HeadingError;
		RepositionProgressTime = Now;
	}
	else if (Now - RepositionStartTime > 12.0 && Now - RepositionProgressTime > 10.0)
	{
		Finish(TEXT("no progress"));
		return FVector2D::ZeroVector;
	}
	if (Now - RepositionStartTime > (bRepositionIsScoot ? ScootMaxSeconds : HullDownMaxSeconds))
	{
		Finish(TEXT("took too long"));
		return FVector2D::ZeroVector;
	}
	if (Now >= NextRepositionLogTime)
	{
		NextRepositionLogTime = Now + 2.0;
		UE_LOG(LogTankSim, Log, TEXT("[TankAI] %s: moving to firing position - %.0fm to go, %s, speed %.1f m/s, %.0f deg off the line."),
			*Owner->GetName(), ToPoint / 100.f, bReverse ? TEXT("reversing") : TEXT("forward"), GetForwardSpeed() / 100.f, HeadingError);
	}
	return Command;
}

float UTSTankAIComponent::ComputeGunLayPitch(const FVector& GunPivot, const FVector& AimPoint, float MuzzleSpeed, float Gravity)
{
	const FVector ToAim = AimPoint - GunPivot;
	const float SightPitch = ToAim.Rotation().Pitch;
	const float SinTwice = Gravity * ToAim.Size() * FMath::Cos(FMath::DegreesToRadians(SightPitch)) / FMath::Square(FMath::Max(MuzzleSpeed, 1.f));
	return SightPitch + 0.5f * FMath::RadiansToDegrees(FMath::Asin(FMath::Clamp(SinTwice, 0.f, 1.f)));
}

FVector2D UTSTankAIComponent::TickEngage(AActor* Target, double Now)
{
	AActor* Owner = GetOwner();
	const FVector MyLocation = Owner->GetActorLocation();
	const FVector TargetPoint = Target->GetActorLocation() + FVector(0.f, 0.f, AimHeight);
	const float Distance = FVector::Dist(MyLocation, TargetPoint);

	// Lay the gun: where the target WILL be when the shell arrives, plus this shot's aim error.
	const FVector LeadPoint = bLeadMovingTargets
		? ComputeLeadPoint(MyLocation, TargetPoint, Target->GetVelocity(), ProjectileSpeed)
		: TargetPoint;
	const FVector TrueDir = (LeadPoint + AimCorrection - MyLocation).GetSafeNormal();
	const FVector AimDir = (TrueDir.Rotation() + AimError).Vector();
	const FVector AimPoint = MyLocation + AimDir * Distance;
	if (Weapon)
	{
		Weapon->AimTurretAuthority(AimPoint);
	}

	// A firing-position move in progress: the gun stays on the target (above), nothing is fired.
	if (bRepositioning && RepositionTarget.Get() != Target)
	{
		bRepositioning = false; // It was against another target.
	}
	if (bRepositioning)
	{
		return TickReposition(Target, Now);
	}

	// A round from here struck the ground on the sight line: move rather than keep firing into the crest.
	if (bMaskedRepositionPending)
	{
		bMaskedRepositionPending = false;
		if (StartReposition(Target, MyLocation, 500.f, TEXT("firing line masked"), Now, false))
		{
			FiringLineMaskedUntil = 0.0; // The new spot was chosen for its clear line.
			return TickReposition(Target, Now);
		}
	}

	// On contact within range, an exposed crew finds a hull-down spot before trading shots.
	if (bSeekHullDown && !bCheckedHullDownForTarget && Distance <= EngageRange)
	{
		bCheckedHullDownForTarget = true;
		const FVector MyGround = MyLocation - FVector(0.f, 0.f, GetPivotHeightAboveGround());
		if (IsHullHiddenFrom(Target, MyGround))
		{
			UE_LOG(LogTankSim, Log, TEXT("[TankAI] %s: already hull-down against %s."), *Owner->GetName(), *Target->GetName());
		}
		else if (StartReposition(Target, MyLocation, 0.f, TEXT("hull exposed"), Now, /*bRequireHullDown*/ true))
		{
			return TickReposition(Target, Now);
		}
	}

	// Manoeuvre.
	// Firing line to the TARGET, not to the corrected aim point: the correction can sit below ground
	// (it compensates for shell drop), and tracing to it read "blocked" for a perfectly good shot.
	// A masked round counts as blocked until the hold runs out: the trace can see over a crest the shell cannot clear.
	const bool bClearShot = Now >= FiringLineMaskedUntil && HasClearShot(Target, LeadPoint);
	FVector2D Command = FVector2D::ZeroVector;
	// Slightly outnumbered: fight from here, never close in. A blocked line is fixed by finding a
	// firing position nearby (or not at all), not by driving at a stronger enemy.
	const bool bHoldGround = (bAssessOdds && LastOdds < HoldGroundOdds) || IsShaken();
	if (bHoldGround && (!bClearShot || Distance > EngageRange))
	{
		if (!bClearShot && Now >= NextHoldGroundRepositionTime)
		{
			NextHoldGroundRepositionTime = Now + 6.0;
			if (StartReposition(Target, MyLocation, 0.f, FString::Printf(TEXT("outnumbered (%s), no shot from here"), *DescribeOdds()), Now, false))
			{
				return TickReposition(Target, Now);
			}
		}
		Command = FVector2D::ZeroVector;
	}
	else if (!bClearShot)
	{
		if (Distance > MinStandoffRange * 1.5f)
		{
			// The commander can see it but the gun cannot clear the ground in between (a crest, a
			// rock): close in until the barrel has a firing line.
			Command = ComputeDriveTowards(Owner->GetActorTransform(), Target->GetActorLocation(), 0.8f, MinStandoffRange);
		}
		else
		{
			// Close and still blocked: closing further will not help. Sidestep for a new angle, and
			// swap sides every few seconds so a dead-end flank is not driven into for ever.
			const FVector ToTarget = (Target->GetActorLocation() - MyLocation).GetSafeNormal2D();
			const float Side = (FMath::FloorToInt(Now / 8.0) % 2 == 0) ? 1.f : -1.f;
			const FVector Flank = MyLocation + FVector::CrossProduct(FVector::UpVector, ToTarget) * Side * 2500.f;
			Command = ComputeDriveTowards(Owner->GetActorTransform(), Flank, 0.6f, 300.f);
		}
	}
	else if (Distance > EngageRange)
	{
		Command = ComputeDriveTowards(Owner->GetActorTransform(), Target->GetActorLocation(), 0.8f, EngageRange * 0.9f);
	}
	else if (Distance < MinStandoffRange)
	{
		// Too close: back off, keeping the frontal armour towards the threat.
		const FVector2D Turn = ComputeDriveTowards(Owner->GetActorTransform(), Target->GetActorLocation(), 1.f, 0.f);
		Command = FVector2D(-0.5f, -Turn.Y);
	}

	// Fire.
	if (!Weapon || Now - TargetAcquiredTime < ReactionTimeSeconds * (bUseMorale ? ComputeMoralePenalty(Morale, ShakenMorale) : 1.f))
	{
		return Command;
	}

	if (Weapon->GetMainCannonAmmo() <= 0)
	{
		if (!Weapon->IsReloading())
		{
			Weapon->ReloadAuthority();
		}
		return Command;
	}

	const ATSTankControllerBase* MyTank = Cast<ATSTankControllerBase>(Owner);
	const float TurretHeading = MyTank ? MyTank->GetTurretCompassHeading() : Owner->GetActorRotation().Yaw;
	const float AimError_Deg = FMath::Abs(FMath::FindDeltaAngleDegrees(TurretHeading, AimDir.Rotation().Yaw));
	// Elevation too: a gun at its depression (or elevation) limit is "on bearing" and still cannot hit.
	// Measured: rounds passing 5 m over a tank in a dip with the correction at -9 m - the gun never
	// went down that far. GunsRot is in hull space, so carry it into the world before comparing.
	float PitchError_Deg = 0.f;
	if (MyTank)
	{
		const FVector GunWorld = Owner->GetActorRotation().RotateVector(MyTank->GetMainGunAimRotation().Vector());
		// From the gun's pivot, not MyLocation: the origin is ~1.7 m lower, which read as a permanent 2 deg
		// error at 45 m and no AI tank ever fired inside about 100 m.
		const float WantedPitch = ComputeGunLayPitch(MyTank->GetMainGunPivotLocation(), AimPoint, ShellMuzzleSpeed, 980.f * ShellGravityScale);
		PitchError_Deg = FMath::Abs(GunWorld.Rotation().Pitch - WantedPitch);
	}
	const bool bLaid = AimError_Deg <= FireToleranceDegrees && PitchError_Deg <= FirePitchToleranceDegrees;
	// On bearing but the gun will not come to the elevation, for a while: no shot from here.
	if (AimError_Deg <= FireToleranceDegrees && PitchError_Deg > FirePitchToleranceDegrees * 3.f)
	{
		if (GunLimitSince < 0.0)
		{
			GunLimitSince = Now;
		}
		else if (Now - GunLimitSince > 4.0 && Now >= FiringLineMaskedUntil)
		{
			GunLimitSince = -1.0;
			FiringLineMaskedUntil = Now + MaskedHoldSeconds;
			bMaskedRepositionPending = true;
			UE_LOG(LogTankSim, Log, TEXT("[TankAI] %s: gun cannot reach the elevation for %s (%.1f deg off) - moving."),
				*Owner->GetName(), *Target->GetName(), PitchError_Deg);
		}
	}
	else
	{
		GunLimitSince = -1.0;
	}
	const bool bSteady = !bHaltToFire || FMath::Abs(GetForwardSpeed()) < HaltedSpeedCmPerSec;
	const bool bInRange = Distance <= EngageRange * 1.05f;
	const float Scatter = (MyTank && MyTank->FinalScattering.Num() > 0) ? static_cast<float>(MyTank->FinalScattering[0]) : 0.f;
	const bool bReady = bLaid && bSteady && bInRange && bClearShot;
	if (!bReady)
	{
		ReadyToFireSince = -1.0;
	}
	else if (ReadyToFireSince < 0.0)
	{
		ReadyToFireSince = Now;
	}
	const bool bSettled = Scatter <= MaxFireScatterDegrees || (bReady && Now - ReadyToFireSince >= MaxSettleWaitSeconds && Scatter <= MaxFireScatterHardDegrees);

	if (bLaid && bSteady && bInRange && bClearShot && bSettled)
	{
		if (Weapon->FireMainCannonAuthority())
		{
			++ShotsAtTarget;
			ReadyToFireSince = -1.0;
			UE_LOG(LogTankSim, Log, TEXT("[TankAI] %s: FIRE #%d at %s, %.0fm, aim error (%.2f, %.2f) deg, gun off by (%.2f, %.2f) deg, scatter %.1f, lead %.1fm."),
				*Owner->GetName(), ShotsAtTarget, *Target->GetName(), Distance / 100.f, AimError.Pitch, AimError.Yaw, PitchError_Deg, AimError_Deg, Scatter,
				FVector::Dist(LeadPoint, TargetPoint) / 100.f);
			RollAimError(Target);
			// Shoot and scoot: the muzzle flash just gave this position away. Move before the next round
			// (the gun reloads on the way, so it costs no rate of fire).
			if (bShootAndScoot && !IsTankDestroyed(Target))
			{
				StartReposition(Target, MyLocation, ScootMinDistance, TEXT("shot fired - scooting"), Now, false);
			}
		}
	}
	else if (bHaltToFire && bLaid && !bSteady && bInRange && bClearShot)
	{
		// In range and on target but still rolling: stop for the shot. Out of range the tank keeps
		// closing - halting there would stop-start it towards the target for ever.
		Command = FVector2D::ZeroVector;
	}

	// Say why the gun is silent, now and then, so a stalled engagement is visible in the log.
	if (Weapon->CanFireMainCannon() && Now >= NextHoldFireLogTime)
	{
		NextHoldFireLogTime = Now + 3.0;
		UE_LOG(LogTankSim, Log, TEXT("[TankAI] %s: holding fire on %s at %.0fm - laid=%d (%.1f deg, elev %.1f deg) steady=%d inRange=%d clearShot=%d settled=%d (scatter %.1f)."),
			*Owner->GetName(), *Target->GetName(), Distance / 100.f, bLaid, AimError_Deg, PitchError_Deg, bSteady, bInRange, bClearShot, bSettled, Scatter);
	}

	return Command;
}

void UTSTankAIComponent::Drive(FVector2D Command, double Now)
{
	if (!Control)
	{
		return;
	}

	// Local obstacle avoidance, only while driving forward.
	if (bAvoidObstacles && Command.X > 0.05f)
	{
		const AActor* Owner = GetOwner();
		const FVector Forward = FRotator(0.f, Owner->GetActorRotation().Yaw, 0.f).Vector();
		const FVector From = Owner->GetActorLocation() + FVector(0.f, 0.f, 150.f);
		const float Length = AvoidanceLookAhead + FMath::Abs(GetForwardSpeed()) * 1.2f;

		const float Left = TraceClearance(From, Forward.RotateAngleAxis(-30.f, FVector::UpVector), Length * 0.8f);
		const float Centre = TraceClearance(From, Forward, Length);
		const float Right = TraceClearance(From, Forward.RotateAngleAxis(30.f, FVector::UpVector), Length * 0.8f);

		const FVector2D Avoid = ComputeAvoidance(Left, Centre, Right);
		Command.X *= Avoid.X;
		Command.Y = FMath::Clamp(Command.Y + Avoid.Y, -1.f, 1.f);
	}

	// Stuck check: asking for real throttle and barely moving.
	if (FMath::Abs(Command.X) > 0.3f && FMath::Abs(GetForwardSpeed()) < StuckSpeedCmPerSec && Now >= RecoverUntilTime)
	{
		if (StuckSinceTime < 0.0)
		{
			StuckSinceTime = Now;
		}
		else if (Now - StuckSinceTime > StuckAfterSeconds)
		{
			RecoverUntilTime = Now + RecoverForSeconds;
			RecoverSteering = FMath::RandBool() ? 1.f : -1.f;
			RecentRecoverTimes.Add(Now);
			StuckSinceTime = -1.0;
			UE_LOG(LogTankSim, Log, TEXT("[TankAI] %s: stuck - backing up."), *GetNameSafe(GetOwner()));
		}
	}
	else
	{
		StuckSinceTime = -1.0;
	}

	// The AI steers "+ = nose to the right" in both directions. With tracked steering a reversing tank
	// swings its nose the other way, as the real one does.
	const ATSTankControllerBase* Tank = Cast<ATSTankControllerBase>(GetOwner());
	if (Tank && Tank->bTrackedSteering && Command.X < -0.05f)
	{
		Command.Y = -Command.Y;
	}

	// Re-send a non-zero command every tick (it refreshes the control component's dead-man timer);
	// send zero once.
	if (!Command.IsZero() || !LastCommand.IsZero())
	{
		Control->ApplyDriveInputAuthority(Command.X, Command.Y);
	}
	LastCommand = Command;
}

float UTSTankAIComponent::TraceClearance(const FVector& From, const FVector& Direction, float Length) const
{
	FCollisionQueryParams Params(SCENE_QUERY_STAT(TSTankAIAvoid), false, GetOwner());
	FHitResult Hit;
	if (!GetWorld()->SweepSingleByChannel(Hit, From, From + Direction * Length, FQuat::Identity, ECC_Visibility,
		FCollisionShape::MakeSphere(AvoidanceRadius), Params))
	{
		return 1.f;
	}

	// Ground a tank can climb is not an obstacle. A steep face is.
	if (Hit.ImpactNormal.Z > 0.6f && !Cast<APawn>(Hit.GetActor()))
	{
		return 1.f;
	}
	return Hit.Distance / Length;
}

FVector UTSTankAIComponent::ResolveWaypoint(const FVector& Goal, double Now)
{
	const AActor* Owner = GetOwner();
	UNavigationSystemV1* Nav = bUseNavMesh ? FNavigationSystem::GetCurrent<UNavigationSystemV1>(GetWorld()) : nullptr;
	if (!Nav || !Nav->GetDefaultNavDataInstance(FNavigationSystem::DontCreate))
	{
		return Goal;
	}

	// Re-plan when the goal has moved a fair way, or every few seconds.
	if (FVector::Dist(Goal, PathGoal) > 800.f || Now - PathTime > 4.0)
	{
		PathGoal = Goal;
		PathTime = Now;
		PathPoints.Reset();
		PathIndex = 0;
		if (const UNavigationPath* Path = Nav->FindPathToLocationSynchronously(GetWorld(), Owner->GetActorLocation(), Goal, const_cast<AActor*>(Owner)))
		{
			if (Path->IsValid() && !Path->IsPartial())
			{
				PathPoints = Path->PathPoints;
				PathIndex = 1;	// 0 is where we stand
			}
		}
	}

	// Advance past points already reached. The threshold must exceed every arrive radius a caller uses:
	// with 6 m here and ArriveRadius 8 m, a path corner 6-8 m away counted as "arrived" for the caller
	// and was never skipped, so a searching tank stopped dead 163 m short and re-planned to the same
	// corner for ever (measured).
	const float PassRadius = FMath::Max(600.f, ArriveRadius + 200.f);
	while (PathPoints.IsValidIndex(PathIndex) && PathIndex < PathPoints.Num() - 1
		&& FVector::Dist2D(Owner->GetActorLocation(), PathPoints[PathIndex]) < PassRadius)
	{
		++PathIndex;
	}
	// The last point is the goal itself: the caller's own arrive radius decides when it is reached.
	return PathPoints.IsValidIndex(PathIndex) ? PathPoints[PathIndex] : Goal;
}

float UTSTankAIComponent::GetForwardSpeed() const
{
	const AActor* Owner = GetOwner();
	const UChaosVehicleMovementComponent* Move = Owner ? Owner->FindComponentByClass<UChaosVehicleMovementComponent>() : nullptr;
	return Move ? Move->GetForwardSpeed() : 0.f;
}

void UTSTankAIComponent::RollAimError(const AActor* Target)
{
	// First round carries the full error; each follow-up at the same target is corrected from the
	// fall of shot. A fast-moving target is harder to lay on.
	float Error = AimErrorDegrees * FMath::Pow(ErrorCorrectionPerShot, static_cast<float>(ShotsAtTarget));
	if (bUseMorale)
	{
		Error *= ComputeMoralePenalty(Morale, ShakenMorale); // A shaken gunner hurries the lay.
	}
	if (Target)
	{
		const float SpeedAlpha = FMath::Clamp(Target->GetVelocity().Size2D() / 1000.f, 0.f, 1.f);
		Error *= FMath::Lerp(1.f, MovingTargetErrorMultiplier, SpeedAlpha);
	}
	AimError = FRotator(FMath::FRandRange(-Error, Error) * 0.5f,	// less vertical error than lateral
		FMath::FRandRange(-Error, Error), 0.f);
}
