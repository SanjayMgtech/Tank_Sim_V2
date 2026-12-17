#include "UI/TSHostDockWidget.h"

#include "Framework/Application/SlateApplication.h"

#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/Button.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "GameFramework/GameStateBase.h"
#include "Player/TSTankPlayerController.h"
#include "Player/TSTankPlayerState.h"
#include "UI/TSHostAIPanelWidget.h"
#include "UI/TSHostVoicePanelWidget.h"
#include "UI/TSEnvironmentPanelWidget.h"
#include "UI/TSRoleDebugWidget.h"

namespace TSHostDock
{
	// Assumed width of a panel that has never been shown, for the side-by-side fit check.
	constexpr float UnmeasuredPanelWidth = 360.f;

	int32 Index(ETSHostPanel Panel) { return static_cast<int32>(Panel); }
}

UTSHostDockWidget::UTSHostDockWidget(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
	// Full screen, but only its own buttons take clicks.
	SetVisibility(ESlateVisibility::SelfHitTestInvisible);
}

UTextBlock* UTSHostDockWidget::MakeText(const FString& Text, int32 InFontSize, bool bBold, const FLinearColor& Colour, int32 LetterSpacing)
{
	UTextBlock* Block = WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass());
	Block->SetText(FText::FromString(Text));
	Block->SetColorAndOpacity(FSlateColor(Colour));
	TSLobbyConsoleUI::SetFont(Block, InFontSize, bBold, LetterSpacing);
	return Block;
}

UButton* UTSHostDockWidget::MakeDockButton(const FString& Label, TObjectPtr<UBorder>& OutDot, TObjectPtr<UTextBlock>& OutStat, const FString& Hint)
{
	const FTSLobbyConsoleStyle& S = Style;
	UButton* Button = WidgetTree->ConstructWidget<UButton>(UButton::StaticClass());
	UTSRoleDebugRowWidget::MakeButtonNonFocusable(Button);
	TSLobbyConsoleUI::ApplyButtonColor(Button, S.ButtonIdleColor, S);
	Hints.Add(Button, Hint);

	UHorizontalBox* Row = WidgetTree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass());
	Button->SetContent(Row);

	USizeBox* DotSize = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
	DotSize->SetWidthOverride(8.f);
	DotSize->SetHeightOverride(8.f);
	OutDot = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass());
	OutDot->SetBrush(TSLobbyConsoleUI::MakeRoundedBrush(S.MutedTextColor, 4.f));
	DotSize->AddChild(OutDot);
	if (UHorizontalBoxSlot* BoxSlot = Row->AddChildToHorizontalBox(DotSize))
	{
		BoxSlot->SetVerticalAlignment(VAlign_Center);
		BoxSlot->SetPadding(FMargin(2.f, 0.f, 8.f, 0.f));
	}

	UTextBlock* LabelText = MakeText(Label, S.FontSize - 1, true, S.TextColor, 80);
	if (UHorizontalBoxSlot* BoxSlot = Row->AddChildToHorizontalBox(LabelText))
	{
		BoxSlot->SetVerticalAlignment(VAlign_Center);
	}

	// The live count, in a small pill like the console's badges.
	UBorder* StatPill = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass());
	StatPill->SetBrush(TSLobbyConsoleUI::MakeRoundedBrush(S.HeaderColor, 8.f));
	StatPill->SetPadding(FMargin(7.f, 1.f));
	OutStat = MakeText(TEXT(""), S.FontSize - 3, true, S.AccentColor, 60);
	StatPill->SetContent(OutStat);
	if (UHorizontalBoxSlot* BoxSlot = Row->AddChildToHorizontalBox(StatPill))
	{
		BoxSlot->SetVerticalAlignment(VAlign_Center);
		BoxSlot->SetPadding(FMargin(10.f, 0.f, 0.f, 0.f));
	}
	return Button;
}


