#include "UI/TSEnvironmentPropertyRow.h"

#include "Components/CheckBox.h"
#include "Components/EditableTextBox.h"
#include "Components/Image.h"
#include "Components/Slider.h"
#include "Components/TextBlock.h"
#include "UI/TSConsoleDropdown.h"
#include "UI/TSEnvironmentPanelWidget.h"

void UTSEnvironmentPropertyRow::NativePreConstruct()
{
	Super::NativePreConstruct();
	// Design time: a sample so the Widget Blueprint is never blank.
	if (IsDesignTime() && Entry.PropertyName.IsNone())
	{
		FTSEnvPropertyEntry Sample;
		Sample.PropertyName = TEXT("Cloud Coverage");
		Sample.DisplayName = TEXT("Cloud Coverage");
		Sample.Kind = ETSEnvValueKind::Float;
		Sample.bHasRange = true;
		Sample.Min = 0.f;
		Sample.Max = 10.f;
		Entry = Sample;
		ApplyKind();
		ShowValue(TEXT("3.8"), true);
		Entry = FTSEnvPropertyEntry();
	}
}

void UTSEnvironmentPropertyRow::NativeConstruct()
{
	Super::NativeConstruct();
	if (ValueSlider)
	{
		ValueSlider->OnValueChanged.AddUniqueDynamic(this, &UTSEnvironmentPropertyRow::OnSliderChanged);
		ValueSlider->OnMouseCaptureEnd.AddUniqueDynamic(this, &UTSEnvironmentPropertyRow::OnSliderCaptureEnd);
	}
	if (ValueBox)
	{
		ValueBox->OnTextCommitted.AddUniqueDynamic(this, &UTSEnvironmentPropertyRow::OnBoxCommitted);
	}
	if (ValueCheck)
	{
		ValueCheck->OnCheckStateChanged.AddUniqueDynamic(this, &UTSEnvironmentPropertyRow::OnCheckChanged);
	}
	if (OptionDropdown)
	{
		OptionDropdown->OnSelectionChanged.AddUniqueDynamic(this, &UTSEnvironmentPropertyRow::OnOptionChanged);
	}
}

void UTSEnvironmentPropertyRow::Setup(UTSEnvironmentPanelWidget* InPanel, const FTSEnvPropertyEntry& InEntry)
{
	Panel = InPanel;
	Entry = InEntry;
	ApplyKind();
}

