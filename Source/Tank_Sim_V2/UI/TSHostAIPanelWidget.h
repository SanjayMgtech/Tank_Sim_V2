// The instructor's AI troop tool: place, route, inspect and remove AI tank troops from the host
// free camera.
//
//   1. Pick the troop in the panel: tank, count, side (OPFOR or a team's friends), skill, formation.
//   2. PLACE TROOP, then click the ground where the troop starts. Its sight and fire ranges are drawn
//      under the cursor before the click, so the instructor sees how far it will see.
//   3. Click more ground points for a patrol route (optional). The troop drives Start -> 1 -> 2 ...
//      and back to Start, LOOPING until it detects an enemy; after a fight it returns to the loop.
//      Right click undoes a point.
//   4. SPAWN (or Enter) sends it to the server. Esc cancels.
//   Every AI troop in play is labelled over the world (side, tank, skill, what it is doing) with its
//   route and its sight / fire rings. Click a troop to select it: change its skill or remove it.
//   CLEAR ALL AI deletes every AI tank.
//
// Clicks are world clicks: the panel itself is hit-testable only on its own buttons, so a click on
// the map falls through to ATSTankPlayerController, which traces it and hands the point back here
// (HandleWorldClick). With the cursor hidden (console not focused, F1) the click aims at the centre
// of the view instead, so the instructor can also place by flying and looking.
//
// Troop state is read straight off the AI components, which exist only on the server - the instructor
// is always the listen server's local player (ATSGameMode::ShouldDesignateAsHost), so that holds.
// Desktop only: the instructor view is never used in VR.
//
// Built entirely in C++ like the rest of this project's UI - no WBP asset required. It follows the house
// look (docs/claude/ui-style.md): the CREW ASSIGNMENT console's FTSLobbyConsoleStyle, read live.
#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "Styling/SlateBrush.h"
#include "Tank/TSAITankSpawner.h"
#include "UI/TSRoleDebugRowWidget.h"
#include "TSHostAIPanelWidget.generated.h"

class UBorder;
class UButton;
class UCanvasPanelSlot;
class UComboBoxString;
class UTextBlock;
class UHorizontalBox;
class UVerticalBox;

UENUM()
enum class ETSHostAIToolMode : uint8
{
	Idle,			// world clicks select a troop
	PlaceStart,		// next world click = the troop's start point
	AddRoute		// world clicks add route points
};

// Which troops get their sight / fire rings drawn.
UENUM()
enum class ETSHostAIRangeDisplay : uint8
{
	All,
	Selected,
	Off
};

// One AI troop as the overlay draws it, rebuilt every tick from the live AI components.
struct FTSHostAITroopView
{
	TWeakObjectPtr<APawn> Leader;
	TArray<TWeakObjectPtr<APawn>> MemberPawns;
	TArray<FVector> Members;
	TArray<bool> MemberDead;
	TArray<FVector> Route;
	FString TankLabel;
	ETSTeamId Team = ETSTeamId::None;
	ETSAIDifficulty Skill = ETSAIDifficulty::Adaptive;
	ETSAIState State = ETSAIState::Idle;
	float DetectionRange = 0.f;
	float EngageRange = 0.f;
	int32 Alive = 0;
};

UCLASS()
class UTSHostAIPanelWidget : public UUserWidget
{
	GENERATED_BODY()

public:
	UTSHostAIPanelWidget(const FObjectInitializer& ObjectInitializer);

	virtual void NativeTick(const FGeometry& MyGeometry, float InDeltaTime) override;

	// Every world click means something: placing, or selecting a troop when idle.
	bool WantsWorldClick() const { return true; }

	// A world click the controller traced. bHit false = the click hit nothing (sky).
	void HandleWorldClick(const FVector& WorldPoint, bool bHit, AActor* HitActor = nullptr);

	// Right click: undo the last route point (or the start).
	void HandleUndo();
	// Enter: spawn the pending troop.
	void HandleConfirm();
	// Escape: cancel placing, else drop the selection.
	void HandleCancel();

	ETSHostAIToolMode GetMode() const { return Mode; }
	const FTSHostAITroopRequest& GetPendingRequest() const { return Pending; }
	bool HasPendingStart() const { return bHasStart; }
	APawn* GetSelectedTank() const { return SelectedTank.Get(); }

