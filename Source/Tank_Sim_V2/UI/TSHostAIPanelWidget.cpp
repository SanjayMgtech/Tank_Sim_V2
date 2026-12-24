#include "UI/TSHostAIPanelWidget.h"

#include "Blueprint/WidgetLayoutLibrary.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/Button.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "UI/TSConsoleDropdown.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Pawn.h"
#include "Player/TSTankPlayerController.h"
#include "Styling/CoreStyle.h"
#include "Tank/TSTankAIComponent.h"
#include "UI/TSHostDockWidget.h"
#include "UI/TSRoleDebugRowWidget.h"
#include "UI/TSWidgetPaintUtils.h"

// Named, not anonymous: this module is a unity build (see TSWidgetPaintUtils.h).
namespace TSHostAIPanel
{
	struct FTankChoice { const TCHAR* ShortName; const TCHAR* Label; const TCHAR* ClassToken; };
	const FTankChoice Tanks[] = {
		{ TEXT("t90"), TEXT("T-90"), TEXT("T90") }, { TEXT("t72"), TEXT("T-72M1"), TEXT("T72") }, { TEXT("leopard2a7"), TEXT("Leopard 2A7"), TEXT("Leopard2A7") },
		{ TEXT("m1a2"), TEXT("M1A2"), TEXT("M1A2") }, { TEXT("merkava"), TEXT("Merkava"), TEXT("Merkava") },
		{ TEXT("proxy"), TEXT("Proxy"), TEXT("Proxy") }, { TEXT("vk1602"), TEXT("VK 16.02"), TEXT("VK1602") } };
	const ETSTeamId Sides[] = { ETSTeamId::None, ETSTeamId::TeamA, ETSTeamId::TeamB, ETSTeamId::TeamC, ETSTeamId::TeamD };
	const ETSAIDifficulty Skills[] = { ETSAIDifficulty::Basic, ETSAIDifficulty::Adaptive, ETSAIDifficulty::Elite };
	const ETSAIFormation Formations[] = { ETSAIFormation::Wedge, ETSAIFormation::Line, ETSAIFormation::Column,
		ETSAIFormation::EchelonLeft, ETSAIFormation::EchelonRight };
	const ETSHostAIRangeDisplay RangeModes[] = { ETSHostAIRangeDisplay::All, ETSHostAIRangeDisplay::Selected, ETSHostAIRangeDisplay::Off };
	constexpr int32 MaxCount = 8;

	// The one colour the console has no entry for: a destroyed tank.
	const FLinearColor Wreck(0.5f, 0.5f, 0.5f, 1.f);

	template <typename T, int32 N>
	int32 IndexOf(const T (&Array)[N], const T& Value)
	{
		for (int32 i = 0; i < N; ++i) { if (Array[i] == Value) { return i; } }
		return 0;
	}

	FString SideLabel(ETSTeamId Team)
	{
		return Team == ETSTeamId::None ? TEXT("Enemy (OPFOR)") : FString::Printf(TEXT("With %s"), *UTSTypeUtils::TeamIdToString(Team));
	}

	FString SideShort(ETSTeamId Team)
	{
		return Team == ETSTeamId::None ? TEXT("ENEMY") : FString::Printf(TEXT("WITH %s"), *UTSTypeUtils::TeamIdToString(Team).ToUpper());
	}

	FString SkillName(ETSAIDifficulty Skill)
	{
		switch (Skill)
		{
		case ETSAIDifficulty::Basic:	return TEXT("Basic");
		case ETSAIDifficulty::Elite:	return TEXT("Elite");
		case ETSAIDifficulty::Custom:	return TEXT("Custom");
		default:						return TEXT("Adaptive");
		}
	}

	int32 Metres(float Cm) { return FMath::RoundToInt(Cm / 100.f); }

	FString SkillOption(ETSAIDifficulty Skill)
	{
		return FString::Printf(TEXT("%s  \u00B7  sees %d m"), *SkillName(Skill), Metres(UTSTankAIComponent::DetectionRangeFor(Skill)));
	}

	FString RangeOption(ETSHostAIRangeDisplay Mode)
	{
		return Mode == ETSHostAIRangeDisplay::All ? TEXT("All troops") : Mode == ETSHostAIRangeDisplay::Selected ? TEXT("Selected only") : TEXT("Off");
	}

	FString StateLabel(ETSAIState State)
	{
		switch (State)
		{
		case ETSAIState::Patrol:	return TEXT("Patrolling");
		case ETSAIState::Formation:	return TEXT("In formation");
		case ETSAIState::Engage:	return TEXT("ENGAGING");
		case ETSAIState::Search:	return TEXT("Searching");
		case ETSAIState::Recover:	return TEXT("Unsticking");
		case ETSAIState::TakeCover:	return TEXT("Taking cover");
		case ETSAIState::Withdraw:	return TEXT("Withdrawing");
		case ETSAIState::Bounding:	return TEXT("Advancing");
		case ETSAIState::Dead:		return TEXT("Destroyed");
		default:					return TEXT("Holding");
		}
	}

	FString TankLabelFor(const AActor* Tank)
	{
		const FString ClassName = Tank ? Tank->GetClass()->GetName() : FString();
		for (const FTankChoice& Choice : Tanks)
		{
			if (ClassName.Contains(Choice.ClassToken)) { return Choice.Label; }
		}
		return TEXT("Tank");
	}

	FSlateFontInfo Font(bool bBold, int32 Size, int32 LetterSpacing = 0)
	{
		FSlateFontInfo Info = FCoreStyle::GetDefaultFontStyle(bBold ? "Bold" : "Regular", Size);
		Info.LetterSpacing = LetterSpacing;
		return Info;
	}

	bool Project(APlayerController* PC, const FVector& World, FVector2D& OutScreen)
	{
		return UWidgetLayoutLibrary::ProjectWorldLocationToWidgetPosition(PC, World, OutScreen, false);
	}

	void DrawPolyline(FSlateWindowElementList& Out, int32 Layer, const FGeometry& Geometry, const TArray<FVector2D>& Points,
		const FLinearColor& Colour, float Thickness)
	{
		if (Points.Num() > 1)
		{
			FSlateDrawElement::MakeLines(Out, Layer, Geometry.ToPaintGeometry(), Points, ESlateDrawEffect::None, Colour, true, Thickness);
		}
	}

	void DrawScreenCircle(FSlateWindowElementList& Out, int32 Layer, const FGeometry& Geometry, const FVector2D& Centre,
		float Radius, const FLinearColor& Colour, float Thickness)
	{
		TArray<FVector2D> Ring;
		TSWidgetPaint::AppendCircle(Ring, Centre, Radius, 20);
		DrawPolyline(Out, Layer, Geometry, Ring, Colour, Thickness);
	}

	// A circle ON THE GROUND around Centre, drawn in perspective. Broken wherever it leaves the screen
	// (or passes behind the camera) so it never draws a line across the view. The label sits on the
	// part of the ring nearest the bottom of the screen, which is the part nearest the camera.
	void DrawWorldRing(APlayerController* PC, FSlateWindowElementList& Out, int32 Layer, const FGeometry& Geometry,
		const FVector& Centre, float Radius, const FLinearColor& Colour, float Thickness, const FString& RingLabel,
		const FSlateFontInfo& LabelFont)
	{
		constexpr int32 Segments = 72;
		const FVector2D Size = Geometry.GetLocalSize();
		const float MaxJump = Size.Size() * 0.5f;

		TArray<FVector2D> Run;
		FVector2D LabelAt = FVector2D::ZeroVector;
		bool bHasLabel = false;
		FVector2D Previous = FVector2D::ZeroVector;
		bool bPrevious = false;
		for (int32 i = 0; i <= Segments; ++i)
		{
			const float Angle = 2.f * UE_PI * i / Segments;
			const FVector P = Centre + FVector(FMath::Cos(Angle) * Radius, FMath::Sin(Angle) * Radius, 0.f);
			FVector2D S;
			const bool bOn = Project(PC, P, S) && S.X > -Size.X && S.X < 2.f * Size.X && S.Y > -Size.Y && S.Y < 2.f * Size.Y;
			if (!bOn || (bPrevious && FVector2D::Distance(S, Previous) > MaxJump))
			{
				DrawPolyline(Out, Layer, Geometry, Run, Colour, Thickness);
				Run.Reset();
			}
			if (bOn)
			{
				Run.Add(S);
				if (S.X > 40.f && S.X < Size.X - 40.f && S.Y > 20.f && S.Y < Size.Y - 20.f && (!bHasLabel || S.Y > LabelAt.Y))
				{
					LabelAt = S;
					bHasLabel = true;
				}
			}
			Previous = S;
			bPrevious = bOn;
		}
		DrawPolyline(Out, Layer, Geometry, Run, Colour, Thickness);
		if (bHasLabel && !RingLabel.IsEmpty())
		{
			TSWidgetPaint::DrawCentredText(Out, Layer, Geometry, RingLabel, LabelAt + FVector2D(0.f, -10.f), LabelFont, Colour);
		}
	}

