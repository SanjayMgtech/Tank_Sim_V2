#include "Player/TSWheelInputSubsystem.h"

#include "Tank_Sim_V2.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EnhancedPlayerInput.h"
#include "GenericPlatform/GenericPlatformInputDeviceMapper.h"
#include "HAL/IConsoleManager.h"
#include "InputKeyEventArgs.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Player/TSCrewPawn.h"
#include "Player/TSTankPlayerController.h"
#include "Player/TSTankPlayerState.h"
#include "Tank/TSDriverControlsComponent.h"

#if PLATFORM_WINDOWS
#include "Windows/AllowWindowsPlatformTypes.h"
#include <mmsystem.h>
// Unreal's sound code has its own PlaySound.
#undef PlaySound
#include "Windows/HideWindowsPlatformTypes.h"
#endif

namespace
{
	// Slower than this the tank counts as stopped for the brake pedal...
	constexpr float WheelStoppedSpeedCm = 30.f;

	// ...and for the wheel. Above the walking speed of a tank that steers with its engine idling (~39 cm/s), or
	// a turned wheel would keep that going for ever.
	constexpr float SteerlessSpeedCm = 50.f;

	constexpr double ScanIntervalSeconds = 5.0;

	// Between two slots the lever is out of gear for a moment; only longer than this means neutral.
	constexpr double NeutralDelaySeconds = 0.3;

	// A refused gear is asked for again: soon with the clutch down, else just often enough to keep the message up.
	constexpr double ShiftRetrySeconds = 0.3;
	constexpr double ShiftReminderSeconds = 1.5;

	const FName WheelKeyCategory(TEXT("TSWheel"));

	void SendAxis(ATSTankPlayerController* Controller, const FKey& Key, float Value, float DeltaTime)
	{
		Controller->InputKey(FInputKeyEventArgs(nullptr, IPlatformInputDeviceMapper::Get().GetDefaultInputDevice(), Key,
			Value, DeltaTime, 1, FPlatformTime::Cycles64()));
	}
}

const FKey FTSWheelKeys::Steering(TEXT("TSWheel_Steering"));
const FKey FTSWheelKeys::Gas(TEXT("TSWheel_Gas"));
const FKey FTSWheelKeys::Brake(TEXT("TSWheel_Brake"));
const FKey FTSWheelKeys::Clutch(TEXT("TSWheel_Clutch"));

FKey FTSWheelKeys::Button(int32 Index)
{
	return FKey(*FString::Printf(TEXT("TSWheel_Button%d"), Index));
}

void FTSWheelKeys::Register()
{
	if (EKeys::GetKeyDetails(Steering).IsValid())
	{
		return;
	}
	EKeys::AddMenuCategoryDisplayInfo(WheelKeyCategory, NSLOCTEXT("TSWheel", "Category", "Steering Wheel"), TEXT("GraphEditor.PadEvent_16x"));
	EKeys::AddKey(FKeyDetails(Steering, NSLOCTEXT("TSWheel", "Steering", "Wheel Steering"), FKeyDetails::Axis1D, WheelKeyCategory));
	EKeys::AddKey(FKeyDetails(Gas, NSLOCTEXT("TSWheel", "Gas", "Wheel Gas Pedal"), FKeyDetails::Axis1D, WheelKeyCategory));
	EKeys::AddKey(FKeyDetails(Brake, NSLOCTEXT("TSWheel", "Brake", "Wheel Brake Pedal"), FKeyDetails::Axis1D, WheelKeyCategory));
	EKeys::AddKey(FKeyDetails(Clutch, NSLOCTEXT("TSWheel", "Clutch", "Wheel Clutch Pedal"), FKeyDetails::Axis1D, WheelKeyCategory));
	for (int32 Index = 0; Index < NumButtons; ++Index)
	{
		const FString Label = Index == 0 ? TEXT(" (X)") : Index == 4 ? TEXT(" (Right Paddle)") : Index == 5 ? TEXT(" (Left Paddle)")
			: Index >= 12 && Index <= 17 ? *FString::Printf(TEXT(" (Shifter %d)"), Index - 11) : Index == 18 ? TEXT(" (Shifter Reverse)") : TEXT("");
		EKeys::AddKey(FKeyDetails(Button(Index), FText::FromString(FString::Printf(TEXT("Wheel Button %d%s"), Index, *Label)), 0, WheelKeyCategory));
	}
}