	// --- For the host dock (UTSHostDockWidget) ---------------------------------------------------
	// The visible panel, whose on-screen rectangle the dock slides.
	UWidget* GetDrawerContent() const;
	// Where the panel's left edge sits (it eases there): beside the console, or at the screen edge.
	void SetDockedLeft(float X);
	// What the hovered control does, for the dock's hint line; empty when nothing is hovered.
	FString GetHoveredHint() const;
	// What to do right now (placing steps), for the hint line; empty when idle.
	FString GetGuidance() const;
	// AI tanks alive on the map, for the dock's count.
	int32 GetAliveTankCount() const;
	// CLEAN HUD hides the troop labels, routes and rings too. The troop being placed stays drawn.
	void SetWorldOverlayVisible(bool bVisible) { bWorldOverlay = bVisible; }
	// A dropdown list is open, or closed a moment ago (the click that closed it must not reach the map).
	bool IsDropdownRecentlyOpen() const;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank Simulation|AI Tool", meta = (ClampMin = "6", ClampMax = "32"))
	int32 FontSize = 12;

	// Top edge, beside the lobby console (the dock sets the X); Y is the distance from the top.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank Simulation|AI Tool")
	FVector2D ScreenPosition = FVector2D(24.f, 24.f);

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank Simulation|AI Tool", meta = (ClampMin = "160.0"))
	float PanelWidth = 360.f;

	// Route points beyond this are refused - a longer list is a mistake, not a route.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank Simulation|AI Tool", meta = (ClampMin = "1", ClampMax = "32"))
	int32 MaxRoutePoints = 16;

	// A click this close to an AI tank selects its troop (cm).
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tank Simulation|AI Tool", meta = (ClampMin = "100.0"))
	float SelectRadius = 2500.f;

protected:
	virtual TSharedRef<SWidget> RebuildWidget() override;
	virtual int32 NativePaint(const FPaintArgs& Args, const FGeometry& AllottedGeometry, const FSlateRect& MyCullingRect,
		FSlateWindowElementList& OutDrawElements, int32 LayerId, const FWidgetStyle& InWidgetStyle, bool bParentEnabled) const override;

private:
	UTextBlock* MakeText(const FString& Text, int32 InFontSize, bool bBold, const FLinearColor& Colour, int32 LetterSpacing = 0);
	UButton* MakeButton(const FString& Label, UTextBlock*& OutText, const FString& Hint, const FLinearColor& Base);
	UComboBoxString* MakeDropdown(const TArray<FString>& Options, const FString& Hint);
	static void SelectQuietly(UComboBoxString* Combo, int32 Index);
	FLinearColor SideColour(ETSTeamId Team) const;
	void RefreshPanel();
	void RefreshTroops();
	void RefreshHover();
	void SetMode(ETSHostAIToolMode NewMode);
	void ClearPending();
	FString DescribeSettings() const;
	FString DescribeTroop(const FTSHostAITroopView& Troop) const;
	const FTSHostAITroopView* FindTroopOf(const APawn* Tank) const;
	APawn* FindAITankAt(const FVector& WorldPoint, AActor* HitActor) const;

	UFUNCTION() void OnTankChosen(FString Item, ESelectInfo::Type How);
	UFUNCTION() void OnCountChosen(FString Item, ESelectInfo::Type How);
	UFUNCTION() void OnSideChosen(FString Item, ESelectInfo::Type How);
	UFUNCTION() void OnSkillChosen(FString Item, ESelectInfo::Type How);
	UFUNCTION() void OnFormationChosen(FString Item, ESelectInfo::Type How);
	UFUNCTION() void OnRangesChosen(FString Item, ESelectInfo::Type How);
	UFUNCTION() void OnSelectedSkillChosen(FString Item, ESelectInfo::Type How);
	UFUNCTION() void OnPlaceClicked();
	UFUNCTION() void OnSpawnClicked();
	UFUNCTION() void OnUndoClicked();
	UFUNCTION() void OnCancelClicked();
	UFUNCTION() void OnSelectedRemoveClicked();
	UFUNCTION() void OnDeselectClicked();
	UFUNCTION() void OnClearAllClicked();