	bool HasMember(const FTSHostAITroopView& Troop, const APawn* Tank)
	{
		return Tank && Troop.MemberPawns.ContainsByPredicate([Tank](const TWeakObjectPtr<APawn>& P) { return P.Get() == Tank; });
	}

	// Sight ring and fire ring. When they are the same size (Basic) draw one, labelled with both.
	void DrawRangeRings(APlayerController* PC, FSlateWindowElementList& Out, int32 Layer, const FGeometry& Geometry,
		const FVector& Centre, float Detect, float Engage, const FLinearColor& Colour, float Alpha, float Thickness,
		const TCHAR* Prefix, const FSlateFontInfo& LabelFont)
	{
		if (FMath::IsNearlyEqual(Detect, Engage, 50.f))
		{
			DrawWorldRing(PC, Out, Layer, Geometry, Centre, Detect, Colour.CopyWithNewOpacity(0.9f * Alpha), Thickness + 0.5f,
				FString::Printf(TEXT("%sSEES + FIRES %d M"), Prefix, Metres(Detect)), LabelFont);
			return;
		}
		DrawWorldRing(PC, Out, Layer, Geometry, Centre, Detect, Colour.CopyWithNewOpacity(0.55f * Alpha), Thickness,
			FString::Printf(TEXT("%sSEES %d M"), Prefix, Metres(Detect)), LabelFont);
		DrawWorldRing(PC, Out, Layer, Geometry, Centre, Engage, Colour.CopyWithNewOpacity(0.9f * Alpha), Thickness + 0.5f,
			FString::Printf(TEXT("%sFIRES %d M"), Prefix, Metres(Engage)), LabelFont);
	}

	// A small card over the world, in the console's card style: rounded backing, a coloured stripe
	// across the top, lines of text centred on Centre.
	void DrawCardLabel(FSlateWindowElementList& Out, int32 Layer, const FGeometry& Geometry, const FSlateBrush* Round,
		const FSlateBrush* Solid, const FLinearColor& Backing, const FLinearColor& Stripe,
		const TArray<TTuple<FString, FLinearColor, FSlateFontInfo>>& Lines, const FVector2D& Centre, const FVector2D& Padding)
	{
		FVector2D BoxSize(0.f, 0.f);
		for (const TTuple<FString, FLinearColor, FSlateFontInfo>& Line : Lines)
		{
			const FVector2D LineSize = TSWidgetPaint::MeasureText(Line.Get<0>(), Line.Get<2>());
			BoxSize.X = FMath::Max(BoxSize.X, LineSize.X);
			BoxSize.Y += LineSize.Y;
		}
		const FVector2D TopLeft = Centre - BoxSize * 0.5f - Padding;
		const FVector2D Outer = BoxSize + Padding * 2.f;
		FSlateDrawElement::MakeBox(Out, Layer, Geometry.ToPaintGeometry(FVector2f(Outer), FSlateLayoutTransform(FVector2f(TopLeft))),
			Round, ESlateDrawEffect::None, Backing);
		FSlateDrawElement::MakeBox(Out, Layer + 1,
			Geometry.ToPaintGeometry(FVector2f(Outer.X - 8.f, 3.f), FSlateLayoutTransform(FVector2f(TopLeft + FVector2D(4.f, 0.f)))),
			Solid, ESlateDrawEffect::None, Stripe);

		float Y = TopLeft.Y + Padding.Y + 1.f;
		for (const TTuple<FString, FLinearColor, FSlateFontInfo>& Line : Lines)
		{
			const FVector2D LineSize = TSWidgetPaint::MeasureText(Line.Get<0>(), Line.Get<2>());
			TSWidgetPaint::DrawTextAt(Out, Layer + 1, Geometry, Line.Get<0>(), FVector2D(Centre.X - LineSize.X * 0.5f, Y), Line.Get<2>(), Line.Get<1>());
			Y += LineSize.Y;
		}
	}

	// A route as a closed loop (the troop drives back to the start), numbered.
	void DrawRoute(APlayerController* PC, FSlateWindowElementList& Out, int32 Layer, const FGeometry& Geometry,
		const TArray<FVector>& Points, const FLinearColor& Colour, const FSlateFontInfo& LabelFont, bool bNumberFromStart)
	{
		TArray<FVector2D> Screen;
		TArray<bool> OnScreen;
		for (const FVector& P : Points)
		{
			FVector2D S;
			OnScreen.Add(Project(PC, P + FVector(0, 0, 100), S));
			Screen.Add(S);
		}
		for (int32 i = 0; i < Screen.Num(); ++i)
		{
			const int32 Next = (i + 1) % Screen.Num();
			if (Screen.Num() > 1 && OnScreen[i] && OnScreen[Next])
			{
				// The closing leg back to the start is fainter, so the direction of travel reads.
				DrawPolyline(Out, Layer, Geometry, { Screen[i], Screen[Next] }, Next == 0 ? Colour.CopyWithNewOpacity(Colour.A * 0.45f) : Colour, 2.f);
			}
			if (OnScreen[i])
			{
				const bool bStart = bNumberFromStart && i == 0;
				DrawScreenCircle(Out, Layer, Geometry, Screen[i], bStart ? 12.f : 8.f, Colour, 2.f);
				TSWidgetPaint::DrawCentredText(Out, Layer, Geometry, bStart ? TEXT("START") : FString::FromInt(bNumberFromStart ? i : i + 1),
					Screen[i] - FVector2D(0.f, 22.f), LabelFont, Colour);
			}
		}
	}
}

UTSHostAIPanelWidget::UTSHostAIPanelWidget(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
	// The widget covers the whole viewport (so it can draw over the world anywhere) but only its
	// buttons may take clicks - everything else must fall through to the world.
	SetVisibility(ESlateVisibility::SelfHitTestInvisible);
	SolidBrush.DrawAs = ESlateBrushDrawType::Image;
	SolidBrush.TintColor = FSlateColor(FLinearColor::White);
	RoundBrush = TSLobbyConsoleUI::MakeRoundedBrush(FLinearColor::White, Style.CornerRadius);
}

FLinearColor UTSHostAIPanelWidget::SideColour(ETSTeamId Team) const
{
	// OPFOR is hostile to everyone, so it takes the console's danger red; a friendly troop wears its team's colour.
	return Team == ETSTeamId::None ? Style.DangerColor : Style.GetTeamColor(Team);
}

UTextBlock* UTSHostAIPanelWidget::MakeText(const FString& Text, int32 InFontSize, bool bBold, const FLinearColor& Colour, int32 LetterSpacing)
{
	UTextBlock* Block = WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass());
	Block->SetText(FText::FromString(Text));
	Block->SetColorAndOpacity(FSlateColor(Colour));
	TSLobbyConsoleUI::SetFont(Block, InFontSize, bBold, LetterSpacing);
	return Block;
}

UButton* UTSHostAIPanelWidget::MakeButton(const FString& Label, UTextBlock*& OutText, const FString& Hint, const FLinearColor& Base)
{
	UButton* Button = WidgetTree->ConstructWidget<UButton>(UButton::StaticClass());
	// A focusable button swallows WASD under FInputModeGameAndUI once clicked (see UTSRoleDebugRowWidget).
	UTSRoleDebugRowWidget::MakeButtonNonFocusable(Button);
	TSLobbyConsoleUI::ApplyButtonColor(Button, Base, Style);
	// No tooltip: the dock's hint line says what the hovered control does, in one fixed place.
	Hints.Add(Button, Hint);
	OutText = MakeText(Label, Style.FontSize - 3, true, Style.TextColor, 60);
	OutText->SetJustification(ETextJustify::Center);
	Button->SetContent(OutText);
	return Button;
}

