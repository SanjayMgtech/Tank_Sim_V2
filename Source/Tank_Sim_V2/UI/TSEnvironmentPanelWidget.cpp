#include "UI/TSEnvironmentPanelWidget.h"

#include "Components/EditableTextBox.h"
#include "Components/PanelWidget.h"
#include "Components/Slider.h"
#include "Components/TextBlock.h"
#include "Environment/TSEnvironmentComponent.h"
#include "Player/TSTankPlayerController.h"
#include "UI/TSConsoleDropdown.h"
#include "UI/TSEnvironmentPropertyRow.h"

namespace TSEnvironmentPanel
{
	const TCHAR* RandomLabel = TEXT("RANDOM VARIATION");
}

UTSEnvironmentComponent* UTSEnvironmentPanelWidget::GetEnvironment() const
{
	return UTSEnvironmentComponent::Get(this);
}

FString UTSEnvironmentPanelWidget::FormatTimeOfDay(double TimeOfDay)
{
	// UDS time is 0-2400 with the last two digits a fraction of the hour (1250 = 12:30).
	const double Wrapped = FMath::Fmod(FMath::Max(TimeOfDay, 0.0), 2400.0);
	const int32 Hours = FMath::FloorToInt(Wrapped / 100.0);
	const int32 Minutes = FMath::Clamp(FMath::FloorToInt(FMath::Fmod(Wrapped, 100.0) * 0.6), 0, 59);
	return FString::Printf(TEXT("%02d:%02d"), Hours, Minutes);
}

FString UTSEnvironmentPanelWidget::PresetLabel(const FString& AssetName)
{
	return AssetName.Replace(TEXT("_"), TEXT(" ")).ToUpper();
}

void UTSEnvironmentPanelWidget::NativePreConstruct()
{
	Super::NativePreConstruct();
	if (!IsDesignTime())
	{
		return;
	}
	// Design time: sample content so the Widget Blueprint is never blank.
	if (StatusText) { StatusText->SetText(FText::FromString(TEXT("LIVE"))); }
	if (SubtitleText) { SubtitleText->SetText(FText::FromString(TEXT("PARTLY CLOUDY  ·  14:30"))); }
	if (TimeSlider) { TimeSlider->SetMinValue(0.f); TimeSlider->SetMaxValue(2400.f); TimeSlider->SetValue(1450.f); }
	if (TimeText) { TimeText->SetText(FText::FromString(FormatTimeOfDay(1450.0))); }
	if (TransitionSlider) { TransitionSlider->SetMinValue(0.f); TransitionSlider->SetMaxValue(MaxTransitionSeconds); TransitionSlider->SetValue(DefaultTransitionSeconds); }
	if (TransitionText) { TransitionText->SetText(FText::FromString(FString::Printf(TEXT("%d S"), FMath::RoundToInt(DefaultTransitionSeconds)))); }
	if (WeatherDropdown && WeatherDropdown->GetOptionCount() == 0)
	{
		for (const TCHAR* Option : { TEXT("CLEAR SKIES"), TEXT("PARTLY CLOUDY"), TEXT("RAIN"), TEXT("SNOW") })
		{
			WeatherDropdown->AddOption(Option);
		}
		WeatherDropdown->SetSelectedIndex(1);
	}
	if (CategoryDropdown && CategoryDropdown->GetOptionCount() == 0)
	{
		CategoryDropdown->AddOption(TEXT("SKY / BASIC CONTROLS"));
		CategoryDropdown->SetSelectedIndex(0);
	}
	if (EmptyText) { EmptyText->SetVisibility(ESlateVisibility::Collapsed); }
	if (PropertyList && RowClass && PropertyList->GetChildrenCount() == 0)
	{
		const TPair<const TCHAR*, ETSEnvValueKind> Samples[] = {
			{ TEXT("Cloud Coverage"), ETSEnvValueKind::Float },
			{ TEXT("Animate Time of Day"), ETSEnvValueKind::Bool },
			{ TEXT("Fog"), ETSEnvValueKind::Float },
		};
		for (const TPair<const TCHAR*, ETSEnvValueKind>& Sample : Samples)
		{
			UTSEnvironmentPropertyRow* Row = CreateWidget<UTSEnvironmentPropertyRow>(this, RowClass);
			if (!Row)
			{
				continue;
			}
			FTSEnvPropertyEntry Entry;
			Entry.PropertyName = Sample.Key;
			Entry.DisplayName = Sample.Key;
			Entry.Kind = Sample.Value;
			Entry.bHasRange = true;
			Entry.Max = 10.f;
			Row->Setup(nullptr, Entry);
			PropertyList->AddChild(Row);
			Row->ShowValue(Sample.Value == ETSEnvValueKind::Bool ? TEXT("True") : TEXT("3.8"), true);
		}
	}
}

