# Crew input - role contexts, the 5.7 IMC trap, the Chaos input flag

Index: [README.md](README.md). VR bindings and OpenXR rules: [vr.md](../vr.md). Test runs: [testing.md](../testing.md).

## ⚠ UE 5.7: `UInputMappingContext::Mappings` is DEAD
```cpp
UE_DEPRECATED(5.7, "Use the DefaultKeyMappings struct instead.")
TArray<FEnhancedActionKeyMapping> Mappings;              // ignored at runtime
FInputMappingContextMappingData   DefaultKeyMappings;    // the ONLY one read
```
`PostLoad` migrates the old array once; an asset re-saved under 5.7 can keep a full `Mappings` array that does nothing,
with no warning. It had emptied `IMC_Shared`, stripped fire/MG/reload from `IMC_Gunner`, and lost `IMC_Driver`'s modifiers.
- `get_editor_property('mappings')` proves nothing - read `project_query export_asset_text`.
- WSAD on the Axis2D `IA_Drive` (`Input_Drive`: throttle = Y, steering = X) needs modifiers:
  `W` Swizzle YXZ · `S` Negate + Swizzle YXZ · `A` Negate · `D` none.
- A modifier must be **outered to the IMC** (`unreal.new_object(cls, outer=imc, ...)`); one made in `/Engine/Transient`
  saves as a reference and loads back null. Prove it with `EditorLoadingAndSavingUtils.reload_packages`.

## Role contexts reach every client
Apply the role IMC from `APawn::NotifyControllerChanged()` (called from `PossessedBy`, `OnRep_Controller` and `UnPossessed`)
and from `OnRep_PlayerState` - never `PossessedBy` alone, which is server-only. Unbind the old PlayerState first.

## Desktop gunner aim
The mouse is a look delta that turns a **seat-relative** view rotation the aim trace reads (relative, so it turns with the
hull). Skipped while head tracking is allowed. VR uses the sticks ([crew-stations.md](crew-stations.md)).

## `bRequiresControllerForInputs` must be FALSE on all seven tank Blueprints
`ChaosVehicleMovementComponent.cpp`: `bProcessLocally = bRequiresControllerForInputs ? (Controller && IsLocalController()) : true`.
Under the crew model nobody possesses the tank, so with the flag true the gearbox stays in neutral and the engine at
600 RPM idle while `GetThrottleInput()` happily reads 1.0 - silent, looks like success. **Children keep their own stored
value**, so set it on every tank BP (`set_component_property` works on children for an existing value).
Open question: with it false every machine simulates its own copy; watch for two writers fighting in listen-server runs.

## Test traps
- **Speed is not evidence on WarZone**: the spawn is on a slope and an idle tank rolls at ~100 cm/s. Assert gear and RPM.
- `pie_inject_input_action` starts at the action, so it proves nothing about key bindings.
- `ATSGameMode` once filled `DefaultTankClass` with `FClassFinder` (RULE 2). Removed - the class is Blueprint data and
  `GetTankClassForTeam` logs an error when unset. `/Game/TankSimulation/Core/BP_TSGameMode` is a stale duplicate that would.
- Baseline: `BP_SetDriveInput(1,0)` on a spawned VK1602 -> 500 cm/s; seats resolve; components `TankCrew`, `TankControl`,
  `TankWeaponSystem`, `TankCommander` present.