void UTSEnvironmentPropertyRow::ApplyKind()
{
	if (NameText)
	{
		NameText->SetText(FText::FromString(Entry.DisplayName.ToUpper()));
	}
	const bool bNumber = Entry.Kind == ETSEnvValueKind::Float || Entry.Kind == ETSEnvValueKind::Int;
	const bool bSlider = bNumber && Entry.bHasRange;
	const bool bBox = bNumber || Entry.Kind == ETSEnvValueKind::Color || Entry.Kind == ETSEnvValueKind::Text;

	auto Show = [](UWidget* W, bool bShow)
	{
		if (W)
		{
			W->SetVisibility(bShow ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
		}
	};
	Show(ValueSlider, bSlider);
	Show(ValueBox, bBox);
	Show(ValueCheck, Entry.Kind == ETSEnvValueKind::Bool);
	Show(OptionDropdown, Entry.Kind == ETSEnvValueKind::Enum);
	Show(ColorSwatch, Entry.Kind == ETSEnvValueKind::Color);

	if (ValueSlider && bSlider)
	{
		ValueSlider->SetMinValue(Entry.Min);
		ValueSlider->SetMaxValue(Entry.Max);
		ValueSlider->SetStepSize(Entry.Kind == ETSEnvValueKind::Int ? 1.f : FMath::Max((Entry.Max - Entry.Min) / 200.f, KINDA_SMALL_NUMBER));
	}
	if (OptionDropdown && Entry.Kind == ETSEnvValueKind::Enum)
	{
		bSettingValue = true;
		OptionDropdown->ClearOptions();
		for (const FString& Option : Entry.EnumDisplayNames)
		{
			OptionDropdown->AddOption(Option.ToUpper());
		}
		bSettingValue = false;
	}
}

FString UTSEnvironmentPropertyRow::FormatNumber(double Value) const
{
	if (Entry.Kind == ETSEnvValueKind::Int)
	{
		return FString::FromInt(FMath::RoundToInt(Value));
	}
	return FString::SanitizeFloat(FMath::RoundToDouble(Value * 1000.0) / 1000.0);
}

void UTSEnvironmentPropertyRow::ShowValue(const FString& Value, bool bAvailable)
{
	SetIsEnabled(bAvailable);
	if (IsBeingEdited())
	{
		return;
	}
	bSettingValue = true;
	switch (Entry.Kind)
	{
	case ETSEnvValueKind::Bool:
		if (ValueCheck)
		{
			ValueCheck->SetIsChecked(Value.Equals(TEXT("True"), ESearchCase::IgnoreCase));
		}
		break;
	case ETSEnvValueKind::Float:
	case ETSEnvValueKind::Int:
	{
		const double Number = FCString::Atod(*Value);
		if (ValueSlider && Entry.bHasRange)
		{
			ValueSlider->SetValue(static_cast<float>(Number));
		}
		if (ValueBox)
		{
			ValueBox->SetText(FText::FromString(FormatNumber(Number)));
		}
		break;
	}
	case ETSEnvValueKind::Enum:
		if (OptionDropdown)
		{
			const int32 Index = Entry.EnumNames.IndexOfByPredicate([&Value](const FString& Name)
			{
				return Name.Equals(Value) || Name.EndsWith(FString(TEXT("::")) + Value);
			});
			if (Index != INDEX_NONE && OptionDropdown->GetSelectedIndex() != Index)
			{
				OptionDropdown->SetSelectedIndex(Index);
			}
		}
		break;
	case ETSEnvValueKind::Color:
		if (ValueBox)
		{
			ValueBox->SetText(FText::FromString(Value));
		}
		if (ColorSwatch)
		{
			FLinearColor Colour = FLinearColor::Black;
			if (!Colour.InitFromString(Value))
			{
				FColor Srgb;
				if (Srgb.InitFromString(Value))
				{
					Colour = FLinearColor(Srgb);
				}
			}
			// The value itself, not a style: the swatch IS the data.
			ColorSwatch->SetColorAndOpacity(Colour.CopyWithNewOpacity(1.f));
		}
		break;
	default:
		if (ValueBox)
		{
			ValueBox->SetText(FText::FromString(Value));
		}
		break;
	}
	bSettingValue = false;
}

bool UTSEnvironmentPropertyRow::IsBeingEdited() const
{
	return bSliderHeld || (ValueBox && ValueBox->HasKeyboardFocus()) || IsDropdownOpen();
}

bool UTSEnvironmentPropertyRow::IsDropdownOpen() const
{
	return OptionDropdown && OptionDropdown->IsOpen();
}

void UTSEnvironmentPropertyRow::Submit(const FString& Value, bool bFinal)
{
	if (!bSettingValue && Panel)
	{
		Panel->SubmitValue(Entry, Value, bFinal);
	}
}

void UTSEnvironmentPropertyRow::OnSliderChanged(float Value)
{
	if (bSettingValue)
	{
		return;
	}
	bSliderHeld = true;
	const FString Text = FormatNumber(Value);
	if (ValueBox)
	{
		ValueBox->SetText(FText::FromString(Text));
	}
	Submit(Text, false);
}

void UTSEnvironmentPropertyRow::OnSliderCaptureEnd()
{
	bSliderHeld = false;
	if (ValueSlider)
	{
		Submit(FormatNumber(ValueSlider->GetValue()), true);
	}
}

void UTSEnvironmentPropertyRow::OnBoxCommitted(const FText& Text, ETextCommit::Type CommitMethod)
{
	if (CommitMethod == ETextCommit::OnCleared)
	{
		return;
	}
	FString Value = Text.ToString().TrimStartAndEnd();
	if (Entry.Kind == ETSEnvValueKind::Float || Entry.Kind == ETSEnvValueKind::Int)
	{
		if (!Value.IsNumeric())
		{
			return;	// typing "abc" into a number is not a change
		}
		double Number = FCString::Atod(*Value);
		if (Entry.bHasRange)
		{
			Number = FMath::Clamp(Number, static_cast<double>(Entry.Min), static_cast<double>(Entry.Max));
		}
		Value = FormatNumber(Number);
	}
	Submit(Value, true);
}

void UTSEnvironmentPropertyRow::OnCheckChanged(bool bIsChecked)
{
	Submit(bIsChecked ? TEXT("True") : TEXT("False"), true);
}

void UTSEnvironmentPropertyRow::OnOptionChanged(FString SelectedItem, ESelectInfo::Type SelectionType)
{
	if (SelectionType == ESelectInfo::Direct || !OptionDropdown)
	{
		return;
	}
	const int32 Index = OptionDropdown->GetSelectedIndex();
	if (Entry.EnumNames.IsValidIndex(Index))
	{
		Submit(Entry.EnumNames[Index], true);
	}
}