void UTSEnvironmentPanelWidget::NativeConstruct()
{
	Super::NativeConstruct();

	if (TimeSlider)
	{
		TimeSlider->SetMinValue(0.f);
		TimeSlider->SetMaxValue(2400.f);
		TimeSlider->OnValueChanged.AddUniqueDynamic(this, &UTSEnvironmentPanelWidget::OnTimeChanged);
		TimeSlider->OnMouseCaptureEnd.AddUniqueDynamic(this, &UTSEnvironmentPanelWidget::OnTimeCaptureEnd);
		Hints.Add(TimeSlider, TEXT("Time of day for everyone  ·  drag to change, the sun and moon follow"));
	}
	if (TransitionSlider)
	{
		TransitionSlider->SetMinValue(0.f);
		TransitionSlider->SetMaxValue(MaxTransitionSeconds);
		TransitionSlider->SetValue(DefaultTransitionSeconds);
		TransitionSlider->OnValueChanged.AddUniqueDynamic(this, &UTSEnvironmentPanelWidget::OnTransitionChanged);
		OnTransitionChanged(DefaultTransitionSeconds);
		Hints.Add(TransitionSlider, TEXT("How long the next weather change takes to blend in  ·  0 = instant"));
	}
	if (WeatherDropdown)
	{
		WeatherDropdown->OnSelectionChanged.AddUniqueDynamic(this, &UTSEnvironmentPanelWidget::OnWeatherChanged);
		Hints.Add(WeatherDropdown, TEXT("Change the weather for everyone, over the TRANSITION time  ·  RANDOM VARIATION lets it change by itself"));
	}
	if (CategoryDropdown)
	{
		CategoryDropdown->OnSelectionChanged.AddUniqueDynamic(this, &UTSEnvironmentPanelWidget::OnCategoryChanged);
		Hints.Add(CategoryDropdown, TEXT("Which group of Ultra Dynamic Sky / Weather settings to show below"));
	}
	if (SearchBox)
	{
		SearchBox->OnTextChanged.AddUniqueDynamic(this, &UTSEnvironmentPanelWidget::OnSearchChanged);
		Hints.Add(SearchBox, TEXT("Type part of a setting's name to find it in any group"));
	}
	BuildFromCatalog();
}

void UTSEnvironmentPanelWidget::BuildFromCatalog()
{
	const UTSEnvironmentComponent* Env = GetEnvironment();
	const UTSEnvironmentCatalog* Cat = Env ? Env->GetCatalog() : nullptr;
	BuiltCatalog = Cat;
	if (!Cat)
	{
		return;
	}

	bSettingControls = true;

	WeatherOptions.Reset();
	if (WeatherDropdown)
	{
		WeatherDropdown->ClearOptions();
		for (const TSoftObjectPtr<UObject>& Preset : Cat->WeatherPresets)
		{
			WeatherOptions.Add(Preset);
			WeatherDropdown->AddOption(PresetLabel(Preset.GetAssetName()));
		}
		WeatherOptions.Add(TSoftObjectPtr<UObject>());
		WeatherDropdown->AddOption(TSEnvironmentPanel::RandomLabel);
	}

	Categories.Reset();
	for (const FTSEnvPropertyEntry& Entry : Cat->Entries)
	{
		const bool bKnown = Categories.ContainsByPredicate([&Entry](const FCategoryKey& K)
		{
			return K.Target == Entry.Target && K.Category == Entry.Category;
		});
		if (!bKnown)
		{
			Categories.Add({ Entry.Target, Entry.Category });
		}
	}
	if (CategoryDropdown)
	{
		CategoryDropdown->ClearOptions();
		for (const FCategoryKey& Key : Categories)
		{
			CategoryDropdown->AddOption(FString::Printf(TEXT("%s / %s"),
				Key.Target == ETSEnvTarget::Sky ? TEXT("SKY") : TEXT("WEATHER"), *Key.Category.ToUpper()));
		}
		CurrentCategory = Categories.IsValidIndex(CurrentCategory) ? CurrentCategory : 0;
		if (Categories.Num() > 0)
		{
			CategoryDropdown->SetSelectedIndex(CurrentCategory);
		}
	}

	bSettingControls = false;
	RebuildRows();
}