TSharedRef<SWidget> UTSHostDockWidget::RebuildWidget()
{
	if (WidgetTree && !WidgetTree->RootWidget)
	{
		if (const ATSTankPlayerController* PC = Cast<ATSTankPlayerController>(GetOwningPlayer()))
		{
			Style = PC->GetLobbyConsoleStyle();
		}
		const FTSLobbyConsoleStyle& S = Style;

		Canvas = WidgetTree->ConstructWidget<UCanvasPanel>(UCanvasPanel::StaticClass());
		WidgetTree->RootWidget = Canvas;

		// ---- Bottom centre: hint line over the dock bar ---------------------------------------------
		UVerticalBox* DockColumn = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());
		DockColumn->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
		DockBarColumn = DockColumn;
		if (UCanvasPanelSlot* CanvasSlot = Cast<UCanvasPanelSlot>(Canvas->AddChild(DockColumn)))
		{
			CanvasSlot->SetAnchors(FAnchors(0.5f, 1.f, 0.5f, 1.f));
			CanvasSlot->SetAlignment(FVector2D(0.5f, 1.f));
			CanvasSlot->SetPosition(FVector2D(0.f, -16.f));
			CanvasSlot->SetAutoSize(true);
		}

		HintPill = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass());
		HintPill->SetBrush(TSLobbyConsoleUI::MakeRoundedBrush(S.HeaderColor.CopyWithNewOpacity(0.92f), 12.f));
		HintPill->SetPadding(FMargin(14.f, 4.f));
		HintPill->SetVisibility(ESlateVisibility::HitTestInvisible);
		HintText = MakeText(TEXT(""), S.FontSize - 1, false, S.MutedTextColor);
		HintPill->SetContent(HintText);
		if (UVerticalBoxSlot* ColumnSlot = DockColumn->AddChildToVerticalBox(HintPill))
		{
			ColumnSlot->SetHorizontalAlignment(HAlign_Center);
			ColumnSlot->SetPadding(FMargin(0.f, 0.f, 0.f, 8.f));
		}

		UBorder* Bar = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass());
		Bar->SetBrush(TSLobbyConsoleUI::MakeRoundedBrush(S.PanelColor, S.CornerRadius + 4.f));
		Bar->SetPadding(FMargin(8.f, 6.f));
		Bar->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
		if (UVerticalBoxSlot* ColumnSlot = DockColumn->AddChildToVerticalBox(Bar))
		{
			ColumnSlot->SetHorizontalAlignment(HAlign_Center);
		}

		UHorizontalBox* Buttons = WidgetTree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass());
		Bar->SetContent(Buttons);
		auto AddToBar = [Buttons](UWidget* Widget, float LeftPad)
		{
			if (UHorizontalBoxSlot* BoxSlot = Buttons->AddChildToHorizontalBox(Widget))
			{
				BoxSlot->SetVerticalAlignment(VAlign_Center);
				BoxSlot->SetPadding(FMargin(LeftPad, 0.f, 0.f, 0.f));
			}
		};

		CrewButton = MakeDockButton(TEXT("CREW"), CrewDot, CrewStat, TEXT("Open or close CREW ASSIGNMENT  [1]  ·  the count is seats filled"));
		CrewButton->OnClicked.AddDynamic(this, &UTSHostDockWidget::OnCrewClicked);
		AddToBar(CrewButton, 0.f);

		AITroopsButton = MakeDockButton(TEXT("AI TROOPS"), AITroopsDot, AITroopsStat, TEXT("Open or close the AI troop tool  [2]  ·  the count is AI tanks alive"));
		AITroopsButton->OnClicked.AddDynamic(this, &UTSHostDockWidget::OnAITroopsClicked);
		AddToBar(AITroopsButton, 4.f);

		CommandNetButton = MakeDockButton(TEXT("COMMAND NET"), CommandNetDot, CommandNetStat, TEXT("Open or close the command net radio  [3]"));
		CommandNetButton->OnClicked.AddDynamic(this, &UTSHostDockWidget::OnCommandNetClicked);
		AddToBar(CommandNetButton, 4.f);

		EnvironmentButton = MakeDockButton(TEXT("ENVIRONMENT"), EnvironmentDot, EnvironmentStat, TEXT("Open or close the sky and weather controls  [4]  ·  the time is the time of day"));
		EnvironmentButton->OnClicked.AddDynamic(this, &UTSHostDockWidget::OnEnvironmentClicked);
		AddToBar(EnvironmentButton, 4.f);

		USizeBox* Divider = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
		Divider->SetWidthOverride(1.f);
		Divider->SetHeightOverride(22.f);
		UBorder* DividerLine = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass());
		DividerLine->SetBrushColor(S.MutedTextColor.CopyWithNewOpacity(0.35f));
		Divider->AddChild(DividerLine);
		AddToBar(Divider, 10.f);

		CleanButton = WidgetTree->ConstructWidget<UButton>(UButton::StaticClass());
		UTSRoleDebugRowWidget::MakeButtonNonFocusable(CleanButton);
		TSLobbyConsoleUI::ApplyButtonColor(CleanButton, S.ButtonIdleColor, S);
		CleanText = MakeText(TEXT("CLEAN HUD"), S.FontSize - 1, true, S.TextColor, 80);
		CleanButton->SetContent(CleanText);
		CleanButton->OnClicked.AddDynamic(this, &UTSHostDockWidget::OnCleanClicked);
		Hints.Add(CleanButton, TEXT("Slide every panel away and hide the AI map markers, to watch the battle  [H]"));
		AddToBar(CleanButton, 10.f);

	}
	return Super::RebuildWidget();
}

