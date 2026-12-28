// Bass shaker signal (UTSShakerSubsystem): pitch, limits, fades, output names. No sound device needed.
//
//     editor_query run_automation_tests  {"prefix": "TankSim.Shaker"}

#include "Misc/AutomationTest.h"

#include "Tank/TSShakerSubsystem.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTSShakerTest, "TankSim.Shaker.Signal",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTSShakerTest::RunTest(const FString& Parameters)
{
	const FTSShakerTuning Tuning;
	auto Levels = [&](float RPM, float Kmh, float Vertical = 0.f, float Brake = 0.f)
	{
		return UTSShakerSubsystem::ComputeLevels(RPM, Kmh, Vertical, Brake, Tuning);
	};

	const FTSShakerLevels Off = Levels(0.f, 0.f);
	TestEqual(TEXT("engine off and parked: still"), Off.EngineLevel + Off.TrackLevel + Off.RoughLevel, 0.f);
	TestTrue(TEXT("idle is felt"), Levels(800.f, 0.f).EngineLevel > 0.1f);
	TestTrue(TEXT("idle 800 rpm = 27 Hz"), FMath::IsNearlyEqual(Levels(800.f, 0.f).EngineHz, 26.7f, 0.1f));
	TestTrue(TEXT("full 2000 rpm = 67 Hz"), FMath::IsNearlyEqual(Levels(2000.f, 0.f).EngineHz, 66.7f, 0.1f));
	TestTrue(TEXT("30 km/h over 13.7 cm links = 61 Hz"), FMath::IsNearlyEqual(Levels(800.f, 30.f).TrackHz, 60.8f, 0.2f));
	TestEqual(TEXT("reverse shakes like forward"), Levels(800.f, -20.f).TrackLevel, Levels(800.f, 20.f).TrackLevel);
	TestEqual(TEXT("60 km/h stays in the band"), Levels(800.f, 60.f).TrackHz, 80.f);
	TestEqual(TEXT("smooth road: no roughness"), Levels(800.f, 30.f, 50.f, 50.f).RoughLevel, 0.f);
	TestTrue(TEXT("a bump and hard braking are felt"), Levels(800.f, 30.f, -900.f).RoughLevel > 0.5f && Levels(800.f, 30.f, 0.f, 600.f).RoughLevel > 0.2f);

	struct FResult { float Peak = 0.f; float Step = 0.f; float Hz = 0.f; };
	auto Render = [](FTSShakerSynth& Synth, float Seconds)
	{
		TArray<float> Samples;
		Samples.SetNumZeroed(FMath::RoundToInt(Seconds * FTSShakerSynth::SampleRate));
		Synth.Render(Samples);
		FResult Result;
		int32 Rises = 0;
		for (int32 i = 0; i < Samples.Num(); ++i)
		{
			Result.Peak = FMath::Max(Result.Peak, FMath::Abs(Samples[i]));
			Result.Step = i ? FMath::Max(Result.Step, FMath::Abs(Samples[i] - Samples[i - 1])) : 0.f;
			Rises += i && Samples[i - 1] <= 0.f && Samples[i] > 0.f;
		}
		Result.Hz = Rises / Seconds;
		return Result;
	};

	FTSShakerSynth Idle;
	Idle.SetStrength(1.f);
	Idle.SetLevels(Levels(900.f, 0.f));
	Render(Idle, 0.2f);
	Idle.SetLevels(Levels(900.f, 0.f));
	const FResult IdleResult = Render(Idle, 0.4f);
	TestTrue(FString::Printf(TEXT("900 rpm comes out at 30 Hz (%.1f)"), IdleResult.Hz), FMath::IsNearlyEqual(IdleResult.Hz, 30.f, 3.f));
	TestTrue(TEXT("idle is gentle"), IdleResult.Peak > 0.1f && IdleResult.Peak < 0.3f);

	// Everything at once.
	FTSShakerSynth Loud;
	Loud.SetStrength(0.5f);
	Loud.SetLevels(Levels(2000.f, 60.f, 2000.f, 2000.f));
	Render(Loud, 0.2f);
	Loud.SetLevels(Levels(2000.f, 60.f, 2000.f, 2000.f));
	Loud.AddJolt(Tuning.CannonJolt, 35.f, 0.5f);
	const FResult LoudResult = Render(Loud, 0.3f);
	TestTrue(FString::Printf(TEXT("strength 0.5 is never passed (%.2f)"), LoudResult.Peak), LoudResult.Peak <= 0.5f && LoudResult.Peak > 0.35f);
	TestTrue(FString::Printf(TEXT("no clicks (%.4f)"), LoudResult.Step), LoudResult.Step < 0.02f);

	Render(Loud, 1.5f);
	TestTrue(TEXT("still when the game stops sending"), Render(Loud, 0.1f).Peak < 0.01f);

	Loud.AddJolt(Tuning.GearJolt, 30.f, 0.2f);
	TestTrue(TEXT("a jolt is felt"), Render(Loud, 0.1f).Peak > 0.1f);
	TestTrue(TEXT("and ends"), (Render(Loud, 0.4f), Render(Loud, 0.1f).Peak) < 0.01f);

	const TArray<FString> Outputs = { TEXT("Speakers (Realtek)"), TEXT("Speakers (USB Audio Device)") };
	TestEqual(TEXT("finds the output by part of its name"), UTSShakerSubsystem::FindOutput(Outputs, TEXT("usb")), 1);
	TestEqual(TEXT("never falls back to another output"), UTSShakerSubsystem::FindOutput(Outputs, TEXT("HDMI")), static_cast<int32>(INDEX_NONE));
	TestEqual(TEXT("no name, no output"), UTSShakerSubsystem::FindOutput(Outputs, FString()), static_cast<int32>(INDEX_NONE));
	return true;
}

#endif
