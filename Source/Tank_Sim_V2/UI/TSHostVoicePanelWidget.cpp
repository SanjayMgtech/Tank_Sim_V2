#include "UI/TSHostVoicePanelWidget.h"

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
#include "Engine/World.h"
#include "Misc/App.h"
#include "Player/TSTankPlayerController.h"
#include "Player/TSTankPlayerState.h"
#include "UI/TSRoleDebugRowWidget.h"
#include "UI/TSVoiceIndicatorWidget.h"
#include "Voice/TSVoiceRouterSubsystem.h"

namespace
{
	const TArray<ETSTeamId> PanelTeams = { ETSTeamId::TeamA, ETSTeamId::TeamB, ETSTeamId::TeamC, ETSTeamId::TeamD };

}

UTSHostVoicePanelWidget::UTSHostVoicePanelWidget(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
	SetVisibility(ESlateVisibility::SelfHitTestInvisible);
}

UTextBlock* UTSHostVoicePanelWidget::MakeText(const FString& Text, int32 InFontSize, bool bBold, const FLinearColor& Colour, int32 LetterSpacing)
{
	UTextBlock* Block = WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass());
	Block->SetText(FText::FromString(Text));
	Block->SetColorAndOpacity(FSlateColor(Colour));
	TSLobbyConsoleUI::SetFont(Block, InFontSize, bBold, LetterSpacing);
	return Block;
}

UButton* UTSHostVoicePanelWidget::MakeButton(const FString& Label, float MinWidth)
{
	UButton* Button = WidgetTree->ConstructWidget<UButton>(UButton::StaticClass());

	// See UTSRoleDebugRowWidget: a focusable button swallows WASD under FInputModeGameAndUI once
	// clicked, which for the host means losing free-camera movement to a radio button.
	UTSRoleDebugRowWidget::MakeButtonNonFocusable(Button);
	TSLobbyConsoleUI::ApplyButtonColor(Button, Style.ButtonIdleColor, Style);

	UTextBlock* Text = MakeText(Label, Style.FontSize - 3, true, Style.TextColor, 60);
	Text->SetJustification(ETextJustify::Center);
	Text->SetMinDesiredWidth(MinWidth);
	Button->SetContent(Text);

	return Button;
}