UComboBoxString* UTSHostAIPanelWidget::MakeDropdown(const TArray<FString>& Options, const FString& Hint)
{
	UTSConsoleDropdown* Combo = WidgetTree->ConstructWidget<UTSConsoleDropdown>(UTSConsoleDropdown::StaticClass());
	Combo->ApplyConsoleStyle(Style, Style.FontSize - 1);
	for (const FString& Option : Options)
	{
		Combo->AddOption(Option);
	}
	Hints.Add(Combo, Hint);
	return Combo;
}

void UTSHostAIPanelWidget::SelectQuietly(UComboBoxString* Combo, int32 Index)
{
	// Only when it differs: SetSelectedIndex fires OnSelectionChanged (as Direct, which the handlers ignore).
	if (Combo && Combo->GetSelectedIndex() != Index)
	{
		if (Index < 0)
		{
			Combo->ClearSelection();
		}
		else
		{
			Combo->SetSelectedIndex(Index);
		}
	}
}

UWidget* UTSHostAIPanelWidget::GetDrawerContent() const
{
	return PanelBorder;
}

void UTSHostAIPanelWidget::SetDockedLeft(float X)
{
	if (!bDockedLeftSet && PanelSlot)
	{
		// First placement: jump there rather than sliding in from wherever the default was.
		PanelSlot->SetPosition(FVector2D(X, ScreenPosition.Y));
	}
	DockedLeft = X;
	bDockedLeftSet = true;
}

FString UTSHostAIPanelWidget::GetHoveredHint() const
{
	for (const TPair<TObjectPtr<UWidget>, FString>& Hint : Hints)
	{
		if (Hint.Key && Hint.Key->IsVisible() && Hint.Key->IsHovered())
		{
			return Hint.Value;
		}
	}
	return FString();
}

FString UTSHostAIPanelWidget::GetGuidance() const
{
	switch (Mode)
	{
	case ETSHostAIToolMode::PlaceStart:
		return TEXT("Step 2  \u00B7  click the ground where the troop starts  \u00B7  Esc cancels");
	case ETSHostAIToolMode::AddRoute:
		return Pending.Route.Num() == 0
			? TEXT("Step 3  \u00B7  click to add route points (driven in a loop), or SPAWN TROOP now to hold at the start  \u00B7  right click undoes")
			: FString::Printf(TEXT("Step 3  \u00B7  %d route point(s)  \u00B7  click to add more  \u00B7  Enter or SPAWN TROOP sends it  \u00B7  right click undoes"), Pending.Route.Num());
	default:
		return SelectedTank.IsValid() ? TEXT("Selected troop  \u00B7  change its skill or remove it  \u00B7  DONE, Esc or a click on empty ground goes back") : FString();
	}
}

int32 UTSHostAIPanelWidget::GetAliveTankCount() const
{
	int32 Alive = 0;
	for (const FTSHostAITroopView& Troop : Troops)
	{
		Alive += Troop.Alive;
	}
	return Alive;
}