UUserWidget* UTSHostDockWidget::GetPanelWidget(ETSHostPanel Panel) const
{
	const ATSTankPlayerController* PC = Cast<ATSTankPlayerController>(GetOwningPlayer());
	if (!PC)
	{
		return nullptr;
	}
	switch (Panel)
	{
	case ETSHostPanel::Crew:		return PC->GetLobbyConsoleWidget();
	case ETSHostPanel::AITroops:	return PC->GetHostAIPanel();
	case ETSHostPanel::CommandNet:	return PC->GetHostVoicePanel();
	case ETSHostPanel::Environment:	return PC->GetHostEnvironmentPanel();
	default:						return nullptr;
	}
}

UWidget* UTSHostDockWidget::GetPanelContent(ETSHostPanel Panel) const
{
	UUserWidget* Widget = GetPanelWidget(Panel);
	// Only a panel on this screen: one mounted in a headset is not ours to move.
	if (!Widget || !Widget->IsInViewport())
	{
		return nullptr;
	}
	if (const UTSRoleDebugWidget* Console = Cast<UTSRoleDebugWidget>(Widget))
	{
		return Console->GetDrawerContent();
	}
	if (const UTSHostAIPanelWidget* AIPanel = Cast<UTSHostAIPanelWidget>(Widget))
	{
		return AIPanel->GetDrawerContent();
	}
	if (const UTSHostVoicePanelWidget* VoicePanel = Cast<UTSHostVoicePanelWidget>(Widget))
	{
		return VoicePanel->GetDrawerContent();
	}
	if (const UTSEnvironmentPanelWidget* EnvPanel = Cast<UTSEnvironmentPanelWidget>(Widget))
	{
		return EnvPanel->GetDrawerContent();
	}
	return nullptr;
}

void UTSHostDockWidget::NativeTick(const FGeometry& MyGeometry, float InDeltaTime)
{
	Super::NativeTick(MyGeometry, InDeltaTime);
	ViewWidth = MyGeometry.GetLocalSize().X;

	if (!bStartApplied)
	{
		bStartApplied = true;
		Drawers[TSHostDock::Index(ETSHostPanel::Crew)].bOpen = bCrewOpenAtStart;
		Drawers[TSHostDock::Index(ETSHostPanel::AITroops)].bOpen = bAITroopsOpenAtStart;
		Drawers[TSHostDock::Index(ETSHostPanel::CommandNet)].bOpen = bCommandNetOpenAtStart;
		Drawers[TSHostDock::Index(ETSHostPanel::Environment)].bOpen = bEnvironmentOpenAtStart;
	}

	for (int32 i = 0; i < static_cast<int32>(ETSHostPanel::Count); ++i)
	{
		TickDrawer(static_cast<ETSHostPanel>(i), MyGeometry, InDeltaTime);
	}

	// AI TROOPS sits beside the console while the console is open, else at the screen edge.
	if (UTSHostAIPanelWidget* AIPanel = Cast<UTSHostAIPanelWidget>(GetPanelWidget(ETSHostPanel::AITroops)))
	{
		const FDrawer& Crew = Drawers[TSHostDock::Index(ETSHostPanel::Crew)];
		const bool bBeside = Crew.bOpen && Crew.Content.IsValid() && Crew.OpenRect.bIsValid;
		AIPanel->SetDockedLeft(bBeside ? Crew.OpenRect.Max.X + PanelGap : EdgeMargin);
		AIPanel->SetWorldOverlayVisible(!bClean);
	}

	HintText->SetText(FText::FromString(BuildHint()));

	TimeSinceRefresh += InDeltaTime;
	if (TimeSinceRefresh >= 0.25f)
	{
		TimeSinceRefresh = 0.f;
		RefreshDock();
	}
}

