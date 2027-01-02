// The T-72 driver's own controls: clutch pedal, seven-speed gear selector, brake pedal latch (the T-72's parking
// brake), horn, turn signal switch, hand throttle, dome light and gyro direction indicator. Added on the tank Blueprint; a tank without it drives as before and ignores the keys.
//
// Rules, from the T-72 technical description:
//  - the selector runs reverse - neutral - 1..7 and moves one notch at a time, so reverse only comes after neutral;
//  - changing gear needs the clutch pedal down;
//  - 7->6, 6->5 and 5->4 are locked while the engine would turn too fast, and a lamp left of the periscope says so;
//  - the brake pedal is parked on a toothed latch;
//  - the hand throttle holds the fuel where it is set, on top of the pedal: handle forward = more;
//  - the starter turns the engine until it catches; without a running engine there is no drive and no steering;
//  - the GPK-59 gyro shows the hull's heading on a drum of 60-00 mils, 20 to a small mark; its knob sets the reading.
// The real tank has no automatic gears. They stay the default here; the selector then follows the gearbox.
//
// Server decides, everyone sees. Moving parts are Blueprint components (all optional), found by name: DriverPart_<Clutch,
// Brake, Fuel, GearLever, BrakeLatch, Horn, TurnSwitch, HandThrottle, DomeSwitch, Starter>, each travelling to its sibling scene
// component DriverPart_<name>_Worked. Also by name: GyroDrum (turned), TurnLamp_<Left|Right|Switch>* (blink),
// DomeLamp* (glow) and the light component DriverDomeLight. DriverPart_GearLever_Notch: the lever at rest, leaned into its
// notch; the lever leaves the notch, runs along the plate and drops into the next one.
#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "TSDriverControlsComponent.generated.h"

class ATSTankControllerBase;
class ATSTankPlayerState;
class UAudioComponent;
class UChaosWheeledVehicleMovementComponent;
class UFXSystemComponent;
class ULightComponent;
class UPrimitiveComponent;
class USceneComponent;
class USoundBase;

UENUM()
enum class ETSDriverControl : uint8
{
	Clutch,			// value 0 (up) .. 1 (down)
	GearUp,
	GearDown,
	ManualGears,	// toggles
	ParkingBrake,	// toggles
	Horn,			// value 1 = pressed
	TurnSignal,		// one notch of the left - off - right switch: value -1 or 1
	HandThrottle,	// value is added to the setting, 0..1
	DomeLight,		// toggles
	GyroSet,		// value in mils is added to the reading
	SelectGear,		// value is the gear, -1..7, from a gear lever that jumps between them. Takes the automatic gearbox out
	Engine,			// starts or stops it
	BrakePedal		// last: checked by ServerDriverControl_Validate. Value 0 (up) .. 1 (down): only where the pedal is shown. Braking itself comes with the drive input
};

UENUM()
enum class ETSDriverControlResult : uint8
{
	Done,
	Denied,			// not this tank's driver, or the tank has no such control
	NeedsManual,	// the automatic gearbox has the selector
	NeedsClutch,
	EndOfTravel,
	TooFast,		// the selector is locked
	NeedsNeutral,	// the starter would push the tank
	EngineOff
};

