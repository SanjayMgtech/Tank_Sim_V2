// Steering wheel and pedals (Logitech G29) for a seated Driver.
//
// Unreal does not recognise the wheel, so this reads it through the Windows joystick API and passes it on as input
// keys (FTSWheelKeys). IMC_Driver maps those keys to the IA_Wheel* actions - which control does what, dead zones and
// steering range are edited there. The action values come back here and become the same ServerSetDriveInput as the
// keyboard and the VR stick. Runs only on the machine whose player is the Driver; not in Levers mode.
//
//     TSWheel status            what is connected and what it reads
//     TSWheel scan              look again, for a wheel plugged in after the game started
//
// Test without a wheel (not in Shipping): -TSWheelSim="seconds,steer,gas,brake,buttons,clutch;..." seconds count from
// taking the Driver seat, each line holds until the next. It feeds the same keys as a real wheel.
#pragma once

#include "CoreMinimal.h"
#include "InputCoreTypes.h"
#include "Subsystems/WorldSubsystem.h"
#include "TSWheelInputSubsystem.generated.h"

class APawn;
class ATSTankPlayerController;

// The wheel as Unreal input keys. Registered at module startup, before any mapping context that uses them loads.
struct FTSWheelKeys
{
	static constexpr int32 NumButtons = 24;

	static const FKey Steering;	// -1..1 over the wheel's whole turning range
	static const FKey Gas;		// 0 (up) .. 1 (down)
	static const FKey Brake;
	static const FKey Clutch;

	// Numbered from 0, as Windows reports them: 0 = X, 4 = right paddle, 5 = left paddle.
	static FKey Button(int32 Index);

	static void Register();
};

// One raw reading. Steering -1..1 over the wheel's whole turning range, pedals 0 (up) .. 1 (down).
struct FTSWheelState
{
	float Steering = 0.f;
	float Gas = 0.f;
	float Brake = 0.f;
	float Clutch = 0.f;
	uint32 Buttons = 0;

	bool IsPressed(int32 Button) const { return Button >= 0 && Button < 32 && (Buttons & (1u << Button)) != 0; }
};

// The IA_Wheel* action values, after IMC_Driver's modifiers.
struct FTSWheelCommand
{
	float Steering = 0.f;
	float Gas = 0.f;
	float Brake = 0.f;
	bool bLeftLever = false;
	bool bRightLever = false;
	bool bToggleReverse = false;
	int32 ShifterGear = 0;	// -1 reverse, 0 no slot
};

// Turns the slots of an H-pattern gear lever into gear changes. Asks only when the lever moved, so a shifter that is not
// there or not touched changes nothing and the other gear controls keep working; asks again while the gearbox refuses.
struct FTSWheelShifter
{
	// The gear to ask for now, if any. SelectedGear: where the tank's selector stands. Automatic gears ignore neutral.
	TOptional<int32> Update(int32 LeverGear, int32 SelectedGear, bool bManualGears, bool bClutchDown, double Now);

	// The slot the lever was last moved to.
	int32 GetSettled() const { return Settled; }

private:
	int32 Settled = 0;
	TOptional<int32> Pending;
	double LeftSlotAt = -1.0;
	double AskedAt = -1.0;
};

UENUM()
enum class ETSWheelAxis : uint8 { X, Y, Z, R, U, V };

USTRUCT()
struct FTSWheelAxes
{
	GENERATED_BODY()

	UPROPERTY() ETSWheelAxis SteeringAxis = ETSWheelAxis::X;
	UPROPERTY() ETSWheelAxis GasAxis = ETSWheelAxis::Y;
	UPROPERTY() ETSWheelAxis BrakeAxis = ETSWheelAxis::R;

	// Not confirmed on a real G29: "TSWheel status" prints every axis, so press the pedal and look which one moves.
	UPROPERTY() ETSWheelAxis ClutchAxis = ETSWheelAxis::U;

	// The G29's pedals read maximum when released.
	UPROPERTY() bool bPedalsInverted = true;
};

UCLASS(Config = Game, DefaultConfig)
class UTSWheelInputSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

	// The wheel is commanding the tank, so the keyboard and stick must keep out.
	bool IsDriving() const { return bCommandActive; }

	bool IsReverseSelected() const { return bReverse; }

	void ScanForWheel(bool bRefreshDeviceList);
	FString DescribeStatus() const;

	// X throttle, Y steering, as ServerSetDriveInput wants them. In the simulator negative throttle is brake AND
	// reverse, so the brake pedal lets go once the tank has stopped. Turning the wheel of a parked tank does nothing.
	// With the gear selector in the driver's hand gas is gas, brake is brake, and the selector picks the direction.
	static FVector2D ComputeWheelDrive(const FTSWheelCommand& Command, bool bReverse, float ForwardSpeedCm, bool bManualGears = false);

	// Raw axis value to 0..1.
	static float NormalizeAxis(uint32 Raw, uint32 Min, uint32 Max);

protected:
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;

	// USB ids. Defaults: Logitech, G29 in PS3 and PS4 mode.
	UPROPERTY(Config) int32 VendorId = 0x046D;
	UPROPERTY(Config) TArray<int32> ProductIds = { 0xC24F, 0xC260 };
	UPROPERTY(Config) FTSWheelAxes Axes;

private:
	ATSTankPlayerController* FindLocalDriver() const;
	bool ReadWheel(FTSWheelState& OutState);
	bool ReadSimulated(FTSWheelState& OutState) const;
	void SendKeys(ATSTankPlayerController* Controller, const FTSWheelState& State, float DeltaTime);
	void ReleaseKeys(float DeltaTime);
	bool ReadActions(const ATSTankPlayerController* Controller, FTSWheelCommand& OutCommand);
	void SendIdle(ATSTankPlayerController* Controller);

	// Where the brake pedal is, for the cabin only: the drive input lets go of the brake once the tank stands.
	void SendBrakePedal(ATSTankPlayerController* Controller, float Value);
	void ResetWheel();

	int32 DeviceIndex = INDEX_NONE;
	FString DeviceName;
	double NextScanTime = 0.0;

	FTSWheelState Last;
	FString RawAxes;

	// Input keys are latched by Unreal, so what was sent has to be let go again.
	bool bKeysSent = false;
	uint32 SentButtons = 0;
	bool bWarnedNoActions = false;

	// A pedal counts only after it has been seen released: before its first report it can read half pressed.
	bool bGasArmed = false;
	bool bBrakeArmed = false;
	bool bClutchArmed = false;

	bool bReverse = false;
	bool bReverseButtonWasDown = false;
	FTSWheelShifter Shifter;
	float SentBrakePedal = 0.f;
	bool bCommandActive = false;

	struct FSimStep { double Time = 0.0; FTSWheelState State; };
	TArray<FSimStep> SimSteps;
	double SeatedSince = -1.0;
	double LastLogTime = 0.0;
};