TSharedRef<SWidget> UTSHostVoicePanelWidget::RebuildWidget()
{
	if (WidgetTree && !WidgetTree->RootWidget)
	{
		// The house look: whatever the lobby console is wearing (docs/claude/ui-style.md).
		if (const ATSTankPlayerController* PC = Cast<ATSTankPlayerController>(GetOwningPlayer()))
		{
			Style = PC->GetLobbyConsoleStyle();
		}
		const FTSLobbyConsoleStyle& S = Style;

		// A CanvasPanel so the panel can be anchored to the top RIGHT. The lobby console already owns
		// the top left, and the two overlapping would make both unreadable.
		UCanvasPanel* Canvas = WidgetTree->ConstructWidget<UCanvasPanel>(UCanvasPanel::StaticClass());
		WidgetTree->RootWidget = Canvas;

		RootBorder = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass());
		RootBorder->SetBrush(TSLobbyConsoleUI::MakeRoundedBrush(S.PanelColor, S.CornerRadius + 4.f));
		RootBorder->SetPadding(FMargin(0.f));

		if (UCanvasPanelSlot* CanvasSlot = Cast<UCanvasPanelSlot>(Canvas->AddChild(RootBorder)))
		{
			// Anchored to the top-right corner, so a negative X in ScreenPosition reads as "this far
			// in from the right edge" and the panel stays put at any resolution.
			CanvasSlot->SetAnchors(FAnchors(1.f, 0.f, 1.f, 0.f));
			CanvasSlot->SetAlignment(FVector2D(0.f, 0.f));
			CanvasSlot->SetPosition(ScreenPosition);
			CanvasSlot->SetAutoSize(true);
		}

		USizeBox* PanelSize = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
		PanelSize->SetWidthOverride(PanelWidth);
		RootBorder->SetContent(PanelSize);

		UVerticalBox* Column = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());
		PanelSize->AddChild(Column);

		// ---- Header bar: accent bar, title, the host's own TX lamp ------------------------------
		UBorder* Header = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass());
		Header->SetBrush(TSLobbyConsoleUI::MakeRoundedBrush(S.HeaderColor, S.CornerRadius + 4.f));
		Header->SetPadding(FMargin(16.f, 12.f));
		Column->AddChildToVerticalBox(Header);
		{
			UHorizontalBox* HeaderRow = WidgetTree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass());
			Header->SetContent(HeaderRow);

			USizeBox* AccentSize = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
			AccentSize->SetWidthOverride(4.f);
			AccentSize->SetHeightOverride(S.TitleFontSize + 6.f);
			UBorder* Accent = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass());
			Accent->SetBrush(TSLobbyConsoleUI::MakeRoundedBrush(S.AccentColor, 2.f));
			AccentSize->AddChild(Accent);
			if (UHorizontalBoxSlot* BoxSlot = HeaderRow->AddChildToHorizontalBox(AccentSize))
			{
				BoxSlot->SetVerticalAlignment(VAlign_Center);
				BoxSlot->SetPadding(FMargin(0.f, 0.f, 10.f, 0.f));
			}

			HeaderText = MakeText(TEXT("COMMAND NET"), S.TitleFontSize, true, S.TextColor, 80);
			if (UHorizontalBoxSlot* BoxSlot = HeaderRow->AddChildToHorizontalBox(HeaderText))
			{
				BoxSlot->SetVerticalAlignment(VAlign_Center);
				BoxSlot->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
			}

			USizeBox* IndicatorBox = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
			IndicatorBox->SetWidthOverride(IndicatorWidth + 20.f);
			IndicatorBox->SetHeightOverride(IndicatorHeight);

			SelfIndicator = WidgetTree->ConstructWidget<UTSVoiceIndicatorWidget>(UTSVoiceIndicatorWidget::StaticClass());
			// The host's own row is transmit-only: "am I keyed". Whether anyone is calling IN is
			// shown per commander, on their own row, which is more useful than one merged lamp.
			SelfIndicator->bShowReceive = false;
			IndicatorBox->AddChild(SelfIndicator);
			if (UHorizontalBoxSlot* BoxSlot = HeaderRow->AddChildToHorizontalBox(IndicatorBox))
			{
				BoxSlot->SetVerticalAlignment(VAlign_Center);
			}
		}

		UTextBlock* Section = MakeText(TEXT("TEAM COMMANDERS"), S.FontSize - 1, true, S.AccentColor, 150);
		if (UVerticalBoxSlot* ColumnSlot = Column->AddChildToVerticalBox(Section))
		{
			ColumnSlot->SetPadding(FMargin(16.f, 14.f, 16.f, 6.f));
		}

		// One card holds the rows, like a team card on the console.
		UBorder* Card = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass());
		Card->SetBrush(TSLobbyConsoleUI::MakeRoundedBrush(S.CardColor, S.CornerRadius));
		Card->SetPadding(FMargin(12.f, 8.f, 12.f, 10.f));
		if (UVerticalBoxSlot* ColumnSlot = Column->AddChildToVerticalBox(Card))
		{
			ColumnSlot->SetPadding(FMargin(16.f, 0.f));
		}
		RowsBox = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());
		Card->SetContent(RowsBox);

		const int32 RowCount = FMath::Clamp(NumTeamRows, 1, PanelTeams.Num());
		TeamButtons.Reset();
		TeamLabels.Reset();
		TeamIndicators.Reset();

		for (int32 Index = 0; Index < RowCount; ++Index)
		{
			UHorizontalBox* Row = WidgetTree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass());

			UButton* Button = MakeButton(UTSTypeUtils::TeamIdToString(PanelTeams[Index]).ToUpper(), 72.f);
			TeamButtons.Add(Button);
			if (UHorizontalBoxSlot* BoxSlot = Row->AddChildToHorizontalBox(Button))
			{
				BoxSlot->SetVerticalAlignment(VAlign_Center);
			}

			UTextBlock* Label = MakeText(TEXT(""), S.FontSize, false, S.MutedTextColor);
			TeamLabels.Add(Label);
			if (UHorizontalBoxSlot* BoxSlot = Row->AddChildToHorizontalBox(Label))
			{
				BoxSlot->SetPadding(FMargin(10.f, 0.f, 6.f, 0.f));
				BoxSlot->SetVerticalAlignment(VAlign_Center);
				BoxSlot->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
			}

			// The indicator paints and carries no desired size, so the USizeBox is mandatory.
			USizeBox* IndicatorBox = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
			IndicatorBox->SetWidthOverride(IndicatorWidth);
			IndicatorBox->SetHeightOverride(IndicatorHeight);

			UTSVoiceIndicatorWidget* Indicator = WidgetTree->ConstructWidget<UTSVoiceIndicatorWidget>(UTSVoiceIndicatorWidget::StaticClass());
			// Receive only: this lamp is that commander calling the host. What the host is sending
			// is one decision for the whole net, shown once in the header.
			Indicator->bShowTransmit = false;
			TeamIndicators.Add(Indicator);
			IndicatorBox->AddChild(Indicator);

			if (UHorizontalBoxSlot* BoxSlot = Row->AddChildToHorizontalBox(IndicatorBox))
			{
				BoxSlot->SetVerticalAlignment(VAlign_Center);
			}

			if (UVerticalBoxSlot* ColumnSlot = RowsBox->AddChildToVerticalBox(Row))
			{
				ColumnSlot->SetPadding(FMargin(0.f, 2.f));
			}
		}

		for (int32 Index = 0; Index < TeamButtons.Num(); ++Index)
		{
			Hints.Add(TeamButtons[Index], FString::Printf(TEXT("Talk to the %s commander: tick one or several teams, then hold the talk key"),
				*UTSTypeUtils::TeamIdToString(PanelTeams[Index])));
		}

		// UButton::OnClicked carries no payload, so each team gets its own handler.
		if (TeamButtons.IsValidIndex(0) && TeamButtons[0]) { TeamButtons[0]->OnClicked.AddUniqueDynamic(this, &UTSHostVoicePanelWidget::OnTeamAClicked); }
		if (TeamButtons.IsValidIndex(1) && TeamButtons[1]) { TeamButtons[1]->OnClicked.AddUniqueDynamic(this, &UTSHostVoicePanelWidget::OnTeamBClicked); }
		if (TeamButtons.IsValidIndex(2) && TeamButtons[2]) { TeamButtons[2]->OnClicked.AddUniqueDynamic(this, &UTSHostVoicePanelWidget::OnTeamCClicked); }
		if (TeamButtons.IsValidIndex(3) && TeamButtons[3]) { TeamButtons[3]->OnClicked.AddUniqueDynamic(this, &UTSHostVoicePanelWidget::OnTeamDClicked); }

		// All / none, because "address every commander at once" is the most common thing a host
		// wants and ticking four boxes for it would be silly.
		{
			UHorizontalBox* ActionRow = WidgetTree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass());

			SelectAllButton = MakeButton(TEXT("ALL"), 52.f);
			SelectAllButton->OnClicked.AddUniqueDynamic(this, &UTSHostVoicePanelWidget::OnSelectAllClicked);
			Hints.Add(SelectAllButton, TEXT("Address every team commander at once"));
			if (UHorizontalBoxSlot* BoxSlot = ActionRow->AddChildToHorizontalBox(SelectAllButton))
			{
				BoxSlot->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
			}

			ClearButton = MakeButton(TEXT("NONE"), 52.f);
			ClearButton->OnClicked.AddUniqueDynamic(this, &UTSHostVoicePanelWidget::OnClearClicked);
			Hints.Add(ClearButton, TEXT("Address nobody - the talk key then sends to no one"));
			if (UHorizontalBoxSlot* BoxSlot = ActionRow->AddChildToHorizontalBox(ClearButton))
			{
				BoxSlot->SetPadding(FMargin(3.f, 0.f, 0.f, 0.f));
				BoxSlot->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
			}

			if (UVerticalBoxSlot* ColumnSlot = Column->AddChildToVerticalBox(ActionRow))
			{
				ColumnSlot->SetPadding(FMargin(16.f, 8.f, 16.f, 0.f));
			}
		}

		FooterText = MakeText(TEXT(""), S.FontSize - 1, false, S.MutedTextColor);
		FooterText->SetAutoWrapText(true);
		if (UVerticalBoxSlot* ColumnSlot = Column->AddChildToVerticalBox(FooterText))
		{
			ColumnSlot->SetPadding(FMargin(16.f, 8.f, 16.f, 14.f));
		}
	}

	return Super::RebuildWidget();
}