void UTSHostDockWidget::TickDrawer(ETSHostPanel Panel, const FGeometry& MyGeometry, float InDeltaTime)
{
	FDrawer& D = Drawers[TSHostDock::Index(Panel)];
	UWidget* Content = GetPanelContent(Panel);
	if (D.Content.Get() != Content)
	{
		RestoreDrawer(Panel);
		D.Content = Content;
		D.Offset = 0.f;
		D.OffsetY = 0.f;
		D.OpenRect = FBox2D(ForceInit);
		D.bTouched = false;
		if (Content)
		{
			D.OriginalVisibility = Content->GetVisibility();
			D.bTouched = true;
		}
	}
	if (!Content)
	{
		return;
	}

	// Measure only while fully open and settled: that is the rectangle the panel lays out at.
	if (D.bOpen && FMath::Abs(D.Offset) < 0.5f && Content->GetVisibility() != ESlateVisibility::Collapsed)
	{
		const FGeometry& Geometry = Content->GetCachedGeometry();
		const FVector2D Size = Geometry.GetLocalSize() * (Geometry.Scale / FMath::Max(MyGeometry.Scale, KINDA_SMALL_NUMBER));
		if (Size.X > 1.f)
		{
			const FVector2D TopLeft = MyGeometry.AbsoluteToLocal(Geometry.GetAbsolutePosition()) - FVector2D(0.f, D.OffsetY);
			D.OpenRect = FBox2D(TopLeft, TopLeft + Size);
		}
	}

	const bool bRightEdge = Panel == ETSHostPanel::CommandNet || Panel == ETSHostPanel::Environment;
	float Target = 0.f;
	if (!D.bOpen)
	{
		// Just past the screen edge, so nothing of it shows.
		Target = !D.OpenRect.bIsValid ? 0.f
			: bRightEdge ? (ViewWidth - D.OpenRect.Min.X + 8.f) : -(D.OpenRect.Max.X + 8.f);
	}

	D.Offset = FMath::FInterpTo(D.Offset, Target, InDeltaTime, SlideSpeed);
	if (FMath::Abs(D.Offset - Target) < 0.5f)
	{
		D.Offset = Target;
	}
	// ENVIRONMENT drops below COMMAND NET while that is open (both live on the right edge).
	float TargetY = 0.f;
	if (Panel == ETSHostPanel::Environment && D.OpenRect.bIsValid)
	{
		const FDrawer& Net = Drawers[TSHostDock::Index(ETSHostPanel::CommandNet)];
		if (Net.bOpen && Net.Content.IsValid() && Net.OpenRect.bIsValid)
		{
			TargetY = FMath::Max(0.f, Net.OpenRect.Max.Y + PanelGap - D.OpenRect.Min.Y);
		}
	}
	D.OffsetY = FMath::FInterpTo(D.OffsetY, TargetY, InDeltaTime, SlideSpeed);
	if (FMath::Abs(D.OffsetY - TargetY) < 0.5f)
	{
		D.OffsetY = TargetY;
	}
	Content->SetRenderTranslation(FVector2D(D.Offset, D.OffsetY));

	// Gone once it is off screen (or never measured): it takes no clicks and costs no layout.
	const bool bHidden = !D.bOpen && (D.Offset == Target);
	const ESlateVisibility Wanted = bHidden ? ESlateVisibility::Collapsed : D.OriginalVisibility;
	if (Content->GetVisibility() != Wanted)
	{
		Content->SetVisibility(Wanted);
	}
}

void UTSHostDockWidget::RestoreDrawer(ETSHostPanel Panel)
{
	FDrawer& D = Drawers[TSHostDock::Index(Panel)];
	if (UWidget* Content = D.Content.Get())
	{
		if (D.bTouched)
		{
			Content->SetRenderTranslation(FVector2D::ZeroVector);
			Content->SetVisibility(D.OriginalVisibility);
		}
	}
	D.Content.Reset();
	D.bTouched = false;
}