void UTSEnvironmentPanelWidget::RebuildRows()
{
	if (!PropertyList || !BuiltCatalog)
	{
		return;
	}
	if (!RowClass)
	{
		if (EmptyText)
		{
			EmptyText->SetText(FText::FromString(TEXT("No row class set on this panel (RowClass).")));
			EmptyText->SetVisibility(ESlateVisibility::HitTestInvisible);
		}
		return;
	}

	TArray<const FTSEnvPropertyEntry*> Wanted;
	if (!SearchText.IsEmpty())
	{
		for (const FTSEnvPropertyEntry& Entry : BuiltCatalog->Entries)
		{
			if (Entry.DisplayName.Contains(SearchText) || Entry.Category.Contains(SearchText))
			{
				Wanted.Add(&Entry);
				if (Wanted.Num() >= MaxSearchResults)
				{
					break;
				}
			}
		}
	}
	else if (Categories.IsValidIndex(CurrentCategory))
	{
		const FCategoryKey& Key = Categories[CurrentCategory];
		for (const FTSEnvPropertyEntry& Entry : BuiltCatalog->Entries)
		{
			if (Entry.Target == Key.Target && Entry.Category == Key.Category)
			{
				Wanted.Add(&Entry);
			}
		}
	}

	// Rows are pooled: reused in order, created when short, removed when extra.
	PropertyList->ClearChildren();
	for (int32 i = 0; i < Wanted.Num(); ++i)
	{
		if (!Rows.IsValidIndex(i))
		{
			Rows.Add(CreateWidget<UTSEnvironmentPropertyRow>(this, RowClass));
		}
		UTSEnvironmentPropertyRow* Row = Rows[i];
		if (!Row)
		{
			continue;
		}
		Row->Setup(this, *Wanted[i]);
		PropertyList->AddChild(Row);
	}

	if (EmptyText)
	{
		const bool bEmpty = Wanted.Num() == 0;
		EmptyText->SetText(FText::FromString(SearchText.IsEmpty() ? TEXT("Nothing in this group.") : TEXT("No setting matches that search.")));
		EmptyText->SetVisibility(bEmpty ? ESlateVisibility::HitTestInvisible : ESlateVisibility::Collapsed);
	}
	RefreshValues();
}

void UTSEnvironmentPanelWidget::NativeTick(const FGeometry& MyGeometry, float InDeltaTime)
{
	Super::NativeTick(MyGeometry, InDeltaTime);

	// The GameState (and so the catalog) may arrive after the panel.
	const UTSEnvironmentComponent* Env = GetEnvironment();
	if (!BuiltCatalog && Env && Env->GetCatalog())
	{
		BuildFromCatalog();
	}

	// A dropdown list floats outside the panel; the dock treats it as UI for a moment after it closes.
	bool bAnyOpen = (WeatherDropdown && WeatherDropdown->IsOpen()) || (CategoryDropdown && CategoryDropdown->IsOpen());
	for (const UTSEnvironmentPropertyRow* Row : Rows)
	{
		bAnyOpen |= Row && Row->GetParent() && Row->IsDropdownOpen();
	}
	if (bAnyOpen)
	{
		LastDropdownOpenTime = FPlatformTime::Seconds();
	}

	FlushPending(false);

	RefreshTimer += InDeltaTime;
	if (RefreshTimer >= 0.2f)
	{
		RefreshTimer = 0.f;
		RefreshValues();
	}
}

