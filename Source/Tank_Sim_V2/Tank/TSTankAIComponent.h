// AI crew for a tank nobody is sitting in: patrols, holds a formation, finds hostile tanks and
// fights them.
//
// It drives the SAME server paths the human crew use - UTSTankControlComponent for the tracks and
// UTSTankWeaponComponent for the gun - so an AI tank moves, aims, reloads and replicates exactly like
// a crewed one, and nothing in the tank Blueprint knows the difference. Server only; the component
// does nothing on clients.
#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "Core/TSTypes.h"
#include "TSTankAIComponent.generated.h"

class UTSTankControlComponent;
class UTSTankWeaponComponent;

UENUM(BlueprintType)
enum class ETSAIFormation : uint8
{
	Column			UMETA(DisplayName = "Column"),
	Line			UMETA(DisplayName = "Line"),
	Wedge			UMETA(DisplayName = "Wedge"),
	EchelonLeft		UMETA(DisplayName = "Echelon Left"),
	EchelonRight	UMETA(DisplayName = "Echelon Right")
};

// Crew skill. Sets reaction time, first-round accuracy, how fast the crew corrects onto a target
// after a miss, spotting range and whether it leads moving targets. Custom = leave the values alone.
UENUM(BlueprintType)
enum class ETSAIDifficulty : uint8
{
	Basic		UMETA(DisplayName = "Basic (recruit crew)"),
	Adaptive	UMETA(DisplayName = "Adaptive (trained crew)"),
	Elite		UMETA(DisplayName = "Elite (veteran crew)"),
	Custom		UMETA(DisplayName = "Custom")
};

UENUM(BlueprintType)
enum class ETSAIState : uint8
{
	Idle		UMETA(DisplayName = "Idle"),
	Patrol		UMETA(DisplayName = "Patrol"),
	Formation	UMETA(DisplayName = "Formation"),
	Engage		UMETA(DisplayName = "Engage"),
	Search		UMETA(DisplayName = "Search (last known position)"),
	Recover		UMETA(DisplayName = "Recover (unstick)"),
	TakeCover	UMETA(DisplayName = "Take cover"),
	Withdraw	UMETA(DisplayName = "Withdraw (outnumbered)"),
	Bounding	UMETA(DisplayName = "Bounding overwatch"),
	Dead		UMETA(DisplayName = "Dead")
};

// Watches ONE fired round and reports where it struck. Bound to the shell's ProjectileMovement
// stop/bounce events, so the impact is exact whatever the frame rate (sampling a 200 m/s shell from a
// slow tick missed most impacts). One watcher per round, so a bounce and the later stop are not both
// counted.
UCLASS(Transient)
class UTSAIShellWatcher : public UObject
{
	GENERATED_BODY()
public:
	TWeakObjectPtr<UTSTankAIComponent> AI;
	TWeakObjectPtr<AActor> Target;
	bool bDone = false;

	UFUNCTION()
	void HandleStop(const FHitResult& Hit);
	UFUNCTION()
	void HandleBounce(const FHitResult& Hit, const FVector& ImpactVelocity);
};