TOptional<int32> FTSWheelShifter::Update(int32 LeverGear, int32 SelectedGear, bool bManualGears, bool bClutchDown, double Now)
{
	if (LeverGear != 0)
	{
		LeftSlotAt = -1.0;
	}
	else if (LeftSlotAt < 0.0)
	{
		LeftSlotAt = Now;
	}
	if (LeverGear != Settled && (LeverGear != 0 || Now - LeftSlotAt >= NeutralDelaySeconds))
	{
		Settled = LeverGear;
		Pending = LeverGear;
		AskedAt = -1.0;
	}
	if (!Pending.IsSet())
	{
		return {};
	}
	// Done, or the driver went back to automatic gears. Always asked once: SelectedGear is a network trip old.
	const bool bAsked = AskedAt >= 0.0;
	if (bManualGears ? bAsked && SelectedGear == Pending.GetValue() : Pending.GetValue() == 0 || (bAsked && Now - AskedAt > 1.0))
	{
		Pending.Reset();
		return {};
	}
	if (bAsked && Now - AskedAt < (bClutchDown ? ShiftRetrySeconds : ShiftReminderSeconds))
	{
		return {};
	}
	AskedAt = Now;
	return Pending;
}

float UTSWheelInputSubsystem::NormalizeAxis(uint32 Raw, uint32 Min, uint32 Max)
{
	return Max > Min ? static_cast<float>(FMath::Clamp((static_cast<double>(Raw) - Min) / (static_cast<double>(Max) - Min), 0.0, 1.0)) : 0.f;
}

FVector2D UTSWheelInputSubsystem::ComputeWheelDrive(const FTSWheelCommand& Command, bool bReverse, float ForwardSpeedCm, bool bManualGears)
{
	if (bManualGears)
	{
		return FVector2D(Command.Brake > 0.f ? -Command.Brake : Command.Gas,
			FMath::Clamp(Command.Steering + (Command.bRightLever ? 1.f : 0.f) - (Command.bLeftLever ? 1.f : 0.f), -1.f, 1.f));
	}

	float Throttle = bReverse ? -Command.Gas : Command.Gas;
	if (Command.Brake > 0.f)
	{
		// Push against the movement, then nothing: the tank's own idle brake holds it.
		Throttle = FMath::Abs(ForwardSpeedCm) > WheelStoppedSpeedCm ? -FMath::Sign(ForwardSpeedCm) * Command.Brake : 0.f;
	}

	float Steering = Command.Steering + (Command.bRightLever ? 1.f : 0.f) - (Command.bLeftLever ? 1.f : 0.f);

	if (FMath::IsNearlyZero(Throttle) && FMath::Abs(ForwardSpeedCm) < SteerlessSpeedCm)
	{
		Steering = 0.f;
	}
	return FVector2D(Throttle, FMath::Clamp(Steering, -1.f, 1.f));
}

bool UTSWheelInputSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

TStatId UTSWheelInputSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UTSWheelInputSubsystem, STATGROUP_Tickables);
}

void UTSWheelInputSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);

#if !UE_BUILD_SHIPPING
	FString Script;
	if (FParse::Value(FCommandLine::Get(), TEXT("TSWheelSim="), Script, false))
	{
		TArray<FString> Lines;
		Script.ParseIntoArray(Lines, TEXT(";"));
		for (const FString& Line : Lines)
		{
			TArray<FString> Fields;
			Line.ParseIntoArray(Fields, TEXT(","));
			if (Fields.Num() < 4)
			{
				UE_LOG(LogTankSim, Warning, TEXT("[Wheel] TSWheelSim: '%s' needs seconds,steer,gas,brake[,buttons[,clutch]]."), *Line);
				continue;
			}
			FSimStep& Step = SimSteps.AddDefaulted_GetRef();
			Step.Time = FCString::Atod(*Fields[0]);
			Step.State.Steering = FCString::Atof(*Fields[1]);
			Step.State.Gas = FCString::Atof(*Fields[2]);
			Step.State.Brake = FCString::Atof(*Fields[3]);
			Step.State.Buttons = Fields.Num() > 4 ? static_cast<uint32>(FCString::Atoi(*Fields[4])) : 0u;
			Step.State.Clutch = Fields.Num() > 5 ? FCString::Atof(*Fields[5]) : 0.f;
		}
	}
