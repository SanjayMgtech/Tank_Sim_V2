// The instructor's ENVIRONMENT panel (dock key 4, right side, under COMMAND NET): time of day, weather and
// every exposed Ultra Dynamic Sky / Weather variable, changed live for the whole match.
//
//   ENVIRONMENT                              [LIVE]
//   Partly Cloudy · 14:30
//   TIME OF DAY  [=========o--------]  14:30
//   WEATHER      [ PARTLY CLOUDY  v ]
//   TRANSITION   [===o--------------]  10 s
//   ADVANCED     [ SKY / BASIC CONTROLS v ]  [ search... ]
//     CLOUD COVERAGE   [====o-----] 3.8
//     ...
//
// Layout and look: WBP_HostEnvironmentPanel (every component below is BindWidget). Rows are
// WBP_EnvironmentPropertyRow (RowClass). C++ fills them from the catalog and sends edits to the server
// through ATSTankPlayerController's host-checked RPCs; UTSEnvironmentComponent applies them everywhere.
#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "Environment/TSEnvironmentCatalog.h"
#include "TSEnvironmentPanelWidget.generated.h"

class UEditableTextBox;
class UPanelWidget;
class USlider;
class UTextBlock;
class UTSConsoleDropdown;
class UTSEnvironmentComponent;
class UTSEnvironmentPropertyRow;

UCLASS()
class UTSEnvironmentPanelWidget : public UUserWidget
{
	GENERATED_BODY()

public:
	// --- For the host dock (UTSHostDockWidget) ---------------------------------------------------
	UWidget* GetDrawerContent() const;
	FString GetHoveredHint() const;
	bool IsDropdownRecentlyOpen() const;
	// Short status for the dock button: "14:30" or "NO SKY".
	FString GetDockStat() const;

	// Called by a row. bFinal = the operator let go / committed; otherwise sends are rate limited.
	void SubmitValue(const FTSEnvPropertyEntry& Entry, const FString& Value, bool bFinal);

	// The row Widget Blueprint (WBP_EnvironmentPropertyRow).
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Environment")
	TSubclassOf<UTSEnvironmentPropertyRow> RowClass;

	// Longest weather transition the TRANSITION slider offers, in seconds.
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Environment", meta = (ClampMin = "1.0"))
	float MaxTransitionSeconds = 120.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Environment", meta = (ClampMin = "0.0"))
	float DefaultTransitionSeconds = 10.f;

	// While a slider is dragged, values go to the server at most this often.
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Environment", meta = (ClampMin = "0.02"))
	float SendInterval = 0.1f;

	// A search shows at most this many matches.
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Environment", meta = (ClampMin = "1"))
	int32 MaxSearchResults = 60;

protected:
	virtual void NativePreConstruct() override;
	virtual void NativeConstruct() override;
	virtual void NativeTick(const FGeometry& MyGeometry, float InDeltaTime) override;

	// What the dock slides in and out: the visible panel, not the full-screen widget.
	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UWidget> DrawerRoot;

	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UTextBlock> StatusText;

	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UTextBlock> SubtitleText;

	UPROPERTY(meta = (BindWidget))
	TObjectPtr<USlider> TimeSlider;

	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UTextBlock> TimeText;

	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UTSConsoleDropdown> WeatherDropdown;

	UPROPERTY(meta = (BindWidget))
	TObjectPtr<USlider> TransitionSlider;

	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UTextBlock> TransitionText;

	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UTSConsoleDropdown> CategoryDropdown;

	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UEditableTextBox> SearchBox;

	// Holds the rows (a ScrollBox in the Widget Blueprint).
	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UPanelWidget> PropertyList;

	// "No Ultra Dynamic Sky in this map" and similar. Optional.
	UPROPERTY(meta = (BindWidgetOptional))
	TObjectPtr<UTextBlock> EmptyText;

private:
	struct FCategoryKey
	{
		ETSEnvTarget Target;
		FString Category;
	};

	UFUNCTION() void OnTimeChanged(float Value);
	UFUNCTION() void OnTimeCaptureEnd();
	UFUNCTION() void OnTransitionChanged(float Value);
	UFUNCTION() void OnWeatherChanged(FString SelectedItem, ESelectInfo::Type SelectionType);
	UFUNCTION() void OnCategoryChanged(FString SelectedItem, ESelectInfo::Type SelectionType);
	UFUNCTION() void OnSearchChanged(const FText& Text);

	void BuildFromCatalog();
	void RebuildRows();
	void RefreshValues();
	void SendValue(ETSEnvTarget Target, FName Property, const FString& Value);
	void FlushPending(bool bAll);
	UTSEnvironmentComponent* GetEnvironment() const;
	static FString FormatTimeOfDay(double TimeOfDay);
	static FString PresetLabel(const FString& AssetName);

	UPROPERTY(Transient)
	TArray<TObjectPtr<UTSEnvironmentPropertyRow>> Rows;

	UPROPERTY(Transient)
	TObjectPtr<const UTSEnvironmentCatalog> BuiltCatalog;

	TArray<FCategoryKey> Categories;
	TArray<TSoftObjectPtr<UObject>> WeatherOptions;	// matches WeatherDropdown's options; the last is RANDOM
	int32 CurrentCategory = 0;
	FString SearchText;

	struct FPendingSend
	{
		ETSEnvTarget Target;
		FName Property;
		FString Value;
		double LastSent = 0.0;
		bool bDirty = false;
	};
	TMap<FString, FPendingSend> Pending;

	bool bTimeHeld = false;
	bool bSettingControls = false;
	float RefreshTimer = 0.f;
	double LastDropdownOpenTime = -1.0;

	// What the fixed controls do, for the dock's hint line.
	UPROPERTY(Transient) TMap<TObjectPtr<UWidget>, FString> Hints;
};