UCLASS(ClassGroup = (TankSimulation), meta = (BlueprintSpawnableComponent))
class UTSDriverControlsComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UTSDriverControlsComponent();

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

	// Server only.
	ETSDriverControlResult TryControl(const ATSTankPlayerState* Requester, ETSDriverControl Control, float Value);

	// Server only, no crew check: used by TryControl and tests.
	ETSDriverControlResult ApplyControl(ETSDriverControl Control, float Value);

	// Server only. An AI driver has no hands: automatic gears, everything released.
	void ResetControls();

	// Server only, after the tank worked out this frame's drive input. ThrottleCap: see UpdateTrackedSteering.
	// Returns true while these controls decide throttle, brake and gear.
	bool ApplyToVehicle(ATSTankControllerBase& Tank, UChaosWheeledVehicleMovementComponent& Move, float Drive, float ThrottleCap);

	bool IsManualGears() const { return bManualGears; }
	bool IsParkingBrakeOn() const { return bParkingBrake; }
	bool IsHornOn() const { return bHorn; }
	float GetClutch() const { return RepClutch / 255.f; }
	float GetHandThrottle() const { return RepHandThrottle / 255.f; }
	bool IsDomeLightOn() const { return bDomeLight; }

	// Switched on, also while the starter still turns it.
	bool IsEngineOn() const { return bEngineOn; }

	// Runs by itself: only now can it drive and steer the tank.
	bool IsEngineRunning() const;

	// The jerk as it catches or comes to rest, for things that happen once per jerk.
	bool IsEngineShuddering() const { return FMath::Abs(GetEngineShudder()) > 0.05f; }

	// -1..1, dying away.
	float GetEngineShudder() const;

	// What the rev counter shows and everybody hears. RunningRPM: the vehicle's own, which never stops idling.
	float GetShownEngineRPM(float RunningRPM) const;

	// Pure, tested. Seconds: since the switch. RunningRPM: what it turns at, or turned at when it was switched off.
	static float ComputeEngineRPM(bool bOn, float Seconds, float CrankSeconds, float StopSeconds, float IdleRPM, float RunningRPM);
	static float ComputeEngineShudder(bool bOn, float Seconds, float CrankSeconds, float StopSeconds);

	// -1 left, 0 off, 1 right.
	int32 GetTurnSignal() const { return TurnSignal; }

	// What the gyro's index points at, 0..5999 mils, growing clockwise.
	int32 GetGyroReading() const;
	static int32 ComputeGyroReading(float HullYawDeg, int32 SetMils);

	// The fuel setting that counts: the pedal, or the hand throttle when that asks for more. Braking always wins.
	static float ComputeDriveWithHandThrottle(float Drive, float HandThrottle);

	// -1 reverse, 0 neutral, 1..7.
	int32 GetSelectedGear() const { return GearLever; }

	bool IsGearLocked() const { return bGearLocked; }

	bool IsClutchDown() const { return GetClutch() >= ClutchReleasePoint; }

	// The gearbox must be left alone by everything else.
	bool OwnsGearbox() const { return bManualGears || IsClutchDown(); }

	// 1 = fully engaged, 0 = engine disconnected.
	static float ComputeClutchGrip(float Clutch);

	// Pure, tested. EngineRpmInGear: what the road speed makes the engine turn in Gear.
	static bool IsDownshiftLocked(int32 Gear, float EngineRpmInGear, float LockRpm);
	static ETSDriverControlResult ComputeShift(int32 Gear, int32 Wanted, int32 NumForwardGears, float Clutch, bool bLocked);

	// Pure, tested. The lever's way between two notches (0 = reverse .. 8 = 7th): out of the notch, along the plate, in again.
	// OutSeat: 1 = fully in the notch, 0 = in the open lane. A change may start half way through another one.
	static void ComputeLeverPose(float FromNotch, float FromSeat, float ToNotch, float Seconds, float& OutNotch, float& OutSeat);

	// Pure, tested. How far down the fuel and brake pedals are shown. BrakeFoot: see ETSDriverControl::BrakePedal; without it
	// (keyboard, VR) the drive input is all there is.
	static void ComputeShownPedals(float DriveForward, float DriveBack, float BrakeFoot, bool bAutoReverse, bool bParked, float& OutFuel, float& OutBrake);

	// Pure, tested. The gear the lever shows with automatic gears. Braked to a stop, the gearbox already takes the first
	// gear of the other direction; the lever shows neutral until the driver asks for power.
	static int32 ComputeShownAutoGear(int32 EngineGear, float ForwardSpeedCm, float Drive, int32 Shown);

	// Where a hand takes hold of a part, in the world: its child DriverPart_<name>_Grab, or the part itself. False when
	// the tank has no such part.
	bool GetPartGrabLocation(FName PartName, FVector& OutLocation) const;

	// Where a hand holding a part has moved it to: 0 = rest, 1 = worked.
	float GetPartAlphaAtHand(FName PartName, const FVector& HandLocation, float Fallback) const;

	// The selector notch a hand holding the knob is at.
	int32 GetGearAtHand(const FVector& HandLocation) const;

	// This machine only: a VR hand has the lever, so its movement must keep up with the hand.
	void SetGearLeverHeld(bool bHeld) { bGearLeverHeld = bHeld; }

	static const FName PartGearLever;
	static const FName PartBrakeLatch;
	static const FName PartHorn;
	static const FName PartTurnSwitch;
	static const FName PartHandThrottle;
	static const FName PartDomeSwitch;
	static const FName PartGyroKnob;
	static const FName PartStarter;

	// How near a hand must be to a part to work it in VR, cm.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Driver Controls", meta = (ClampMin = "1.0"))
	float HandReach = 9.f;

	static constexpr float ClutchReleasePoint = 0.6f;

