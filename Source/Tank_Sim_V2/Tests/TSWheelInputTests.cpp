// Logitech G29 mapping, without a wheel. What this cannot cover: the axis and button numbers a real G29 reports.
//
//     editor_query run_automation_tests  {"prefix": "TankSim.Wheel"}

#include "Misc/AutomationTest.h"

#include "InputAction.h"
#include "InputMappingContext.h"
#include "InputModifiers.h"
#include "Player/TSCrewPawn.h"
#include "Player/TSWheelInputSubsystem.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTSWheelMappingTest, "TankSim.Wheel.Mapping",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTSWheelMappingTest::RunTest(const FString& Parameters)
{
	// --- The assets: key -> action in IMC_Driver, and the actions set on both pawns.
	const UInputMappingContext* Driver = LoadObject<UInputMappingContext>(nullptr, TEXT("/Game/TankSimulation/Input/Contexts/IMC_Driver.IMC_Driver"));
	if (!TestNotNull(TEXT("IMC_Driver loads"), Driver))
	{
		return false;
	}
	auto FindMapping = [Driver](const FKey& Key)
	{
		return Driver->GetMappings().FindByPredicate([&Key](const FEnhancedActionKeyMapping& Mapping) { return Mapping.Key == Key; });
	};

	struct FExpected { const TCHAR* Action; FKey Key; EInputActionValueType Type; };
	const FExpected Expected[] = {
		{ TEXT("IA_WheelSteering"),   FTSWheelKeys::Steering,  EInputActionValueType::Axis1D },
		{ TEXT("IA_WheelGas"),        FTSWheelKeys::Gas,       EInputActionValueType::Axis1D },
		{ TEXT("IA_WheelBrake"),      FTSWheelKeys::Brake,     EInputActionValueType::Axis1D },
		{ TEXT("IA_WheelReverse"),    FTSWheelKeys::Button(0), EInputActionValueType::Boolean },
		{ TEXT("IA_WheelRightLever"), FTSWheelKeys::Button(4), EInputActionValueType::Boolean },
		{ TEXT("IA_WheelLeftLever"),  FTSWheelKeys::Button(5), EInputActionValueType::Boolean },
		{ TEXT("IA_DriverClutch"),       FTSWheelKeys::Clutch,    EInputActionValueType::Axis1D },
		{ TEXT("IA_DriverManualGears"),  FTSWheelKeys::Button(1), EInputActionValueType::Boolean },
		{ TEXT("IA_DriverParkingBrake"), FTSWheelKeys::Button(2), EInputActionValueType::Boolean },
		{ TEXT("IA_DriverHorn"),         FTSWheelKeys::Button(3), EInputActionValueType::Boolean },
		{ TEXT("IA_DriverGearUp"),       FTSWheelKeys::Button(6), EInputActionValueType::Boolean },
		{ TEXT("IA_DriverGearDown"),     FTSWheelKeys::Button(7), EInputActionValueType::Boolean },
		{ TEXT("IA_DriverTurnRight"),    FTSWheelKeys::Button(10), EInputActionValueType::Boolean },
		{ TEXT("IA_DriverTurnLeft"),     FTSWheelKeys::Button(11), EInputActionValueType::Boolean },
		{ TEXT("IA_DriverDomeLight"),    FTSWheelKeys::Button(9), EInputActionValueType::Boolean },
		{ TEXT("IA_DriverHandThrottle"), FTSWheelKeys::Button(19), EInputActionValueType::Axis1D },
		{ TEXT("IA_DriverGyroSet"),      EKeys::RightBracket,     EInputActionValueType::Axis1D },
	};
	for (const FExpected& E : Expected)
	{
		TestTrue(FString::Printf(TEXT("%s is a registered key"), *E.Key.ToString()), E.Key.IsValid());
		const FEnhancedActionKeyMapping* Mapping = FindMapping(E.Key);
		if (TestNotNull(FString::Printf(TEXT("%s is mapped in IMC_Driver"), *E.Key.ToString()), Mapping) && TestNotNull(TEXT("its action"), Mapping->Action.Get()))
		{
			TestEqual(TEXT("mapped action"), Mapping->Action->GetName(), FString(E.Action));
			TestTrue(FString::Printf(TEXT("%s value type"), E.Action), Mapping->Action->ValueType == E.Type);
		}
	}

	for (const TCHAR* PawnPath : { TEXT("/Game/TankSimulation/Player/BP_TSDesktopPawn.BP_TSDesktopPawn_C"), TEXT("/Game/TankSimulation/Player/BP_TSVRPawn.BP_TSVRPawn_C") })
	{
		const UClass* PawnClass = LoadClass<ATSCrewPawn>(nullptr, PawnPath);
		if (!TestNotNull(PawnPath, PawnClass))
		{
			continue;
		}
		const ATSCrewPawn* Pawn = PawnClass->GetDefaultObject<ATSCrewPawn>();
		const UInputAction* Set[] = { Pawn->IA_WheelSteering, Pawn->IA_WheelGas, Pawn->IA_WheelBrake, Pawn->IA_WheelReverse, Pawn->IA_WheelRightLever, Pawn->IA_WheelLeftLever,
			Pawn->IA_DriverClutch, Pawn->IA_DriverManualGears, Pawn->IA_DriverParkingBrake, Pawn->IA_DriverHorn, Pawn->IA_DriverGearUp, Pawn->IA_DriverGearDown,
			Pawn->IA_DriverTurnRight, Pawn->IA_DriverTurnLeft, Pawn->IA_DriverDomeLight, Pawn->IA_DriverHandThrottle, Pawn->IA_DriverGyroSet };
		for (int32 Index = 0; Index < UE_ARRAY_COUNT(Expected); ++Index)
		{
			TestEqual(FString::Printf(TEXT("%s.%s"), *PawnClass->GetName(), Expected[Index].Action), GetNameSafe(Set[Index]), FString(Expected[Index].Action));
		}
	}

	// --- The driving: raw reading -> the asset's modifiers -> throttle and steering.
	auto Modified = [&FindMapping](const FKey& Key, float Raw)
	{
		FInputActionValue Value(Raw);
		if (const FEnhancedActionKeyMapping* Mapping = FindMapping(Key))
		{
			for (UInputModifier* Modifier : Mapping->Modifiers)
			{
				Value = Modifier ? Modifier->ModifyRaw(nullptr, Value, 0.f) : Value;
			}
		}
		return Value.Get<float>();
	};
	auto Drive = [&Modified](float WheelDeg, float Gas, float Brake, bool bReverse, float SpeedCm, bool bLeftLever = false, bool bRightLever = false)
	{
		FTSWheelCommand Command;
		Command.Steering = Modified(FTSWheelKeys::Steering, WheelDeg / 450.f);
		Command.Gas = Modified(FTSWheelKeys::Gas, Gas);
		Command.Brake = Modified(FTSWheelKeys::Brake, Brake);
		Command.bLeftLever = bLeftLever;
		Command.bRightLever = bRightLever;
		return UTSWheelInputSubsystem::ComputeWheelDrive(Command, bReverse, SpeedCm);
	};
	auto Near = [](const FVector2D& A, double Throttle, double Steering) { return A.Equals(FVector2D(Throttle, Steering), 0.02); };

	TestTrue(TEXT("nothing touched"), Near(Drive(0, 0, 0, false, 0), 0, 0));
	TestTrue(TEXT("full gas"), Near(Drive(0, 1, 0, false, 0), 1, 0));
	TestTrue(TEXT("half gas stays partial"), Near(Drive(0, 0.5f, 0, false, 0), 0.47, 0));
	TestTrue(TEXT("resting foot ignored"), Near(Drive(0, 0.04f, 0, false, 0), 0, 0));
	TestTrue(TEXT("reverse gas"), Near(Drive(0, 1, 0, true, 0), -1, 0));

	TestTrue(TEXT("brake while driving forward"), Near(Drive(0, 0, 1, false, 500), -1, 0));
	TestTrue(TEXT("light brake stays light"), Near(Drive(0, 0, 0.3f, false, 500), -0.26, 0));
	TestTrue(TEXT("brake held after stopping must not reverse"), Near(Drive(0, 0, 1, false, 10), 0, 0));
	TestTrue(TEXT("brake while reversing pushes forward"), Near(Drive(0, 0, 1, true, -200), 1, 0));
	TestTrue(TEXT("brake wins over gas"), Near(Drive(0, 1, 1, false, 0), 0, 0));

	FTSWheelCommand Foot;
	Foot.Gas = 0.5f;
	TestTrue(TEXT("manual gears: gas is gas even with X in reverse"), Near(UTSWheelInputSubsystem::ComputeWheelDrive(Foot, true, 0.f, true), 0.5, 0));
	Foot.Brake = 0.4f;
	TestTrue(TEXT("manual gears: brake holds a stopped tank"), Near(UTSWheelInputSubsystem::ComputeWheelDrive(Foot, false, -200.f, true), -0.4, 0));

	TestTrue(TEXT("180 deg right is full steering"), Near(Drive(180, 1, 0, false, 0), 1, 1));
	TestTrue(TEXT("90 deg left is about half"), Near(Drive(-90, 1, 0, false, 0), 1, -0.49));
	TestTrue(TEXT("past full steering stays full"), Near(Drive(400, 1, 0, false, 0), 1, 1));
	TestTrue(TEXT("3 deg off centre ignored"), Near(Drive(3, 1, 0, false, 0), 1, 0));
	TestTrue(TEXT("turning the wheel while parked does nothing"), Near(Drive(180, 0, 0, false, 0), 0, 0));
	TestTrue(TEXT("steers while coasting"), Near(Drive(180, 0, 0, false, 500), 0, 1));

	TestTrue(TEXT("left paddle = left lever"), Near(Drive(0, 1, 0, false, 0, true, false), 1, -1));
	TestTrue(TEXT("both paddles cancel"), Near(Drive(0, 1, 0, false, 0, true, true), 1, 0));

	TestTrue(TEXT("axis middle"), FMath::IsNearlyEqual(UTSWheelInputSubsystem::NormalizeAxis(32768, 0, 65535), 0.5f, 0.001f));
	TestEqual(TEXT("axis without a range"), UTSWheelInputSubsystem::NormalizeAxis(5, 0, 0), 0.f);
	return true;
}

#endif
