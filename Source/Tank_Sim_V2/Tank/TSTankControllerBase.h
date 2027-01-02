// Native base class for BP_TankController_Chaos.
//
// PORTING CONTRACT (see CLAUDE.md):
//   - This class owns LOGIC only.
//   - Components stay in the Blueprint's construction script. Do NOT add
//     CreateDefaultSubobject calls for components that already exist in the BP.
//   - Asset references stay in the Blueprint. Do NOT use ConstructorHelpers here.
//
// Phase 1: intentionally empty. It exists only so the Blueprint can be reparented
// onto it without changing any behaviour.
#pragma once

#include "CoreMinimal.h"
#include "WheeledVehiclePawn.h"
#include "Core/TSTypes.h"
#include "Tank/TSTankInterface.h"
#include "TSTankControllerBase.generated.h"

class UMaterialInterface;
class UMaterialInstanceDynamic;
class UInstancedStaticMeshComponent;
class USplineComponent;
class UChaosWheeledVehicleMovementComponent;
class ULightComponent;

// What an interior dial shows.
UENUM(BlueprintType)
enum class ETSInteriorGaugeSource : uint8
{
	None,
	SpeedKmh,
	EngineRPM,
	Gear        // forward gear number; neutral and reverse read 0
};

// The driver's warning lamps. A tank gets one by having a mesh component named Lamp_<name> (Lamp_Engine, ...).
// A number at the end makes a second lamp for the same warning (Lamp_Gun2).
UENUM()
enum class ETSInteriorLamp : uint8
{
	Engine,     // running
	Neutral,    // standing still, no gas
	Reverse,    // reverse gear
	Brake,      // pedal slowing the tank
	Lights,     // headlights on
	HighRpm,    // engine at its limit
	Gun,        // barrel sticks out past the side of the hull
	Tilt,       // slope the tank is not made for
	Water,      // in water
	Damage,     // health below half, or wrecked
	GearLock    // the selector cannot go down: engine too fast
};

// What the lamps are worked out from, on the server.
struct FTSInteriorLampInputs
{
	float EngineRPM = 0.f;
	float MaxRPM = 0.f;
	int32 Gear = 0;
	float Throttle = 0.f;        // negative = brake / reverse
	float ForwardSpeedCm = 0.f;
	float PitchDeg = 0.f;
	float RollDeg = 0.f;
	float TurretYawDeg = 0.f;    // relative to the hull
	float GunWarningYawDeg = 17.f;
	float Health = 1.f;          // 0..1
	bool bHeadlights = false;
	bool bInWater = false;
	bool bWrecked = false;
	bool bManualGears = false;	// the driver has the selector: Gear is where it stands, a negative throttle only brakes
	bool bParkingBrake = false;
	bool bGearLocked = false;
};

// One dial of a tank's interior. Angles are clock degrees as the reader sees them: 0 = straight up,
// positive = clockwise.
USTRUCT(BlueprintType)
struct FTSInteriorGauge
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Gauge")
	ETSInteriorGaugeSource Source = ETSInteriorGaugeSource::None;

	// The value at the last mark on the printed scale. Higher values stop there.
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Gauge", meta = (ClampMin = "0.01"))
	float FullScaleValue = 1.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Gauge")
	float ZeroMarkAngle = -120.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Gauge")
	float FullMarkAngle = 120.f;

	// Where the needle points in the mesh's own rest pose.
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Gauge")
	float RestAngle = 0.f;
};

UCLASS(Blueprintable, BlueprintType)
class TANK_SIM_V2_API ATSTankControllerBase : public AWheeledVehiclePawn, public ITSTankInterface
{
	GENERATED_BODY()

	// Automation tests (Tests/TSManualDrivingTests.cpp) drive the private input handlers and read
	// private state through this, so they exercise the real code paths rather than a copy of them.
	friend struct FTSManualDrivingTestAccess;

public:
	ATSTankControllerBase();

	// ---------------------------------------------------------------------
	// Phase 4: chassis distance accumulators.
	//
	// Pure runtime scratch state, written by ChassisDistanceDefinition and read
	// by the track/spline animation. Not per-tank configuration - every child
	// Blueprint leaves these at 0, so moving them carries no default-value risk.
	//
	// Names, types and category match the Blueprint variables they replace
	// exactly, so existing Get/Set nodes rebind to these on compile (RULE 4).
	// BP type "double" -> C++ double. Not instance-editable in the BP, so
	// BlueprintReadWrite only (no EditAnywhere).
	// ---------------------------------------------------------------------
	UPROPERTY(BlueprintReadWrite, Category = "Hidden (Used for logic)|Chassis")
	double ChassisDistanceR = 0.0;

	UPROPERTY(BlueprintReadWrite, Category = "Hidden (Used for logic)|Chassis")
	double ChassisDistanceL = 0.0;

	UPROPERTY(BlueprintReadWrite, Category = "Hidden (Used for logic)|Chassis")
	double ChassisDeltaDistanceR = 0.0;

	UPROPERTY(BlueprintReadWrite, Category = "Hidden (Used for logic)|Chassis")
	double ChassisDeltaDistanceL = 0.0;

	// ---------------------------------------------------------------------
	// Phase 5: remaining chassis runtime scratch.
	//
	// Same risk class as Phase 4 - default 0, written by ChassisDistanceDefinition,
	// read only by ChassisDistanceDefinition and TrackPathAnimations. Confirmed not
	// referenced by ABP_Chaos_<Tank> (which touches only its own ChassisLockedL/R),
	// so nothing outside the master Blueprint consumes these.
	//
	// Deliberately EXCLUDES SaggingDegreeR/L and the WheelRot* group: the AnimBPs
	// read those across an asset boundary, which is a different risk class and gets
	// its own phase with its own test.
	// ---------------------------------------------------------------------
	UPROPERTY(BlueprintReadWrite, Category = "Hidden (Used for logic)|Chassis")
	double ChassisAccelerationR = 0.0;

	UPROPERTY(BlueprintReadWrite, Category = "Hidden (Used for logic)|Chassis")
	double ChassisAccelerationL = 0.0;

	UPROPERTY(BlueprintReadWrite, Category = "Hidden (Used for logic)|Chassis")
	double HullZRot = 0.0;

	UPROPERTY(BlueprintReadWrite, Category = "Hidden (Used for logic)|Chassis")
	double ChassisDistanceZRotComponentR = 0.0;

	UPROPERTY(BlueprintReadWrite, Category = "Hidden (Used for logic)|Chassis")
	double ChassisDistanceZRotComponentL = 0.0;

	UPROPERTY(BlueprintReadWrite, Category = "Hidden (Used for logic)|Chassis")
	double ChassisDistanceXMoveComponentR = 0.0;

	UPROPERTY(BlueprintReadWrite, Category = "Hidden (Used for logic)|Chassis")
	double ChassisDistanceXMoveComponentL = 0.0;

	// ---------------------------------------------------------------------
	// Phase 6: turret / machine gun scratch. First phase to move STRUCT types.
	//
	// All default-zero runtime scratch, no per-tank configuration. Confirmed the
	// AnimBP does not consume any of these - ABP_Chaos_T90 drives the turret bone
	// from TurretsRot (the replicated ARRAY), which is deliberately NOT in this
	// group. Replicated properties and arrays are a later phase.
	//
	// All three are written every tick via TurretsAndGunsRotCalculation / EventGraph.
	//
	// This group originally also held TurretRotation, MGRotation, TurretYaw and
	// TurretPitch, which were read only by UpdateTurretRotation_Old and
	// UpdateMachineGunRotation_Old. Those two functions were dead code and have been
	// deleted, so those four properties went with them.
	// ---------------------------------------------------------------------
	UPROPERTY(BlueprintReadWrite, Category = "Hidden (Used for logic)|Turret")
	FRotator MainTurretAndGunRotation = FRotator::ZeroRotator;

	UPROPERTY(BlueprintReadWrite, Category = "Hidden (Used for logic)|Turret")
	bool TurretBlocking = false;

	UPROPERTY(BlueprintReadWrite, Category = "Hidden (Used for logic)|Turret")
	bool IsTurretRotating = false;

	// ---------------------------------------------------------------------
	// Phase 18: moved so RecalculateGunAndTurretRotation can read it from C++.
	//
	// Pure runtime scratch - written once in the EventGraph (the stabilizer input)
	// and read six times. Verified false on the master AND all six per-tank
	// Blueprints before moving, so there is no override to lose.
	//
	// Category is "Hidden (Used for logic)" with no subcategory, unlike the
	// Turret-suffixed group above; carried across verbatim so the details panel
	// groups it where it was.
	// ---------------------------------------------------------------------
	UPROPERTY(BlueprintReadWrite, Category = "Hidden (Used for logic)")
	bool Stabilization = false;

	// ---------------------------------------------------------------------
	// Phase 7: antenna / UI / misc runtime scratch. First FVector, float and int32.
	//
	// Verified against all six per-tank Blueprints: every one of these matches the
	// master's default, so no child override can be dropped by the move.
	//
	// Three exact-match traps in this group - do not "tidy" any of them:
	//   * TrackSpeedModifier defaults to 1.0, NOT 0. Zeroing it would silently
	//     scale every track animation to nothing.
	//   * ForwardSpeedMPH is a Blueprint float, not a double.
	//   * CurentRPMRatio is misspelled in the Blueprint ("Curent"). The name must
	//     match exactly or the rebind orphans the data (RULE 4).
	// ---------------------------------------------------------------------
	UPROPERTY(BlueprintReadWrite, Category = "Hidden (Used for logic)|Antenna")
	FVector HullSpeedWorld = FVector::ZeroVector;

	UPROPERTY(BlueprintReadWrite, Category = "Hidden (Used for logic)|Antenna")
	FVector HullAccelerationWorldInverted = FVector::ZeroVector;

	UPROPERTY(BlueprintReadWrite, Category = "Hidden (Used for logic)|Antenna")
	FVector TurretSpeedLocalInverted = FVector::ZeroVector;

	UPROPERTY(BlueprintReadWrite, Category = "Hidden (Used for logic)|UI")
	double CrosshairTraceClamp = 0.0;

	UPROPERTY(BlueprintReadWrite, Category = "Hidden (Used for logic)|UI")
	double AimPointCorrectionUI = 0.0;

	UPROPERTY(BlueprintReadWrite, Category = "Hidden (Used for logic)|UI")
	int32 DamageCausedUI = 0;

	UPROPERTY(BlueprintReadWrite, Category = "Hidden (Used for logic)|Chassis")
	double CurrentAmplitudeMultiplierR = 0.0;

	UPROPERTY(BlueprintReadWrite, Category = "Hidden (Used for logic)|Chassis")
	double CurrentAmplitudeMultiplierL = 0.0;

	UPROPERTY(BlueprintReadWrite, Category = "Hidden (Used for logic)|Chassis")
	double FilletsCompensation = 0.0;