protected:
	// Above this the selector cannot leave 7, 6 or 5 downwards.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Driver Controls")
	float DownshiftLockRpm = 1500.f;

	// The tank comes into the match with the engine running, so a player can drive off at once.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Driver Controls")
	bool bEngineOnAtStart = true;

	// How long the starter turns before the engine catches, and how long it runs down (estimated).
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Driver Controls", meta = (ClampMin = "0.1"))
	float EngineCrankSeconds = 1.5f;

	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Driver Controls", meta = (ClampMin = "0.1"))
	float EngineStopSeconds = 1.6f;

	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Driver Controls")
	TObjectPtr<USoundBase> HornSound;

	// Where the horn sounds from: a scene component of the tank. Falls back to the tank itself.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Driver Controls")
	FName HornEmitterName = TEXT("HornEmitter");

	// Turn signal flashes per second.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Driver Controls", meta = (ClampMin = "0.1"))
	float TurnSignalHz = 1.5f;

	// Bones of the interior mesh that this tank's own parts replace, hidden at BeginPlay.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Driver Controls")
	TArray<FName> ReplacedInteriorBones;

private:
	struct FPart
	{
		TWeakObjectPtr<USceneComponent> Component;
		FTransform Rest;
		FTransform Worked;
		float Shown = -1.f;
	};

	void FindParts();
	USceneComponent* GetPart(FName PartName) const;
	void MovePart(FName PartName, float Alpha, float DeltaTime);
	void MoveGearLever(int32 Gear, float DeltaTime);
	void UpdateTurnLamps();
	void UpdateDomeLight();
	void UpdateEngineEffects();
	double GetServerTime() const;
	float GetSecondsSinceEngineSwitch() const;
	float GetIdleRPM() const;
	void WarnEngineOff(const ATSTankControllerBase& Tank);
	bool IsLockedInGear(const UChaosWheeledVehicleMovementComponent& Move, int32 Gear) const;
	void SetManualGears(bool bManual, const UChaosWheeledVehicleMovementComponent* Move);

	UFUNCTION()
	void OnRep_Horn();

	UPROPERTY(Replicated)
	uint8 RepClutch = 0;

	UPROPERTY(Replicated)
	uint8 RepBrakePedal = 0;

	UPROPERTY(Replicated)
	int8 GearLever = 0;

	UPROPERTY(Replicated)
	bool bManualGears = false;

	UPROPERTY(Replicated)
	bool bParkingBrake = false;

	UPROPERTY(Replicated)
	int8 TurnSignal = 0;

	UPROPERTY(Replicated)
	uint8 RepHandThrottle = 0;

	UPROPERTY(Replicated)
	bool bDomeLight = false;

	UPROPERTY(Replicated)
	bool bEngineOn = true;

	// Server world time of the last switch, so that every machine shows the same moment of the start.
	UPROPERTY(Replicated)
	double EngineSwitchTime = -1000.0;

	// Added to the hull's heading, 0..5999.
	UPROPERTY(Replicated)
	int16 GyroSetMils = 0;

	UPROPERTY(ReplicatedUsing = OnRep_Horn)
	bool bHorn = false;

	UPROPERTY(Transient)
	TObjectPtr<UAudioComponent> HornAudio;

	TMap<FName, FPart> Parts;

	// Lamp -> the switch position it blinks for; 0 = both.
	TMap<TWeakObjectPtr<UPrimitiveComponent>, int32> TurnLamps;
	uint8 ShownTurnLamps = 0;

	TArray<TWeakObjectPtr<UPrimitiveComponent>> DomeLamps;
	TWeakObjectPtr<ULightComponent> DomeLight;
	float DomeIntensity = 0.f;
	int32 ShownDomeLight = -1;

	// The tank's own engine sound and smoke, which know nothing of a stopped engine.
	TWeakObjectPtr<UAudioComponent> EngineAudio;
	float EngineVolume = 1.f;
	float EnginePitch = 1.f;
	float ShownEngineSound = 1.f;
	TArray<TWeakObjectPtr<UFXSystemComponent>> Exhausts;
	bool bExhaustsOn = true;

	TWeakObjectPtr<USceneComponent> GyroDrum;
	FQuat GyroRest = FQuat::Identity;

	// Server only.
	bool bGearLocked = false;
	bool bOverriding = false;
	double NextEngineOffWarning = 0.0;
	int32 AutoGearBeforeClutch = 1;

	// Selector position shown with automatic gears.
	int32 ShownAutoGear = 0;

	// The lever's lean into a notch, from DriverPart_GearLever_Notch, and the change it is making.
	FQuat LeverSeatTurn = FQuat::Identity;
	float LeverFromNotch = 0.f;
	float LeverFromSeat = 1.f;
	float LeverNotch = 0.f;
	float LeverSeat = 1.f;
	float LeverSeconds = 0.f;
	int32 LeverTarget = INDEX_NONE;
	bool bGearLeverHeld = false;
};
