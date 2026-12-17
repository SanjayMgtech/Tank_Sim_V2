// The host's dock: one bar at the bottom centre that opens and closes the host panels, plus a single
// hint line above it. It exists to keep the battlefield clear.
//
//   [ * CREW  5/12 ]  [ * AI TROOPS  3 TANKS ]  [ * COMMAND NET  OFF ]  [ * ENVIRONMENT  14:30 ]  |  [ CLEAN HUD ]
//
//   - Each button slides its panel in or out from the screen edge (keys 1 / 2 / 3 / 4).
//   - ENVIRONMENT sits on the right under COMMAND NET, or at the top when COMMAND NET is closed.
//   - CLEAN HUD (H) slides every panel away and hides the AI map markers; pressing it again (or
//     opening any panel) brings back what was open.
//   - The hint line says what the hovered control does, else what to do next, else the shortcuts.
//     It replaces tooltips and the per-panel "hover for help" lines.
//   - AI TROOPS sits beside CREW ASSIGNMENT at the top. If the two do not fit side by side (a narrow
//     window), opening one slides the other away.
//
// Host only, flat screen only (a headset has its own world-space panels). The dock moves the panels'
// visible content (GetDrawerContent) and never the panel widgets themselves, so the AI tool keeps
// drawing its map overlay while its panel is closed.
//
// Looks like the CREW ASSIGNMENT console (docs/claude/ui-style.md). Built in C++, no asset.
#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "UI/TSRoleDebugRowWidget.h"
#include "TSHostDockWidget.generated.h"

class UBorder;
class UButton;
class UCanvasPanel;
class UTextBlock;

enum class ETSHostPanel : uint8
{
	Crew,
	AITroops,
	CommandNet,
	Environment,
	Count
};

UCLASS()
class UTSHostDockWidget : public UUserWidget
{
	GENERATED_BODY()

public:
	UTSHostDockWidget(const FObjectInitializer& ObjectInitializer);

	virtual void NativeTick(const FGeometry& MyGeometry, float InDeltaTime) override;
	virtual void NativeDestruct() override;

	void SetPanelOpen(ETSHostPanel Panel, bool bOpen);
	void TogglePanel(ETSHostPanel Panel);
	bool IsPanelOpen(ETSHostPanel Panel) const;
	void ToggleCleanHud();
	bool IsCleanHud() const { return bClean; }

	// The mouse is over the dock, an open panel or a dropdown list: a click there is not a map click.
	bool IsCursorOverUI() const;

	// Which panels are open when the dock first appears.
	UPROPERTY(EditAnywhere, Category = "Tank Simulation|Host Dock")
	bool bCrewOpenAtStart = true;

	UPROPERTY(EditAnywhere, Category = "Tank Simulation|Host Dock")
	bool bAITroopsOpenAtStart = false;

	UPROPERTY(EditAnywhere, Category = "Tank Simulation|Host Dock")
	bool bCommandNetOpenAtStart = true;

	UPROPERTY(EditAnywhere, Category = "Tank Simulation|Host Dock")
	bool bEnvironmentOpenAtStart = false;

	// Panels' margin from the screen edge, and the gap between the console and the AI panel.
	UPROPERTY(EditAnywhere, Category = "Tank Simulation|Host Dock")
	float EdgeMargin = 24.f;

	UPROPERTY(EditAnywhere, Category = "Tank Simulation|Host Dock")
	float PanelGap = 12.f;

	// How fast panels slide (higher = snappier).
	UPROPERTY(EditAnywhere, Category = "Tank Simulation|Host Dock", meta = (ClampMin = "1.0"))
	float SlideSpeed = 12.f;

protected:
	virtual TSharedRef<SWidget> RebuildWidget() override;

private:
	struct FDrawer
	{
		bool bOpen = true;
		bool bWasOpenBeforeClean = true;
		float Offset = 0.f;					// current slide, in slate units (negative = left)
		float OffsetY = 0.f;				// vertical push (ENVIRONMENT drops below COMMAND NET)
		FBox2D OpenRect = FBox2D(ForceInit);	// the content's rectangle when fully open, untranslated
		TWeakObjectPtr<UWidget> Content;
		ESlateVisibility OriginalVisibility = ESlateVisibility::SelfHitTestInvisible;
		bool bTouched = false;
	};

	UUserWidget* GetPanelWidget(ETSHostPanel Panel) const;
	UWidget* GetPanelContent(ETSHostPanel Panel) const;
	void TickDrawer(ETSHostPanel Panel, const FGeometry& MyGeometry, float InDeltaTime);
	void RestoreDrawer(ETSHostPanel Panel);
	bool LeftPanelsFit() const;
	void RefreshDock();
	FString BuildHint() const;

	UButton* MakeDockButton(const FString& Label, TObjectPtr<UBorder>& OutDot, TObjectPtr<UTextBlock>& OutStat, const FString& Hint);
	UTextBlock* MakeText(const FString& Text, int32 InFontSize, bool bBold, const FLinearColor& Colour, int32 LetterSpacing = 0);

	UFUNCTION() void OnCrewClicked();
	UFUNCTION() void OnAITroopsClicked();
	UFUNCTION() void OnCommandNetClicked();
	UFUNCTION() void OnEnvironmentClicked();
	UFUNCTION() void OnCleanClicked();

	FDrawer Drawers[static_cast<int32>(ETSHostPanel::Count)];
	bool bClean = false;
	bool bStartApplied = false;
	float ViewWidth = 0.f;
	float TimeSinceRefresh = 0.f;
	FTSLobbyConsoleStyle Style;

	// What each dock control does, for the hint line.
	UPROPERTY(Transient) TMap<TObjectPtr<UWidget>, FString> Hints;

	UPROPERTY(Transient) TObjectPtr<UCanvasPanel> Canvas;
	UPROPERTY(Transient) TObjectPtr<UButton> CrewButton;
	UPROPERTY(Transient) TObjectPtr<UButton> AITroopsButton;
	UPROPERTY(Transient) TObjectPtr<UButton> CommandNetButton;
	UPROPERTY(Transient) TObjectPtr<UButton> EnvironmentButton;
	UPROPERTY(Transient) TObjectPtr<UBorder> EnvironmentDot;
	UPROPERTY(Transient) TObjectPtr<UTextBlock> EnvironmentStat;
	UPROPERTY(Transient) TObjectPtr<UButton> CleanButton;
	UPROPERTY(Transient) TObjectPtr<UBorder> CrewDot;
	UPROPERTY(Transient) TObjectPtr<UBorder> AITroopsDot;
	UPROPERTY(Transient) TObjectPtr<UBorder> CommandNetDot;
	UPROPERTY(Transient) TObjectPtr<UTextBlock> CrewStat;
	UPROPERTY(Transient) TObjectPtr<UTextBlock> AITroopsStat;
	UPROPERTY(Transient) TObjectPtr<UTextBlock> CommandNetStat;
	UPROPERTY(Transient) TObjectPtr<UTextBlock> CleanText;
	UPROPERTY(Transient) TObjectPtr<UBorder> HintPill;
	UPROPERTY(Transient) TObjectPtr<UTextBlock> HintText;
	UPROPERTY(Transient) TObjectPtr<UWidget> DockBarColumn;
};