	UPROPERTY(BlueprintReadWrite, Category = "Hidden (Used for logic)|Chassis")
	double HullDeltaXLocation = 0.0;

	UPROPERTY(BlueprintReadWrite, Category = "Hidden (Used for logic)|Chassis")
	float ForwardSpeedMPH = 0.0f;

	UPROPERTY(BlueprintReadWrite, Category = "Hidden (Used for logic)")
	double DeltaSeconds = 0.0;

	UPROPERTY(BlueprintReadWrite, Category = "Hidden (Used for logic)")
	double CurentRPMRatio = 0.0;

	// Default is 1.0 in the Blueprint - see the trap note above.
	UPROPERTY(BlueprintReadWrite, Category = "Hidden (Used for logic)")
	double TrackSpeedModifier = 1.0;

	// ---------------------------------------------------------------------
	// Phase 8: runtime scratch ARRAYS.
	//
	// Array LENGTH is the new risk. Several of these ship with a pre-sized
	// default and the graph indexes into them directly, so an empty array would
	// throw "Attempted to access index N from array of length 0" at runtime.
	// The sized ones are filled in the constructor - verified identical across
	// all six per-tank Blueprints.
	//
	// Excluded from this phase:
	//   * WheelsZOffsets, AntennaRotation - consumed by ABP_Chaos_<Tank>, so they
	//     belong with the AnimBP group and its animation-level test.
	//   * TurretsRot, GunsRot - replicated; replication is its own phase.
	//   * TracksInstances_R/L - arrays of component object pointers.
	//   * TankSplineAnim, TrackStaticMeshes, AntennaParameters, CamoVariations,
	//     PawnClassSelection - real per-tank configuration, not scratch.
	// ---------------------------------------------------------------------

	// Empty by default.
	UPROPERTY(BlueprintReadWrite, Category = "Hidden (Used for logic)|Chassis")
	TArray<double> VibrationOffset_R;

	UPROPERTY(BlueprintReadWrite, Category = "Hidden (Used for logic)|Chassis")
	TArray<double> VibrationOffset_L;

	UPROPERTY(BlueprintReadWrite, Category = "Hidden (Used for logic)|Chassis")
	TArray<FVector> SplinePointLocation;

	UPROPERTY(BlueprintReadWrite, Category = "Hidden (Used for logic)|Chassis")
	TArray<FVector> SplinePointPerpendicularVectors;

	UPROPERTY(BlueprintReadWrite, Category = "Hidden (Used for logic)|Chassis")
	TArray<int32> CopyPointIndices;

	UPROPERTY(BlueprintReadWrite, Category = "Hidden (Used for logic)|Scattering")
	TArray<double> FinalScattering;

	// Pre-sized in the constructor - see TSTankControllerBase.cpp.
	UPROPERTY(BlueprintReadWrite, Category = "Hidden (Used for logic)|Antenna")
	TArray<FVector> AntennaCurrentSpeed;

	UPROPERTY(BlueprintReadWrite, Category = "Hidden (Used for logic)|Turret")
	TArray<FRotator> TurretsRotUnstabilized;

	UPROPERTY(BlueprintReadWrite, Category = "Hidden (Used for logic)|Scattering")
	TArray<FRotator> TurretsRotPrevFrame;

	UPROPERTY(BlueprintReadWrite, Category = "Hidden (Used for logic)|Gun")
	TArray<FRotator> GunsRotUnstabilized;

	UPROPERTY(BlueprintReadWrite, Category = "Hidden (Used for logic)|Scattering")
	TArray<FRotator> GunsRotPrevFrame;

	// ---------------------------------------------------------------------
	// Phase 9: REPLICATED properties. First phase needing real C++, not just
	// declarations.
	//
	// A Blueprint variable with "Replicated" ticked stops replicating the moment
	// it becomes a C++ property, unless BOTH of these are present:
	//   1. the Replicated specifier on the UPROPERTY, and
	//   2. an entry in GetLifetimeReplicatedProps (see the .cpp).
	// Miss either one and the value still reads and writes correctly in a
	// single-player PIE session - the loss only shows up over the network. This
	// is the least visible failure mode in the whole port.
	//
	// Verified there are no RepNotify handlers: the Blueprint has no OnRep nodes
	// and no OnRep_* functions, so these are plain Replicated, not ReplicatedUsing.
	//
	// TurretsRot and GunsRot are read by ABP_Chaos_<Tank> through its TankPawn
	// reference (the AnimBP does NOT declare its own copies of these, unlike
	// WheelRot*/SaggingDegree*), so the exact names matter across an asset
	// boundary as well as inside the master Blueprint.
	// ---------------------------------------------------------------------
	UPROPERTY(BlueprintReadWrite, Replicated, Category = "Hidden (Used for logic)|Turret")
	TArray<FRotator> TurretsRot;

	UPROPERTY(BlueprintReadWrite, Replicated, Category = "Hidden (Used for logic)|Gun")
	TArray<FRotator> GunsRot;

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

	// ---------------------------------------------------------------------
	// Phase 10: object / component REFERENCE variables.
	//
	// These are plain variables that hold references assigned at runtime - they
	// are NOT components. Verified against the Blueprint's component list: the
	// actual SCS components are TrackPath_R and BP_TankWeapon (plus the 19 others),
	// and those stay in the Blueprint untouched per RULE 1. Note the deliberate
	// asymmetry - TrackPath_R is a component, TrackPath_L is a variable.
	//
	// All seven default to null/empty on the master and on all six tanks, so
	// there is no per-tank asset reference to drop.
	//
	// TObjectPtr rather than raw pointers: UHT runs with -WarningsAsErrors here,
	// and raw object pointers in a UPROPERTY can be reported as a member-pointer
	// violation.
	//
	// NOT PORTABLE - deliberately excluded, see CLAUDE.md:
	//   HUD (W_MainHUD_C), Crosshair (W_Crosshair_C), BPC_TankWeapon (BP_TankWeapon_C)
	//   are typed as Blueprint-generated classes. C++ cannot name those types, and
	//   widening them to a native base would break the graph nodes that call
	//   Blueprint-only members on them.
	// ---------------------------------------------------------------------
	UPROPERTY(BlueprintReadWrite, Category = "Hidden (Used for logic)|Chassis")
	TObjectPtr<UMaterialInterface> BaseTrackMaterial;

	UPROPERTY(BlueprintReadWrite, Category = "Hidden (Used for logic)|Chassis")
	TObjectPtr<UMaterialInstanceDynamic> RightTrackMID;

	UPROPERTY(BlueprintReadWrite, Category = "Hidden (Used for logic)|Chassis")
	TObjectPtr<UMaterialInstanceDynamic> LeftTrackMID;

	UPROPERTY(BlueprintReadWrite, Category = "Hidden (Used for logic)|Chassis")
	TArray<TObjectPtr<UInstancedStaticMeshComponent>> TracksInstances_R;

	UPROPERTY(BlueprintReadWrite, Category = "Hidden (Used for logic)|Chassis")
	TArray<TObjectPtr<UInstancedStaticMeshComponent>> TracksInstances_L;

	UPROPERTY(BlueprintReadWrite, Category = "Default")
	TObjectPtr<USplineComponent> TrackPath_L;

	UPROPERTY(BlueprintReadWrite, Category = "Default")
	TObjectPtr<UChaosWheeledVehicleMovementComponent> VehicleMovement;

	// ---------------------------------------------------------------------
	// Phase 11 (retry, MIDDLE PATH): vibration + sagging tuning.
	//
	// The first Phase 11 attempt moved the WheelRadius* group and lost 19 of 24
	// per-tank overrides. See CLAUDE.md - moving a variable to C++ discards child
	// Blueprint Class Defaults overrides. That attempt was reverted.
	//
	// The middle path: move a tuning value ONLY when a C++ function will read it,
	// and prefer values with no override risk. Every variable below is verified
	// IDENTICAL across all six tanks, so there is no override to lose. The 18
	// values that genuinely differ per tank stay in the Blueprint until a function
	// port actually needs them, and then only with the full re-application
	// procedure in CLAUDE.md.
	//
	// Why these nine: they are the vibration/sagging subsystem's tuning, ported as
	// a unit. Two are read directly by the smallest leaf functions -
	// VibrationCalculation reads TrackFrequency and nothing else; SaggingCalculation
	// reads SaggingMaxDistance and nothing else (everything else in both is passed
	// as a parameter). The remaining seven are read by their callers.
	//
	// EditDefaultsOnly: these are designer-tunable configuration, and the Blueprint
	// has Instance Editable unchecked. Without an Edit specifier they would vanish
	// from Class Defaults and could never be re-tuned.
	// ---------------------------------------------------------------------
	UPROPERTY(EditDefaultsOnly, BlueprintReadWrite, Category = "Chassis|Vibration")
	double SpeedInfluence = 0.3;

	UPROPERTY(EditDefaultsOnly, BlueprintReadWrite, Category = "Chassis|Vibration")
	double MaxSpeedInfluence = 0.6;

	UPROPERTY(EditDefaultsOnly, BlueprintReadWrite, Category = "Chassis|Vibration")
	double AccelerationInfluence = 0.2;

	UPROPERTY(EditDefaultsOnly, BlueprintReadWrite, Category = "Chassis|Vibration")
	double MaxAccelerationInfluence = 1.0;

	UPROPERTY(EditDefaultsOnly, BlueprintReadWrite, Category = "Chassis|Vibration")
	double TrackFrequency = 1500.0;

	UPROPERTY(EditDefaultsOnly, BlueprintReadWrite, Category = "Chassis|Vibration")
	double DecayRate = 0.3;

	UPROPERTY(EditDefaultsOnly, BlueprintReadWrite, Category = "Chassis|Vibration")
	double InteractionAmplitudeMultiplier = 0.4;

	UPROPERTY(EditDefaultsOnly, BlueprintReadWrite, Category = "Chassis")
	double SaggingMaxDistance = 20.0;

	UPROPERTY(EditDefaultsOnly, BlueprintReadWrite, Category = "Chassis")
	double ProportionalCoefficient = 5.0;

	// ---------------------------------------------------------------------
	// Phase 12: FIRST FUNCTION MOVE.
	//
	// Ported 1:1 from the Blueprint graph, which was:
	//   VibrationOffset = VibrationAmplitude
	//                   * DegSin(VibrationPhase + GetTimeSeconds() * TrackFrequency)
	//
	// Signature matching rules learned here - the call site rebinds by NAME, so
	// every part of the signature has to match the Blueprint's exactly:
	//   * BlueprintCallable, NOT BlueprintPure. The Blueprint function is impure
	//     (is_pure=false) and its call site wires exec pins. A pure function has no
	//     exec pins, which would break that connection.
	//   * The output is a NAMED output pin, "VibrationOffset". Returning a double
	//     from C++ would produce a pin called "ReturnValue" instead and orphan the
	//     link, so it is an out-parameter with the exact original name.
	//   * Parameter names must match too - pins are matched by name, not position.
	//   * Category and tooltip carried across so the node looks identical.
	// ---------------------------------------------------------------------
	UFUNCTION(BlueprintCallable, Category = "Chassis", meta = (ToolTip = "Track vibration calculation"))
	void VibrationCalculation(double VibrationAmplitude, double VibrationPhase, double& VibrationOffset);