TSharedRef<SWidget> UTSHostAIPanelWidget::RebuildWidget()
{
	if (WidgetTree && !WidgetTree->RootWidget)
	{
		// The house look: whatever the lobby console is wearing (docs/claude/ui-style.md).
		if (const ATSTankPlayerController* PC = Cast<ATSTankPlayerController>(GetOwningPlayer()))
		{
			Style = PC->GetLobbyConsoleStyle();
		}
		RoundBrush = TSLobbyConsoleUI::MakeRoundedBrush(FLinearColor::White, Style.CornerRadius);
		const FTSLobbyConsoleStyle& S = Style;

		UCanvasPanel* Canvas = WidgetTree->ConstructWidget<UCanvasPanel>(UCanvasPanel::StaticClass());
		WidgetTree->RootWidget = Canvas;

		UBorder* Panel = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass());
		PanelBorder = Panel;
		Panel->SetBrush(TSLobbyConsoleUI::MakeRoundedBrush(S.PanelColor, S.CornerRadius + 4.f));
		Panel->SetPadding(FMargin(0.f));
		Panel->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
		if (UCanvasPanelSlot* CanvasSlot = Cast<UCanvasPanelSlot>(Canvas->AddChild(Panel)))
		{
			// Top-left, beside the lobby console: the dock moves the X (SetDockedLeft) and keeps the
			// bottom of the screen clear for the battlefield.
			CanvasSlot->SetAnchors(FAnchors(0.f, 0.f, 0.f, 0.f));
			CanvasSlot->SetAlignment(FVector2D(0.f, 0.f));
			CanvasSlot->SetPosition(bDockedLeftSet ? FVector2D(DockedLeft, ScreenPosition.Y) : ScreenPosition);
			CanvasSlot->SetAutoSize(true);
			PanelSlot = CanvasSlot;
		}

		USizeBox* PanelSize = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
		PanelSize->SetWidthOverride(PanelWidth);
		Panel->SetContent(PanelSize);

		UVerticalBox* Column = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());
		PanelSize->AddChild(Column);

		auto Pad = [](UWidget* InWidget, const FMargin& InPadding)
		{
			if (UVerticalBoxSlot* VSlot = Cast<UVerticalBoxSlot>(InWidget->Slot))
			{
				VSlot->SetPadding(InPadding);
			}
		};
		auto AddRow = [this](UVerticalBox* Box, std::initializer_list<UWidget*> Widgets, const FMargin& RowPadding)
		{
			UHorizontalBox* Row = WidgetTree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass());
			int32 Index = 0;
			for (UWidget* W : Widgets)
			{
				if (UHorizontalBoxSlot* BoxSlot = Row->AddChildToHorizontalBox(W))
				{
					BoxSlot->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
					BoxSlot->SetPadding(FMargin(Index == 0 ? 0.f : 3.f, 0.f, 0.f, 0.f));
					BoxSlot->SetVerticalAlignment(VAlign_Center);
				}
				++Index;
			}
			if (UVerticalBoxSlot* ColumnSlot = Box->AddChildToVerticalBox(Row))
			{
				ColumnSlot->SetPadding(RowPadding);
			}
		};
		// A card: rounded CardColor, a stripe across the top (coloured per refresh), padded inner column.
		auto MakeCard = [this, &S](UVerticalBox* Parent, TObjectPtr<UBorder>& OutStripe) -> UVerticalBox*
		{
			UBorder* Card = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass());
			Card->SetBrush(TSLobbyConsoleUI::MakeRoundedBrush(S.CardColor, S.CornerRadius));
			Card->SetPadding(FMargin(0.f));
			Card->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
			if (UVerticalBoxSlot* CardSlot = Parent->AddChildToVerticalBox(Card))
			{
				CardSlot->SetPadding(FMargin(16.f, 0.f));
			}
			UVerticalBox* CardColumn = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());
			Card->SetContent(CardColumn);
			USizeBox* StripeSize = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
			StripeSize->SetHeightOverride(4.f);
			OutStripe = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass());
			StripeSize->AddChild(OutStripe);
			CardColumn->AddChildToVerticalBox(StripeSize);
			UVerticalBox* Inner = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());
			if (UVerticalBoxSlot* InnerSlot = CardColumn->AddChildToVerticalBox(Inner))
			{
				InnerSlot->SetPadding(FMargin(12.f, 8.f, 12.f, 10.f));
			}
			return Inner;
		};
		auto AddSection = [this, &S, &Pad](UVerticalBox* Box, const FString& Title)
		{
			UTextBlock* Section = MakeText(Title, S.FontSize - 1, true, S.AccentColor, 150);
			Box->AddChildToVerticalBox(Section);
			Pad(Section, FMargin(16.f, 14.f, 16.f, 6.f));
		};

		// ---- Header bar: accent bar, title, and the four steps of placing a troop -------------------
		// The panel shows ONE task at a time - set up, place, or the selected troop - never two at once.
		UBorder* Header = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass());
		Header->SetBrush(TSLobbyConsoleUI::MakeRoundedBrush(S.HeaderColor, S.CornerRadius + 4.f));
		Header->SetPadding(FMargin(16.f, 12.f));
		Header->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
		Column->AddChildToVerticalBox(Header);
		UVerticalBox* HeaderColumn = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());
		Header->SetContent(HeaderColumn);

		UHorizontalBox* TitleLine = WidgetTree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass());
		HeaderColumn->AddChildToVerticalBox(TitleLine);
		{
			USizeBox* AccentSize = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
			AccentSize->SetWidthOverride(4.f);
			AccentSize->SetHeightOverride(S.TitleFontSize + 6.f);
			UBorder* Accent = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass());
			Accent->SetBrush(TSLobbyConsoleUI::MakeRoundedBrush(S.AccentColor, 2.f));
			AccentSize->AddChild(Accent);
			if (UHorizontalBoxSlot* AccentSlot = TitleLine->AddChildToHorizontalBox(AccentSize))
			{
				AccentSlot->SetVerticalAlignment(VAlign_Center);
				AccentSlot->SetPadding(FMargin(0.f, 0.f, 10.f, 0.f));
			}
			TitleText = MakeText(TEXT("AI TROOPS"), S.TitleFontSize, true, S.TextColor, 80);
			if (UHorizontalBoxSlot* TitleSlot = TitleLine->AddChildToHorizontalBox(TitleText))
			{
				TitleSlot->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
				TitleSlot->SetVerticalAlignment(VAlign_Center);
			}
		}

		StepRow = WidgetTree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass());
		if (UVerticalBoxSlot* StepSlot = HeaderColumn->AddChildToVerticalBox(StepRow))
		{
			StepSlot->SetPadding(FMargin(14.f, 8.f, 0.f, 0.f));
		}
		{
			const TCHAR* StepNames[] = { TEXT("1 SET UP"), TEXT("2 START"), TEXT("3 ROUTE"), TEXT("4 SPAWN") };
			for (int32 i = 0; i < UE_ARRAY_COUNT(StepNames); ++i)
			{
				if (i > 0)
				{
					UTextBlock* Arrow = MakeText(TEXT("›"), S.FontSize - 2, false, S.MutedTextColor);
					if (UHorizontalBoxSlot* ArrowSlot = StepRow->AddChildToHorizontalBox(Arrow))
					{
						ArrowSlot->SetPadding(FMargin(8.f, 0.f));
						ArrowSlot->SetVerticalAlignment(VAlign_Center);
					}
				}
				UTextBlock* StepText = MakeText(StepNames[i], S.FontSize - 3, true, S.MutedTextColor, 80);
				if (UHorizontalBoxSlot* TextSlot = StepRow->AddChildToHorizontalBox(StepText))
				{
					TextSlot->SetVerticalAlignment(VAlign_Center);
				}
				StepTexts.Add(StepText);
			}
		}

		BodyBox = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());
		Column->AddChildToVerticalBox(BodyBox);
		UTextBlock* Unused = nullptr;

		// A full-width main action, as the console's START MATCH.
		auto MakeMainButton = [this, &S](const FString& Label, const FString& Hint, const FLinearColor& Base) -> UButton*
		{
			UTextBlock* LabelText = nullptr;
			UButton* Button = MakeButton(Label, LabelText, Hint, Base);
			TSLobbyConsoleUI::SetFont(LabelText, S.FontSize + 2, true, 120);
			Button->SetContent(nullptr);
			UBorder* Pad16 = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass());
			Pad16->SetBrushColor(FLinearColor::Transparent);
			Pad16->SetPadding(FMargin(16.f, 6.f));
			Pad16->SetHorizontalAlignment(HAlign_Center);
			Pad16->SetVisibility(ESlateVisibility::HitTestInvisible);
			Pad16->SetContent(LabelText);
			Button->SetContent(Pad16);
			return Button;
		};

		// ---- 1. SET UP: what the next troop is (only while nothing is being placed or selected) -----
		SetupBox = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());
		BodyBox->AddChildToVerticalBox(SetupBox);
		AddSection(SetupBox, TEXT("NEW TROOP"));
		UVerticalBox* NewCard = MakeCard(SetupBox, NewTroopStripe);
		auto AddSetting = [&](const FString& Name, UComboBoxString* Combo)
		{
			UTextBlock* NameText = MakeText(Name, S.FontSize - 3, true, S.MutedTextColor, 80);
			AddRow(NewCard, { NameText, Combo }, FMargin(0.f, 2.f));
		};
		{
			TArray<FString> TankOptions;
			for (const TSHostAIPanel::FTankChoice& Choice : TSHostAIPanel::Tanks) { TankOptions.Add(Choice.Label); }
			TankCombo = MakeDropdown(TankOptions, TEXT("Which tank the troop drives."));
			TankCombo->OnSelectionChanged.AddDynamic(this, &UTSHostAIPanelWidget::OnTankChosen);
			AddSetting(TEXT("TANK"), TankCombo);

			TArray<FString> CountOptions;
			for (int32 i = 1; i <= TSHostAIPanel::MaxCount; ++i) { CountOptions.Add(FString::FromInt(i)); }
			CountCombo = MakeDropdown(CountOptions, TEXT("How many tanks in the troop."));
			CountCombo->OnSelectionChanged.AddDynamic(this, &UTSHostAIPanelWidget::OnCountChosen);
			AddSetting(TEXT("COUNT"), CountCombo);

			TArray<FString> SideOptions;
			for (const ETSTeamId Side : TSHostAIPanel::Sides) { SideOptions.Add(TSHostAIPanel::SideLabel(Side)); }
			SideCombo = MakeDropdown(SideOptions, TEXT("Enemy (OPFOR) fights every team. 'With Team X' fights alongside that team."));
			SideCombo->OnSelectionChanged.AddDynamic(this, &UTSHostAIPanelWidget::OnSideChosen);
			AddSetting(TEXT("SIDE"), SideCombo);

			TArray<FString> SkillOptions;
			for (const ETSAIDifficulty Skill : TSHostAIPanel::Skills) { SkillOptions.Add(TSHostAIPanel::SkillOption(Skill)); }
			SkillCombo = MakeDropdown(SkillOptions,
				TEXT("Basic: slow, inaccurate, never retreats  ·  Adaptive: hull-down, withdraws when outnumbered  ·  Elite: fast, accurate, shoots and moves"));
			SkillCombo->OnSelectionChanged.AddDynamic(this, &UTSHostAIPanelWidget::OnSkillChosen);
			AddSetting(TEXT("SKILL"), SkillCombo);

			TArray<FString> FormationOptions;
			for (const ETSAIFormation Formation : TSHostAIPanel::Formations) { FormationOptions.Add(UTSTankAIComponent::FormationToString(Formation)); }
			FormationCombo = MakeDropdown(FormationOptions, TEXT("How the troop drives together."));
			FormationCombo->OnSelectionChanged.AddDynamic(this, &UTSHostAIPanelWidget::OnFormationChosen);
			AddSetting(TEXT("FORMATION"), FormationCombo);
		}
		PlaceButton = MakeMainButton(TEXT("PLACE ON MAP"), TEXT("Next: click the ground where the troop starts."), S.StartMatchColor);
		PlaceButton->OnClicked.AddDynamic(this, &UTSHostAIPanelWidget::OnPlaceClicked);
		AddRow(SetupBox, { PlaceButton }, FMargin(16.f, 10.f, 16.f, 0.f));

		// ---- 2-4. PLACING: the troop's settings are locked; only the placing controls show ---------
		PlacingBox = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());
		BodyBox->AddChildToVerticalBox(PlacingBox);
		AddSection(PlacingBox, TEXT("PLACING"));
		UVerticalBox* PlaceCard = MakeCard(PlacingBox, PlacingStripe);
		PlacingTitle = MakeText(TEXT(""), S.FontSize + 2, true, S.TextColor, 100);
		PlaceCard->AddChildToVerticalBox(PlacingTitle);
		PlacingText = MakeText(TEXT(""), S.FontSize - 1, false, S.MutedTextColor);
		PlacingText->SetAutoWrapText(true);
		PlaceCard->AddChildToVerticalBox(PlacingText);
		Pad(PlacingText, FMargin(0.f, 1.f, 0.f, 6.f));
		UndoButton = MakeButton(TEXT("UNDO POINT"), Unused, TEXT("Remove the last point you placed (right click)."), S.ButtonIdleColor);
		UndoButton->OnClicked.AddDynamic(this, &UTSHostAIPanelWidget::OnUndoClicked);
		CancelButton = MakeButton(TEXT("CANCEL"), Unused, TEXT("Stop placing; nothing is spawned (Esc)."), S.ButtonBlockedColor);
		CancelButton->OnClicked.AddDynamic(this, &UTSHostAIPanelWidget::OnCancelClicked);
		AddRow(PlaceCard, { UndoButton, CancelButton }, FMargin(0.f, 2.f));
		SpawnButton = MakeMainButton(TEXT("SPAWN TROOP"), TEXT("Send the troop (Enter). It drives its route in a loop until it sees an enemy."), S.StartMatchColor);
		SpawnButton->OnClicked.AddDynamic(this, &UTSHostAIPanelWidget::OnSpawnClicked);
		AddRow(PlacingBox, { SpawnButton }, FMargin(16.f, 10.f, 16.f, 0.f));

		// ---- SELECTED TROOP: replaces the rest while a troop on the map is selected ----------------
		SelectionBox = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());
		BodyBox->AddChildToVerticalBox(SelectionBox);
		AddSection(SelectionBox, TEXT("SELECTED TROOP"));
		UVerticalBox* SelCard = MakeCard(SelectionBox, SelectionStripe);
		SelectionTitle = MakeText(TEXT(""), S.FontSize + 2, true, S.TextColor, 100);
		SelCard->AddChildToVerticalBox(SelectionTitle);
		SelectionText = MakeText(TEXT(""), S.FontSize - 1, false, S.MutedTextColor);
		SelCard->AddChildToVerticalBox(SelectionText);
		Pad(SelectionText, FMargin(0.f, 1.f, 0.f, 6.f));
		{
			UTextBlock* SeesLabel = MakeText(TEXT("SEES"), S.FontSize - 3, true, S.MutedTextColor, 80);
			SelectionSees = MakeText(TEXT(""), S.FontSize, false, S.TextColor);
			AddRow(SelCard, { SeesLabel, SelectionSees }, FMargin(0.f, 1.f));
			UTextBlock* FiresLabel = MakeText(TEXT("OPENS FIRE"), S.FontSize - 3, true, S.MutedTextColor, 80);
			SelectionFires = MakeText(TEXT(""), S.FontSize, false, S.TextColor);
			AddRow(SelCard, { FiresLabel, SelectionFires }, FMargin(0.f, 1.f));

			TArray<FString> SkillOptions;
			for (const ETSAIDifficulty Skill : TSHostAIPanel::Skills) { SkillOptions.Add(TSHostAIPanel::SkillName(Skill)); }
			SelectedSkillCombo = MakeDropdown(SkillOptions, TEXT("Change this troop's crew skill. Takes effect at once."));
			SelectedSkillCombo->OnSelectionChanged.AddDynamic(this, &UTSHostAIPanelWidget::OnSelectedSkillChosen);
			UTextBlock* SkillLabel = MakeText(TEXT("SKILL"), S.FontSize - 3, true, S.MutedTextColor, 80);
			AddRow(SelCard, { SkillLabel, SelectedSkillCombo }, FMargin(0.f, 4.f, 0.f, 0.f));
			UButton* Remove = MakeButton(TEXT("REMOVE TROOP"), Unused, TEXT("Delete this troop and its route."), S.ButtonBlockedColor);
			Remove->OnClicked.AddDynamic(this, &UTSHostAIPanelWidget::OnSelectedRemoveClicked);
			UButton* Deselect = MakeButton(TEXT("DONE"), Unused, TEXT("Back to adding troops (Esc)."), S.ButtonIdleColor);
			Deselect->OnClicked.AddDynamic(this, &UTSHostAIPanelWidget::OnDeselectClicked);
			AddRow(SelCard, { Remove, Deselect }, FMargin(0.f, 6.f, 0.f, 0.f));
		}

		// ---- ON THE MAP: with SET UP only ---------------------------------------------------------
		MapBox = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());
		BodyBox->AddChildToVerticalBox(MapBox);
		AddSection(MapBox, TEXT("ON THE MAP"));
		MapSummaryText = MakeText(TEXT(""), S.FontSize - 1, false, S.MutedTextColor);
		MapSummaryText->SetAutoWrapText(true);
		MapBox->AddChildToVerticalBox(MapSummaryText);
		Pad(MapSummaryText, FMargin(16.f, 0.f, 16.f, 4.f));
		{
			UTextBlock* RangesLabel = MakeText(TEXT("SHOW RANGES"), S.FontSize - 3, true, S.MutedTextColor, 80);
			RangesCombo = MakeDropdown({ TSHostAIPanel::RangeOption(ETSHostAIRangeDisplay::All),
				TSHostAIPanel::RangeOption(ETSHostAIRangeDisplay::Selected), TSHostAIPanel::RangeOption(ETSHostAIRangeDisplay::Off) },
				TEXT("Rings on the map: the outer ring is how far a troop SEES you, the inner one where it OPENS FIRE. A hill or wreck in between hides you."));
			RangesCombo->OnSelectionChanged.AddDynamic(this, &UTSHostAIPanelWidget::OnRangesChosen);
			AddRow(MapBox, { RangesLabel, RangesCombo }, FMargin(16.f, 2.f));
		}
		ClearAllButton = MakeButton(TEXT("CLEAR ALL AI"), Unused, TEXT("Delete every AI tank on the map."), S.ButtonBlockedColor);
		ClearAllButton->OnClicked.AddDynamic(this, &UTSHostAIPanelWidget::OnClearAllClicked);
		AddRow(MapBox, { ClearAllButton }, FMargin(16.f, 6.f, 16.f, 0.f));

		StatusText = MakeText(TEXT(""), S.FontSize, false, S.MutedTextColor);
		StatusText->SetAutoWrapText(true);
		BodyBox->AddChildToVerticalBox(StatusText);
		Pad(StatusText, FMargin(16.f, 10.f, 16.f, 16.f));

		RefreshPanel();
	}
	return Super::RebuildWidget();
}