UCLASS(ClassGroup = (TankSimulation), meta = (BlueprintSpawnableComponent))
class TANK_SIM_V2_API UTSTankAIComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UTSTankAIComponent();

	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

	// --- Side -----------------------------------------------------------------------------------
	// None means OPFOR: hostile to every player team, friendly to every other OPFOR tank. Set a real
	// team to make this AI fight ALONGSIDE that team's players.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Side")
	ETSTeamId Team = ETSTeamId::None;

	// --- Patrol ---------------------------------------------------------------------------------
	// Points driven in order. Any actors will do (TargetPoints are the usual choice). Followers in a
	// formation ignore their own list while their leader is alive.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Patrol")
	TArray<TObjectPtr<AActor>> PatrolPoints;

	// Loop back to the first point. Off = drive the list back and forth.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Patrol")
	bool bLoopPatrol = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Patrol", meta = (ClampMin = "0.1", ClampMax = "1"))
	float PatrolThrottle = 0.6f;

	// How close counts as "reached" a patrol point (cm).
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Patrol", meta = (ClampMin = "100"))
	float ArriveRadius = 800.f;

	// --- Formation ------------------------------------------------------------------------------
	// Set on a FOLLOWER: the tank to keep station on. Leave empty on the leader.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Formation")
	TObjectPtr<AActor> FormationLeader;

	// This follower's place in the formation, 1 = first behind/beside the leader.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Formation", meta = (ClampMin = "1"))
	int32 FormationSlot = 1;

	// Read from the LEADER: the whole troop takes the leader's formation, so changing it on the
	// leader (SetFormation) re-forms everyone.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Formation")
	ETSAIFormation Formation = ETSAIFormation::Wedge;

	// Distance between neighbouring tanks (cm).
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Formation", meta = (ClampMin = "500"))
	float FormationSpacing = 1500.f;

	// --- Combat ---------------------------------------------------------------------------------
	// Hostile tanks inside this range with a clear line of sight are detected (cm).
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Combat", meta = (ClampMin = "1000"))
	float DetectionRange = 20000.f;

	// Closes to this range before opening fire (cm).
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Combat", meta = (ClampMin = "1000"))
	float EngageRange = 15000.f;

	// Backs off when a target gets closer than this (cm).
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Combat", meta = (ClampMin = "0"))
	float MinStandoffRange = 3000.f;

	// Time from first sighting to the first shot - the crew "laying" the gun.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Combat", meta = (ClampMin = "0"))
	float ReactionTimeSeconds = 2.0f;

	// Random aim error per shot, in degrees. 0 = never misses; ~1.5 hits often at mid range.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Combat", meta = (ClampMin = "0"))
	float AimErrorDegrees = 1.0f;

	// Fires only once the turret points within this many degrees of the target.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Combat", meta = (ClampMin = "0.1"))
	float FireToleranceDegrees = 2.5f;

	// Stops before firing, as a real crew does for an accurate shot (short halt).
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Combat")
	bool bHaltToFire = true;

	// Height above a target's origin to aim at (cm) - centre mass rather than the tracks.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Combat")
	float AimHeight = 150.f;

	// Height of the gun above the tank's origin (cm). The firing-line check traces from here, so a
	// crest the commander can see over but the gun cannot clear is caught before the shot.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Combat")
	float GunHeight = 200.f;

	// After losing sight of a target, drive to where it was last seen for up to this long.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Combat", meta = (ClampMin = "0"))
	float SearchSeconds = 20.f;

	// Each follow-up shot at the SAME target multiplies the aim error by this: the crew watches the
	// fall of shot and corrects. 1 = never improves; 0.5 = halves the error every shot.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Combat", meta = (ClampMin = "0.05", ClampMax = "1"))
	float ErrorCorrectionPerShot = 0.55f;

	// Extra error when the target is moving fast (multiplier at full speed).
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Combat", meta = (ClampMin = "1"))
	float MovingTargetErrorMultiplier = 1.6f;

	// Aim ahead of a moving target by its velocity x the shell's time of flight.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Combat")
	bool bLeadMovingTargets = true;

	// Shell speed used for leading (cm/s). 120000 = 1200 m/s.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Combat", meta = (ClampMin = "10000"))
	float ProjectileSpeed = 120000.f;

	// Applied at BeginPlay unless Custom.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Combat")
	ETSAIDifficulty Difficulty = ETSAIDifficulty::Adaptive;

	// --- Movement -------------------------------------------------------------------------------
	// Look ahead and steer around rocks, wrecks, buildings and slopes too steep to climb.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Movement")
	bool bAvoidObstacles = true;

	// How far ahead the look-ahead reaches at a standstill (cm); grows with speed.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Movement", meta = (ClampMin = "300"))
	float AvoidanceLookAhead = 1800.f;

	// Half-width of the swept look-ahead (cm), roughly half the hull's width.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Movement", meta = (ClampMin = "50"))
	float AvoidanceRadius = 170.f;

	// Follow a NavMesh path to long-distance goals when the map has one. Straight line otherwise.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Movement")
	bool bUseNavMesh = true;

	// Seconds a destroyed AI tank stays in the world as a wreck before it is removed. 0 = keep for the
	// whole session (e.g. for an after-action review).
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI", meta = (ClampMin = "0"))
	float WreckLifetimeSeconds = 180.f;

	// How much of each observed miss the crew corrects on the next round (0..1), and the most it will
	// ever shift its aim point (cm).
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Combat", meta = (ClampMin = "0", ClampMax = "1"))
	float FallOfShotGain = 0.3f;

	// Largest single correction step (cm). The weapon has random dispersion (+-5 m at 150 m at rest), so
	// one round's miss is mostly noise: small capped steps average it out and keep only the steady bias.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Combat", meta = (ClampMin = "0"))
	float MaxCorrectionStepCm = 250.f;

	// Fire only when the weapon Blueprint's dispersion (FinalScattering[0], degrees) is at or below this.
	// It sits at 2 at rest and climbs to ~10 while moving or settling; a gunner waits for the gun to settle.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Combat", meta = (ClampMin = "0"))
	float MaxFireScatterDegrees = 2.3f;

	// ...but never wait longer than this once laid, steady, in range and clear: while the turret tracks,
	// dispersion can hover above the floor for a long time, and a gun that never fires is worse.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Combat", meta = (ClampMin = "0"))
	float MaxSettleWaitSeconds = 3.f;

	// Hard ceiling even after that wait: a round fired at 30+ degrees of dispersion cannot hit anything.
	// Set by the difficulty preset (Basic 10, Adaptive 6, Elite 4).
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Combat", meta = (ClampMin = "0"))
	float MaxFireScatterHardDegrees = 6.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Combat", meta = (ClampMin = "0"))
	float MaxAimCorrectionCm = 1000.f;

	// --- Cover -----------------------------------------------------------------------------------
	// One main-gun round kills (100 damage vs 100 health), so surviving means not being hit: a crew
	// that is bracketed by fire, reloading, or wounded breaks line of sight and hides.

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Cover")
	bool bUseCover = true;

	// An enemy round whose flight line passes this close (cm) counts as incoming fire.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Cover", meta = (ClampMin = "0"))
	float IncomingFireRadiusCm = 1500.f;

	// This many incoming rounds within IncomingFireWindowSeconds sends the crew to cover.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Cover", meta = (ClampMin = "1"))
	int32 IncomingRoundsToTakeCover = 2;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Cover", meta = (ClampMin = "0"))
	float IncomingFireWindowSeconds = 8.f;

	// Below this fraction of health the crew stays in cover until the threat is gone.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Cover", meta = (ClampMin = "0", ClampMax = "1"))
	float WoundedHealthFraction = 0.5f;

	// How far to look for cover (cm), and how long to stay hidden once there. Kept short on purpose:
	// measured, a tank that ran 90 m to the only hidden spot was killed in the open on the way - with
	// no cover in reach, standing and fighting is the better choice.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Cover", meta = (ClampMin = "0"))
	float CoverSearchRadius = 5000.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Cover", meta = (ClampMin = "0"))
	float CoverHoldSeconds = 6.f;

	// After coming out of cover, fight for at least this long before hiding again (no yo-yo).
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Cover", meta = (ClampMin = "0"))
	float CoverCooldownSeconds = 10.f;

	// Score candidate cover points around the tank and return the best one hidden from Threat: the
	// terrain (not other tanks) must block the line from the threat's gun to our turret top. Points
	// closer to the threat than we are now are rejected - cover is never an advance.
	bool FindCoverPoint(const AActor* Threat, FVector& OutPoint) const;

	// True when world geometry blocks the line from the threat's gun to a turret at GroundPoint.
	bool IsHiddenFrom(const AActor* Threat, const FVector& GroundPoint) const;

	// Take cover from Threat now, whatever the triggers say (console/test use). False if none in reach.
	bool OrderTakeCover(AActor* Threat, const FString& Reason);

	// Health / HealthMax of a tank Blueprint (read by name). 1 when the tank has no such variables.
	static float GetHealthFraction(const AActor* Tank);

	// --- Odds: do not pick a losing fight ------------------------------------------------------
	// Strength is the sum of health fractions (a full-health tank is 1). Friendly strength counts every
	// live tank on our side within SupportRadius, us included; hostile strength counts every enemy that
	// we OR a friendly within SupportRadius has seen in the last KnownHostileMemorySeconds. Odds =
	// friendly / hostile.

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Odds")
	bool bAssessOdds = true;

	// Below these odds, break contact and fall back towards friends. 0.6 = withdraw at worse than 3 v 5.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Odds", meta = (ClampMin = "0"))
	float WithdrawOdds = 0.6f;

	// A withdrawing tank comes back into the fight only at these odds (hysteresis, so it does not flap).
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Odds", meta = (ClampMin = "0"))
	float RegroupOdds = 1.f;

	// Below these odds (but above WithdrawOdds), fight from where we are: never advance.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Odds", meta = (ClampMin = "0"))
	float HoldGroundOdds = 0.85f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Odds", meta = (ClampMin = "0"))
	float SupportRadius = 30000.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Odds", meta = (ClampMin = "0"))
	float KnownHostileMemorySeconds = 15.f;

	// How far to fall back (cm). Candidates are tested at 0.5x and 1x this.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Odds", meta = (ClampMin = "0"))
	float WithdrawDistance = 12000.f;

	// After reaching the fallback point, wait this long (s) for the odds to improve before fighting again.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Odds", meta = (ClampMin = "0"))
	float WithdrawHoldSeconds = 30.f;

	// --- Bounding overwatch ---------------------------------------------------------------------
	// A troop advancing on a known enemy position splits in two: one element moves a bound while the
	// other halts with its guns on the objective, then they swap. Any contact stops every move.

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Bounding overwatch")
	bool bBoundingOverwatch = true;

	// Length of one bound (cm).
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Bounding overwatch", meta = (ClampMin = "0"))
	float BoundDistance = 3000.f;

	// A bound ends on arrival, or when the tank has made no headway for BoundStallSeconds, or at this hard
	// cap (s) - so one stuck tank cannot stall the troop. Progress-based on purpose: a fixed timer cut every
	// bound short when the frame rate (and so the physics) ran slow.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Bounding overwatch", meta = (ClampMin = "0"))
	float BoundTimeoutSeconds = 60.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Bounding overwatch", meta = (ClampMin = "0"))
	float BoundStallSeconds = 8.f;

	// The troop stops bounding this close (cm) to the objective and searches it normally.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Bounding overwatch", meta = (ClampMin = "0"))
	float BoundEndRadius = 4000.f;

	// Give up the bounded advance after this long (s).
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Bounding overwatch", meta = (ClampMin = "0"))
	float BoundingMaxSeconds = 300.f;

	// --- Morale ---------------------------------------------------------------------------------
	// 0..1. Falls when a friend nearby is destroyed (more if it was the troop leader), under close
	// incoming fire and when the tank is hit; rises with kills and with quiet time. Shaken crews aim
	// worse, react slower, never advance and withdraw at better odds; a broken crew falls back whatever
	// the odds and only rallies once its morale has recovered.

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Morale")
	bool bUseMorale = true;

	// Starting (and recovered-to) morale. Set by difficulty.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Morale", meta = (ClampMin = "0", ClampMax = "1"))
	float BaseMorale = 0.9f;

	// Every morale LOSS is multiplied by this: a veteran crew shrugs off what breaks a recruit one.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Morale", meta = (ClampMin = "0"))
	float MoraleLossScale = 1.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Morale", meta = (ClampMin = "0", ClampMax = "1"))
	float ShakenMorale = 0.5f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Morale", meta = (ClampMin = "0", ClampMax = "1"))
	float BrokenMorale = 0.2f;

	// A broken crew rallies (stops falling back for morale) at this level.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Morale", meta = (ClampMin = "0", ClampMax = "1"))
	float RallyMorale = 0.4f;

	// Recovery per second once no round has come close for 10 s.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Morale", meta = (ClampMin = "0"))
	float MoraleRecoveryPerSecond = 0.01f;

	UFUNCTION(BlueprintPure, Category = "Tank AI")
	float GetMorale() const { return Morale; }
	// Test / scenario hook: set morale directly (no loss scaling).
	UFUNCTION(BlueprintCallable, Category = "Tank AI")
	void SetMorale(float NewMorale);

	// Withdraw threshold raised by low morale: +1 odds per unit of morale below ShakenMorale.
	static float ComputeEffectiveWithdrawOdds(float BaseWithdrawOdds, float InMorale, float InShakenMorale);
	// Aim-error and reaction-time multiplier from morale: 1 when steady, up to 2 as morale reaches 0.
	static float ComputeMoralePenalty(float InMorale, float InShakenMorale);

	// Odds from strengths: friendly / hostile, capped at 10 (no hostiles = 10).
	static float ComputeOddsRatio(float FriendlyStrength, float HostileStrength);
	// Should a tank be withdrawing, given the odds and whether it already is (hysteresis)?
	static bool ShouldWithdraw(float Odds, bool bCurrentlyWithdrawing, float InWithdrawOdds, float InRegroupOdds);

	// Current odds as last assessed (10 when no enemy is known), and the counts behind them.
	UFUNCTION(BlueprintPure, Category = "Tank AI")
	float GetOdds() const { return LastOdds; }
	FString DescribeOdds() const;

	// --- Firing positions: hull-down and shoot-and-scoot ----------------------------------------
	// Hull-down: only the turret shows over a crest, so the gun has a line to the target while the
	// hull (most of the target area) is hidden. Shoot-and-scoot: after each shot, move to another
	// firing position before the enemy has ranged in on the muzzle flash.

	// On contact, if the tank's hull is exposed, move to a hull-down spot nearby (when one exists).
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Firing positions")
	bool bSeekHullDown = true;

	// After each shot, relocate to another firing position before firing again.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Firing positions")
	bool bShootAndScoot = true;

	// How far to look for a firing position (cm). Short, like cover: a long drive in the open costs more
	// than an exposed hull.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Firing positions", meta = (ClampMin = "0"))
	float FiringPositionSearchRadius = 3000.f;

	// A scoot must move at least this far (cm) from where the last shot was fired.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Firing positions", meta = (ClampMin = "0"))
	float ScootMinDistance = 1000.f;

	// Height above the ground (cm) of the hull point that must be hidden for a spot to count as hull-down.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Firing positions", meta = (ClampMin = "0"))
	float HullCheckHeight = 120.f;

	// The gun must be within this many degrees of the wanted elevation to fire (bearing uses FireToleranceDegrees).
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Engagement", meta = (ClampMin = "0"))
	float FirePitchToleranceDegrees = 1.f;

	// Muzzle speed (cm/s) and gravity scale of the main gun's shell. The turret Blueprint raises the gun for
	// shell drop with these, so the elevation check needs the same. Must match BP_MainTurret_Projectile.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Engagement", meta = (ClampMin = "1000"))
	float ShellMuzzleSpeed = 20000.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Engagement", meta = (ClampMin = "0"))
	float ShellGravityScale = 0.5f;

	// A round striking the ground more than this (cm) short of the target is read as a short round or a
	// masked shot, not as a near miss at the target.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Firing positions", meta = (ClampMin = "0"))
	float MaskedImpactShortOfTargetCm = 1500.f;

	// A short round less than this (cm, carried out to the target's range) below the sight line counts as
	// flying the sight line: the terrain, not the aim, stopped it.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Firing positions", meta = (ClampMin = "0"))
	float MaskedLowToleranceCm = 150.f;

	// After a masked round, hold fire from this spot for this long (s) and move to another firing position.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Firing positions", meta = (ClampMin = "0"))
	float MaskedHoldSeconds = 8.f;

	// Score penalty (cm of extra drive) per degree the hull must turn to drive (or back) straight at a
	// spot. Measured: a 10 m scoot at 90 degrees to the hull took ~20 s, most of it pivoting in place.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Firing positions", meta = (ClampMin = "0"))
	float FiringPositionTurnCost = 40.f;

	// Give up a firing-position move after this long (s): a scoot, or the first move to hull-down.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Firing positions", meta = (ClampMin = "0"))
	float ScootMaxSeconds = 15.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank AI|Firing positions", meta = (ClampMin = "0"))
	float HullDownMaxSeconds = 25.f;

	// Best firing position around the tank against Target: the gun must have a clear shot from it, it
	// must be within EngageRange and outside MinStandoffRange, at least MinMove (cm) from AvoidPoint, and
	// it is scored hull-down first, then nearest.
	bool FindFiringPosition(const AActor* Target, const FVector& AvoidPoint, float MinMove, FVector& OutPoint, bool& bOutHullDown) const;

	// From a tank standing at GroundPoint: can the gun hit Target, and is the hull hidden from it?
	// MuzzleDrop / HullRaise make the test stricter than the real tank: a spot is chosen from a ground
	// trace but the tank stops up to a few metres off it, and a crest line is sensitive to that.
	bool HasClearShotFrom(const FVector& GroundPoint, const AActor* Target, float MuzzleDrop = 0.f) const;
	bool IsHullHiddenFrom(const AActor* Threat, const FVector& GroundPoint, float HullRaise = 0.f) const;

	// Order a move to a firing position against the current target now (console/test use).
	bool OrderReposition(const FString& Reason, bool bForceMove);

	// --- Runtime --------------------------------------------------------------------------------
	UFUNCTION(BlueprintPure, Category = "Tank AI")
	ETSAIState GetState() const { return State; }

	UFUNCTION(BlueprintPure, Category = "Tank AI")
	AActor* GetCurrentTarget() const { return CurrentTarget.Get(); }

	UFUNCTION(BlueprintCallable, Category = "Tank AI")
	void ApplyDifficulty(ETSAIDifficulty NewDifficulty);

	// Spotting range a difficulty preset gives (cm). Custom answers the class default.
	static float DetectionRangeFor(ETSAIDifficulty InDifficulty);

	// Range a crew of that skill opens fire at (cm): the class EngageRange, never beyond spotting.
	static float EngageRangeFor(ETSAIDifficulty InDifficulty);

	// Re-forms the troop. Call on the leader.
	UFUNCTION(BlueprintCallable, Category = "Tank AI")
	void SetFormation(ETSAIFormation NewFormation) { Formation = NewFormation; }

	// --- Pure helpers (static so tests reach them with no world) ---------------------------------
	// Throttle (X) and steering (Y) to drive a tank at TankTransform towards Goal. Zero inside
	// ArriveRadius. Turns on the spot when the goal is well off the nose.
	static FVector2D ComputeDriveTowards(const FTransform& TankTransform, const FVector& Goal, float MaxThrottle, float InArriveRadius);

	// World position of formation slot Slot (1-based) behind a leader at LeaderTransform.
	static FVector ComputeFormationSlot(const FTransform& LeaderTransform, ETSAIFormation InFormation, int32 Slot, float Spacing);

	// Which side a tank is on: an AI tank's Team (OPFOR when None), else its crew's team.
	// INDEX_NONE for a tank on no side, which nobody fights.
	static int32 GetEffectiveTeam(const AActor* Tank);
	static bool AreHostile(const AActor* A, const AActor* B);

	// True once the tank Blueprint has flagged itself Destroyed (its own health/damage logic).
	static bool IsTankDestroyed(const AActor* Tank);

	// Where to aim so a shell at ShellSpeed meets a target moving at TargetVelocity. Iterates the
	// time of flight twice, which is plenty for tank ranges and speeds.
	static FVector ComputeLeadPoint(const FVector& Shooter, const FVector& TargetPoint, const FVector& TargetVelocity, float ShellSpeed);

	// World pitch (degrees) the turret Blueprint lays the gun at to hit AimPoint: line of sight from the gun's
	// own pivot plus the elevation for shell drop (see UpdateGunRotation / BallisticsCalculation).
	static float ComputeGunLayPitch(const FVector& GunPivot, const FVector& AimPoint, float MuzzleSpeed, float Gravity);

	// Steering bias from three look-ahead distances (left, centre, right), each 0..1 of the
	// look-ahead length (1 = clear). Returns (throttle scale, steering add).
	static FVector2D ComputeAvoidance(float LeftClear, float CentreClear, float RightClear);

	static FString FormationToString(ETSAIFormation InFormation);
	static bool DifficultyFromString(const FString& Text, ETSAIDifficulty& OutDifficulty);
	static bool FormationFromString(const FString& Text, ETSAIFormation& OutFormation);