#endif
}

ATSTankPlayerController* UTSWheelInputSubsystem::FindLocalDriver() const
{
	const UWorld* World = GetWorld();
	ATSTankPlayerController* Controller = World ? Cast<ATSTankPlayerController>(World->GetFirstPlayerController()) : nullptr;
	const ATSTankPlayerState* PS = Controller && Controller->IsLocalController() ? Controller->GetPlayerState<ATSTankPlayerState>() : nullptr;
	return PS && PS->GetCrewRole() == ETSCrewRole::Driver && PS->GetDriveControlMode() != ETSDriveControlMode::Manual
		&& Controller->GetAssignedTank() ? Controller : nullptr;
}

void UTSWheelInputSubsystem::ScanForWheel(bool bRefreshDeviceList)
{
	NextScanTime = FPlatformTime::Seconds() + ScanIntervalSeconds;
#if PLATFORM_WINDOWS
	if (bRefreshDeviceList)
	{
		joyConfigChanged(0);
	}
	ResetWheel();
	for (uint32 Index = 0; Index < joyGetNumDevs(); ++Index)
	{
		JOYCAPSW Caps;
		if (joyGetDevCapsW(Index, &Caps, sizeof(Caps)) != JOYERR_NOERROR)
		{
			continue;
		}
		JOYINFOEX Info = {};
		Info.dwSize = sizeof(Info);
		Info.dwFlags = JOY_RETURNALL;
		const bool bPresent = joyGetPosEx(Index, &Info) == JOYERR_NOERROR;
		const bool bIsWheel = Caps.wMid == VendorId && ProductIds.Contains(static_cast<int32>(Caps.wPid));
		if (bRefreshDeviceList && bPresent)
		{
			UE_LOG(LogTankSim, Log, TEXT("[Wheel] game controller %u: USB %04X:%04X, %u axes, %u buttons%s"), Index, Caps.wMid, Caps.wPid,
				Caps.wNumAxes, Caps.wNumButtons, bIsWheel ? TEXT(" <- the wheel") : TEXT(""));
		}
		if (bPresent && bIsWheel && DeviceIndex == INDEX_NONE)
		{
			DeviceIndex = static_cast<int32>(Index);
			DeviceName = FString::Printf(TEXT("%04X:%04X"), Caps.wMid, Caps.wPid);
			UE_LOG(LogTankSim, Log, TEXT("[Wheel] connected (%s, controller %u)."), *DeviceName, Index);
		}
	}
#endif
}

void UTSWheelInputSubsystem::ResetWheel()
{
	DeviceIndex = INDEX_NONE;
	DeviceName.Reset();
	bGasArmed = false;
	bBrakeArmed = false;
	bClutchArmed = false;
	Last = FTSWheelState();
}

bool UTSWheelInputSubsystem::ReadSimulated(FTSWheelState& OutState) const
{
	const double Elapsed = SeatedSince >= 0.0 ? GetWorld()->GetTimeSeconds() - SeatedSince : -1.0;
	for (const FSimStep& Step : SimSteps)
	{
		if (Elapsed >= Step.Time)
		{
			OutState = Step.State;
		}
	}
	return true;
}