void UTSEnvironmentPanelWidget::RefreshValues()
{
	UTSEnvironmentComponent* Env = GetEnvironment();
	const UTSEnvironmentCatalog* Cat = BuiltCatalog;
	const bool bSky = Env && Env->FindTargetActor(ETSEnvTarget::Sky);
	const bool bWeather = Env && Env->FindTargetActor(ETSEnvTarget::Weather);

	if (StatusText)
	{
		StatusText->SetText(FText::FromString(!Cat ? TEXT("NO CATALOG") : (bSky ? TEXT("LIVE") : TEXT("NO SKY"))));
	}

	bSettingControls = true;

	// Time of day.
	FString TimeString;
	double TimeOfDay = 0.0;
	if (Cat && Env && Env->ReadValue(ETSEnvTarget::Sky, Cat->TimeOfDayProperty, TimeString))
	{
		TimeOfDay = FCString::Atod(*TimeString);
		if (TimeSlider && !bTimeHeld)
		{
			TimeSlider->SetValue(static_cast<float>(TimeOfDay));
		}
		if (TimeText && !bTimeHeld)
		{
			TimeText->SetText(FText::FromString(FormatTimeOfDay(TimeOfDay)));
		}
	}
	if (TimeSlider)
	{
		TimeSlider->SetIsEnabled(bSky);
	}

	// Weather.
	FString WeatherName = bWeather ? FString(TEXT("Weather")) : FString(TEXT("No weather actor"));
	if (UObject* Preset = Env ? Env->ReadWeatherPreset() : nullptr)
	{
		WeatherName = PresetLabel(Preset->GetName());
		const int32 Index = WeatherOptions.IndexOfByPredicate([Preset](const TSoftObjectPtr<UObject>& P)
		{
			return P.ToSoftObjectPath() == FSoftObjectPath(Preset);
		});
		if (WeatherDropdown && !WeatherDropdown->IsOpen() && Index != INDEX_NONE && WeatherDropdown->GetSelectedIndex() != Index)
		{
			WeatherDropdown->SetSelectedIndex(Index);
		}
	}
	if (WeatherDropdown)
	{
		WeatherDropdown->SetIsEnabled(bWeather);
	}

	if (SubtitleText)
	{
		SubtitleText->SetText(FText::FromString(!bSky
			? FString(TEXT("No Ultra Dynamic Sky in this map  ·  place one in the level"))
			: FString::Printf(TEXT("%s  ·  %s"), *WeatherName, *FormatTimeOfDay(TimeOfDay))));
	}

	bSettingControls = false;

	// Rows.
	for (UTSEnvironmentPropertyRow* Row : Rows)
	{
		if (!Row || !Row->GetParent())
		{
			continue;
		}
		const FTSEnvPropertyEntry& Entry = Row->GetEntry();
		FString Value;
		const bool bHas = Env && Env->ReadValue(Entry.Target, Entry.PropertyName, Value);
		Row->ShowValue(Value, bHas);
	}
}

void UTSEnvironmentPanelWidget::SubmitValue(const FTSEnvPropertyEntry& Entry, const FString& Value, bool bFinal)
{
	const FString Key = FString::Printf(TEXT("%d:%s"), static_cast<int32>(Entry.Target), *Entry.PropertyName.ToString());
	FPendingSend& Send = Pending.FindOrAdd(Key);
	Send.Target = Entry.Target;
	Send.Property = Entry.PropertyName;
	Send.Value = Value;
	Send.bDirty = true;
	const double Now = FPlatformTime::Seconds();
	if (bFinal || Now - Send.LastSent >= SendInterval)
	{
		Send.LastSent = Now;
		Send.bDirty = false;
		SendValue(Send.Target, Send.Property, Send.Value);
	}
}

void UTSEnvironmentPanelWidget::FlushPending(bool bAll)
{
	const double Now = FPlatformTime::Seconds();
	for (TPair<FString, FPendingSend>& Pair : Pending)
	{
		FPendingSend& Send = Pair.Value;
		if (Send.bDirty && (bAll || Now - Send.LastSent >= SendInterval))
		{
			Send.LastSent = Now;
			Send.bDirty = false;
			SendValue(Send.Target, Send.Property, Send.Value);
		}
	}
}

void UTSEnvironmentPanelWidget::SendValue(ETSEnvTarget Target, FName Property, const FString& Value)
{
	if (ATSTankPlayerController* PC = Cast<ATSTankPlayerController>(GetOwningPlayer()))
	{
		PC->ServerHostSetEnvironmentValue(Target, Property, Value);
	}
}

void UTSEnvironmentPanelWidget::OnTimeChanged(float Value)
{
	if (bSettingControls || !BuiltCatalog)
	{
		return;
	}
	bTimeHeld = true;
	if (TimeText)
	{
		TimeText->SetText(FText::FromString(FormatTimeOfDay(Value)));
	}
	FTSEnvPropertyEntry Entry;
	Entry.Target = ETSEnvTarget::Sky;
	Entry.PropertyName = BuiltCatalog->TimeOfDayProperty;
	SubmitValue(Entry, FString::SanitizeFloat(Value), false);
}