	// ---------------------------------------------------------------------
	// Phase 13: HullAccelerationDefinition. Second function moved.
	//
	// Ported 1:1:
	//   V = Mesh->GetPhysicsLinearVelocity()
	//   HullAccelerationWorldInverted = HullSpeedWorld (previous frame) - V
	//   HullSpeedWorld = V
	// Order matters - the old HullSpeedWorld is read before being overwritten.
	//
	// Chosen over SaggingCalculation, which is BLOCKED - see CLAUDE.md. Its
	// parameter `HullDeltaXLocation` collides with the member of the same name
	// moved in Phase 7, and UHT rejects a parameter that shadows a UPROPERTY.
	// This function has NO parameters, so it cannot hit that.
	//
	// The Blueprint declares an unused local `HullAcceleration` (FVector); no node
	// references it, so it is deliberately not reproduced.
	// ---------------------------------------------------------------------
	UFUNCTION(BlueprintCallable, Category = "Default", meta = (ToolTip = "Calculates the force of inertia"))
	void HullAccelerationDefinition();

	// ---------------------------------------------------------------------
	// Phase 14: tuning values REQUIRED BY A FUNCTION PORT, with per-tank
	// overrides. This is the first group where the six tanks genuinely differ,
	// so the Phase 11 failure mode applies and the overrides must be re-applied
	// explicitly after the move (see CLAUDE.md).
	//
	// Moved because UpdateTracksMID reads both and cannot be ported otherwise -
	// exactly the middle-path criterion: move a tuning value only when a C++
	// function needs it.
	//
	// Recorded values that MUST survive (re-applied per child Blueprint):
	//   TilingSegmentLength  master 70   T90 69.58  Leo 66.424  M1A2 78.66
	//                                    Merk 42.56 Proxy 36.7  VK 29.15
	//   InvertTrackDirection master False  T90/Leo/M1A2/Merk/Proxy True  VK False
	//
	// InvertTrackDirection is the dangerous one: the master default is False but
	// five of six tanks override it to True, so a lost override silently flips
	// track direction on five tanks.
	// ---------------------------------------------------------------------
	UPROPERTY(EditDefaultsOnly, BlueprintReadWrite, Category = "Chassis")
	double TilingSegmentLength = 70.0;

	UPROPERTY(EditDefaultsOnly, BlueprintReadWrite, Category = "Default")
	bool InvertTrackDirection = false;

	// ---------------------------------------------------------------------
	// Phase 14: UpdateTracksMID. Third function moved.
	//
	// Ported 1:1:
	//   if IsValid(MaterialInstance):
	//       V     = fmod(ChassisDistance / TilingSegmentLength, 1.0)
	//       Value = InvertTrackDirection ? -V : V
	//       MaterialInstance->SetScalarParameterValue("OffsetV", Value)
	//
	// This is why TilingSegmentLength and InvertTrackDirection moved above - the
	// function cannot be ported without them, which is the middle-path criterion.
	//
	// Impure (is_pure=false) so BlueprintCallable; two call sites in the EventGraph
	// wire exec pins. Neither parameter name collides with a member, so no UHT
	// shadowing problem (contrast SaggingCalculation).
	//
	// Only runs when UseGeometricTracks is FALSE - the UV-track path. Every tank
	// ships with UseGeometricTracks=True, so this does NOT execute in a normal PIE
	// session; it is verified by calling it directly.
	// ---------------------------------------------------------------------
	UFUNCTION(BlueprintCallable, Category = "Chassis", meta = (ToolTip = "Updates dynamic material instance"))
	void UpdateTracksMID(UMaterialInstanceDynamic* MaterialInstance, double ChassisDistance);

	// ---------------------------------------------------------------------
	// Phase 16: SaggingCalculation. Unblocked by the Phase 15 parameter rename.
	//
	// Ported 1:1:
	//   Selected = ChassisLocked ? (InHullDeltaXLocation * -1) : ChassisDeltaDistance
	//   SaggingDegreeNew = Clamp(SaggingDegree + Selected / SaggingMaxDistance, 0, 1)
	//
	// BlueprintPURE, unlike the other ported functions: get_function_signature reports
	// is_pure=true and both EventGraph call sites carry data pins only, no exec pins.
	// (The function graph's own entry/result nodes do show exec pins internally - that
	// is an artifact. Trust the CALL SITE, not the graph.)
	//
	// The parameter is InHullDeltaXLocation, not HullDeltaXLocation: UHT forbids a
	// parameter shadowing the member of that name moved in Phase 7. The Blueprint
	// parameter was renamed first (Phase 15) so the pin name still matches.
	//
	// `SaggingDegree` is the input parameter, not a member - there is no member of
	// that name, only SaggingDegreeR/L.
	// ---------------------------------------------------------------------
	UFUNCTION(BlueprintPure, Category = "Chassis", meta = (ToolTip = "Calculation of the amount of sagging tracks"))
	void SaggingCalculation(double SaggingDegree, double InHullDeltaXLocation, double ChassisDeltaDistance, bool ChassisLocked, double& SaggingDegreeNew) const;

	// ---------------------------------------------------------------------
	// Phase 17: UseGeometricTracks + WheelRotationDefinition.
	//
	// UseGeometricTracks is the ONLY member WheelRotationDefinition reads; it is
	// True on the master and all six tanks, so there is no override to lose.
	// EditAnywhere because the Blueprint has Instance Editable CHECKED (contrast
	// the EditDefaultsOnly tuning values above).
	//
	// Everything else the function needs arrives as a PARAMETER - wheel radius,
	// track thickness, start angles, speed correction - so those per-tank values
	// stay in the Blueprint and are passed in by the callers. A function taking its
	// tuning as parameters does not require that tuning to be moved.
	//
	// !! PERMANENT CONSTRAINT !!
	// TrackThickness and WheelSpeedCorrectionUV must NEVER be moved to C++. They are
	// parameter names of this function, and UHT forbids a parameter shadowing a
	// UPROPERTY - moving either would retroactively break this port (the Phase 13
	// blocker). C++ never needs them, since they arrive as parameters.
	// ---------------------------------------------------------------------
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Chassis")
	bool UseGeometricTracks = true;

	// Ported 1:1:
	//   SpeedCorr     = UseGeometricTracks ? 0.0 : WheelSpeedCorrectionUV
	//   Circumference = 2 * (WheelRadius + TrackThickness + SpeedCorr) * PI
	//   StartAngle    = UseGeometricTracks ? (LeftWheel ? LeftGeo : RightGeo)
	//                                      : (LeftWheel ? LeftUV  : RightUV)
	//   Degrees       = -360 * (Distance / Circumference) + StartAngle
	UFUNCTION(BlueprintCallable, Category = "Chassis")
	void WheelRotationDefinition(double Distance, double WheelRadius, double TrackThickness, double WheelSpeedCorrectionUV, double WheelStartAngleLeftGeoTracks, double WheelStartAngleRightGeoTracks, double WheelStartAngleLeftUVTracks, double WheelStartAngleRightUVTracks, bool LeftWheel, double& Degrees);

	// ---------------------------------------------------------------------
	// Phase 18: RecalculateGunAndTurretRotation. No parameters, no outputs.
	//
	// Re-bases the unstabilized turret/gun rotations when the stabilizer is
	// toggled, so the turret does not jump. Ported 1:1:
	//
	//   Sign        = Stabilization ? 1.0 : -1.0                (Select Float A/B)
	//   RotCorrector = MakeRotator(0, 0, ActorRotation.Yaw * Sign)
	//   for each i:  TurretsRotUnstabilized[i] = Compose(elem, RotCorrector)
	//   RotCorrector = MakeRotator(0, Mesh socket "turret" Pitch * Sign, 0)
	//   for each i:  GunsRotUnstabilized[i]    = Compose(elem, RotCorrector)
	//
	// RotCorrector is a function-LOCAL variable in the Blueprint, not a member -
	// it does not appear in the variable list, so it stays a C++ local. Both
	// loops read and write the SAME array in place (the ForEach's array pin and
	// the SetArrayElem's target pin are two Get nodes for one variable).
	//
	// Only member read is Stabilization, moved just above for this port.
	// The two arrays moved in Phase 8 and Mesh is the native pawn mesh, so
	// nothing else needed migrating.
	//
	// Not BlueprintPure: get_functions reports is_pure=false and the single
	// EventGraph call site wires exec pins.
	// ---------------------------------------------------------------------
	UFUNCTION(BlueprintCallable, Category = "Default")
	void RecalculateGunAndTurretRotation();

	// ---------------------------------------------------------------------
	// Multiplayer jitter fix (NOT a port phase - this CHANGES behaviour).
	//
	// TurretsAndGunsRotCalculation is the only writer of TurretsRot/GunsRot (it
	// feeds them into SetArrayElem; ScatteringCalculation only reads via
	// GetArrayItem). Event Tick is gated solely on NOT Destroyed, so a client
	// recomputes those arrays every frame for EVERY tank - including tanks it does
	// not control - and overwrites whatever the server replicated down. Two writers
	// alternating is the observed jitter.
	//
	// This helper gates that recompute: simulate locally only when we own the pawn
	// (authority) or are the one aiming it (locally controlled). Anyone else should
	// consume the replicated value instead.
	//
	// Single player is unaffected: the pawn is both authority and locally
	// controlled, so this returns true and behaviour is identical.
	// ---------------------------------------------------------------------
	UFUNCTION(BlueprintPure, Category = "Networking", meta = (ToolTip = "True when this machine should compute turret/gun rotation itself rather than use the replicated value."))
	bool IsTurretSimulatedLocally() const;

	// ---------------------------------------------------------------------
	// Multiplayer fix 2: carry a client's AIM POINT up to the server.
	//
	// Control rotation does NOT replicate for a Pawn (it does for Character), and
	// this pawn has bUseControllerRotationYaw=false, so the server genuinely cannot
	// know where a client is looking. See the multiplayer section of CLAUDE.md.
	//
	// The turret is aimed by a line trace from the Camera in
	// TurretsAndGunsRotCalculation, producing a world-space TargetPoint. On the
	// server, a remote client's camera is not looking anywhere useful, so its trace
	// is meaningless. The owning client therefore sends its traced point up, and the
	// server uses that instead of tracing.
	//
	// An earlier attempt sent Rep_ControlRotation instead. That failed because
	// nothing live reads it - its only readers are the dead UpdateTurretRotation_Old
	// and UpdateMachineGunRotation_Old. Check a variable's consumers before building
	// on its name.
	//
	// Unreliable: this fires every frame. A reliable RPC at that rate can disconnect
	// the client. BlueprintCallable is required for a Server RPC invoked from a graph.
	// ---------------------------------------------------------------------
	UFUNCTION(BlueprintPure, Category = "Networking", meta = (ToolTip = "True only on a locally-controlled client, i.e. we must send our aim to the server."))
	bool ShouldSendAimToServer() const;