bool UTSWheelInputSubsystem::ReadWheel(FTSWheelState& OutState)
{
	if (!SimSteps.IsEmpty())
	{
		return ReadSimulated(OutState);
	}
#if PLATFORM_WINDOWS
	if (DeviceIndex == INDEX_NONE)
	{
		if (FPlatformTime::Seconds() >= NextScanTime)
		{
			ScanForWheel(false);
		}
		if (DeviceIndex == INDEX_NONE)
		{
			return false;
		}
	}

	JOYCAPSW Caps;
	JOYINFOEX Info = {};
	Info.dwSize = sizeof(Info);
	Info.dwFlags = JOY_RETURNALL;
	if (joyGetDevCapsW(DeviceIndex, &Caps, sizeof(Caps)) != JOYERR_NOERROR || joyGetPosEx(DeviceIndex, &Info) != JOYERR_NOERROR)
	{
		UE_LOG(LogTankSim, Warning, TEXT("[Wheel] unplugged."));
		ResetWheel();
		return false;
	}

	const auto Axis = [&](ETSWheelAxis Which)
	{
		switch (Which)
		{
		case ETSWheelAxis::X: return NormalizeAxis(Info.dwXpos, Caps.wXmin, Caps.wXmax);
		case ETSWheelAxis::Y: return NormalizeAxis(Info.dwYpos, Caps.wYmin, Caps.wYmax);
		case ETSWheelAxis::Z: return NormalizeAxis(Info.dwZpos, Caps.wZmin, Caps.wZmax);
		case ETSWheelAxis::R: return NormalizeAxis(Info.dwRpos, Caps.wRmin, Caps.wRmax);
		case ETSWheelAxis::U: return NormalizeAxis(Info.dwUpos, Caps.wUmin, Caps.wUmax);
		default: return NormalizeAxis(Info.dwVpos, Caps.wVmin, Caps.wVmax);
		}
	};
	const auto Pedal = [&](ETSWheelAxis Which) { return Axes.bPedalsInverted ? 1.f - Axis(Which) : Axis(Which); };

	OutState.Steering = Axis(Axes.SteeringAxis) * 2.f - 1.f;
	OutState.Gas = Pedal(Axes.GasAxis);
	OutState.Brake = Pedal(Axes.BrakeAxis);
	OutState.Clutch = Pedal(Axes.ClutchAxis);
	OutState.Buttons = Info.dwButtons;
	RawAxes = FString::Printf(TEXT(", raw axes X %u Y %u Z %u R %u U %u V %u"), Info.dwXpos, Info.dwYpos, Info.dwZpos, Info.dwRpos, Info.dwUpos, Info.dwVpos);
	return true;
#else
	return false;
#endif
}

void UTSWheelInputSubsystem::SendKeys(ATSTankPlayerController* Controller, const FTSWheelState& State, float DeltaTime)
{
	SendAxis(Controller, FTSWheelKeys::Steering, State.Steering, DeltaTime);
	SendAxis(Controller, FTSWheelKeys::Gas, State.Gas, DeltaTime);
	SendAxis(Controller, FTSWheelKeys::Brake, State.Brake, DeltaTime);
	SendAxis(Controller, FTSWheelKeys::Clutch, State.Clutch, DeltaTime);

	for (int32 Index = 0; Index < FTSWheelKeys::NumButtons; ++Index)
	{
		const uint32 Bit = 1u << Index;
		if ((State.Buttons ^ SentButtons) & Bit)
		{
			const bool bDown = (State.Buttons & Bit) != 0;
			Controller->InputKey(FInputKeyEventArgs(nullptr, IPlatformInputDeviceMapper::Get().GetDefaultInputDevice(), FTSWheelKeys::Button(Index),
				bDown ? IE_Pressed : IE_Released, bDown ? 1.f : 0.f, false, FPlatformTime::Cycles64()));
		}
	}
	SentButtons = State.Buttons;
	bKeysSent = true;
}

void UTSWheelInputSubsystem::ReleaseKeys(float DeltaTime)
{
	ATSTankPlayerController* Controller = bKeysSent ? Cast<ATSTankPlayerController>(GetWorld()->GetFirstPlayerController()) : nullptr;
	if (Controller)
	{
		SendKeys(Controller, FTSWheelState(), DeltaTime);
	}
	bKeysSent = false;
	SentButtons = 0;
}