void UTSEnvironmentPanelWidget::OnTimeCaptureEnd()
{
	bTimeHeld = false;
	if (TimeSlider && BuiltCatalog)
	{
		FTSEnvPropertyEntry Entry;
		Entry.Target = ETSEnvTarget::Sky;
		Entry.PropertyName = BuiltCatalog->TimeOfDayProperty;
		SubmitValue(Entry, FString::SanitizeFloat(TimeSlider->GetValue()), true);
	}
}

void UTSEnvironmentPanelWidget::OnTransitionChanged(float Value)
{
	if (TransitionText)
	{
		TransitionText->SetText(FText::FromString(Value < 0.5f ? FString(TEXT("INSTANT")) : FString::Printf(TEXT("%d S"), FMath::RoundToInt(Value))));
	}
}

void UTSEnvironmentPanelWidget::OnWeatherChanged(FString SelectedItem, ESelectInfo::Type SelectionType)
{
	if (bSettingControls || SelectionType == ESelectInfo::Direct || !WeatherDropdown)
	{
		return;
	}
	const int32 Index = WeatherDropdown->GetSelectedIndex();
	if (!WeatherOptions.IsValidIndex(Index))
	{
		return;
	}
	const bool bRandom = WeatherOptions[Index].IsNull();
	UObject* Preset = bRandom ? nullptr : WeatherOptions[Index].LoadSynchronous();
	const float Seconds = TransitionSlider ? TransitionSlider->GetValue() : DefaultTransitionSeconds;
	if (ATSTankPlayerController* PC = Cast<ATSTankPlayerController>(GetOwningPlayer()))
	{
		PC->ServerHostChangeWeather(Preset, bRandom, Seconds);
	}
}

void UTSEnvironmentPanelWidget::OnCategoryChanged(FString SelectedItem, ESelectInfo::Type SelectionType)
{
	if (bSettingControls || SelectionType == ESelectInfo::Direct || !CategoryDropdown)
	{
		return;
	}
	CurrentCategory = CategoryDropdown->GetSelectedIndex();
	if (SearchBox && !SearchText.IsEmpty())
	{
		SearchBox->SetText(FText::GetEmpty());	// picking a group ends the search
		SearchText.Reset();
	}
	RebuildRows();
}

void UTSEnvironmentPanelWidget::OnSearchChanged(const FText& Text)
{
	SearchText = Text.ToString().TrimStartAndEnd();
	RebuildRows();
}

UWidget* UTSEnvironmentPanelWidget::GetDrawerContent() const
{
	return DrawerRoot;
}

FString UTSEnvironmentPanelWidget::GetHoveredHint() const
{
	for (const TPair<TObjectPtr<UWidget>, FString>& Hint : Hints)
	{
		if (Hint.Key && Hint.Key->IsVisible() && Hint.Key->IsHovered())
		{
			return Hint.Value;
		}
	}
	for (const UTSEnvironmentPropertyRow* Row : Rows)
	{
		if (Row && Row->GetParent() && Row->IsHovered())
		{
			const FTSEnvPropertyEntry& Entry = Row->GetEntry();
			return Entry.Tooltip.IsEmpty() ? Entry.DisplayName.ToUpper()
				: FString::Printf(TEXT("%s  ·  %s"), *Entry.DisplayName.ToUpper(), *Entry.Tooltip.Left(220));
		}
	}
	return FString();
}

bool UTSEnvironmentPanelWidget::IsDropdownRecentlyOpen() const
{
	return LastDropdownOpenTime >= 0.0 && FPlatformTime::Seconds() - LastDropdownOpenTime < 0.25;
}

FString UTSEnvironmentPanelWidget::GetDockStat() const
{
	const UTSEnvironmentComponent* Env = GetEnvironment();
	const UTSEnvironmentCatalog* Cat = Env ? Env->GetCatalog() : nullptr;
	FString TimeString;
	if (Cat && Env->ReadValue(ETSEnvTarget::Sky, Cat->TimeOfDayProperty, TimeString))
	{
		return FormatTimeOfDay(FCString::Atod(*TimeString));
	}
	return TEXT("NO SKY");
}
