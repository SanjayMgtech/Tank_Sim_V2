// Motion platform maths (UTSMotionCueSubsystem): directions, limits, washout.
//
//     editor_query run_automation_tests  {"prefix": "TankSim.Motion"}

#include "Misc/AutomationTest.h"

#include "Tank/TSMotionCueSubsystem.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTSMotionCueTest, "TankSim.Motion.Cues",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTSMotionCueTest::RunTest(const FString& Parameters)
{
	const FTSMotionCueTuning Tuning;
	constexpr float Dt = 1.f / 60.f;

	// Constant acceleration along Direction for Seconds.
	auto Accelerate = [&](FTSMotionCueFilter& Filter, const FVector& Acceleration, float Seconds)
	{
		FVector Location = FVector::ZeroVector, Velocity = FVector::ZeroVector;
		for (float Time = 0.f; Time < Seconds; Time += Dt)
		{
			Velocity += Acceleration * Dt;
			Location += Velocity * Dt;
			Filter.Step(FTransform(Location), Velocity, Dt, Tuning);
		}
	};

	FTSMotionCueFilter Start, Brake, Right;
	Accelerate(Start, FVector(200, 0, 0), 2.f);
	Accelerate(Brake, FVector(-200, 0, 0), 2.f);
	Accelerate(Right, FVector(0, 200, 0), 2.f);
	TestTrue(TEXT("speeding up: nose up about 7 deg"), FMath::IsNearlyEqual(Start.GetCue().PitchDeg, 6.98f, 0.2f));
	TestTrue(TEXT("braking: nose down"), Brake.GetCue().PitchDeg < -6.f);
	TestTrue(TEXT("pushed right: left side down"), Right.GetCue().RollDeg < -6.f);

	FTSMotionCueFilter Slope;
	const FTransform Steep(FRotator(40.f, 90.f, -40.f));
	float MaxStep = 0.f, Last = 0.f;
	for (int32 i = 0; i < 180; ++i)
	{
		const float Pitch = Slope.Step(Steep, FVector::ZeroVector, Dt, Tuning).PitchDeg;
		MaxStep = FMath::Max(MaxStep, FMath::Abs(Pitch - Last));
		Last = Pitch;
	}
	TestTrue(TEXT("steep slope stops at +15 deg"), FMath::IsNearlyEqual(Slope.GetCue().PitchDeg, 15.f, 0.01f));
	TestTrue(TEXT("steep side slope stops at -15 deg"), FMath::IsNearlyEqual(Slope.GetCue().RollDeg, -15.f, 0.01f));
	TestTrue(TEXT("never faster than 30 deg/s"), MaxStep <= 30.f * Dt + 0.001f);

	for (int32 i = 0; i < 60; ++i)
	{
		Slope.StepToLevel(Dt, Tuning);
	}
	TestTrue(TEXT("switching off returns to level"), Slope.IsLevel());

	FTSMotionCueFilter Climb;
	float Highest = 0.f;
	for (int32 i = 0; i < 600; ++i)
	{
		Highest = FMath::Max(Highest, Climb.Step(FTransform(FVector(0, 0, i * 200.f * Dt)), FVector(0, 0, 200), Dt, Tuning).HeaveCm);
	}
	TestTrue(TEXT("start of a climb lifts the platform"), Highest > 5.f && Highest <= 25.f);
	TestTrue(TEXT("a steady climb settles back to the middle"), FMath::Abs(Climb.GetCue().HeaveCm) < 1.f);

	FTSMotionCueFilter Teleport;
	Teleport.Step(FTransform::Identity, FVector::ZeroVector, Dt, Tuning);
	Teleport.Step(FTransform(FVector(0, 0, 100000)), FVector::ZeroVector, Dt, Tuning);
	TestTrue(TEXT("a teleport does not kick the platform"), Teleport.IsLevel());

	FTSMotionCue Cue;
	Cue.PitchDeg = 1.5f;
	Cue.RollDeg = -2.f;
	Cue.HeaveCm = 3.25f;
	TestEqual(TEXT("packet text"), UTSMotionCueSubsystem::FormatPacket(7, 1.5, Cue, 36.f), FString(TEXT("TSM1,7,1.500,1.500,-2.000,3.250,36.0\n")));
	return true;
}

#endif