void UTSHostAIPanelWidget::NativeTick(const FGeometry& MyGeometry, float InDeltaTime)
{
	Super::NativeTick(MyGeometry, InDeltaTime);

	for (UComboBoxString* Combo : { TankCombo.Get(), CountCombo.Get(), SideCombo.Get(), SkillCombo.Get(), FormationCombo.Get(), RangesCombo.Get(), SelectedSkillCombo.Get() })
	{
		if (Combo && Combo->IsOpen())
		{
			LastDropdownOpenTime = FPlatformTime::Seconds();
		}
	}

	// Every frame: the overlay follows moving tanks and the cursor.
	RefreshTroops();
	RefreshHover();

	// Ease to where the dock wants the panel (beside the console, or at the screen edge).
	if (PanelSlot && bDockedLeftSet)
	{
		const FVector2D Now = PanelSlot->GetPosition();
		if (!FMath::IsNearlyEqual(Now.X, DockedLeft, 0.5f))
		{
			PanelSlot->SetPosition(FVector2D(FMath::FInterpTo(Now.X, DockedLeft, InDeltaTime, 14.f), ScreenPosition.Y));
		}
	}

	TimeSinceRefresh += InDeltaTime;
	if (TimeSinceRefresh >= 0.25f)
	{
		TimeSinceRefresh = 0.f;
		RefreshPanel();
	}
}

