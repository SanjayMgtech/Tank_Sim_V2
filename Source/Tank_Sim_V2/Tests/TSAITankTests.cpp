// Automation tests for the AI tank maths: steering towards a goal and formation slot placement.
//
//     editor_query run_automation_tests  {"prefix": "TankSim.AI"}
//
// These cover the pure helpers only. Whether a troop actually patrols, keeps station and hits
// anything is a PIE test (TSSpawnAI / TSAIStatus) - it depends on the map, physics and the tank
// Blueprint's own weapon and damage graphs.

#include "Misc/AutomationTest.h"

#include "Tank/TSTankAIComponent.h"
#include "Tank/TSAITankSpawner.h"
#include "Engine/Engine.h"
#include "Engine/TargetPoint.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Pawn.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTSAIDriveTowardsTest, "TankSim.AI.DriveTowards",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTSAIDriveTowardsTest::RunTest(const FString& Parameters)
{
	// Tank at the origin facing +X.
	const FTransform Tank = FTransform::Identity;

	const FVector2D Ahead = UTSTankAIComponent::ComputeDriveTowards(Tank, FVector(10000, 0, 0), 0.6f, 800.f);
	TestTrue(TEXT("dead ahead: full patrol throttle"), FMath::IsNearlyEqual(Ahead.X, 0.6f, 0.01f));
	TestTrue(TEXT("dead ahead: no steering"), FMath::IsNearlyZero(Ahead.Y, 0.01f));

	const FVector2D Right = UTSTankAIComponent::ComputeDriveTowards(Tank, FVector(10000, 3000, 0), 0.6f, 800.f);
	TestTrue(TEXT("goal ahead-right: steers right (positive)"), Right.Y > 0.f);
	TestTrue(TEXT("goal ahead-right: still driving forward"), Right.X > 0.f);

	const FVector2D Left = UTSTankAIComponent::ComputeDriveTowards(Tank, FVector(10000, -3000, 0), 0.6f, 800.f);
	TestTrue(TEXT("left mirrors right"), FMath::IsNearlyEqual(Left.Y, -Right.Y, 0.001f));

	const FVector2D Behind = UTSTankAIComponent::ComputeDriveTowards(Tank, FVector(-10000, 100, 0), 0.6f, 800.f);
	TestTrue(TEXT("goal behind: pivots in place (no throttle)"), FMath::IsNearlyZero(Behind.X));
	TestTrue(TEXT("goal behind: full lock"), FMath::IsNearlyEqual(FMath::Abs(Behind.Y), 1.f));

	const FVector2D Arrived = UTSTankAIComponent::ComputeDriveTowards(Tank, FVector(500, 0, 0), 0.6f, 800.f);
	TestTrue(TEXT("inside arrive radius: stop"), Arrived.IsZero());

	// Height must not matter: a goal up a hill dead ahead is still dead ahead.
	const FVector2D Uphill = UTSTankAIComponent::ComputeDriveTowards(Tank, FVector(10000, 0, 3000), 0.6f, 800.f);
	TestTrue(TEXT("goal uphill: no steering"), FMath::IsNearlyZero(Uphill.Y, 0.01f));

	// Rotated tank: facing +Y, a goal at +Y is ahead.
	const FTransform FacingY(FRotator(0, 90, 0), FVector::ZeroVector);
	const FVector2D RotAhead = UTSTankAIComponent::ComputeDriveTowards(FacingY, FVector(0, 10000, 0), 1.f, 800.f);
	TestTrue(TEXT("rotated tank: goal ahead in its own frame"), RotAhead.X > 0.9f && FMath::IsNearlyZero(RotAhead.Y, 0.01f));

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTSAIFormationSlotTest, "TankSim.AI.FormationSlots",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTSAIFormationSlotTest::RunTest(const FString& Parameters)
{
	const float S = 1000.f;
	const FTransform Leader = FTransform::Identity;	// facing +X
	auto Slot = [&](ETSAIFormation F, int32 N) { return UTSTankAIComponent::ComputeFormationSlot(Leader, F, N, S); };

	TestEqual(TEXT("column 1 directly behind"), Slot(ETSAIFormation::Column, 1), FVector(-1000, 0, 0));
	TestEqual(TEXT("column 2 two back"), Slot(ETSAIFormation::Column, 2), FVector(-2000, 0, 0));

	TestEqual(TEXT("line 1 right"), Slot(ETSAIFormation::Line, 1), FVector(0, 1000, 0));
	TestEqual(TEXT("line 2 left"), Slot(ETSAIFormation::Line, 2), FVector(0, -1000, 0));
	TestEqual(TEXT("line 3 further right"), Slot(ETSAIFormation::Line, 3), FVector(0, 2000, 0));

	TestEqual(TEXT("wedge 1 back-right"), Slot(ETSAIFormation::Wedge, 1), FVector(-1000, 1000, 0));
	TestEqual(TEXT("wedge 2 back-left"), Slot(ETSAIFormation::Wedge, 2), FVector(-1000, -1000, 0));

	TestEqual(TEXT("echelon right 2"), Slot(ETSAIFormation::EchelonRight, 2), FVector(-2000, 2000, 0));
	TestEqual(TEXT("echelon left 2"), Slot(ETSAIFormation::EchelonLeft, 2), FVector(-2000, -2000, 0));

	// Turns with the leader, and ignores the leader's pitch.
	const FTransform Turned(FRotator(20, 90, 0), FVector(500, 500, 100));	// pitched up, facing +Y
	const FVector Behind = UTSTankAIComponent::ComputeFormationSlot(Turned, ETSAIFormation::Column, 1, S);
	TestTrue(TEXT("column follows a turned leader"), Behind.Equals(FVector(500, -500, 100), 0.5f));

	ETSAIFormation Parsed;
	TestTrue(TEXT("parse wedge"), UTSTankAIComponent::FormationFromString(TEXT(" Wedge "), Parsed) && Parsed == ETSAIFormation::Wedge);
	TestFalse(TEXT("reject nonsense"), UTSTankAIComponent::FormationFromString(TEXT("blob"), Parsed));

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTSAILeadAvoidTest, "TankSim.AI.LeadAndAvoidance",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTSAILeadAvoidTest::RunTest(const FString& Parameters)
{
	// Target 1200 m away crossing at 10 m/s, shell 1200 m/s: about 1 s of flight, so ~10 m of lead.
	const FVector Lead = UTSTankAIComponent::ComputeLeadPoint(FVector::ZeroVector, FVector(120000, 0, 0), FVector(0, 1000, 0), 120000.f);
	TestTrue(TEXT("lead is ahead along the target's motion"), FMath::IsNearlyEqual(Lead.Y, 1000.f, 20.f));
	TestTrue(TEXT("lead keeps the range"), FMath::IsNearlyEqual(Lead.X, 120000.f, 1.f));

	const FVector Still = UTSTankAIComponent::ComputeLeadPoint(FVector::ZeroVector, FVector(50000, 0, 0), FVector::ZeroVector, 120000.f);
	TestEqual(TEXT("stationary target: no lead"), Still, FVector(50000, 0, 0));

	// Gun 173 cm above the origin, target point 150 cm up at 45 m on level ground: the gun looks slightly DOWN.
	// Measured from the origin the same shot reads +1.9 deg, which is why AI tanks never fired close in.
	const float Close = UTSTankAIComponent::ComputeGunLayPitch(FVector(0, 0, 173), FVector(4500, 0, 150), 20000.f, 490.f);
	TestTrue(TEXT("45 m: sight line -0.29 deg plus 0.16 for drop"), FMath::IsNearlyEqual(Close, -0.135f, 0.02f));
	const float Far = UTSTankAIComponent::ComputeGunLayPitch(FVector(0, 0, 173), FVector(15000, 0, 173), 20000.f, 490.f);
	TestTrue(TEXT("150 m: 0.53 deg up for drop"), FMath::IsNearlyEqual(Far, 0.526f, 0.02f));

	const FVector2D Clear = UTSTankAIComponent::ComputeAvoidance(1.f, 1.f, 1.f);
	TestTrue(TEXT("all clear: full throttle, no steer"), FMath::IsNearlyEqual(Clear.X, 1.f) && FMath::IsNearlyZero(Clear.Y));

	const FVector2D LeftBlocked = UTSTankAIComponent::ComputeAvoidance(0.2f, 1.f, 1.f);
	TestTrue(TEXT("obstacle on the left: steer right"), LeftBlocked.Y > 0.5f);

	const FVector2D RightBlocked = UTSTankAIComponent::ComputeAvoidance(1.f, 1.f, 0.2f);
	TestTrue(TEXT("obstacle on the right: steer left"), RightBlocked.Y < -0.5f);

	const FVector2D Ahead = UTSTankAIComponent::ComputeAvoidance(0.9f, 0.2f, 0.5f);
	TestTrue(TEXT("blocked ahead: turn to the freer (left) side"), Ahead.Y < -0.5f);
	TestTrue(TEXT("blocked ahead: slow down"), Ahead.X < 0.5f);

	ETSAIDifficulty D;
	TestTrue(TEXT("parse elite"), UTSTankAIComponent::DifficultyFromString(TEXT("Elite"), D) && D == ETSAIDifficulty::Elite);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTSAIOddsTest, "TankSim.AI.Odds",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTSAIOddsTest::RunTest(const FString& Parameters)
{
	using AI = UTSTankAIComponent;
	TestEqual(TEXT("3 v 3 is even"), AI::ComputeOddsRatio(3.f, 3.f), 1.f);
	TestEqual(TEXT("1 v 3"), AI::ComputeOddsRatio(1.f, 3.f), 1.f / 3.f, 1e-4f);
	TestEqual(TEXT("no enemy caps at 10"), AI::ComputeOddsRatio(2.f, 0.f), 10.f);
	TestEqual(TEXT("overwhelming caps at 10"), AI::ComputeOddsRatio(50.f, 1.f), 10.f);
	TestEqual(TEXT("negative friendly clamps to 0"), AI::ComputeOddsRatio(-1.f, 2.f), 0.f);

	// Hysteresis: start below 0.6, keep going until 1.0, nothing flips in between.
	TestTrue(TEXT("1 v 3 starts a withdrawal"), AI::ShouldWithdraw(0.33f, false, 0.6f, 1.f));
	TestFalse(TEXT("2 v 3 does not start one"), AI::ShouldWithdraw(0.67f, false, 0.6f, 1.f));
	TestTrue(TEXT("2 v 3 keeps one going"), AI::ShouldWithdraw(0.67f, true, 0.6f, 1.f));
	TestFalse(TEXT("even odds end it"), AI::ShouldWithdraw(1.f, true, 0.6f, 1.f));
	TestFalse(TEXT("no enemy never withdraws"), AI::ShouldWithdraw(10.f, false, 0.6f, 1.f));

	// Morale: steady crews are unaffected; shaken ones withdraw sooner and aim/react worse.
	TestEqual(TEXT("steady: withdraw odds unchanged"), AI::ComputeEffectiveWithdrawOdds(0.6f, 0.9f, 0.5f), 0.6f);
	TestEqual(TEXT("morale 0.3: withdraw odds +0.2"), AI::ComputeEffectiveWithdrawOdds(0.6f, 0.3f, 0.5f), 0.8f, 1e-4f);
	TestTrue(TEXT("shaken 2 v 3 withdraws"), AI::ShouldWithdraw(0.67f, false, AI::ComputeEffectiveWithdrawOdds(0.6f, 0.3f, 0.5f), 1.f));
	TestEqual(TEXT("steady: no penalty"), AI::ComputeMoralePenalty(0.9f, 0.5f), 1.f);
	TestEqual(TEXT("morale 0.25: penalty 1.5"), AI::ComputeMoralePenalty(0.25f, 0.5f), 1.5f, 1e-4f);
	TestEqual(TEXT("morale 0: penalty 2"), AI::ComputeMoralePenalty(0.f, 0.5f), 2.f, 1e-4f);
	return true;
}

// Instructor placement: removing a troop takes the leader, its followers and its route markers, and
// nothing else; clearing takes the rest. Stand-in pawns carry an UNREGISTERED AI component - that is
// all the remove logic looks at, and it keeps Chaos vehicles (and their teardown traps) out of it.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTSAIHostPlacementTest, "TankSim.AI.HostPlacement",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTSAIHostPlacementTest::RunTest(const FString& Parameters)
{
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, /*bInformEngineOfWorld=*/false);
	if (!TestNotNull(TEXT("transient world created"), World))
	{
		return false;
	}
	FWorldContext& Context = GEngine->CreateNewWorldContext(EWorldType::Game);
	Context.SetCurrentWorld(World);
	World->InitializeActorsForPlay(FURL());

	auto MakeRoutePoint = [World](const FVector& At)
	{
		ATargetPoint* Point = World->SpawnActor<ATargetPoint>(ATargetPoint::StaticClass(), FTransform(At));
		Point->Tags.Add(ATSAITankSpawner::HostRouteTag);
		return Point;
	};
	auto MakeTank = [World](const FVector& At, AActor* Leader, const TArray<AActor*>& Route)
	{
		APawn* Tank = World->SpawnActor<APawn>(APawn::StaticClass(), FTransform(At));
		// A bare APawn has no root, so GetActorLocation() would be the origin for every stand-in.
		USceneComponent* Root = NewObject<USceneComponent>(Tank, TEXT("Root"));
		Tank->SetRootComponent(Root);
		Root->RegisterComponent();
		Tank->SetActorLocation(At);
		UTSTankAIComponent* AI = NewObject<UTSTankAIComponent>(Tank, TEXT("TankAI"));
		AI->FormationLeader = Leader;
		AI->PatrolPoints.Append(Route);
		return Tank;
	};
	auto CountAI = [World]() { int32 N = 0; for (TActorIterator<APawn> It(World); It; ++It) { if (It->FindComponentByClass<UTSTankAIComponent>()) { ++N; } } return N; };
	auto CountRoute = [World]() { int32 N = 0; for (TActorIterator<ATargetPoint> It(World); It; ++It) { if (IsValid(*It) && !It->IsActorBeingDestroyed() && It->ActorHasTag(ATSAITankSpawner::HostRouteTag)) { ++N; } } return N; };

	// Troop A at the origin with a 2-point route; troop B 1 km away with a 1-point route.
	const TArray<AActor*> RouteA = { MakeRoutePoint(FVector(0, 0, 0)), MakeRoutePoint(FVector(5000, 0, 0)) };
	APawn* LeaderA = MakeTank(FVector(0, 0, 0), nullptr, RouteA);
	MakeTank(FVector(-1500, 1500, 0), LeaderA, {});
	MakeTank(FVector(-1500, -1500, 0), LeaderA, {});
	const TArray<AActor*> RouteB = { MakeRoutePoint(FVector(100000, 0, 0)) };
	APawn* LeaderB = MakeTank(FVector(100000, 0, 0), nullptr, RouteB);
	MakeTank(FVector(98500, 1500, 0), LeaderB, {});

	TestEqual(TEXT("5 AI tanks to start"), CountAI(), 5);
	TestEqual(TEXT("3 route points to start"), CountRoute(), 3);

	TestEqual(TEXT("a click far from any tank removes nothing"), ATSAITankSpawner::RemoveTroopNear(World, FVector(50000, 50000, 0)), 0);

	// Clicking next to a FOLLOWER removes its whole troop, leader included.
	TestEqual(TEXT("clicking a follower of troop A removes all 3"), ATSAITankSpawner::RemoveTroopNear(World, FVector(-1400, 1500, 0)), 3);
	TestEqual(TEXT("troop B untouched (2 left)"), CountAI(), 2);
	TestEqual(TEXT("troop A route gone, troop B route kept"), CountRoute(), 1);

	// Selecting and re-skilling a troop (the instructor's selection panel).
	TestEqual(TEXT("troop B is its leader and 1 follower"), ATSAITankSpawner::GetTroop(LeaderB).Num(), 2);
	TestEqual(TEXT("re-skilling troop B changes both tanks"), ATSAITankSpawner::SetTroopDifficulty(LeaderB, ETSAIDifficulty::Elite), 2);
	TestEqual(TEXT("an Elite leader spots at 250 m"), LeaderB->FindComponentByClass<UTSTankAIComponent>()->DetectionRange, 25000.f);
	TestEqual(TEXT("Basic spots at 150 m"), UTSTankAIComponent::DetectionRangeFor(ETSAIDifficulty::Basic), 15000.f);
	TestEqual(TEXT("Adaptive spots at 200 m"), UTSTankAIComponent::DetectionRangeFor(ETSAIDifficulty::Adaptive), 20000.f);
	TestEqual(TEXT("fire range never beyond spotting (Basic 150 m)"), UTSTankAIComponent::EngageRangeFor(ETSAIDifficulty::Basic), 15000.f);
	TestEqual(TEXT("Elite opens fire at 150 m"), UTSTankAIComponent::EngageRangeFor(ETSAIDifficulty::Elite), 15000.f);
	TestNull(TEXT("no AI tank within 25 m of empty ground"), ATSAITankSpawner::FindAITankNear(World, FVector(50000, 50000, 0)));

	// A request for an unknown tank spawns nothing and leaves no route markers behind.
	FTSHostAITroopRequest Bad;
	Bad.Tank = TEXT("no_such_tank");
	Bad.Route = { FVector(1000, 0, 0) };
	TestEqual(TEXT("unknown tank spawns nothing"), ATSAITankSpawner::SpawnHostTroop(World, Bad).Num(), 0);
	TestEqual(TEXT("and leaves no route markers"), CountRoute(), 1);

	TestEqual(TEXT("clear all removes the last 2"), ATSAITankSpawner::RemoveAllAI(World), 2);
	TestEqual(TEXT("no AI left"), CountAI(), 0);
	TestEqual(TEXT("no route points left"), CountRoute(), 0);

	GEngine->DestroyWorldContext(World);
	World->DestroyWorld(false);
	return true;
}

#endif
