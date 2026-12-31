// The loading screen shown while a hosted map loads (driven by UTSMapLoadSubsystem).
//
// Layout and look live in WBP_LoadingScreen; C++ only fills the map name, picture, badge, steps and progress.
// Each step's dot is a WidgetSwitcher whose children are, in order: waiting, running, done.
#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "TSLoadingScreenWidget.generated.h"

class UImage;
class UProgressBar;
class UTextBlock;
class UTexture2D;
class UWidgetSwitcher;

UCLASS()
class UTSLoadingScreenWidget : public UUserWidget
{
	GENERATED_BODY()

public:
	// A null Thumbnail hides the picture.
	void SetMap(const FText& DisplayName, UTexture2D* Thumbnail);

	// Words the badge and the first and last steps for joining rather than hosting.
	void SetJoining(bool bJoining);

	// Fraction is 0..1. RunningStep is the row in progress: 1 assets, 2 map, 3 opening. Row 0, the
	// session, is done before the screen shows.
	void SetProgress(float Fraction, int32 RunningStep);

protected:
	virtual void NativePreConstruct() override;

	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UImage> Img_Map;

	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UTextBlock> Txt_MapName;

	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UTextBlock> Txt_Badge;

	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UTextBlock> Txt_Step1;

	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UTextBlock> Txt_Step2;

	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UTextBlock> Txt_Step3;

	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UTextBlock> Txt_Step4;

	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UWidgetSwitcher> Switch_Step1;

	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UWidgetSwitcher> Switch_Step2;

	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UWidgetSwitcher> Switch_Step3;

	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UWidgetSwitcher> Switch_Step4;

	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UTextBlock> Txt_Percent;

	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UProgressBar> Bar_Loading;
};