void UTSHostAIPanelWidget::RefreshTroops()
{
	Troops.Reset();
	UWorld* World = GetWorld();
	if (!World || World->GetNetMode() == NM_Client)
	{
		return;
	}

	// Group AI tanks by leader: a tank with no live leader leads its own troop.
	TMap<AActor*, int32> ByLeader;
	for (TActorIterator<APawn> It(World); It; ++It)
	{
		const UTSTankAIComponent* AI = It->FindComponentByClass<UTSTankAIComponent>();
		if (!AI)
		{
			continue;
		}
		AActor* LeaderActor = IsValid(AI->FormationLeader) ? AI->FormationLeader.Get() : *It;
		int32* Found = ByLeader.Find(LeaderActor);
		const int32 Index = Found ? *Found : Troops.AddDefaulted();
		ByLeader.Add(LeaderActor, Index);

		FTSHostAITroopView& Troop = Troops[Index];
		const bool bDead = AI->GetState() == ETSAIState::Dead;
		Troop.MemberPawns.Add(*It);
		Troop.Members.Add(It->GetActorLocation());
		Troop.MemberDead.Add(bDead);
		Troop.Alive += bDead ? 0 : 1;
		if (LeaderActor == *It)
		{
			Troop.Leader = *It;
		}
	}

	for (FTSHostAITroopView& Troop : Troops)
	{
		APawn* Leader = Troop.Leader.Get();
		if (!Leader && Troop.MemberPawns.Num() > 0)
		{
			Leader = Troop.MemberPawns[0].Get();
			Troop.Leader = Leader;
		}
		const UTSTankAIComponent* AI = Leader ? Leader->FindComponentByClass<UTSTankAIComponent>() : nullptr;
		if (!AI)
		{
			continue;
		}
		Troop.TankLabel = TSHostAIPanel::TankLabelFor(Leader);
		Troop.Team = AI->Team;
		Troop.Skill = AI->Difficulty;
		Troop.State = AI->GetState();
		Troop.DetectionRange = AI->DetectionRange;
		Troop.EngageRange = FMath::Min(AI->EngageRange, AI->DetectionRange);
		for (const AActor* Point : AI->PatrolPoints)
		{
			if (IsValid(Point))
			{
				Troop.Route.Add(Point->GetActorLocation());
			}
		}
	}

	// Wrecks are not troops any more - unless the instructor has one selected (to remove it).
	Troops.RemoveAll([this](const FTSHostAITroopView& Troop)
	{
		return Troop.Alive == 0 && !TSHostAIPanel::HasMember(Troop, SelectedTank.Get());
	});

	if (SelectedTank.IsValid() && !FindTroopOf(SelectedTank.Get()))
	{
		SelectedTank.Reset();
	}
}

bool UTSHostAIPanelWidget::IsDropdownRecentlyOpen() const
{
	return LastDropdownOpenTime >= 0.0 && FPlatformTime::Seconds() - LastDropdownOpenTime < 0.25;
}

void UTSHostAIPanelWidget::RefreshHover()
{
	bHoverHit = false;
	HoverTank.Reset();
	ATSTankPlayerController* PC = Cast<ATSTankPlayerController>(GetOwningPlayer());
	// Over a panel: no marker, no hover highlight - the mouse is working the UI, not the map.
	if (!PC || PC->IsCursorOverHostUI())
	{
		return;
	}
	FHitResult Hit;
	bHoverHit = PC->TraceWorldPoint(Hit);
	HoverPoint = Hit.ImpactPoint;
	if (bHoverHit && Mode == ETSHostAIToolMode::Idle)
	{
		HoverTank = FindAITankAt(HoverPoint, Hit.GetActor());
	}
}

const FTSHostAITroopView* UTSHostAIPanelWidget::FindTroopOf(const APawn* Tank) const
{
	if (!Tank)
	{
		return nullptr;
	}
	for (const FTSHostAITroopView& Troop : Troops)
	{
		if (TSHostAIPanel::HasMember(Troop, Tank))
		{
			return &Troop;
		}
	}
	return nullptr;
}

APawn* UTSHostAIPanelWidget::FindAITankAt(const FVector& WorldPoint, AActor* HitActor) const
{
	APawn* HitPawn = Cast<APawn>(HitActor);
	if (HitPawn && HitPawn->FindComponentByClass<UTSTankAIComponent>())
	{
		return HitPawn;
	}
	return ATSAITankSpawner::FindAITankNear(GetWorld(), WorldPoint, SelectRadius);
}

FString UTSHostAIPanelWidget::DescribeSettings() const
{
	return FString::Printf(TEXT("%d x %s, %s, %s"), Pending.Count, TSHostAIPanel::Tanks[TankIndex].Label,
		*TSHostAIPanel::SideLabel(Pending.Team), *UTSTankAIComponent::FormationToString(Pending.Formation));
}

FString UTSHostAIPanelWidget::DescribeTroop(const FTSHostAITroopView& Troop) const
{
	using namespace TSHostAIPanel;
	return FString::Printf(TEXT("%s  \u00B7  %d x %s"), *SideShort(Troop.Team), Troop.Alive, *Troop.TankLabel);
}

void UTSHostAIPanelWidget::RefreshPanel()
{
	using namespace TSHostAIPanel;
	if (!StatusText)
	{
		return;
	}
	const FTSLobbyConsoleStyle& S = Style;

	// Which ONE task the panel shows: placing beats a selection beats setting up.
	const bool bPlacing = Mode != ETSHostAIToolMode::Idle;
	const FTSHostAITroopView* Selected = bPlacing ? nullptr : FindTroopOf(SelectedTank.Get());
	const bool bSetUp = !bPlacing && !Selected;
	auto Show = [](UWidget* W, bool bShow) { W->SetVisibility(bShow ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed); };
	Show(SetupBox, bSetUp);
	Show(MapBox, bSetUp);
	Show(PlacingBox, bPlacing);
	Show(SelectionBox, Selected != nullptr);
	Show(StepRow, Selected == nullptr);

	// The steps: done ones green, the current one amber, the rest muted.
	const int32 CurrentStep = !bPlacing ? 0 : Mode == ETSHostAIToolMode::PlaceStart ? 1 : (Pending.Route.Num() == 0 ? 2 : 3);
	for (int32 i = 0; i < StepTexts.Num(); ++i)
	{
		const FLinearColor Colour = i < CurrentStep ? S.ButtonSelectedColor * 1.6f : i == CurrentStep ? S.AccentColor : S.MutedTextColor;
		StepTexts[i]->SetColorAndOpacity(FSlateColor(Colour));
	}

	if (bSetUp)
	{
		SelectQuietly(TankCombo, TankIndex);
		SelectQuietly(CountCombo, Pending.Count - 1);
		SelectQuietly(SideCombo, IndexOf(Sides, Pending.Team));
		SelectQuietly(SkillCombo, IndexOf(Skills, Pending.Difficulty));
		SelectQuietly(FormationCombo, IndexOf(Formations, Pending.Formation));
		SelectQuietly(RangesCombo, IndexOf(RangeModes, RangeDisplay));
		NewTroopStripe->SetBrush(TSLobbyConsoleUI::MakeRoundedBrush(SideColour(Pending.Team), 2.f));

		int32 NumTanks = 0;
		for (const FTSHostAITroopView& Troop : Troops) { NumTanks += Troop.Alive; }
		MapSummaryText->SetText(FText::FromString(Troops.Num() == 0 ? TEXT("None yet.")
			: FString::Printf(TEXT("%d troop(s), %d tank(s). Click one on the map to change or remove it."), Troops.Num(), NumTanks)));
		ClearAllButton->SetIsEnabled(Troops.Num() > 0);
	}

	if (bPlacing)
	{
		PlacingStripe->SetBrush(TSLobbyConsoleUI::MakeRoundedBrush(SideColour(Pending.Team), 2.f));
		PlacingTitle->SetText(FText::FromString(FString::Printf(TEXT("%d x %s"), Pending.Count, Tanks[TankIndex].Label)));
		PlacingTitle->SetColorAndOpacity(FSlateColor(SideColour(Pending.Team)));
		FString Detail = FString::Printf(TEXT("%s  ·  %s  ·  %s"), *SideLabel(Pending.Team), *SkillName(Pending.Difficulty),
			*UTSTankAIComponent::FormationToString(Pending.Formation));
		Detail += !bHasStart ? TEXT("\nNo start point yet.")
			: Pending.Route.Num() == 0 ? TEXT("\nStart placed. No route: it will hold there.")
			: FString::Printf(TEXT("\nStart placed  ·  route of %d point(s), driven in a loop."), Pending.Route.Num());
		PlacingText->SetText(FText::FromString(Detail));
		UndoButton->SetIsEnabled(bHasStart);
		SpawnButton->SetIsEnabled(bHasStart);
	}

	if (Selected)
	{
		SelectionStripe->SetBrush(TSLobbyConsoleUI::MakeRoundedBrush(SideColour(Selected->Team), 2.f));
		SelectionTitle->SetText(FText::FromString(DescribeTroop(*Selected)));
		SelectionTitle->SetColorAndOpacity(FSlateColor(SideColour(Selected->Team)));
		SelectionText->SetText(FText::FromString(FString::Printf(TEXT("%s crew  ·  %s"), *SkillName(Selected->Skill), *StateLabel(Selected->State))));
		SelectionSees->SetText(FText::FromString(FString::Printf(TEXT("%d m"), Metres(Selected->DetectionRange))));
		SelectionFires->SetText(FText::FromString(FString::Printf(TEXT("%d m"), Metres(Selected->EngageRange))));
		// A Custom troop (console-made) matches no option: show the box empty rather than lie.
		const bool bListed = Selected->Skill != ETSAIDifficulty::Custom;
		SelectQuietly(SelectedSkillCombo, bListed ? IndexOf(Skills, Selected->Skill) : -1);
	}

	// What to do now lives in the dock's hint line; this line only reports what just happened.
	StatusText->SetText(FText::FromString(LastResult));
	StatusText->SetVisibility(LastResult.IsEmpty() ? ESlateVisibility::Collapsed : ESlateVisibility::HitTestInvisible);
}

