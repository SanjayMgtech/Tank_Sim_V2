// One Ultra Dynamic Sky / Weather variable in the instructor's ENVIRONMENT panel: its name and an editor
// that suits its type.
//
//   Bool          -> ValueCheck (a checkbox styled as an ON / OFF toggle in the Widget Blueprint)
//   Float / Int   -> ValueSlider + ValueBox when the variable has a range, ValueBox alone when not
//   Enum          -> OptionDropdown
//   Color / Text  -> ValueBox (the value as text, e.g. "(R=1.0,G=0.5,B=0.2,A=1.0)"), ColorSwatch for colours
//
// The layout and look live in WBP_EnvironmentPropertyRow; C++ only fills values and shows the editor that
// fits. Edits go to the owning UTSEnvironmentPanelWidget, which sends them to the server.
#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "Environment/TSEnvironmentCatalog.h"
#include "TSEnvironmentPropertyRow.generated.h"

class UCheckBox;
class UEditableTextBox;
class UImage;
class USlider;
class UTextBlock;
class UTSConsoleDropdown;
class UTSEnvironmentPanelWidget;

UCLASS()
class UTSEnvironmentPropertyRow : public UUserWidget
{
	GENERATED_BODY()

public:
	// Points the row at a catalog entry. Called once per row, before Refresh.
	void Setup(UTSEnvironmentPanelWidget* InPanel, const FTSEnvPropertyEntry& InEntry);

	// Shows the live value. Skipped while the operator is editing this row.
	void ShowValue(const FString& Value, bool bAvailable);

	const FTSEnvPropertyEntry& GetEntry() const { return Entry; }

	// The operator has the mouse on it, or a slider grabbed, or the text box focused.
	bool IsBeingEdited() const;

	bool IsDropdownOpen() const;

protected:
	virtual void NativePreConstruct() override;
	virtual void NativeConstruct() override;

	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UTextBlock> NameText;

	UPROPERTY(meta = (BindWidget))
	TObjectPtr<USlider> ValueSlider;

	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UEditableTextBox> ValueBox;

	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UCheckBox> ValueCheck;

	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UTSConsoleDropdown> OptionDropdown;

	// Tinted with a colour variable's value. Optional.
	UPROPERTY(meta = (BindWidgetOptional))
	TObjectPtr<UImage> ColorSwatch;

private:
	UFUNCTION() void OnSliderChanged(float Value);
	UFUNCTION() void OnSliderCaptureEnd();
	UFUNCTION() void OnBoxCommitted(const FText& Text, ETextCommit::Type CommitMethod);
	UFUNCTION() void OnCheckChanged(bool bIsChecked);
	UFUNCTION() void OnOptionChanged(FString SelectedItem, ESelectInfo::Type SelectionType);

	void ApplyKind();
	void Submit(const FString& Value, bool bFinal);
	FString FormatNumber(double Value) const;

	UPROPERTY(Transient)
	TObjectPtr<UTSEnvironmentPanelWidget> Panel;

	FTSEnvPropertyEntry Entry;
	bool bSettingValue = false;	// true while code sets a control, so its change event is not sent back
	bool bSliderHeld = false;
};