void UTSHostDockWidget::NativeDestruct()
{
	// The panels outlive the dock (VR, a world change): hand them back as they were.
	for (int32 i = 0; i < static_cast<int32>(ETSHostPanel::Count); ++i)
	{
		RestoreDrawer(static_cast<ETSHostPanel>(i));
	}
	if (UTSHostAIPanelWidget* AIPanel = Cast<UTSHostAIPanelWidget>(GetPanelWidget(ETSHostPanel::AITroops)))
	{
		AIPanel->SetWorldOverlayVisible(true);
	}
	Super::NativeDestruct();
}

bool UTSHostDockWidget::LeftPanelsFit() const
{
	const FDrawer& Crew = Drawers[TSHostDock::Index(ETSHostPanel::Crew)];
	const FDrawer& AI = Drawers[TSHostDock::Index(ETSHostPanel::AITroops)];
	const FDrawer& Net = Drawers[TSHostDock::Index(ETSHostPanel::CommandNet)];
	if (ViewWidth <= 0.f || !Crew.OpenRect.bIsValid)
	{
		return true;	// nothing measured yet: no grounds to close anything
	}
	const float AIWidth = AI.OpenRect.bIsValid ? AI.OpenRect.GetSize().X : TSHostDock::UnmeasuredPanelWidth;
	const float Right = Crew.OpenRect.Max.X + PanelGap + AIWidth;
	const float Limit = (Net.bOpen && Net.OpenRect.bIsValid) ? Net.OpenRect.Min.X - PanelGap : ViewWidth - EdgeMargin;
	return Right <= Limit;
}

void UTSHostDockWidget::SetPanelOpen(ETSHostPanel Panel, bool bOpen)
{
	if (Panel == ETSHostPanel::Count)
	{
		return;
	}
	if (bOpen && bClean)
	{
		// Opening anything ends CLEAN HUD; only what was asked for comes back.
		bClean = false;
	}
	Drawers[TSHostDock::Index(Panel)].bOpen = bOpen;

	// The console and the AI tool share the top-left. If they do not fit side by side, the one just
	// opened wins and the other slides away (its tab stays).
	FDrawer& Crew = Drawers[TSHostDock::Index(ETSHostPanel::Crew)];
	FDrawer& AI = Drawers[TSHostDock::Index(ETSHostPanel::AITroops)];
	if (bOpen && Crew.bOpen && AI.bOpen && !LeftPanelsFit())
	{
		if (Panel == ETSHostPanel::Crew)
		{
			AI.bOpen = false;
		}
		else
		{
			Crew.bOpen = false;
		}
	}
	RefreshDock();
}

void UTSHostDockWidget::TogglePanel(ETSHostPanel Panel)
{
	SetPanelOpen(Panel, !IsPanelOpen(Panel));
}

bool UTSHostDockWidget::IsPanelOpen(ETSHostPanel Panel) const
{
	return Panel != ETSHostPanel::Count && Drawers[TSHostDock::Index(Panel)].bOpen;
}

void UTSHostDockWidget::ToggleCleanHud()
{
	if (!bClean)
	{
		for (FDrawer& D : Drawers)
		{
			D.bWasOpenBeforeClean = D.bOpen;
			D.bOpen = false;
		}
		bClean = true;
	}
	else
	{
		for (FDrawer& D : Drawers)
		{
			D.bOpen = D.bWasOpenBeforeClean;
		}
		bClean = false;
	}
	RefreshDock();
}

void UTSHostDockWidget::OnCrewClicked() { TogglePanel(ETSHostPanel::Crew); }
void UTSHostDockWidget::OnAITroopsClicked() { TogglePanel(ETSHostPanel::AITroops); }
void UTSHostDockWidget::OnCommandNetClicked() { TogglePanel(ETSHostPanel::CommandNet); }
void UTSHostDockWidget::OnEnvironmentClicked() { TogglePanel(ETSHostPanel::Environment); }
void UTSHostDockWidget::OnCleanClicked() { ToggleCleanHud(); }