	ETSHostAIToolMode Mode = ETSHostAIToolMode::Idle;
	ETSHostAIRangeDisplay RangeDisplay = ETSHostAIRangeDisplay::All;
	FTSHostAITroopRequest Pending;
	bool bHasStart = false;
	bool bWorldOverlay = true;
	float DockedLeft = 24.f;
	bool bDockedLeftSet = false;
	int32 TankIndex = 0;
	FString LastResult;
	float TimeSinceRefresh = 0.f;
	double LastDropdownOpenTime = -1.0;

	TWeakObjectPtr<APawn> SelectedTank;
	TArray<FTSHostAITroopView> Troops;

	// What a click would hit right now - drives the cursor marker and the hover highlight.
	FVector HoverPoint = FVector::ZeroVector;
	bool bHoverHit = false;
	TWeakObjectPtr<APawn> HoverTank;

	// The house look, taken from the lobby console when the tree is built.
	FTSLobbyConsoleStyle Style;

	// Over-the-world drawing: rounded backings, and solid stripes (see TSRadarWidget.h for why not FSlateColorBrush).
	FSlateBrush RoundBrush;
	FSlateBrush SolidBrush;

	// What each control does, shown in the dock's hint line while it is hovered (in place of tooltips).
	UPROPERTY(Transient) TMap<TObjectPtr<UWidget>, FString> Hints;

	UPROPERTY(Transient) TObjectPtr<UBorder> PanelBorder;
	UPROPERTY(Transient) TObjectPtr<UCanvasPanelSlot> PanelSlot;
	UPROPERTY(Transient) TObjectPtr<UVerticalBox> BodyBox;
	UPROPERTY(Transient) TObjectPtr<UTextBlock> TitleText;
	UPROPERTY(Transient) TObjectPtr<UHorizontalBox> StepRow;
	UPROPERTY(Transient) TArray<TObjectPtr<UTextBlock>> StepTexts;
	UPROPERTY(Transient) TObjectPtr<UVerticalBox> SetupBox;
	UPROPERTY(Transient) TObjectPtr<UVerticalBox> PlacingBox;
	UPROPERTY(Transient) TObjectPtr<UBorder> PlacingStripe;
	UPROPERTY(Transient) TObjectPtr<UTextBlock> PlacingTitle;
	UPROPERTY(Transient) TObjectPtr<UTextBlock> PlacingText;
	UPROPERTY(Transient) TObjectPtr<UVerticalBox> MapBox;
	UPROPERTY(Transient) TObjectPtr<UButton> ClearAllButton;
	UPROPERTY(Transient) TObjectPtr<UBorder> NewTroopStripe;
	UPROPERTY(Transient) TObjectPtr<UBorder> SelectionStripe;
	UPROPERTY(Transient) TObjectPtr<UTextBlock> SelectionTitle;
	UPROPERTY(Transient) TObjectPtr<UTextBlock> SelectionSees;
	UPROPERTY(Transient) TObjectPtr<UTextBlock> SelectionFires;
	UPROPERTY(Transient) TObjectPtr<UTextBlock> MapSummaryText;
	UPROPERTY(Transient) TObjectPtr<UComboBoxString> TankCombo;
	UPROPERTY(Transient) TObjectPtr<UComboBoxString> CountCombo;
	UPROPERTY(Transient) TObjectPtr<UComboBoxString> SideCombo;
	UPROPERTY(Transient) TObjectPtr<UComboBoxString> SkillCombo;
	UPROPERTY(Transient) TObjectPtr<UComboBoxString> FormationCombo;
	UPROPERTY(Transient) TObjectPtr<UComboBoxString> RangesCombo;
	UPROPERTY(Transient) TObjectPtr<UComboBoxString> SelectedSkillCombo;
	UPROPERTY(Transient) TObjectPtr<UButton> PlaceButton;
	UPROPERTY(Transient) TObjectPtr<UButton> SpawnButton;
	UPROPERTY(Transient) TObjectPtr<UButton> UndoButton;
	UPROPERTY(Transient) TObjectPtr<UButton> CancelButton;
	UPROPERTY(Transient) TObjectPtr<UVerticalBox> SelectionBox;
	UPROPERTY(Transient) TObjectPtr<UTextBlock> SelectionText;
	UPROPERTY(Transient) TObjectPtr<UTextBlock> StatusText;
};