	// Whether TurretsAndGunsRotCalculation adds elevation for shell drop. A possessed tank aims with its own
	// Camera, so there bCameraSeesTarget decides, as before. A crewed or AI tank aims at ReceivedAimPoint and
	// nobody looks through that Camera: going by it left the gun 1.1 degrees low at 300 m on level ground and
	// made it jump whenever the hull nodded.
	UFUNCTION(BlueprintPure, Category = "Networking")
	bool ShouldAddShellDrop(bool bCameraSeesTarget) const;

	// Aim points further off than this are open sky, not a target, and get no elevation for shell drop. Keep it
	// just under ATSCrewPawn::AimTraceDistance (1 km), the far end the Gunner's aim uses when it hits nothing.
	UPROPERTY(EditDefaultsOnly, Category = "Networking")
	float MaxShellDropRange = 99000.f;

	// True when a player on THIS machine is the Gunner of THIS tank, per the framework's crew
	// assignment.
	//
	// Needed because under the three-crew model NOBODY possesses the tank - each crew member
	// possesses their own VR pawn - so IsLocallyControlled() is false on every machine and can
	// no longer answer "should I simulate this turret locally".
	UFUNCTION(BlueprintPure, Category = "Networking")
	bool IsLocalGunnerOfThisTank() const;

	// Which crew seat on THIS tank a player sitting at THIS machine holds, or None.
	//
	// The general form of IsLocalGunnerOfThisTank, which now defers to it. Everything that has to
	// ask "is the person in front of this screen crewing this particular tank, and in what seat"
	// wants this: turret simulation, and which periscope is worth rendering.
	//
	// Returns None on a dedicated server and on every remote copy of a tank, which is exactly the
	// answer those machines need.
	UFUNCTION(BlueprintPure, Category = "Networking")
	ETSCrewRole GetLocalCrewRoleOnThisTank() const;

	// Written on the SERVER by ServerSetAimPoint. Not replicated: clients never need
	// it, they receive the finished TurretsRot/GunsRot.
	UPROPERTY(BlueprintReadWrite, Category = "Networking")
	FVector ReceivedAimPoint = FVector::ZeroVector;

	// How far in front of the gun the turret aims before any Gunner has aimed. The point travels with the
	// tank, so an unmanned gun stays in line with the hull. Keep it short: the turret Blueprint adds
	// elevation for shell drop only while the tank's own camera trace hits something, so at 1 km the
	// barrel jumped 3 degrees whenever the hull nodded. At 20 m that elevation is under 0.1 degrees.
	UPROPERTY(EditDefaultsOnly, Category = "Networking")
	float DefaultAimDistance = 2000.f;

	// Points an unmanned gun straight ahead; does nothing once anyone has aimed.
	void UpdateUnmannedAim();

	// Run the Chaos vehicle simulation on the SERVER ONLY, and let clients take the tank's motion
	// from replication.
	//
	// The Blueprints must ship bRequiresControllerForInputs = False or the tank does not move at all
	// (nobody possesses it, so Chaos skips gear shifting and the whole mechanical simulation - see
	// ChaosVehicleMovementComponent.cpp:1177). But False means bProcessLocally is true on EVERY
	// machine, so each client would also run its own unsynchronised sim from the replicated drive
	// input. That is not client prediction: there is no reconciliation, so the two sims drift and
	// then movement replication yanks the client copy back - the same two-writers-fighting fault as
	// the turret jitter documented in CLAUDE.md.
	//
	// So BeginPlay puts the flag back to True on clients, where the absence of a controller then
	// makes Chaos skip the sim exactly as before this was ever touched. The flag is a plain
	// (non-replicated) bool, so this per-machine split is safe.
	//
	// Turn this off to let every client simulate locally - do that only with a two-window listen
	// server test in front of you.
	UPROPERTY(EditDefaultsOnly, Category = "Networking")
	bool bSimulateVehicleOnAuthorityOnly = true;

	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

	// Exists for the crew station views, and the ordering is the whole point - see
	// UpdateCrewViewCapture. Super::Tick runs the Blueprint's Event Tick, so the turret has already
	// been rotated for this frame by the time the sight is captured.
	// InDeltaSeconds, not DeltaSeconds: this class has a ported Blueprint member of that name and
	// UHT builds with -WarningsAsErrors, so the shadow is a hard error (CLAUDE.md).
	virtual void Tick(float InDeltaSeconds) override;

	// Server simulates, clients replicate. See bSimulateVehicleOnAuthorityOnly.
	void ApplyVehicleSimulationAuthorityPolicy();

	UFUNCTION(Server, Unreliable, BlueprintCallable, Category = "Networking")
	void ServerSetAimPoint(FVector NewAimPoint);

	// =====================================================================
	// ITSTankInterface - the stable contract the multiplayer framework calls.
	//
	// This is the join between the C++ framework and this tank. The framework
	// decides WHO may act (team, crew role, permission matrix); these five
	// functions are HOW this particular tank carries the action out.
	//
	// They are BlueprintNativeEvents, so the BLUEPRINT is expected to override
	// every one of them - that is the point. The tank's real behaviour lives in
	// Blueprint graphs (ThrottleControl, TurningControl, the weapon component,
	// the turret chain), and most of it can never move to C++ because it touches
	// Blueprint-generated types. See CLAUDE.md "NOT PORTABLE".
	//
	// The C++ defaults below therefore do NOT implement tank behaviour. They log
	// a warning, so a missing Blueprint override is loud instead of silent - the
	// failure mode otherwise is "the tank simply does not respond" with nothing
	// in the log to explain it.
	//
	// We deliberately do NOT drive the vehicle directly here (e.g. calling
	// SetThrottleInput on the movement component). That would bypass
	// ThrottleControl/TurningControl, which carry the gearing, speed limiting,
	// MoveRightAxis state and the PoliceTurn behaviour. Bypassing them would
	// "work" in a smoke test and be wrong in every real case.
	// =====================================================================
	virtual void BP_SetDriveInput_Implementation(float Throttle, float Steering) override;
	virtual void BP_AimTurret_Implementation(FVector_NetQuantize AimPoint) override;
	virtual void BP_FireMainCannon_Implementation() override;
	virtual void BP_FireMachineGun_Implementation() override;
	virtual void BP_SelectWeapon_Implementation(int32 WeaponIndex) override;

	// --- Weapon hooks -----------------------------------------------------------------------------
	// The tank's actual firing lives on BP_TankWeapon (StartShooting / StopShooting), and
	// BP_TankWeapon_C is a Blueprint-generated type C++ cannot name (see CLAUDE.md, NOT PORTABLE).
	// So the Blueprint implements these two as one node each, and C++ keeps the TIMING - which is
	// the part that actually needs logic, because the framework's fire events are single shots while
	// the weapon is a hold-to-fire pair.
	UFUNCTION(BlueprintImplementableEvent, Category = "Tank Simulation|Blueprint Integration")
	void BP_WeaponStartShooting();

	UFUNCTION(BlueprintImplementableEvent, Category = "Tank Simulation|Blueprint Integration")
	void BP_WeaponStopShooting();

	// The Blueprint hooks this to BP_TankWeapon's own SERVER_ChangeWeapon(WeaponIndex) - the exact
	// function the (now-dead) legacy IA_UseWeapon1/IA_UseWeapon2 nodes called - plus UpdateChosenWeaponUI
	// so the HUD reflects the switch. See BP_SelectWeapon_Implementation.
	UFUNCTION(BlueprintImplementableEvent, Category = "Tank Simulation|Blueprint Integration")
	void BP_WeaponSelect(int32 WeaponIndex);

	// --- Crew seats that ride the turret ----------------------------------------------------------
	// DriverSeat/GunnerSeat/CommanderSeat are authored as plain scene components on the tank, which
	// puts them all on the HULL. That is right for the Driver and wrong for the other two: a Gunner
	// and Commander sit in the turret basket and must traverse with the gun, or the turret swings
	// around them while they stay facing the hull's forward.
	//
	// It cannot be fixed by parenting in the Blueprint through this project's tooling: the seats are
	// SCS components and the turret bone lives on VehicleMesh, an inherited NATIVE component, which
	// the reparent action cannot target. So the attach happens here instead, once, at BeginPlay.
	//
	// KeepWorldTransform is deliberate: designers keep placing seats in the viewport in hull space
	// exactly as before, and this only changes what they RIDE, never where they start. That keeps
	// RULE 8 intact - placement stays Blueprint data, C++ only does the plumbing.
	void AttachTurretCrewSeats();

	// Bone/socket on VehicleMesh that the turret crew ride. Per-tank because the vendor meshes do not
	// have to agree on a bone name (VK1602 uses "turret").
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Crew Station")
	FName TurretSocketName = TEXT("turret");

	// Bone the main gun elevates about. The same name on every tank mesh so far.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Turret")
	FName MainGunBoneName = TEXT("main_gun");

	// --- Tracked steering -------------------------------------------------------------------------
	// Off: the shared Blueprint TurningControl twists the hull, spinning on the spot if asked.
	// On: a gearbox per track, as on the T-72. Steering puts the inner track one gear lower, so each gear
	// has its own turning radius; 1st and reverse stop the inner track and the tank pivots round it.
	// In reverse the nose swings the other way, as it does on the real tank.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Tracked Steering")
	bool bTrackedSteering = false;

	// Distance between the track centre lines (cm).
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Tracked Steering", meta = (EditCondition = "bTrackedSteering", ClampMin = "50"))
	float TrackGaugeCm = 279.f;

	// Hardest turn before the tracks would slide (g). Limits how fast it can turn at speed.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Tracked Steering", meta = (EditCondition = "bTrackedSteering", ClampMin = "0.05"))
	float MaxTurnLateralG = 0.45f;

	// How fast the turn itself builds up and dies away (deg/s per second): the hull's weight against the tracks.
	// 0 = at once. Estimated by eye, not from a T-72 figure.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Tracked Steering", meta = (EditCondition = "bTrackedSteering", ClampMin = "0"))
	float TurnBuildUpRate = 0.f;

	// Next yaw rate on the way from Current to Wanted. BuildUpRate <= 0: straight to Wanted.
	static float StepTurnRate(float Current, float Wanted, float BuildUpRate, float DeltaTime);

	// How far (cm) the drawn hull rocks, once and softly, as the engine catches and as it comes to rest. 0 = off. Needs driver
	// controls (UTSDriverControlsComponent). Looks only: the AnimBP adds EngineShakeOffset to the body bone, physics never sees
	// it. A running engine does not visibly shake a 41 t hull.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Engine Shake", meta = (ClampMin = "0"))
	float EngineShudder = 0.f;