void UTSHostAIPanelWidget::SetMode(ETSHostAIToolMode NewMode)
{
	Mode = NewMode;
	RefreshPanel();
}

void UTSHostAIPanelWidget::ClearPending()
{
	bHasStart = false;
	Pending.Route.Reset();
}

void UTSHostAIPanelWidget::HandleWorldClick(const FVector& WorldPoint, bool bHit, AActor* HitActor)
{
	if (!bHit)
	{
		if (Mode != ETSHostAIToolMode::Idle)
		{
			LastResult = TEXT("That click hit nothing - aim at the ground.");
			RefreshPanel();
		}
		return;
	}

	switch (Mode)
	{
	case ETSHostAIToolMode::PlaceStart:
		Pending.Start = WorldPoint;
		bHasStart = true;
		LastResult.Reset();
		SetMode(ETSHostAIToolMode::AddRoute);
		break;
	case ETSHostAIToolMode::AddRoute:
		if (Pending.Route.Num() < MaxRoutePoints)
		{
			Pending.Route.Add(WorldPoint);
			LastResult.Reset();
		}
		else
		{
			LastResult = FString::Printf(TEXT("Route is full (%d points)."), MaxRoutePoints);
		}
		RefreshPanel();
		break;
	default:
		// Idle: select the troop under the click, or clear the selection.
		if (APawn* Tank = FindAITankAt(WorldPoint, HitActor))
		{
			SelectedTank = Tank;
			LastResult.Reset();
		}
		else if (SelectedTank.IsValid())
		{
			SelectedTank.Reset();
		}
		RefreshPanel();
		break;
	}
}

void UTSHostAIPanelWidget::HandleUndo()
{
	if (Mode != ETSHostAIToolMode::Idle)
	{
		OnUndoClicked();
	}
}

void UTSHostAIPanelWidget::HandleConfirm()
{
	if (bHasStart)
	{
		OnSpawnClicked();
	}
}

void UTSHostAIPanelWidget::HandleCancel()
{
	if (Mode != ETSHostAIToolMode::Idle || bHasStart)
	{
		OnCancelClicked();
	}
	else if (SelectedTank.IsValid())
	{
		OnDeselectClicked();
	}
}

void UTSHostAIPanelWidget::OnTankChosen(FString Item, ESelectInfo::Type How)
{
	if (How == ESelectInfo::Direct) { return; }	// our own SelectQuietly, not the instructor
	TankIndex = FMath::Max(TankCombo->GetSelectedIndex(), 0);
	Pending.Tank = TSHostAIPanel::Tanks[TankIndex].ShortName;
	RefreshPanel();
}

void UTSHostAIPanelWidget::OnCountChosen(FString Item, ESelectInfo::Type How)
{
	if (How == ESelectInfo::Direct) { return; }
	Pending.Count = FMath::Clamp(CountCombo->GetSelectedIndex() + 1, 1, TSHostAIPanel::MaxCount);
	RefreshPanel();
}

void UTSHostAIPanelWidget::OnSideChosen(FString Item, ESelectInfo::Type How)
{
	if (How == ESelectInfo::Direct) { return; }
	const int32 Index = SideCombo->GetSelectedIndex();
	if (Index >= 0 && Index < UE_ARRAY_COUNT(TSHostAIPanel::Sides)) { Pending.Team = TSHostAIPanel::Sides[Index]; }
	RefreshPanel();
}

void UTSHostAIPanelWidget::OnSkillChosen(FString Item, ESelectInfo::Type How)
{
	if (How == ESelectInfo::Direct) { return; }
	const int32 Index = SkillCombo->GetSelectedIndex();
	if (Index >= 0 && Index < UE_ARRAY_COUNT(TSHostAIPanel::Skills)) { Pending.Difficulty = TSHostAIPanel::Skills[Index]; }
	RefreshPanel();
}

void UTSHostAIPanelWidget::OnFormationChosen(FString Item, ESelectInfo::Type How)
{
	if (How == ESelectInfo::Direct) { return; }
	const int32 Index = FormationCombo->GetSelectedIndex();
	if (Index >= 0 && Index < UE_ARRAY_COUNT(TSHostAIPanel::Formations)) { Pending.Formation = TSHostAIPanel::Formations[Index]; }
	RefreshPanel();
}

void UTSHostAIPanelWidget::OnRangesChosen(FString Item, ESelectInfo::Type How)
{
	if (How == ESelectInfo::Direct) { return; }
	const int32 Index = RangesCombo->GetSelectedIndex();
	if (Index >= 0 && Index < UE_ARRAY_COUNT(TSHostAIPanel::RangeModes)) { RangeDisplay = TSHostAIPanel::RangeModes[Index]; }
	RefreshPanel();
}

void UTSHostAIPanelWidget::OnPlaceClicked()
{
	ClearPending();
	SelectedTank.Reset();
	LastResult.Reset();
	SetMode(ETSHostAIToolMode::PlaceStart);
}

void UTSHostAIPanelWidget::OnSpawnClicked()
{
	ATSTankPlayerController* PC = Cast<ATSTankPlayerController>(GetOwningPlayer());
	if (!PC || !bHasStart)
	{
		return;
	}

	// No route: face the way the instructor is looking.
	FVector ViewLocation;
	FRotator ViewRotation;
	PC->GetPlayerViewPoint(ViewLocation, ViewRotation);
	Pending.Yaw = ViewRotation.Yaw;

	PC->ServerHostSpawnAITroop(Pending);
	LastResult = FString::Printf(TEXT("Sent: %s, %d route point(s)."), *DescribeSettings(), Pending.Route.Num());
	ClearPending();
	SetMode(ETSHostAIToolMode::Idle);
}

void UTSHostAIPanelWidget::OnUndoClicked()
{
	if (Pending.Route.Num() > 0)
	{
		Pending.Route.Pop();
	}
	else if (bHasStart)
	{
		bHasStart = false;
		Mode = ETSHostAIToolMode::PlaceStart;
	}
	RefreshPanel();
}

void UTSHostAIPanelWidget::OnCancelClicked()
{
	ClearPending();
	LastResult.Reset();
	SetMode(ETSHostAIToolMode::Idle);
}

void UTSHostAIPanelWidget::OnSelectedSkillChosen(FString Item, ESelectInfo::Type How)
{
	using namespace TSHostAIPanel;
	if (How == ESelectInfo::Direct) { return; }
	const FTSHostAITroopView* Selected = FindTroopOf(SelectedTank.Get());
	ATSTankPlayerController* PC = Cast<ATSTankPlayerController>(GetOwningPlayer());
	const int32 Index = SelectedSkillCombo->GetSelectedIndex();
	if (!Selected || !PC || Index < 0 || Index >= UE_ARRAY_COUNT(Skills))
	{
		return;
	}
	PC->ServerHostSetAITroopSkill(SelectedTank.Get(), Skills[Index]);
	LastResult = FString::Printf(TEXT("Troop set to %s."), *SkillName(Skills[Index]));
	RefreshTroops();
	RefreshPanel();
}

void UTSHostAIPanelWidget::OnSelectedRemoveClicked()
{
	ATSTankPlayerController* PC = Cast<ATSTankPlayerController>(GetOwningPlayer());
	if (PC && SelectedTank.IsValid())
	{
		PC->ServerHostRemoveAITroop(SelectedTank.Get());
		LastResult = TEXT("Troop removed.");
	}
	SelectedTank.Reset();
	RefreshPanel();
}

void UTSHostAIPanelWidget::OnDeselectClicked()
{
	SelectedTank.Reset();
	RefreshPanel();
}

void UTSHostAIPanelWidget::OnClearAllClicked()
{
	if (ATSTankPlayerController* PC = Cast<ATSTankPlayerController>(GetOwningPlayer()))
	{
		PC->ServerHostRemoveAllAI();
		SelectedTank.Reset();
		LastResult = TEXT("Cleared all AI.");
		RefreshPanel();
	}
}