void UTSHostDockWidget::RefreshDock()
{
	const FTSLobbyConsoleStyle& S = Style;
	if (!CrewButton)
	{
		return;
	}

	// Window resized narrower: keep the console, slide the AI tool away.
	if (Drawers[TSHostDock::Index(ETSHostPanel::Crew)].bOpen && Drawers[TSHostDock::Index(ETSHostPanel::AITroops)].bOpen && !LeftPanelsFit())
	{
		Drawers[TSHostDock::Index(ETSHostPanel::AITroops)].bOpen = false;
	}

	// An open panel is the CURRENT state: green, as the console marks a current seat.
	auto Paint = [this, &S](ETSHostPanel Panel, UButton* Button, UBorder* Dot)
	{
		const FDrawer& D = Drawers[TSHostDock::Index(Panel)];
		const bool bAvailable = GetPanelContent(Panel) != nullptr;
		TSLobbyConsoleUI::ApplyButtonColor(Button, D.bOpen && bAvailable ? S.ButtonSelectedColor : S.ButtonIdleColor, S);
		Button->SetIsEnabled(bAvailable);
		Dot->SetBrush(TSLobbyConsoleUI::MakeRoundedBrush(D.bOpen && bAvailable ? S.AccentColor : S.MutedTextColor, 4.f));
	};
	Paint(ETSHostPanel::Crew, CrewButton, CrewDot);
	Paint(ETSHostPanel::AITroops, AITroopsButton, AITroopsDot);
	Paint(ETSHostPanel::CommandNet, CommandNetButton, CommandNetDot);
	Paint(ETSHostPanel::Environment, EnvironmentButton, EnvironmentDot);
	TSLobbyConsoleUI::ApplyButtonColor(CleanButton, bClean ? S.ButtonSelectedColor : S.ButtonIdleColor, S);

	// Seats filled out of seats offered.
	int32 Seated = 0;
	if (const AGameStateBase* GameState = GetWorld() ? GetWorld()->GetGameState() : nullptr)
	{
		for (const APlayerState* PS : GameState->PlayerArray)
		{
			const ATSTankPlayerState* TankPS = Cast<ATSTankPlayerState>(PS);
			Seated += (TankPS && TankPS->GetCrewRole() != ETSCrewRole::None) ? 1 : 0;
		}
	}
	const UTSRoleDebugWidget* Console = Cast<UTSRoleDebugWidget>(GetPanelWidget(ETSHostPanel::Crew));
	const int32 Seats = (Console ? Console->GetNumTeams() : 4) * 3;
	CrewStat->SetText(FText::FromString(FString::Printf(TEXT("%d/%d"), Seated, Seats)));

	const UTSHostAIPanelWidget* AIPanel = Cast<UTSHostAIPanelWidget>(GetPanelWidget(ETSHostPanel::AITroops));
	const int32 Tanks = AIPanel ? AIPanel->GetAliveTankCount() : 0;
	AITroopsStat->SetText(FText::FromString(FString::Printf(TEXT("%d %s"), Tanks, Tanks == 1 ? TEXT("TANK") : TEXT("TANKS"))));
	AITroopsStat->SetColorAndOpacity(FSlateColor(Tanks > 0 ? S.AccentColor : S.MutedTextColor));

	// Someone calling in beats who the host is talking to.
	const UTSHostVoicePanelWidget* VoicePanel = Cast<UTSHostVoicePanelWidget>(GetPanelWidget(ETSHostPanel::CommandNet));
	const int32 Calling = VoicePanel ? VoicePanel->GetCallingCount() : 0;
	const int32 Addressed = VoicePanel ? VoicePanel->GetAddressedCount() : 0;
	FString NetStat = TEXT("OFF");
	FLinearColor NetColour = S.MutedTextColor;
	if (Calling > 0)
	{
		NetStat = FString::Printf(TEXT("%d CALLING"), Calling);
		NetColour = S.ButtonSelectedColor * 1.6f;
	}
	else if (Addressed > 0)
	{
		NetStat = FString::Printf(TEXT("TO %d"), Addressed);
		NetColour = S.AccentColor;
	}
	CommandNetStat->SetText(FText::FromString(NetStat));
	CommandNetStat->SetColorAndOpacity(FSlateColor(NetColour));

	const UTSEnvironmentPanelWidget* EnvPanel = Cast<UTSEnvironmentPanelWidget>(GetPanelWidget(ETSHostPanel::Environment));
	const FString EnvStat = EnvPanel ? EnvPanel->GetDockStat() : FString(TEXT("OFF"));
	EnvironmentStat->SetText(FText::FromString(EnvStat));
	EnvironmentStat->SetColorAndOpacity(FSlateColor(EnvPanel && EnvStat != TEXT("NO SKY") ? S.AccentColor : S.MutedTextColor));
}