	// This frame's rock in tank space (cm). A shift, never a tilt, so the gun keeps its direction. Zero for this
	// tank's own crew: it would move their sights, and in a headset their view.
	UPROPERTY(BlueprintReadOnly, Category = "Tank Simulation|Engine Shake")
	FVector EngineShakeOffset = FVector::ZeroVector;

	// For the AnimBP's update event, which copies it before its Delay node. Zero without a tank (editor preview,
	// first frames).
	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Engine Shake")
	static FVector GetEngineShakeOffset(const ATSTankControllerBase* Tank);

	void UpdateEngineShake();

	// Turning radius of the hull centre (cm) with the inner track one gear lower than the outer one.
	// InnerRatio <= 0: the inner track is stopped. Partial Steer (0..1) widens the turn.
	static float ComputeTrackedTurnRadius(float GaugeCm, float OuterRatio, float InnerRatio, float Steer);

	// Server only. Replaces this frame's throttle, yaw and gear choice while steering. Called after the
	// Blueprint has had the drive input, and every Tick before the movement component reads it.
	void UpdateTrackedSteering(float DeltaTime);

	// Off: Chaos brakes at full force for any brake input (bReverseAsBrake). On: the brake follows the pedal,
	// from the idle brake (foot off everything) up to full.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Brake")
	bool bGradualBrake = false;

	// Server only, after UpdateTrackedSteering. Input against the movement brakes; once stopped, the normal
	// reverse / forward behaviour takes over again.
	void UpdateGradualBrake();

	// Clutch, selector, brake latch and horn; null on a tank without them.
	class UTSDriverControlsComponent* GetDriverControls() const;

	int32 GetEngineGear() const { return RepEngineGear; }

	// Protected in Chaos.
	static float GetIdleBrakeInput(const UChaosVehicleMovementComponent& Move);

	// Which seat components ride the turret. The Driver is deliberately absent - the driver's station
	// is in the hull and must NOT rotate with the gun.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Crew Station")
	TArray<FName> TurretMountedSeatComponents = { TEXT("GunnerSeat"), TEXT("CommanderSeat") };

	// Make every non-root skeletal mesh (the crew interior) tick AFTER this pawn.
	//
	// TurretsAndGunsRotCalculation writes TurretsRot in the pawn's Event Tick. Without an explicit
	// prerequisite the interior mesh can evaluate its AnimBP BEFORE that runs, so it draws last
	// frame's turret angle while the exterior gun draws this frame's - which reads as the interior
	// lagging behind the gun, and only the interior, because VehicleMesh is the root and does not
	// have the problem.
	//
	// Deliberately skips the root VehicleMesh: that one carries the vehicle physics, and reordering
	// its tick against the pawn is not worth the risk to fix a problem it does not have.
	void SyncInteriorMeshTickToPawn();

public:
	// --- Crew-only interior (real-size interiors) -------------------------------------------------
	// A real-size interior is bigger than the hull, so it cannot be drawn for everyone. Per MACHINE:
	//  - the interior is drawn only where the local player crews THIS tank (everyone else, AI tanks
	//    and the host included, never sees it poking through the hull);
	//  - that local crew's own eye view hides the hull (APlayerController::HiddenPrimitiveComponents,
	//    so sight and periscope captures still see it, and the hull keeps casting its shadow).
	// Components named here, plus everything attached below them, are "interior". EMPTY = off: a tank
	// whose interior still fits inside its hull keeps the old always-visible behaviour.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Crew Station")
	TArray<FName> CrewOnlyInteriorComponents;

	// The driver's periscope camera shows this tank's own hull and gun, as a real periscope does. The interior,
	// the seated crew and attached actors stay hidden from it. Off: the whole own tank is hidden. Needs the camera
	// placed OUTSIDE the hull mesh, and an interior listed in CrewOnlyInteriorComponents.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Crew Station")
	bool bDriverViewShowsOwnHull = false;

	// The driver sees outside only through the periscope picture, never past the cabin. Clouds and fog are then not
	// drawn for the player's own eyes while they sit there (about 3 ms in VR); the periscope camera still draws them.
	// Leave off for a tank whose driver can look out directly.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Crew Station")
	bool bDriverCabinIsClosed = false;

	// True on this machine when its local player is crew of this tank (updated on a short timer).
	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Crew Station")
	bool IsLocalPlayerCrewOfThisTank() const { return bLocalCrewInteriorShown; }

	// Static and pure so it can be unit tested: is Primitive part of the interior (named or below one)?
	static bool IsInteriorComponent(const USceneComponent* Component, const TArray<FName>& InteriorNames);

private:
	void UpdateCrewOnlyInterior();
	void ApplyCrewOnlyInterior(bool bLocalCrew, class APlayerController* LocalPC);

	FTimerHandle CrewOnlyInteriorTimerHandle;
	bool bCrewOnlyInteriorApplied = false;
	bool bLocalCrewInteriorShown = false;
	TWeakObjectPtr<class APlayerController> HullHiddenForPC;
	TArray<TWeakObjectPtr<class UPrimitiveComponent>> HullHiddenComponents;

public:

	// Smoothed toward CurrentDriveInput every frame; read by the interior AnimBP through the
	// GetInterior*Alpha accessors above. Driven from Tick, which is declared once, above.
	void UpdateInteriorControlState(float DeltaTime);

	// --- Interior turret bone ---------------------------------------------------------------------
	// The crew compartment is a SEPARATE skeletal mesh from the hull, with its own skeleton, so the
	// exterior ABP does not touch it. Its turret basket bone (b_Upper on the VK1602) has to be driven
	// from the same turret rotation the outside uses, or a Gunner traverses the gun and the interior
	// the crew are sitting in stays put.
	//
	// Read by ABP_<Tank>_Interior's Transform (Modify) Bone node. Yaw only: the basket spins, it does
	// not elevate - gun elevation is a different bone on the exterior mesh.
	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Turret")
	FRotator GetInteriorTurretRotation() const;

	// Which component of TurretsRot[0] feeds the interior bone, and how it maps onto that bone's local
	// axes. EditDefaultsOnly because the answer is per-mesh: whoever rigged the interior chose the
	// bone orientation, and it will not always match the hull's.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Turret")
	bool bInvertInteriorTurretYaw = false;

	// Extra yaw applied after the invert, for a basket whose bind pose is not facing forward.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Turret")
	float InteriorTurretYawOffset = 0.f;

	// --- Interior DRIVER controls -----------------------------------------------------------------
	// The crew compartment has driver control bones (b_Gas, b_Brake, b_Brake_001, b_L_Lever,
	// b_R_Lever on the VK1602). They are driven from CurrentDriveInput, which is REPLICATED, so a
	// remote crew member watching the driver sees the same lever positions - the animation is not a
	// local guess reconstructed from input this machine happens to own.
	//
	// C++ publishes normalised values and leaves the geometry to the AnimBP, which is where the bone
	// axis and travel actually live. See GetInteriorLeverRotation for why an angle is offered too.

	// 0..1, how far the gas pedal is pressed. Forward throttle only.
	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Interior")
	float GetInteriorThrottleAlpha() const { return DisplayThrottle; }

	// 0..1, how far the brake pedal is pressed.
	//
	// ASSUMPTION, stated because it is a design decision and not a fact about the tank: reverse
	// throttle drives the brake pedal. This vehicle has no separate brake input - braking is applied
	// through negative throttle - so there is no dedicated brake channel to read. If a real brake
	// input is added later, point this at that instead.
	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Interior")
	float GetInteriorBrakeAlpha() const { return DisplayBrake; }

	// -1..1. Negative pulls the LEFT lever, positive the RIGHT - a tracked vehicle steers by braking
	// the track on the side it turns towards, so the lever that moves is the direction of travel.
	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Interior")
	float GetInteriorSteeringAlpha() const { return DisplaySteering; }

	// 0..1 per lever, split out so the AnimBP needs no Select node per side. Normally derived from the
	// net steering; on the manual Driver's own machine each lever shows its OWN pull instead - see
	// SetLocalLeverPullOverride.
	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Interior")
	float GetInteriorLeftLeverAlpha() const { return DisplayLeftLever; }

	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Interior")
	float GetInteriorRightLeverAlpha() const { return DisplayRightLever; }

	// --- Interior dials -----------------------------------------------------------------------------
	// Per tank Blueprint: which dials are live and how their printed scale maps to an angle. Empty = none.
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Tank Simulation|Interior")
	TArray<FTSInteriorGauge> InteriorGauges;

	// How fast a needle chases its value. 0 disables smoothing.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Interior", meta = (ClampMin = "0.0"))
	float InteriorGaugeInterpSpeed = 6.f;

	// Needle turn from its rest pose, about the needle bone's Y (the dial normal), for an ADDITIVE
	// bone-space Transform (Modify) Bone. A rotator, not an alpha: a dial sweeps more than 180 degrees
	// and blending by alpha would take the short way round. Zero for an index that is not a live dial.
	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Interior")
	FRotator GetInteriorGaugeRotation(int32 GaugeIndex) const;

	// The value a source has now, in its own unit. Same on every machine: RPM and gear are replicated,
	// because only the server simulates the engine.
	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Interior")
	float GetInteriorGaugeValue(ETSInteriorGaugeSource Source) const;

	// Clock angle the needle should point at for Value. Pure, tested.
	static float ComputeGaugeAngle(const FTSInteriorGauge& Gauge, float Value);

	// --- Interior warning lamps ---------------------------------------------------------------------
	// Placement, colour and glow are Blueprint data: the components' material reads Custom Primitive Data 0
	// (0 = off, 1 = on). The server decides, because health and headlights are not known on every machine.

	// Turret angle from which the barrel sticks out past the side of the hull.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Interior", meta = (ClampMin = "0.0", ClampMax = "180.0"))
	float GunWarningYawDeg = 17.f;

	bool IsInteriorLampOn(ETSInteriorLamp Lamp) const { return (RepInteriorLamps & (1 << static_cast<uint8>(Lamp))) != 0; }

	// Bit n = lamp n. Pure, tested.
	static uint16 ComputeInteriorLamps(const FTSInteriorLampInputs& In);

	// Convenience rotators, so a Transform (Modify) Bone node can be fed directly instead of wiring a
	// multiply per bone. The ANGLE is Blueprint data (below) because the travel differs per tank;
	// which AXIS is correct depends on the bone's local frame - b_Upper needed Component space
	// precisely because its frame is rolled. Expect to try more than one and check against the mesh.
	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Interior")
	FRotator GetInteriorGasPedalRotation() const;

	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Interior")
	FRotator GetInteriorBrakePedalRotation() const;

	// bLeft picks the lever. Both use the same travel angle; they differ only in which alpha drives
	// them and, if the mesh is mirrored, the sign.
	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Interior")
	FRotator GetInteriorLeverRotation(bool bLeft) const;