private:
	UPROPERTY(Transient)
	ETSAIState State = ETSAIState::Idle;

	TWeakObjectPtr<AActor> CurrentTarget;
	double TargetAcquiredTime = 0.0;
	double NextPerceptionTime = 0.0;
	FRotator AimError = FRotator::ZeroRotator;

	// Where the last target was seen, and until when it is worth driving there.
	FVector LastKnownTargetLocation = FVector::ZeroVector;
	double SearchUntilTime = 0.0;
	double SearchStartTime = 0.0;
	double NextSearchLogTime = 0.0;

	double NextHoldFireLogTime = 0.0;
	double ReadyToFireSince = -1.0;

	// Shots fired at CurrentTarget - drives ErrorCorrectionPerShot.
	int32 ShotsAtTarget = 0;

	// Fall-of-shot correction: the crew watches where its own round lands and moves the next aim point
	// by the miss. This is what makes every tank's gun hit, whatever its shell speed, drop or gun height -
	// the aim point alone ignores shell drop (measured: T-90 rounds struck ~3.5 m short at 155 m).
	void HandleActorSpawned(AActor* Spawned);
	void RegisterIncomingFire(AActor* Shooter, float MissDistance);
	bool EvaluateTakeCover(double Now);
	FVector2D TickTakeCover(double Now);
	TArray<double> IncomingFireTimes;
	TWeakObjectPtr<AActor> CoverThreat;
	FString CoverReason;
	bool bTakingCover = false;
	bool bCoverHasPoint = false;
	FVector CoverPoint = FVector::ZeroVector;
	double CoverStartTime = 0.0;
	double CoverHoldUntil = -1.0;
	double CoverCooldownUntil = 0.0;
	double NextCoverLogTime = 0.0;
	double CoverProgressTime = 0.0;
	double NextCoverRecheckTime = 0.0;
	int32 CoverRepicks = 0;
	float CoverBestDistance = 0.f;
	float CoverBestHeadingError = 180.f;

	// Firing-position move in progress (part of Engage; the gun stays on the target, no firing).
	bool bRepositioning = false;
	bool bRepositionHullDown = false;
	bool bRepositionIsScoot = false;
	bool bCheckedHullDownForTarget = false;
	FVector RepositionPoint = FVector::ZeroVector;
	FString RepositionReason;
	TWeakObjectPtr<AActor> RepositionTarget;
	double RepositionStartTime = 0.0;
	double RepositionProgressTime = 0.0;
	double NextRepositionRecheckTime = 0.0;
	double NextRepositionLogTime = 0.0;
	float RepositionBestDistance = 0.f;
	float RepositionBestHeadingError = 180.f;
	int32 RepositionRepicks = 0;
	FVector2D TickReposition(AActor* Target, double Now);
	bool StartReposition(AActor* Target, const FVector& AvoidPoint, float MinMove, const FString& Reason, double Now, bool bRequireHullDown);

	// Ground under a candidate point: 0 ok (InOut moved onto the ground), 1 none, 2 too steep, 3 off the NavMesh.
	int32 ProjectToDrivableGround(FVector& InOutPoint) const;
	// Height of the actor's pivot above the ground under it (cm) - turns "standing at a ground point"
	// into the gun and hull heights the traces need.
	float GetPivotHeightAboveGround() const;

	// Drive to Point, backing up when it is behind (front armour stays towards the enemy).
	// bForwardOnly turns round instead of reversing (used once out of the enemy's sight).
	FVector2D DriveToPoint(const FVector& Point, double Now, float MaxThrottle, bool& bOutReverse, float& OutHeadingError, bool bForwardOnly = false);
	FDelegateHandle ActorSpawnedHandle;
	FVector AimCorrection = FVector::ZeroVector;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UTSAIShellWatcher>> ShellWatchers;

