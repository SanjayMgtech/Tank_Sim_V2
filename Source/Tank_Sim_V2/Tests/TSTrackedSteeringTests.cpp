// Turning radius per gear for tanks with a gearbox per track (ATSTankControllerBase::bTrackedSteering).
//
//     editor_query run_automation_tests  {"prefix": "TankSim.Steering"}

#include "Misc/AutomationTest.h"

#include "Tank/TSTankControllerBase.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTSTrackedTurnRadiusTest, "TankSim.Steering.TrackedTurnRadius",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTSTrackedTurnRadiusTest::RunTest(const FString& Parameters)
{
	constexpr float Gauge = 279.f;
	auto Radius = [](float Outer, float Inner, float Steer) { return ATSTankControllerBase::ComputeTrackedTurnRadius(Gauge, Outer, Inner, Steer); };

	TestTrue(TEXT("1st: pivots round the stopped track"), FMath::IsNearlyEqual(Radius(8.173f, 0.f, 1.f), Gauge * 0.5f, 0.1f));
	TestTrue(TEXT("T-72 2nd gear: 6.04 m to the outer track"), FMath::IsNearlyEqual(Radius(4.4f, 8.173f, 1.f) + Gauge * 0.5f, 604.f, 2.f));
	TestTrue(TEXT("T-72 7th gear: 8.76 m to the outer track"), FMath::IsNearlyEqual(Radius(1.f, 1.467f, 1.f) + Gauge * 0.5f, 876.f, 2.f));
	TestTrue(TEXT("half steering doubles the radius"), FMath::IsNearlyEqual(Radius(1.f, 1.467f, 0.5f), 2.f * Radius(1.f, 1.467f, 1.f), 0.1f));

	auto Step = [](float From, float To, float Rate) { return ATSTankControllerBase::StepTurnRate(From, To, Rate, 0.1f); };
	TestTrue(TEXT("a turn builds up"), FMath::IsNearlyEqual(Step(0.f, 20.f, 30.f), 3.f, 0.01f));
	TestTrue(TEXT("and dies away"), FMath::IsNearlyEqual(Step(-20.f, 0.f, 30.f), -17.f, 0.01f));
	TestTrue(TEXT("without passing the wanted rate"), FMath::IsNearlyEqual(Step(19.f, 20.f, 30.f), 20.f, 0.01f));
	TestTrue(TEXT("no build-up: at once"), FMath::IsNearlyEqual(Step(0.f, 20.f, 0.f), 20.f, 0.01f));
	return true;
}

#endif
