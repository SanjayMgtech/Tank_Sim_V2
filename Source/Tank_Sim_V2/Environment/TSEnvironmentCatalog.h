// What the instructor's ENVIRONMENT panel offers: which Ultra Dynamic Sky / Weather variables, grouped how,
// with what ranges, plus the weather presets and the names of the UDS functions that make a change visible.
//
// It is DATA (a Data Asset, DA_EnvironmentCatalog), not code, for two reasons:
//   * a packaged build has no property metadata - no categories, no UIMin/UIMax, no tooltips - so they
//     must be captured in the editor and stored;
//   * a designer can delete, reorder or re-range entries without touching C++.
//
// Fill it with the "Rebuild From Ultra Dynamic Sky" button on the asset (editor only). It reflects every
// instance-editable variable of SkyClass and WeatherClass, so a UDS update is one click away.
#pragma once

#include "CoreMinimal.h"
#include "Engine/DataAsset.h"
#include "TSEnvironmentCatalog.generated.h"

UENUM(BlueprintType)
enum class ETSEnvTarget : uint8
{
	Sky,		// Ultra Dynamic Sky
	Weather,	// Ultra Dynamic Weather
};

UENUM(BlueprintType)
enum class ETSEnvValueKind : uint8
{
	Bool,
	Float,
	Int,
	Enum,
	Color,
	Text,	// anything else that round-trips as text (vectors, rotators, names, strings)
};

USTRUCT(BlueprintType)
struct FTSEnvPropertyEntry
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Entry")
	ETSEnvTarget Target = ETSEnvTarget::Sky;

	// The variable's real name on the actor (UDS names contain spaces: "Cloud Coverage").
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Entry")
	FName PropertyName;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Entry")
	FString DisplayName;

	// Cleaned UDS category, e.g. "Volumetric Clouds" or "Volumetric Clouds / Second Cloud Layer".
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Entry")
	FString Category;

	// Shown in the dock's hint line while the row is hovered.
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Entry")
	FString Tooltip;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Entry")
	ETSEnvValueKind Kind = ETSEnvValueKind::Float;

	// Numbers with a range get a slider; without one, a number box.
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Entry")
	bool bHasRange = false;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Entry")
	float Min = 0.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Entry")
	float Max = 1.f;

	// Enum options: the text the property imports/exports, and what the dropdown shows.
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Entry")
	TArray<FString> EnumNames;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Entry")
	TArray<FString> EnumDisplayNames;

	// Optional UDS function that applies this value properly at runtime (it takes the value as its
	// one input), used INSTEAD of writing the variable: "Set Cloud Coverage", "Change Sky Mode at Runtime".
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Entry")
	FName SetterFunction;

	// Optional no-input function called after the variable is written, so UDS pushes the change to
	// its lights / materials: "Static Properties - Sun". None = the catalog's fallback refresh.
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Entry")
	FName RefreshFunction;
};

UCLASS(BlueprintType)
class UTSEnvironmentCatalog : public UDataAsset
{
	GENERATED_BODY()

public:
	// The Ultra Dynamic Sky / Weather Blueprint classes. Found in the level by class.
	UPROPERTY(EditAnywhere, Category = "Classes")
	TSoftClassPtr<AActor> SkyClass;

	UPROPERTY(EditAnywhere, Category = "Classes")
	TSoftClassPtr<AActor> WeatherClass;

	// The sky variable the panel's TIME slider drives (0-2400, 1200 = noon).
	UPROPERTY(EditAnywhere, Category = "Time")
	FName TimeOfDayProperty = TEXT("Time of Day");

	// UDW's weather preset variable, read to show the current weather.
	UPROPERTY(EditAnywhere, Category = "Weather")
	FName WeatherPresetProperty = TEXT("Weather");

	// UDW event: (preset, transition seconds). A server event in UDW, which replicates the result itself.
	UPROPERTY(EditAnywhere, Category = "Weather")
	FName ChangeWeatherFunction = TEXT("Change Weather");

	// UDW event that hands the weather back to Random Weather Variation.
	UPROPERTY(EditAnywhere, Category = "Weather")
	FName RandomWeatherFunction = TEXT("Change to Random Weather Variation");

	// What the WEATHER dropdown offers, in order.
	UPROPERTY(EditAnywhere, Category = "Weather")
	TArray<TSoftObjectPtr<UObject>> WeatherPresets;

	// Called after any variable change on that actor (after the entry's own refresh).
	UPROPERTY(EditAnywhere, Category = "Refresh")
	TArray<FName> SkyAfterChangeFunctions = { TEXT("Update Active Variables") };

	UPROPERTY(EditAnywhere, Category = "Refresh")
	TArray<FName> WeatherAfterChangeFunctions;

	// Used when an entry has no RefreshFunction of its own.
	UPROPERTY(EditAnywhere, Category = "Refresh")
	FName SkyFallbackRefresh = TEXT("Update Static Variables");

	UPROPERTY(EditAnywhere, Category = "Refresh")
	FName WeatherFallbackRefresh = TEXT("Update Static Variables");

	// Rebuild skips categories containing any of these (case-insensitive).
	UPROPERTY(EditAnywhere, Category = "Rebuild")
	TArray<FString> ExcludedCategoryWords = { TEXT("Hidden"), TEXT("Editor"), TEXT("Cinematics"), TEXT("Path Tracer"), TEXT("Mobile"),
		TEXT("Event Dispatch"), TEXT("Weather Mask"), TEXT("Override Volume"), TEXT("Occlusion Volume") };

	// Variables whose runtime setter is not simply "Set <name>".
	UPROPERTY(EditAnywhere, Category = "Rebuild")
	TMap<FName, FName> SetterOverrides = { { TEXT("Sky Mode"), TEXT("Change Sky Mode at Runtime") } };

	// Variables that need a lighter (or different) refresh than their group's. Time of Day is dragged
	// live, so it must not run the full static update on every step.
	UPROPERTY(EditAnywhere, Category = "Rebuild")
	TMap<FName, FName> RefreshOverrides = { { TEXT("Time of Day"), TEXT("Update Active Variables") } };

	UPROPERTY(EditAnywhere, Category = "Entries")
	TArray<FTSEnvPropertyEntry> Entries;

	// Categories in first-seen order.
	TArray<FString> GetCategories() const;

	const FTSEnvPropertyEntry* FindEntry(ETSEnvTarget Target, FName PropertyName) const;

	TSoftClassPtr<AActor> GetTargetClass(ETSEnvTarget Target) const { return Target == ETSEnvTarget::Sky ? SkyClass : WeatherClass; }

	// "𝙲𝟷  ·  Volumetric Clouds|Second Cloud Layer" -> "Volumetric Clouds / Second Cloud Layer".
	static FString CleanCategory(const FString& Raw);

#if WITH_EDITOR
	// Re-reads SkyClass / WeatherClass and replaces Entries and WeatherPresets.
	UFUNCTION(CallInEditor, Category = "Rebuild")
	void RebuildFromUltraDynamicSky();
#endif
};