ATSTankPlayerController* UTSHostVoicePanelWidget::GetOwningTankController() const
{
	return Cast<ATSTankPlayerController>(GetOwningPlayer());
}

ATSTankPlayerState* UTSHostVoicePanelWidget::GetOwningTankPlayerState() const
{
	const APlayerController* PlayerController = GetOwningPlayer();
	return PlayerController ? Cast<ATSTankPlayerState>(PlayerController->PlayerState) : nullptr;
}

float UTSHostVoicePanelWidget::GetPulseSeconds() const
{
	if (const UWorld* World = GetWorld())
	{
		return World->GetRealTimeSeconds();
	}
	return static_cast<float>(FApp::GetCurrentTime());
}

void UTSHostVoicePanelWidget::ToggleTeam(ETSTeamId Team)
{
	if (ATSTankPlayerController* PlayerController = GetOwningTankController())
	{
		PlayerController->ToggleCommandVoiceTarget(Team);
	}
}

void UTSHostVoicePanelWidget::OnTeamAClicked() { ToggleTeam(ETSTeamId::TeamA); }
void UTSHostVoicePanelWidget::OnTeamBClicked() { ToggleTeam(ETSTeamId::TeamB); }
void UTSHostVoicePanelWidget::OnTeamCClicked() { ToggleTeam(ETSTeamId::TeamC); }
void UTSHostVoicePanelWidget::OnTeamDClicked() { ToggleTeam(ETSTeamId::TeamD); }