bool UTSWheelInputSubsystem::ReadActions(const ATSTankPlayerController* Controller, FTSWheelCommand& OutCommand)
{
	const ATSCrewPawn* Pawn = Cast<ATSCrewPawn>(Controller->GetPawn());
	const UEnhancedPlayerInput* Input = Cast<UEnhancedPlayerInput>(Controller->PlayerInput);
	if (!Pawn || !Input)
	{
		return false;
	}
	if (!Pawn->IA_WheelSteering || !Pawn->IA_WheelGas || !Pawn->IA_WheelBrake || !Pawn->IA_WheelReverse || !Pawn->IA_WheelLeftLever || !Pawn->IA_WheelRightLever)
	{
		if (!bWarnedNoActions)
		{
			bWarnedNoActions = true;
			UE_LOG(LogTankSim, Warning, TEXT("[Wheel] %s has an IA_Wheel* action unset: the steering wheel will not work."), *Pawn->GetClass()->GetName());
		}
		return false;
	}
	OutCommand.Steering = Input->GetActionValue(Pawn->IA_WheelSteering).Get<float>();
	OutCommand.Gas = Input->GetActionValue(Pawn->IA_WheelGas).Get<float>();
	OutCommand.Brake = Input->GetActionValue(Pawn->IA_WheelBrake).Get<float>();
	OutCommand.bToggleReverse = Input->GetActionValue(Pawn->IA_WheelReverse).Get<bool>();
	OutCommand.bLeftLever = Input->GetActionValue(Pawn->IA_WheelLeftLever).Get<bool>();
	OutCommand.bRightLever = Input->GetActionValue(Pawn->IA_WheelRightLever).Get<bool>();
	const int32 Gear = Pawn->IA_DriverShifter ? FMath::RoundToInt(Input->GetActionValue(Pawn->IA_DriverShifter).Get<float>()) : 0;
	OutCommand.ShifterGear = FMath::Max(Gear, -1);
	return true;
}

void UTSWheelInputSubsystem::SendIdle(ATSTankPlayerController* Controller)
{
	if (bCommandActive && Controller)
	{
		Controller->ServerSetDriveInput(0.f, 0.f);
	}
	bCommandActive = false;
}

void UTSWheelInputSubsystem::SendBrakePedal(ATSTankPlayerController* Controller, float Value)
{
	// In steps: the RPC is reliable and a pedal moves every frame.
	const float Stepped = FMath::RoundToFloat(FMath::Clamp(Value, 0.f, 1.f) * 20.f) / 20.f;
	if (Stepped != SentBrakePedal)
	{
		SentBrakePedal = Stepped;
		Controller->ServerDriverControl(ETSDriverControl::BrakePedal, Stepped);
	}
}

void UTSWheelInputSubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);

	ATSTankPlayerController* Controller = FindLocalDriver();
	if (!Controller)
	{
		// Left the seat: the server clears the drive input itself.
		ReleaseKeys(DeltaTime);
		SentBrakePedal = 0.f;
		bCommandActive = false;
		bReverse = false;
		Shifter = FTSWheelShifter();
		SeatedSince = -1.0;
		return;
	}
	if (SeatedSince < 0.0)
	{
		SeatedSince = GetWorld()->GetTimeSeconds();
	}

	// Another window in front: this wheel is not meant for us.
	FTSWheelState State;
	if ((SimSteps.IsEmpty() && !FApp::HasFocus()) || !ReadWheel(State))
	{
		ReleaseKeys(DeltaTime);
		SendBrakePedal(Controller, 0.f);
		SendIdle(Controller);
		return;
	}

	bGasArmed |= State.Gas < 0.1f;
	bBrakeArmed |= State.Brake < 0.1f;
	bClutchArmed |= State.Clutch < 0.1f;
	State.Clutch = bClutchArmed ? State.Clutch : 0.f;
	State.Gas = bGasArmed ? State.Gas : 0.f;
	State.Brake = bBrakeArmed ? State.Brake : 0.f;
	Last = State;
	SendKeys(Controller, State, DeltaTime);

	// What the actions made of the previous frame's keys.
	FTSWheelCommand Command;
	if (!ReadActions(Controller, Command))
	{
		SendBrakePedal(Controller, 0.f);
		SendIdle(Controller);
		return;
	}
	SendBrakePedal(Controller, Command.Brake);

	if (Command.bToggleReverse && !bReverseButtonWasDown)
	{
		bReverse = !bReverse;
		UE_LOG(LogTankSim, Log, TEXT("[Wheel] %s selected."), bReverse ? TEXT("REVERSE") : TEXT("FORWARD"));
		if (GEngine)
		{
			GEngine->AddOnScreenDebugMessage(reinterpret_cast<uint64>(this), 3.f, FColor::White, bReverse ? TEXT("REVERSE") : TEXT("FORWARD"));
		}
	}
	bReverseButtonWasDown = Command.bToggleReverse;

	const APawn* Tank = Controller->GetAssignedTank();
	const float ForwardSpeed = static_cast<float>(FVector::DotProduct(Tank->GetVelocity(), Tank->GetActorForwardVector()));
	const UTSDriverControlsComponent* Controls = Tank->FindComponentByClass<UTSDriverControlsComponent>();
	const int32 LeverWas = Shifter.GetSettled();
	const TOptional<int32> Gear = Shifter.Update(Command.ShifterGear, Controls ? Controls->GetSelectedGear() : 0,
		Controls && Controls->IsManualGears(), Controls && Controls->IsClutchDown(), GetWorld()->GetTimeSeconds());
	if (Controls && Gear.IsSet())
	{
		Controller->ServerDriverControl(ETSDriverControl::SelectGear, static_cast<float>(Gear.GetValue()));
	}
	else if (!Controls && Shifter.GetSettled() != LeverWas && Shifter.GetSettled() != 0)
	{
		// A tank without a driver's gearbox knows only forward and reverse.
		bReverse = Shifter.GetSettled() < 0;
	}
	const FVector2D Drive = ComputeWheelDrive(Command, bReverse, ForwardSpeed, Controls && Controls->IsManualGears());

	const double Now = GetWorld()->GetTimeSeconds();
	if (Now - LastLogTime > 1.0)
	{
		LastLogTime = Now;
		UE_LOG(LogTankSim, Verbose, TEXT("[Wheel] %s"), *DescribeStatus());
	}

	// Every frame while non-zero: the RPC is unreliable and the server lets go after 0.5 s without one.
	if (!Drive.IsNearlyZero())
	{
		Controller->ServerSetDriveInput(static_cast<float>(Drive.X), static_cast<float>(Drive.Y));
		bCommandActive = true;
	}
	else
	{
		SendIdle(Controller);
	}
}

FString UTSWheelInputSubsystem::DescribeStatus() const
{
	const APawn* Tank = FindLocalDriver() ? FindLocalDriver()->GetAssignedTank() : nullptr;
	return FString::Printf(TEXT("wheel %s, seat %s, %s, steering %.3f gas %.2f%s brake %.2f%s clutch %.2f%s buttons 0x%X, shifter %d, speed %.1f km/h%s"),
		!SimSteps.IsEmpty() ? TEXT("simulated") : DeviceIndex == INDEX_NONE ? TEXT("not found") : *DeviceName,
		Tank ? TEXT("driver") : TEXT("not driving"), bReverse ? TEXT("reverse") : TEXT("forward"),
		Last.Steering, Last.Gas, bGasArmed ? TEXT("") : TEXT(" (press and release once)"),
		Last.Brake, bBrakeArmed ? TEXT("") : TEXT(" (press and release once)"),
		Last.Clutch, bClutchArmed ? TEXT("") : TEXT(" (press and release once)"), Last.Buttons, Shifter.GetSettled(),
		Tank ? static_cast<float>(FVector::DotProduct(Tank->GetVelocity(), Tank->GetActorForwardVector())) * 0.036f : 0.f, *RawAxes);
}

static FAutoConsoleCommandWithWorldAndArgs GTSWheelCommand(
	TEXT("TSWheel"),
	TEXT("Steering wheel (Logitech G29): TSWheel status | scan"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		UTSWheelInputSubsystem* Wheel = World ? World->GetSubsystem<UTSWheelInputSubsystem>() : nullptr;
		if (!Wheel)
		{
			UE_LOG(LogTankSim, Warning, TEXT("TSWheel: only works while playing."));
			return;
		}
		if (Args.Num() > 0 && Args[0].Equals(TEXT("scan"), ESearchCase::IgnoreCase))
		{
			Wheel->ScanForWheel(true);
		}
		UE_LOG(LogTankSim, Log, TEXT("TSWheel: %s."), *Wheel->DescribeStatus());
	}));