	// --- Authored control POSES ------------------------------------------------------------------
	// Two measured rotations per control - where it sits released, and where it sits fully worked -
	// and the accessors above SLERP between them by alpha. This replaced an additive "full travel"
	// angle, which was a guess about both the axis and the amount; a pose pair is read straight off
	// the bone in the skeleton tree, so it cannot be wrong about either.
	//
	// These are the bone's LOCAL rotation, exactly as the Details panel shows it, so the matching
	// AnimGraph node is Transform (Modify) Bone in **Parent Bone Space** with Rotation Mode
	// **Replace Existing**. Replace is correct here precisely because the authored value already
	// contains the bind orientation - the opposite of the b_Upper case, where Replace in BONE space
	// wiped it.
	//
	// NOTE the Details panel lists rotation as X/Y/Z = Roll/Pitch/Yaw. Typing into these properties
	// in the editor uses that same order, so values can be copied across as-is; only C++ constructors
	// take (Pitch, Yaw, Roll). That mismatch has already put a tank upside down once.
	// DEFAULTS ARE THE MEASURED VK1602 POSES, deliberately, not zero. Stored as Blueprint overrides
	// these were wiped THREE times - by the editor's reload-assets modal, by a binary merge conflict,
	// and by another session re-saving BP_VK1602Leopard_Controller_Chaos from an older copy - and each
	// time every control collapsed to a zero pose, which reads as "no rest pose and no animation", not
	// as lost data. As C++ defaults they survive all three: a Blueprint that stores nothing still gets
	// them. Another tank's interior overrides them in its own Blueprint; on a tank with no rigged
	// interior they are simply never read.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Interior|Poses")
	FRotator GasPedalRestRotation = FRotator(-82.780956f, 76.474784f, -104.122554f);

	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Interior|Poses")
	FRotator GasPedalPressedRotation = FRotator(-82.780956f, 76.474784f, -104.122554f);

	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Interior|Poses")
	FRotator BrakePedalRestRotation = FRotator(-85.945284f, -33.590524f, 90.408865f);

	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Interior|Poses")
	FRotator BrakePedalPressedRotation = FRotator(-85.945369f, -33.588752f, 110.407088f);

	// Levers get their own pair each: they are mirrored geometry, so one pose pair mirrored in code
	// would only be right if the rigger mirrored them exactly. Measuring both removes the guess.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Interior|Poses")
	FRotator LeftLeverRestRotation = FRotator(-89.676731f, 100.339338f, -104.799808f);

	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Interior|Poses")
	FRotator LeftLeverPulledRotation = FRotator(-89.676731f, 100.339338f, -94.799808f);

	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Interior|Poses")
	FRotator RightLeverRestRotation = FRotator(-87.327567f, -63.007877f, 58.656313f);

	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Interior|Poses")
	FRotator RightLeverPulledRotation = FRotator(-87.327567f, -63.007877f, 68.656313f);

	// The controls TRANSLATE as well as rotate - the VK1602's gas pedal moves about 0.035 on X and
	// 0.073 on Y between rest and pressed, which a rotation-only version silently dropped. Left at
	// zero these are ignored, so a control that only pivots needs nothing set here.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Interior|Poses")
	FVector GasPedalRestLocation = FVector(1.525485f, -0.058008f, -0.348026f);

	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Interior|Poses")
	FVector GasPedalPressedLocation = FVector(1.455214f, -0.000887f, -0.343073f);

	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Interior|Poses")
	FVector BrakePedalRestLocation = FVector(1.128539f, -0.026828f, -0.623563f);

	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Interior|Poses")
	FVector BrakePedalPressedLocation = FVector(1.128539f, -0.026828f, -0.623563f);

	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Interior|Poses")
	FVector LeftLeverRestLocation = FVector(1.269585f, -0.114225f, -0.468422f);

	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Interior|Poses")
	FVector LeftLeverPulledLocation = FVector(1.269585f, -0.114225f, -0.468422f);

	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Interior|Poses")
	FVector RightLeverRestLocation = FVector(1.286263f, -0.106559f, -0.422223f);

	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Interior|Poses")
	FVector RightLeverPulledLocation = FVector(1.286263f, -0.106559f, -0.422223f);

	// Paired with the rotation accessors; feed these into the same Transform (Modify) Bone node's
	// Translation pin, also in Parent Bone Space with Translation Mode Replace Existing.
	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Interior")
	FVector GetInteriorGasPedalLocation() const;

	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Interior")
	FVector GetInteriorBrakePedalLocation() const;

	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Interior")
	FVector GetInteriorLeverLocation(bool bLeft) const;

public:
	// --- Manual (VR hand) driving: where the levers can be GRABBED ------------------------------
	// A socket OR bone name on whichever skeletal mesh carries it - the interior mesh on the VK1602.
	//
	// Defaults are the HANDLE sockets on Tank_New_Skeleton (2026-09-10), placed at the centroid of the
	// top 6cm of the vertices skinned to each lever bone - measured, not eyeballed. They ride their
	// lever bone, so the grab point follows the animated lever. The bones themselves (b_L_Lever /
	// b_R_Lever) are floor PIVOTS 69cm below the handles and are the wrong thing to reach for.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Interior|Manual Driving")
	FName LeftLeverGrabSocket = TEXT("LeverHandle_L");

	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Interior|Manual Driving")
	FName RightLeverGrabSocket = TEXT("LeverHandle_R");

	// How close, in cm, the gripping hand must be to the handle socket to take hold of the lever.
	// Was 60 while the grab points were the floor pivots; with sockets ON the handles a hand-sized
	// sphere is right. The handles are only ~8cm apart, which is safe because each hand can only
	// take its own side's lever.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Interior|Manual Driving", meta = (ClampMin = "1.0"))
	float LeverGrabRadius = 15.f;

	// Direction the hand moves to work a lever, in the tank's own space (so it does not change as the
	// hull turns). MEASURED from the authored pose pair: going rest -> "pulled" (roll +10) moves the
	// handle 11.6cm along +X - FORWARD, away from the driver - so that is the direction the hand works
	// it, and the lever stays under the hand 1:1. The rest pose already has the handle ~31cm from the
	// driver's head, so a pull-back pose would drive it into the driver's chest. To make it a pull
	// instead, re-author the pulled pose (roll -10) and flip this to -X.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Interior|Manual Driving")
	FVector LeverPullAxisLocal = FVector(1.f, 0.f, 0.f);

	// Hand travel, in cm along LeverPullAxisLocal, that counts as a fully worked lever. 11.6 is the
	// measured handle travel between the two poses, so a hand moving N cm moves the handle N cm.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Interior|Manual Driving", meta = (ClampMin = "1.0"))
	float LeverPullDistance = 11.6f;

	// World location of a lever's grab point, from whichever skeletal mesh owns that socket/bone.
	// False when no mesh on this tank has it - the lever simply cannot be grabbed then.
	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Interior|Manual Driving")
	bool GetLeverGrabLocation(bool bLeft, FVector& OutLocation) const;

	// The skeletal mesh carrying that lever's grab socket (or bone), or null. Lets a marker ATTACH to
	// the socket and ride the animated bone instead of being re-placed every tick a frame behind.
	class USkeletalMeshComponent* FindLeverGrabMesh(bool bLeft) const;

	// LOCAL ONLY, never replicated. While active, each interior lever shows the pull of the hand
	// holding it instead of the net steering, unsmoothed. Two reasons it cannot come from the
	// replicated CurrentDriveInput: steering is right-minus-left, so pulling both levers equally
	// shows as zero and neither lever would move; and the round trip plus smoothing would leave the
	// handle trailing the hand that is holding it. Other crew still see the steering-derived pose.
	void SetLocalLeverPullOverride(bool bActive, float LeftPull, float RightPull);

public:

	// How fast the controls chase the input, in units per second. Raw input is a STEP - a stick or a
	// key goes 0 -> 1 in one frame - and a pedal that teleports reads as broken. 0 disables smoothing.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Interior", meta = (ClampMin = "0.0"))
	float InteriorControlInterpSpeed = 8.f;

	// Logs what UpdateInteriorControlState actually sees, once a second. On by default while the
	// interior controls are being brought up.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Interior")
	bool bLogInteriorControlState = true;

	// --- Where the gun is ACTUALLY pointing -------------------------------------------------------
	// Turret traverse and gun elevation as one rotation in the tank's own space: yaw from the turret,
	// pitch from the main gun. Both come out of TurretsRot/GunsRot, the same arrays the AnimBP draws
	// the mesh from, so a reader of this cannot disagree with what the player sees on the barrel.
	//
	// This is the ACHIEVED rotation, already rate-limited by UpdateTurretRotation/UpdateGunRotation -
	// deliberately not the requested one. ATSVRPawn hangs the Gunner's sight off it so the view can
	// only turn as fast as the gun does.
	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Turret")
	FRotator GetMainGunAimRotation() const;

	// World location of the turret socket - the point the aim maths actually pivots about.
	//
	// UpdateTurretRotation resolves the aim POINT into an angle from here (SocketToTargetTurret),
	// so anyone building an aim point out of a direction has to project it from this location. Fire
	// the same ray from anywhere else - the Gunner's eye, say - and the angle that comes back is not
	// the angle that was asked for, by an error that scales with 1/range.
	//
	// Falls back to the actor location if the socket is missing, which is where the aim previously
	// pivoted anyway and is still far better than the seat.
	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Turret")
	FVector GetTurretPivotLocation() const;

	// World location of the main gun's bone - what UpdateGunRotation measures ELEVATION from
	// (SocketToTargetGun). Anything comparing the gun's pitch with a target must measure from here too:
	// it is ~1.7 m above the actor origin, which is over 2 degrees at 45 m.
	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Turret")
	FVector GetMainGunPivotLocation() const;

	// =====================================================================
	// Crew station views - the periscope / sight render targets.
	//
	// Each station has a SceneCaptureComponent2D on the tank Blueprint drawing into a render target
	// that a screen mesh inside the crew compartment displays. A scene capture is close to a whole
	// extra render of the world, so the cost of getting this wrong is not subtle: shipped as
	// authored, EVERY capture on EVERY tank ran with bCaptureEveryFrame on EVERY machine - the
	// server and every remote copy included - so a two-tank match rendered the world four extra
	// times a frame for views nobody was looking through.
	//
	// The rule here is that a capture runs ONLY for the seat the player at this machine is actually
	// sitting in, and only on their own tank. One capture, one machine, ever.
	//
	// That is not only about frame time. The render targets are shared ASSETS: two tanks capturing
	// into RT_Gunner would take turns overwriting each other and both sights would show the wrong
	// tank's view. Gating to the local crew member's own tank is what makes a single shared asset
	// per station correct.
	//
	// Placement, render targets and materials stay Blueprint data (RULE 8). C++ owns only WHICH
	// capture runs, HOW OFTEN, and the settings that exist purely to make it affordable.
	// =====================================================================