void UTSHostVoicePanelWidget::OnSelectAllClicked()
{
	if (ATSTankPlayerController* PlayerController = GetOwningTankController())
	{
		TArray<ETSTeamId> All;
		for (int32 Index = 0; Index < FMath::Clamp(NumTeamRows, 1, PanelTeams.Num()); ++Index)
		{
			All.Add(PanelTeams[Index]);
		}
		PlayerController->SetCommandVoiceTargets(All);
	}
}

void UTSHostVoicePanelWidget::OnClearClicked()
{
	if (ATSTankPlayerController* PlayerController = GetOwningTankController())
	{
		PlayerController->SetCommandVoiceTargets(TArray<ETSTeamId>());
	}
}

void UTSHostVoicePanelWidget::StyleSelectionButton(UButton* Button, bool bSelected) const
{
	if (!Button)
	{
		return;
	}

	// A ticked team is the CURRENT choice: green, as the console marks a player's current seat.
	TSLobbyConsoleUI::ApplyButtonColor(Button, bSelected ? Style.ButtonSelectedColor : Style.ButtonIdleColor, Style);
}

void UTSHostVoicePanelWidget::NativeTick(const FGeometry& MyGeometry, float InDeltaTime)
{
	Super::NativeTick(MyGeometry, InDeltaTime);
	RefreshPanel();
}