bool UTSHostDockWidget::IsCursorOverUI() const
{
	if (!FSlateApplication::IsInitialized())
	{
		return false;
	}
	const FVector2D MousePos = FSlateApplication::Get().GetCursorPos();
	auto Under = [&MousePos](const UWidget* W)
	{
		return W && W->GetVisibility() != ESlateVisibility::Collapsed && W->GetVisibility() != ESlateVisibility::Hidden
			&& W->GetCachedGeometry().GetLocalSize().X > 1.f && W->GetCachedGeometry().IsUnderLocation(MousePos);
	};
	if (Under(DockBarColumn))
	{
		return true;
	}
	for (int32 i = 0; i < static_cast<int32>(ETSHostPanel::Count); ++i)
	{
		if (Under(GetPanelContent(static_cast<ETSHostPanel>(i))))
		{
			return true;
		}
	}
	// A dropdown list floats outside its panel; a click that picks an item (or closes the list) is not a map click.
	const UTSHostAIPanelWidget* AIPanel = Cast<UTSHostAIPanelWidget>(GetPanelWidget(ETSHostPanel::AITroops));
	const UTSEnvironmentPanelWidget* EnvPanel = Cast<UTSEnvironmentPanelWidget>(GetPanelWidget(ETSHostPanel::Environment));
	return (AIPanel && AIPanel->IsDropdownRecentlyOpen()) || (EnvPanel && EnvPanel->IsDropdownRecentlyOpen());
}

FString UTSHostDockWidget::BuildHint() const
{
	// 1. What the hovered control does.
	for (const TPair<TObjectPtr<UWidget>, FString>& Hint : Hints)
	{
		if (Hint.Key && Hint.Key->IsVisible() && Hint.Key->IsHovered())
		{
			return Hint.Value;
		}
	}
	const UTSHostAIPanelWidget* AIPanel = Cast<UTSHostAIPanelWidget>(GetPanelWidget(ETSHostPanel::AITroops));
	const UTSHostVoicePanelWidget* VoicePanel = Cast<UTSHostVoicePanelWidget>(GetPanelWidget(ETSHostPanel::CommandNet));
	if (AIPanel && IsPanelOpen(ETSHostPanel::AITroops))
	{
		const FString Hovered = AIPanel->GetHoveredHint();
		if (!Hovered.IsEmpty())
		{
			return Hovered;
		}
	}
	if (VoicePanel && IsPanelOpen(ETSHostPanel::CommandNet))
	{
		const FString Hovered = VoicePanel->GetHoveredHint();
		if (!Hovered.IsEmpty())
		{
			return Hovered;
		}
	}
	const UTSEnvironmentPanelWidget* EnvPanel = Cast<UTSEnvironmentPanelWidget>(GetPanelWidget(ETSHostPanel::Environment));
	if (EnvPanel && IsPanelOpen(ETSHostPanel::Environment))
	{
		const FString Hovered = EnvPanel->GetHoveredHint();
		if (!Hovered.IsEmpty())
		{
			return Hovered;
		}
	}

	// 2. What to do next.
	if (AIPanel)
	{
		const FString Guidance = AIPanel->GetGuidance();
		if (!Guidance.IsEmpty())
		{
			return Guidance;
		}
	}

	// 3. The shortcuts.
	if (bClean)
	{
		return TEXT("CLEAN HUD  ·  H or CLEAN HUD brings the panels back");
	}
	const ATSTankPlayerController* PC = Cast<ATSTankPlayerController>(GetOwningPlayer());
	const FString CursorKey = PC ? PC->GetLobbyConsoleFocusKey().GetDisplayName().ToString() : TEXT("F1");
	return FString::Printf(TEXT("%s %s the mouse cursor  ·  1 2 3 4 open and close panels  ·  H hides everything"),
		*CursorKey, (PC && PC->bShowMouseCursor) ? TEXT("hides") : TEXT("shows"));
}
