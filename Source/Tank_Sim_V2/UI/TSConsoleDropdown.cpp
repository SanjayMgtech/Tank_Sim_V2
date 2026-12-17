#include "UI/TSConsoleDropdown.h"

#include "Player/TSTankPlayerController.h"
#include "Styling/CoreStyle.h"

TSharedRef<SWidget> UTSConsoleDropdown::RebuildWidget()
{
	if (bApplyConsoleStyle)
	{
		const ATSTankPlayerController* PC = Cast<ATSTankPlayerController>(GetOwningPlayer());
		const FTSLobbyConsoleStyle Style = PC ? PC->GetLobbyConsoleStyle() : FTSLobbyConsoleStyle();
		ApplyConsoleStyle(Style, ConsoleFontSize > 0 ? ConsoleFontSize : Style.FontSize - 1);
	}
	return Super::RebuildWidget();
}

void UTSConsoleDropdown::ApplyConsoleStyle(const FTSLobbyConsoleStyle& Style, int32 FontSize)
{
	using namespace TSLobbyConsoleUI;
	UTSConsoleDropdown* Combo = this;
	const float Radius = FMath::Max(Style.CornerRadius - 2.f, 0.f);

	FComboBoxStyle BoxStyle = Combo->GetWidgetStyle();
	FButtonStyle& Field = BoxStyle.ComboButtonStyle.ButtonStyle;
	Field.Normal = MakeRoundedBrush(Style.ButtonIdleColor, Radius);
	Field.Hovered = MakeRoundedBrush(Style.ButtonIdleColor * 1.45f, Radius);
	Field.Pressed = MakeRoundedBrush(Style.ButtonIdleColor * 0.75f, Radius);
	Field.Disabled = MakeRoundedBrush(Style.ButtonDisabledColor, Radius);
	Field.NormalPadding = FMargin(8.f, 3.f);
	Field.PressedPadding = FMargin(8.f, 3.f);
	BoxStyle.ComboButtonStyle.MenuBorderBrush = MakeRoundedBrush(Style.CardColor.CopyWithNewOpacity(1.f), Radius);
	BoxStyle.ComboButtonStyle.MenuBorderPadding = FMargin(2.f);
	Combo->SetWidgetStyle(BoxStyle);

	FTableRowStyle Rows = Combo->GetItemStyle();
	const FSlateBrush Clear = MakeRoundedBrush(FLinearColor::Transparent, Radius);
	const FSlateBrush Hover = MakeRoundedBrush(Style.ButtonIdleColor * 1.45f, Radius);
	const FSlateBrush Current = MakeRoundedBrush(Style.ButtonSelectedColor, Radius);
	Rows.SetEvenRowBackgroundBrush(Clear);
	Rows.SetOddRowBackgroundBrush(Clear);
	Rows.SetEvenRowBackgroundHoveredBrush(Hover);
	Rows.SetOddRowBackgroundHoveredBrush(Hover);
	Rows.SetActiveBrush(Current);
	Rows.SetActiveHoveredBrush(Current);
	Rows.SetInactiveBrush(Current);
	Rows.SetInactiveHoveredBrush(Current);
	Rows.SetTextColor(FSlateColor(Style.TextColor));
	Rows.SetSelectedTextColor(FSlateColor(Style.TextColor));
	Combo->SetItemStyle(Rows);

	Combo->SetContentPadding(FMargin(6.f, 1.f));
	Combo->InitFont(FCoreStyle::GetDefaultFontStyle("Regular", FontSize));
	Combo->InitForegroundColor(FSlateColor(Style.TextColor));
	Combo->InitIsFocusable(false);
}