	// Capture component name per crew seat, looked up on this tank by name. Adding the Commander's
	// view is filling in a row here plus authoring the component - no code change.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Crew View")
	TMap<ETSCrewRole, FName> CrewViewCaptureComponents;

	// How often the active station's view is re-rendered, in captures per second. 0 means every
	// frame.
	//
	// This is the main cost dial and it trades directly against latency: at 30 the image can be up
	// to 33ms behind the world, which is fine through a periscope and starts to be noticeable when
	// traversing a sight quickly. Raise it if the sight feels detached, lower it if the frame rate
	// suffers - but resize the render target first, that is the bigger lever by far.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Crew View", meta = (ClampMin = "0.0", ClampMax = "240.0"))
	float CrewViewCaptureHz = 30.f;

	// Console command TSCrewView <show flag> 0|1: one drawing effect of the view being used, on or off, to see what it costs.
	void SetCrewViewShowFlag(const FString& FlagName, bool bOn);

	// --- Periscope compasses -------------------------------------------------------------------
	// MF_HUDCompass reads its heading out of a Material Parameter Collection, so the tank the local
	// player is crewing pushes two headings into it every tick: the HULL's for the Driver's view and
	// the TURRET's for the Gunner's sight. Only that one tank writes, so one shared collection is
	// safe for the same reason one shared render target per station is (see above).
	//
	// The collection is Blueprint data (RULE 2) - leave it empty to switch the compasses off.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Crew View|Compass")
	TObjectPtr<class UMaterialParameterCollection> CompassParameterCollection;

	// Scalar in CompassParameterCollection that receives GetHullCompassHeading().
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Crew View|Compass")
	FName HullHeadingParameterName = TEXT("HullHeading");

	// Scalar in CompassParameterCollection that receives GetTurretCompassHeading().
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Crew View|Compass")
	FName TurretHeadingParameterName = TEXT("TurretHeading");

	// Compass heading of the hull in degrees, 0..360. 0 = North = world +X, 90 = East = world +Y.
	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Crew View|Compass")
	float GetHullCompassHeading() const;

	// Compass heading the turret faces in degrees, 0..360: hull yaw plus the ACHIEVED turret
	// traverse (TurretsRot[0], what the barrel is drawn from - see GetMainGunAimRotation).
	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Crew View|Compass")
	float GetTurretCompassHeading() const;

	// Strip the effects a periscope image does not need. Off renders the station view with the same
	// settings as the main view, which looks marginally better and costs a great deal more.
	//
	// Eye adaptation is in the list for a second reason beyond cost: with it on, the sight
	// re-exposes as the gun traverses across bright and dark parts of the world, so the image
	// visibly pumps while the player is trying to aim through it.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Crew View")
	bool bApplyCrewViewPerformanceDefaults = true;

	// Draw distance for station views, in cm. -1 uses the world's. A periscope looking at nearby
	// terrain does not need the far LODs the main view draws.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Crew View")
	float CrewViewMaxDrawDistance = -1.f;

	// How often the local crew role is re-checked. Crew assignments change on the order of seconds,
	// so polling this every frame on every tank would cost more than it is worth.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Crew View", meta = (ClampMin = "0.05"))
	float CrewViewRoleRefreshSeconds = 0.25f;

	// --- Vision modes (day / night vision / thermal) ----------------------------------------------
	//
	// A viewing filter on the LOCAL crew member's station capture, nothing more. It changes post
	// processing on one SceneCaptureComponent2D on one machine, so it is deliberately NOT replicated
	// and deliberately NOT server-validated: switching to thermal reveals nothing the player's own
	// periscope was not already rendering.
	//
	// Two ways to author a mode, and they are not alternatives to each other:
	//   * leave VisionModeMaterials empty and the built-in colour grading below is used. Works with
	//     no assets at all, which is why it exists - a mode that needs a material nobody has authored
	//     yet is a black screen.
	//   * assign a post-process material for a mode and it is blended over the top instead. That is
	//     the route to a real thermal ramp (inverted luminance through a gradient), which colour
	//     grading alone cannot express.
	UFUNCTION(BlueprintCallable, Category = "Tank Simulation|Crew View")
	void SetCrewViewVisionMode(ETSVisionMode NewMode);

	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Crew View")
	ETSVisionMode GetCrewViewVisionMode() const { return CrewViewVisionMode; }

	// Normal -> NightVision -> Thermal -> Normal. Returns the mode now in effect.
	UFUNCTION(BlueprintCallable, Category = "Tank Simulation|Crew View")
	ETSVisionMode CycleCrewViewVisionMode();

	// --- Commander view filter (M_Commander_View) --------------------------------------------------
	//
	// The Commander's periscope is a mesh (CommanderView) wearing M_Commander_View. Its filter lives IN
	// the material: a scalar parameter (VisionMode: 0 day, 1 night vision, 2 heatmap) drives a Custom
	// node. This sets that parameter on a dynamic instance of every material slot of the component.
	// Local only, like SetCrewViewVisionMode - it changes one mesh on one machine.
	UFUNCTION(BlueprintCallable, Category = "Tank Simulation|Crew View")
	void SetCommanderViewVisionMode(ETSVisionMode NewMode);

	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Crew View")
	ETSVisionMode GetCommanderViewVisionMode() const { return CommanderViewVisionMode; }

	// Name of the mesh component showing the Commander's view. Blueprint data (RULE 8).
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Crew View")
	FName CommanderViewComponentName = TEXT("CommanderView");

	// The scalar parameter in the view material that selects the filter.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Crew View")
	FName CommanderViewVisionParameter = TEXT("VisionMode");

	// --- Commander view rotation (CommanderCameraSocket) -------------------------------------------
	//
	// The Commander's periscope camera is CommanderSceneCaptureComponent (-> RT_Commander ->
	// M_Commander_View), parented in the tank Blueprint to a scene component named
	// CommanderCameraSocket. Turning the view turns THAT socket about its parent's vertical axis, so
	// the capture rides it and where it sits stays Blueprint data (RULE 8).
	//
	// Local only, like the vision filters: the capture renders only on the Commander's own machine
	// and nothing visible hangs off the socket, so replicating it would buy nothing.

	// Adds DeltaYawDegrees (positive = right) to the Commander view's yaw, clamped by
	// CommanderViewYawLimit when that is non-zero.
	UFUNCTION(BlueprintCallable, Category = "Tank Simulation|Crew View|Commander")
	void AddCommanderViewYaw(float DeltaYawDegrees);

	// Sets the yaw outright, relative to the socket's authored rotation.
	UFUNCTION(BlueprintCallable, Category = "Tank Simulation|Crew View|Commander")
	void SetCommanderViewYaw(float YawDegrees);

	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Crew View|Commander")
	float GetCommanderViewYaw() const { return CommanderViewYaw; }

	// Compass heading the Commander's camera faces, 0..360. Falls back to the turret heading when the
	// tank has no CommanderCameraSocket.
	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Crew View|Compass")
	float GetCommanderViewCompassHeading() const;

	// Name of the scene component the Commander's capture is parented to. Blueprint data (RULE 8).
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Crew View|Commander")
	FName CommanderCameraSocketName = TEXT("CommanderCameraSocket");

	// How far the view may turn either side of its authored direction, in degrees. 0 = no limit (a
	// full 360 cupola).
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Crew View|Commander", meta = (ClampMin = "0.0", ClampMax = "180.0"))
	float CommanderViewYawLimit = 0.f;

	// Scalar in CompassParameterCollection that receives GetCommanderViewCompassHeading(), read by
	// M_Commander_View's compass so it turns with the Commander's view rather than the turret.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Crew View|Compass")
	FName CommanderHeadingParameterName = TEXT("CommanderHeading");

	// --- Driver view filter (M_Driver_View) --------------------------------------------------------
	//
	// Same contract as the Commander's: the Driver's screen is a mesh (DriverScreen) wearing
	// M_Driver_View, whose VisionMode scalar (0 day, 1 night vision, 2 heatmap) drives the filter. The
	// parameter name is shared with the Commander's (CommanderViewVisionParameter). Local only.
	UFUNCTION(BlueprintCallable, Category = "Tank Simulation|Crew View")
	void SetDriverViewVisionMode(ETSVisionMode NewMode);

	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Crew View")
	ETSVisionMode GetDriverViewVisionMode() const { return DriverViewVisionMode; }

	// Name of the mesh component showing the Driver's view. Blueprint data (RULE 8).
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Crew View")
	FName DriverViewComponentName = TEXT("DriverScreen");

	// The render target the given station draws into, or null when that station has no capture or
	// the capture has no TextureTarget assigned. A widget showing a periscope feed asks for this
	// rather than hard-referencing RT_Gunner, so per-tank overrides work.
	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Crew View")
	class UTextureRenderTarget2D* GetCrewViewRenderTarget(ETSCrewRole InCrewRole) const;

	// Optional per-mode post-process material. Blueprint data (RULE 8) - no constructor load
	// (RULE 2). A row left unset falls back to the built-in grading.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Crew View")
	TMap<ETSVisionMode, TObjectPtr<class UMaterialInterface>> VisionModeMaterials;

	// Brightness multiplier for the built-in night vision look. This is a COLOUR GAIN, not an
	// exposure bias, on purpose: ConfigureCrewViewCapture turns the EyeAdaptation show flag off, so
	// an exposure bias would have nothing to bias.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Crew View", meta = (ClampMin = "1.0"))
	float NightVisionGain = 5.f;

	// The phosphor tint night vision is graded towards.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Crew View")
	FLinearColor NightVisionTint = FLinearColor(0.14f, 1.f, 0.32f, 1.f);

	// Contrast of the built-in white-hot thermal look. 1 is neutral; the point of thermal is that it
	// is not.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Crew View", meta = (ClampMin = "0.1"))
	float ThermalContrast = 2.f;

	// Silences every station capture on this tank. Called once, on every machine, so that a view
	// only ever renders because the code below deliberately turned it on.
	void InitialiseCrewViewCaptures();

	// Picks the capture matching the local crew seat and drives it. Runs from Tick, AFTER the
	// Blueprint's Event Tick has written TurretsRot - so a sight riding the turret captures this
	// frame's gun angle rather than last frame's, the same ordering SyncInteriorMeshTickToPawn
	// fixes for the interior mesh.
	void UpdateCrewViewCapture(float InDeltaSeconds);

	// Applied once, when a capture is first switched on for a station.
	void ConfigureCrewViewCapture(class USceneCaptureComponent2D* Capture) const;

	// Hides THIS tank - the actor and everything attached to it (weapon actors, seated crew pawns) -
	// from one station capture, so a periscope sees other tanks but never its own hull. By actor
	// instance, not by mesh: every other tank sharing this mesh stays visible. Re-run each time the
	// capture is switched on, so whatever attached since is included.
	void HideOwnTankFromCapture(ETSCrewRole InCrewRole, class USceneCaptureComponent2D* Capture);