void UTSHostVoicePanelWidget::RefreshPanel()
{
	const ATSTankPlayerController* PlayerController = GetOwningTankController();
	const ATSTankPlayerState* PlayerState = GetOwningTankPlayerState();
	const UTSVoiceRouterSubsystem* Router = UTSVoiceRouterSubsystem::Get(this);

	const float Pulse = GetPulseSeconds();
	const bool bTransmitting = PlayerState && PlayerState->IsVoiceTransmitting();

	if (SelfIndicator)
	{
		SelfIndicator->SetIndicatorState(bTransmitting, false, Pulse);
	}

	int32 SelectedCount = 0;

	for (int32 Index = 0; Index < TeamButtons.Num(); ++Index)
	{
		const ETSTeamId Team = PanelTeams[Index];
		const bool bSelected = PlayerState && PlayerState->IsAddressingTeam(Team);
		SelectedCount += bSelected ? 1 : 0;

		StyleSelectionButton(TeamButtons[Index], bSelected);

		const ATSTankPlayerState* Commander = Router ? Router->FindCommanderForTeam(Team) : nullptr;

		// Receiving is asked of the commander's own state, NOT of the host's selection: the host
		// always hears a commander who keys up on the command net, and hiding that until the team
		// happened to be ticked would make the panel lie about an incoming call.
		const bool bCommanderCalling = Router && Router->IsTeamCommanderTransmitting(Team);

		if (TeamIndicators.IsValidIndex(Index) && TeamIndicators[Index])
		{
			TeamIndicators[Index]->SetIndicatorState(false, bCommanderCalling, Pulse);
		}

		if (TeamLabels.IsValidIndex(Index) && TeamLabels[Index])
		{
			FString RowText;
			FLinearColor RowColour = Style.MutedTextColor;

			if (!Commander)
			{
				RowText = TEXT("no commander");
			}
			else if (bCommanderCalling)
			{
				RowText = Commander->GetPlayerName() + TEXT("  \u00B7  CALLING");
				RowColour = Style.ButtonSelectedColor * 1.6f;
			}
			else
			{
				// Saying which net they are on matters: a commander sitting on CREW will still HEAR
				// the host (the host outranks the channel selector), but is listening to their tank
				// and may not answer straight away. That is worth knowing before wondering why.
				const bool bOnCommandNet = Commander->GetVoiceChannel() == ETSVoiceChannel::Command;
				RowText = FString::Printf(TEXT("%s  \u00B7  on %s"),
					*Commander->GetPlayerName(),
					bOnCommandNet ? TEXT("command") : TEXT("crew"));
				RowColour = bOnCommandNet ? Style.TextColor : Style.MutedTextColor;
			}

			TeamLabels[Index]->SetText(FText::FromString(RowText));
			TeamLabels[Index]->SetColorAndOpacity(FSlateColor(RowColour));
		}
	}

	if (FooterText)
	{
		const FString KeyName = PlayerController ? PlayerController->PushToTalkKeyDisplayName() : TEXT("PTT");
		FooterText->SetText(FText::FromString(SelectedCount == 0
			? FString::Printf(TEXT("select a team, then hold %s to talk"), *KeyName)
			: FString::Printf(TEXT("hold %s to talk to %d commander%s"), *KeyName, SelectedCount, SelectedCount == 1 ? TEXT("") : TEXT("s"))));
	}
}

UWidget* UTSHostVoicePanelWidget::GetDrawerContent() const
{
	return RootBorder;
}

FString UTSHostVoicePanelWidget::GetHoveredHint() const
{
	for (const TPair<TObjectPtr<UWidget>, FString>& Hint : Hints)
	{
		if (Hint.Key && Hint.Key->IsHovered())
		{
			return Hint.Value;
		}
	}
	return FString();
}

int32 UTSHostVoicePanelWidget::GetCallingCount() const
{
	const UTSVoiceRouterSubsystem* Router = UTSVoiceRouterSubsystem::Get(this);
	int32 Calling = 0;
	for (int32 Index = 0; Router && Index < FMath::Clamp(NumTeamRows, 1, PanelTeams.Num()); ++Index)
	{
		Calling += Router->IsTeamCommanderTransmitting(PanelTeams[Index]) ? 1 : 0;
	}
	return Calling;
}

int32 UTSHostVoicePanelWidget::GetAddressedCount() const
{
	const ATSTankPlayerState* PlayerState = GetOwningTankPlayerState();
	return PlayerState ? PlayerState->GetCommandVoiceTargets().Num() : 0;
}

FString UTSHostVoicePanelWidget::BuildPanelDebugString() const
{
	const ATSTankPlayerState* PlayerState = GetOwningTankPlayerState();

	FString Selected;
	if (PlayerState)
	{
		for (const ETSTeamId Team : PlayerState->GetCommandVoiceTargets())
		{
			Selected += UTSTypeUtils::TeamIdToString(Team) + TEXT(" ");
		}
	}

	return FString::Printf(TEXT("[HostVoicePanel] tx=%d rows=%d selected=[%s]"),
		PlayerState && PlayerState->IsVoiceTransmitting() ? 1 : 0,
		TeamButtons.Num(),
		*Selected.TrimEnd());
}