int32 UTSHostAIPanelWidget::NativePaint(const FPaintArgs& Args, const FGeometry& AllottedGeometry, const FSlateRect& MyCullingRect,
	FSlateWindowElementList& OutDrawElements, int32 LayerId, const FWidgetStyle& InWidgetStyle, bool bParentEnabled) const
{
	using namespace TSHostAIPanel;
	const FTSLobbyConsoleStyle& S = Style;

	// World overlay first, so the panel paints over it. Same palette and fonts as the console.
	APlayerController* PC = GetOwningPlayer();
	const FSlateFontInfo RingFont = Font(true, S.FontSize - 3, 80);		// like the console's field labels
	const FSlateFontInfo RouteFont = Font(true, S.FontSize);
	const FSlateFontInfo CardTitle = Font(true, S.FontSize, 80);
	const FSlateFontInfo CardDetail = Font(false, S.FontSize - 1);
	const FSlateFontInfo CardHint = Font(true, S.FontSize - 3, 80);
	const int32 Ground = LayerId;			// rings, routes
	const int32 Labels = LayerId + 2;		// troop cards (box + stripe + text)
	const FLinearColor Accent = S.AccentColor;

	if (PC)
	{
		const FTSHostAITroopView* Selected = FindTroopOf(SelectedTank.Get());
		const APawn* Hovered = HoverTank.Get();

		// --- Every AI troop: route, rings, member markers, card ---------------------------------------
		for (const FTSHostAITroopView& Troop : Troops)
		{
			if (!bWorldOverlay)
			{
				break;	// CLEAN HUD
			}
			const bool bSelected = &Troop == Selected;
			const bool bHovered = HasMember(Troop, Hovered);
			const FLinearColor Colour = SideColour(Troop.Team);
			// With something selected, every other troop steps back.
			const float Fade = (Selected && !bSelected) ? 0.4f : 1.f;
			const APawn* Leader = Troop.Leader.Get();
			if (!Leader)
			{
				continue;
			}

			if (Troop.Route.Num() > 0)
			{
				DrawRoute(PC, OutDrawElements, Ground, AllottedGeometry, Troop.Route, Colour.CopyWithNewOpacity((bSelected ? 0.9f : 0.5f) * Fade), RingFont, false);
			}

			const bool bRings = RangeDisplay == ETSHostAIRangeDisplay::All || (RangeDisplay == ETSHostAIRangeDisplay::Selected && bSelected);
			if (bRings && Troop.Alive > 0)
			{
				DrawRangeRings(PC, OutDrawElements, Ground, AllottedGeometry, Leader->GetActorLocation() + FVector(0, 0, 50),
					Troop.DetectionRange, Troop.EngageRange, Colour, Fade, bSelected ? 2.f : 1.5f, TEXT(""), RingFont);
			}

			for (int32 i = 0; i < Troop.Members.Num(); ++i)
			{
				FVector2D Screen;
				if (Project(PC, Troop.Members[i] + FVector(0, 0, 150), Screen))
				{
					const bool bDead = Troop.MemberDead[i];
					DrawScreenCircle(OutDrawElements, Ground, AllottedGeometry, Screen, (bSelected || bHovered) ? 9.f : 6.f,
						(bDead ? Wreck : Colour).CopyWithNewOpacity(Fade), (bSelected || bHovered) ? 2.5f : 1.5f);
				}
			}

			FVector2D LabelPos;
			if (Project(PC, Leader->GetActorLocation() + FVector(0, 0, 600), LabelPos))
			{
				TArray<TTuple<FString, FLinearColor, FSlateFontInfo>> Lines;
				Lines.Emplace(FString::Printf(TEXT("%s  %d x %s"), *SideShort(Troop.Team), Troop.Alive, *Troop.TankLabel.ToUpper()),
					S.TextColor.CopyWithNewOpacity(Fade), CardTitle);
				Lines.Emplace(FString::Printf(TEXT("%s  \u00B7  %s"), *SkillName(Troop.Skill), *StateLabel(Troop.State)),
					(Troop.State == ETSAIState::Engage ? Accent : S.MutedTextColor).CopyWithNewOpacity(Fade), CardDetail);
				if (bHovered && !bSelected && Mode == ETSHostAIToolMode::Idle)
				{
					Lines.Emplace(TEXT("CLICK TO SELECT"), Accent, CardHint);
				}
				DrawCardLabel(OutDrawElements, Labels, AllottedGeometry, &RoundBrush, &SolidBrush,
					(bSelected ? S.HeaderColor : S.PanelColor).CopyWithNewOpacity(S.PanelColor.A * Fade),
					Colour.CopyWithNewOpacity(Fade), Lines, LabelPos, FVector2D(10.f, 6.f));
			}
		}

		// --- The troop being placed (amber: the console's accent, "what you are doing now") -----------
		const bool bPlacing = Mode != ETSHostAIToolMode::Idle;
		const float PendingDetect = UTSTankAIComponent::DetectionRangeFor(Pending.Difficulty);
		const float PendingEngage = UTSTankAIComponent::EngageRangeFor(Pending.Difficulty);
		const bool bPendingRings = RangeDisplay != ETSHostAIRangeDisplay::Off;
		if (bHasStart)
		{
			TArray<FVector> Points;
			Points.Add(Pending.Start);
			Points.Append(Pending.Route);
			DrawRoute(PC, OutDrawElements, Ground, AllottedGeometry, Points, Accent, RouteFont, true);
			if (bPendingRings)
			{
				DrawRangeRings(PC, OutDrawElements, Ground, AllottedGeometry, Pending.Start + FVector(0, 0, 50),
					PendingDetect, PendingEngage, Accent, 0.9f, 1.5f, TEXT("NEW TROOP "), RingFont);
			}
		}

		// --- The cursor marker: where the next click lands, and the leg it would add ---------------------
		if (bPlacing)
		{
			FVector2D CursorScreen;
			if (bHoverHit && Project(PC, HoverPoint + FVector(0, 0, 100), CursorScreen))
			{
				const FLinearColor Ghost = Accent.CopyWithNewOpacity(0.75f);
				DrawScreenCircle(OutDrawElements, Ground + 1, AllottedGeometry, CursorScreen, Mode == ETSHostAIToolMode::PlaceStart ? 12.f : 8.f, Ghost, 2.f);
				DrawPolyline(OutDrawElements, Ground + 1, AllottedGeometry, { CursorScreen + FVector2D(-18.f, 0.f), CursorScreen + FVector2D(18.f, 0.f) }, Ghost, 1.f);
				DrawPolyline(OutDrawElements, Ground + 1, AllottedGeometry, { CursorScreen + FVector2D(0.f, -18.f), CursorScreen + FVector2D(0.f, 18.f) }, Ghost, 1.f);

				if (Mode == ETSHostAIToolMode::PlaceStart)
				{
					TSWidgetPaint::DrawCentredText(OutDrawElements, Ground + 1, AllottedGeometry, TEXT("START"), CursorScreen - FVector2D(0.f, 24.f), RouteFont, Ghost);
					// Preview the ranges where the troop would start, before committing to it.
					if (bPendingRings)
					{
						DrawRangeRings(PC, OutDrawElements, Ground, AllottedGeometry, HoverPoint + FVector(0, 0, 50),
							PendingDetect, PendingEngage, Accent, 0.7f, 1.5f, TEXT("HERE: "), RingFont);
					}
				}
				else if (bHasStart)
				{
					const FVector& Last = Pending.Route.Num() > 0 ? Pending.Route.Last() : Pending.Start;
					FVector2D LastScreen;
					if (Project(PC, Last + FVector(0, 0, 100), LastScreen))
					{
						DrawPolyline(OutDrawElements, Ground + 1, AllottedGeometry, { LastScreen, CursorScreen }, Ghost, 1.5f);
					}
					TSWidgetPaint::DrawCentredText(OutDrawElements, Ground + 1, AllottedGeometry,
						FString::FromInt(Pending.Route.Num() + 1), CursorScreen - FVector2D(0.f, 22.f), RouteFont, Ghost);
				}
			}
		}
	}

	int32 MaxLayer = Super::NativePaint(Args, AllottedGeometry, MyCullingRect, OutDrawElements, Labels + 3, InWidgetStyle, bParentEnabled);

	return MaxLayer;
}