	// The actors HideOwnTankFromCapture added per station, so a refresh removes exactly those and
	// leaves anything else in HiddenActors alone. Weak: a crew pawn may be destroyed meanwhile.
	TMap<ETSCrewRole, TArray<TWeakObjectPtr<AActor>>> SelfHiddenCaptureActors;

	// One trigger pull: how long StartShooting stays held for a main-cannon shot.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Weapons", meta = (ClampMin = "0.01"))
	float MainCannonTriggerHoldSeconds = 0.15f;

	// Hold-to-fire release delay for the machine gun. ServerFireMachineGun arrives once per frame
	// while the key is held, so the gun keeps firing until requests stop arriving for this long.
	// Must comfortably exceed one frame, or the gun stutters on a hitch or a dropped packet
	// (ServerFireMachineGun is Unreliable).
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Weapons", meta = (ClampMin = "0.05"))
	float MachineGunReleaseDelaySeconds = 0.25f;

	// --- Team alert: the host's Danger / No Danger switch (prototype) ----------------------------
	// The host sets a TEAM's alert level from the lobby console (ATSTankPlayerController::
	// ServerHostSetTeamAlertState). ATSGameState stores it per team and pushes it here, onto that
	// team's tank, which replicates it to every machine. Each machine then runs the lights itself -
	// the spin is cosmetic, so it is never replicated frame by frame.
	//
	// What "in danger" looks like is Blueprint data (RULE 8): the warning lights are ordinary light
	// components on the tank Blueprint, found here by NAME. A tank without them simply shows nothing,
	// and says so in the log the first time it is put in danger.

	// Server only. Called by ATSGameState::SetTeamAlertState - go through that, not this, or the
	// lobby console and the tank will disagree about the team's state.
	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category = "Tank Simulation|Team Alert")
	void SetTeamAlertState(ETSTeamAlertState NewState);

	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Team Alert")
	ETSTeamAlertState GetTeamAlertState() const { return TeamAlertState; }

	// Fires on every machine whenever the alert level changes, after the lights have been switched.
	// For Blueprint extras on top (a siren sound, an emissive beacon material).
	UFUNCTION(BlueprintImplementableEvent, Category = "Tank Simulation|Team Alert")
	void BP_OnTeamAlertStateChanged(ETSTeamAlertState NewState);

	// Light components (by component name) that switch on and spin while the team is in danger.
	// The VK1602 Blueprint's two spotlights are literally named with a space: "Warning Light" and
	// "Warning Light1".
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Team Alert")
	TArray<FName> WarningLightComponentNames = { TEXT("Warning Light"), TEXT("Warning Light1") };

	// Siren spin, about the light's parent Z axis. Negative spins the other way.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Team Alert", meta = (Units = "DegreesPerSecond"))
	float WarningLightRotationSpeed = 360.f;

	// On (default): clearing the danger switches the lights off and returns them to their authored
	// rotation, i.e. back to exactly how the tank spawned. Off: they stay lit and just stop spinning
	// where they are.
	UPROPERTY(EditDefaultsOnly, Category = "Tank Simulation|Team Alert")
	bool bTurnWarningLightsOffWhenClear = true;

protected:
	UPROPERTY(ReplicatedUsing = OnRep_TeamAlertState, BlueprintReadOnly, Category = "Tank Simulation|Team Alert")
	ETSTeamAlertState TeamAlertState = ETSTeamAlertState::NoDanger;

	UFUNCTION()
	void OnRep_TeamAlertState();

public:
	// ---------------------------------------------------------------------
	// Wreck state for LATE JOINERS. The Blueprint destroys a tank with the MC_Explode multicast, and a
	// multicast reaches only the clients connected at that moment, so a player joining afterwards saw
	// every earlier wreck as a live tank. bWrecked is the replicated STATE; the Blueprint keeps the
	// visuals: its ReceiveApplyWreckState event holds the lasting part (Destroyed, wreck mesh, flames,
	// hidden lights...) and MC_Explode calls it after the one-shot explosion and sounds.
	// ---------------------------------------------------------------------

	// Server only. Call where the Blueprint sets Destroyed on a kill (Event AnyDamage).
	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category = "Tank Simulation|Damage")
	void MarkWrecked();

	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Damage")
	bool IsWrecked() const { return bWrecked; }

	// The lasting wreck state, implemented in the master Blueprint. Called by MC_Explode on every machine
	// connected at the kill, and from OnRep_Wrecked on a machine that missed it. Must be idempotent and
	// must hold NO one-shot effects (no explosion, no impact sound) - a late joiner would replay them.
	UFUNCTION(BlueprintImplementableEvent, BlueprintCallable, Category = "Tank Simulation|Damage")
	void ReceiveApplyWreckState();

protected:
	UPROPERTY(ReplicatedUsing = OnRep_Wrecked, BlueprintReadOnly, Category = "Tank Simulation|Damage")
	bool bWrecked = false;

	UFUNCTION()
	void OnRep_Wrecked();

public:

private:
	double LastInteriorLogTime = 0.0;
	float DisplayThrottle = 0.f;

	// Server: samples the engine. Every machine: moves the needles.
	void UpdateInteriorGauges(float DeltaTime);

	void FindInteriorLamps();
	void UpdateInteriorLamps();

	// Follows the console variable TSHeadlightShadows (off in VR, see [TankSim.VRGraphics]).
	void UpdateHeadlightShadows();
	bool bHeadlightShadowsShown = true;

	// bDriverCabinIsClosed: switches the sky effects of the player's own view, and back again on leaving the seat.
	void UpdateClosedCabinView();
	void SetSkyHiddenFromPlayer(bool bHide);
	bool bSkyHiddenFromPlayer = false;

	UPROPERTY(Transient)
	TMap<TObjectPtr<class UPrimitiveComponent>, ETSInteriorLamp> InteriorLamps;

	// What the lamp components show now; -1 = nothing sent yet.
	int32 ShownInteriorLamps = -1;

	UPROPERTY(Replicated)
	uint16 RepInteriorLamps = 0;

	// Share of the throttle a held turn allows: the outer track is at the engine's limit. Set by UpdateTrackedSteering.
	float TrackedThrottleCap = 1.f;

	bool bTrackedTurnActive = false;
	bool bGradualBrakeActive = false;
	float TrackedYawIntegral = 0.f;
	// Yaw rate the hull is being held to right now (rad/s); follows the steering at TurnBuildUpRate.
	float TrackedYawTarget = 0.f;


	// Set by the first real aim point, see UpdateUnmannedAim.
	bool bHasBeenAimed = false;

	// Engine RPM / 10 in one byte, and the current gear. Written by the server only.
	UPROPERTY(Replicated)
	uint8 RepEngineRPMTens = 0;

	UPROPERTY(Replicated)
	int8 RepEngineGear = 0;

	// Smoothed needle angles, parallel to InteriorGauges.
	TArray<float> DisplayGaugeAngles;
	float DisplayBrake = 0.f;
	float DisplaySteering = 0.f;
	float DisplayLeftLever = 0.f;
	float DisplayRightLever = 0.f;

	// See SetLocalLeverPullOverride.
	bool bLocalLeverOverride = false;
	float LocalLeftLeverPull = 0.f;
	float LocalRightLeverPull = 0.f;


	FTimerHandle WeaponStopTimerHandle;
	bool bWeaponFiring = false;
	void ReleaseWeaponTrigger();

	// Team alert lights - see WarningLightComponentNames. Resolved lazily, because on a client the
	// first OnRep can arrive before BeginPlay.
	UPROPERTY(Transient)
	TArray<TObjectPtr<ULightComponent>> ResolvedWarningLights;

	// Each light's authored relative rotation, parallel to ResolvedWarningLights. The spin is applied
	// on top of this, so the authored tilt of the beam is kept while it turns.
	TArray<FQuat> WarningLightRestRotations;

	bool bWarningLightsResolved = false;
	bool bWarnedMissingWarningLights = false;
	float WarningLightSpinDegrees = 0.f;

	void ResolveWarningLights();
	void ApplyTeamAlertState();
	void UpdateWarningLights(float InDeltaSeconds);
	void SetWarningLightSpin(float Degrees);

	// CommanderCameraSocket, resolved at BeginPlay, and its authored relative rotation - the yaw is
	// applied on top of it so a designer's tilt on the socket is kept.
	UPROPERTY(Transient)
	TObjectPtr<USceneComponent> CommanderCameraSocket;

	FQuat CommanderCameraSocketRestRotation = FQuat::Identity;
	float CommanderViewYaw = 0.f;
	bool bWarnedCommanderHeadingParameterMissing = false;

	void ResolveCommanderCameraSocket();

	// Resolved once at BeginPlay from CrewViewCaptureComponents - the name lookup is not worth
	// repeating every frame.
	UPROPERTY(Transient)
	TMap<ETSCrewRole, TObjectPtr<class USceneCaptureComponent2D>> ResolvedCrewViewCaptures;

	// The one capture currently allowed to render, and the seat it belongs to. Null and None on a
	// dedicated server, on every remote copy of this tank, and on a machine whose player is crewing
	// a different tank - which is most of them.
	UPROPERTY(Transient)
	TObjectPtr<class USceneCaptureComponent2D> ActiveCrewViewCapture;

	ETSCrewRole ActiveCrewViewRole = ETSCrewRole::None;

	// Local-only viewing filter. See SetCrewViewVisionMode.
	ETSVisionMode CrewViewVisionMode = ETSVisionMode::Normal;

	ETSVisionMode CommanderViewVisionMode = ETSVisionMode::Normal;

	ETSVisionMode DriverViewVisionMode = ETSVisionMode::Normal;

	// Sets the vision parameter on every material slot of the named view mesh. Shared by the
	// Commander and Driver setters; Caller only labels the log lines.
	void ApplyViewMeshVisionMode(FName ComponentName, ETSVisionMode NewMode, const TCHAR* Caller);

	// What the Blueprint authored on each station capture, snapshotted the first time that station
	// is configured. Switching back to Normal restores THIS rather than an engine default, so a
	// designer's own grading on a periscope is not quietly thrown away by using the mode switch.
	UPROPERTY(Transient)
	TMap<ETSCrewRole, FPostProcessSettings> AuthoredCrewViewPostProcess;

	// Re-applies CrewViewVisionMode to whichever capture is currently live. Safe to call when none
	// is - it does nothing.
	void ApplyVisionModeToActiveCapture();

	float CrewViewCaptureAccumulator = 0.f;
	float CrewViewRoleRefreshAccumulator = 0.f;

	// Writes both compass headings into CompassParameterCollection when the local player crews this
	// tank. Runs after Super::Tick, so the turret heading is this frame's.
	void UpdateCompassHeadings();

	// One warning each per tank, not one per frame.
	bool bWarnedCompassCollectionMissing = false;
	bool bWarnedCompassParameterMissing = false;

public:
	virtual void BP_UpdateCommanderIntel_Implementation(const FTSCommanderIntel& Intel) override;
};