public:
	// Called by a shell watcher when our round strikes something.
	void ReportShellImpact(const AActor* Target, const FHitResult& Hit);
	int32 GetHitsOnTarget() const { return HitsOnTarget; }
private:
	int32 HitsOnTarget = 0;

	// Odds and withdrawal.
	struct FKnownHostile { FVector Location = FVector::ZeroVector; double LastSeen = 0.0; };
	TMap<TWeakObjectPtr<AActor>, FKnownHostile> KnownHostiles;
	void RefreshKnownHostiles(double Now);
	void AssessOdds(double Now);
	double NextOddsTime = 0.0;
	float LastOdds = 10.f;
	float LastFriendlyStrength = 1.f;
	float LastHostileStrength = 0.f;
	int32 LastFriendlyCount = 1;
	int32 LastHostileCount = 0;
	FVector HostileCentroid = FVector::ZeroVector;
	bool bWithdrawing = false;
	bool bWithdrawHasPoint = false;
	FVector WithdrawPoint = FVector::ZeroVector;
	double WithdrawStartTime = 0.0;
	double WithdrawHoldUntil = -1.0;
	double WithdrawCooldownUntil = 0.0;
	double WithdrawProgressTime = 0.0;
	double NextWithdrawLogTime = 0.0;
	float WithdrawBestDistance = 0.f;
	float WithdrawBestHeadingError = 180.f;
	bool bWithdrawTurnedAway = false;
	bool bWithdrawForMorale = false;

	// A search interrupted by a new contact, resumed once that contact is dealt with.
	FVector PendingSearchLocation = FVector::ZeroVector;
	double PendingSearchTime = -1000.0;
	void ResumeHuntAfterKill(double Now);

	// Morale.
	float Morale = 0.9f;
	float LastHealthFraction = 1.f;
	double LastCloseRoundTime = -100.0;
	TSet<TWeakObjectPtr<AActor>> KnownFriends;
	void AdjustMorale(float Delta, const FString& Why);
	void UpdateMorale(double Now);
	bool IsShaken() const { return bUseMorale && Morale < ShakenMorale; }

	// Bounding overwatch. The leader holds the troop's plan; every member reads it.
	bool bBoundingActive = false;
	bool bBoundingPaused = false;
	FVector BoundingObjective = FVector::ZeroVector;
	int32 BoundingMovingElement = 0;
	int32 BoundNumber = 0;
	double BoundStartTime = 0.0;
	double BoundingStartTime = 0.0;
	// This member's own bound.
	int32 MyBoundNumber = -1;
	bool bMyBoundDone = true;
	FVector MyBoundPoint = FVector::ZeroVector;
	double MyBoundStartTime = 0.0;
	double MyBoundProgressTime = 0.0;
	float MyBoundBestDistance = 0.f;
	double NextBoundLogTime = 0.0;
	int32 GetBoundingElement() const { return FormationLeader ? (FormationSlot % 2 == 1 ? 1 : 0) : 0; }
	void GetTroop(TArray<UTSTankAIComponent*>& OutMembers) const;	// leader + live followers (call on the leader)
	void UpdateBoundingLeader(double Now);
	const UTSTankAIComponent* GetBoundingLeader() const;			// this tank or its leader, if bounding
	FVector2D TickBounding(double Now);
	int32 WithdrawLegs = 0;
	bool FindWithdrawPoint(FVector& OutPoint) const;
	bool IsHiddenFromKnownHostiles(const FVector& GroundPoint, double Now) const;
	void StartWithdraw(double Now);
	void EndWithdraw(const TCHAR* Why, double Now);
	FVector2D TickWithdraw(double Now);
	// Set when a round struck the ground on the gun's own line of sight, well short of the target: the
	// shot is masked by terrain, so firing again from here is wasted (see ReportShellImpact).
	double FiringLineMaskedUntil = 0.0;
	double NextHoldGroundRepositionTime = 0.0;
	double GunLimitSince = -1.0;
	TArray<double> RecentRecoverTimes;
	bool bHoldingOffSlot = false;
	bool bMaskedRepositionPending = false;

	// NavMesh path to the current long-distance goal.
	TArray<FVector> PathPoints;
	int32 PathIndex = 0;
	FVector PathGoal = FVector(TNumericLimits<float>::Max());
	double PathTime = -100.0;

	int32 PatrolIndex = 0;
	int32 PatrolDirection = 1;

	// Unstick: commanding throttle but going nowhere for a while -> back up and turn.
	double StuckSinceTime = -1.0;
	double RecoverUntilTime = 0.0;
	float RecoverSteering = 1.f;

	FVector2D LastCommand = FVector2D::ZeroVector;

	UPROPERTY(Transient)
	TObjectPtr<UTSTankControlComponent> Control;

	UPROPERTY(Transient)
	TObjectPtr<UTSTankWeaponComponent> Weapon;

	void UpdatePerception(double Now);
	bool HasLineOfSight(const AActor* Target) const;
	bool HasClearShot(const AActor* Target, const FVector& AimPoint) const;

	FVector2D TickPatrol();
	FVector2D TickFormation(const AActor* Leader);
	FVector2D TickEngage(AActor* Target, double Now);

	void Drive(FVector2D Command, double Now);
	FVector ResolveWaypoint(const FVector& Goal, double Now);
	float TraceClearance(const FVector& From, const FVector& Direction, float Length) const;
	float GetForwardSpeed() const;
	void RollAimError(const AActor* Target = nullptr);
	void SetState(ETSAIState NewState);
};
