#include "UI/TSLoadingScreenWidget.h"

#include "Components/Image.h"
#include "Components/ProgressBar.h"
#include "Components/TextBlock.h"
#include "Components/WidgetSwitcher.h"
#include "Engine/Texture2D.h"

void UTSLoadingScreenWidget::NativePreConstruct()
{
	Super::NativePreConstruct();

	// Sample data, so the Blueprint is not blank in the designer.
	if (IsDesignTime() && Txt_MapName)
	{
		Txt_MapName->SetText(FText::FromString(TEXT("War Zone")));
		SetJoining(false);
		SetProgress(0.6f, 1);
	}
}

void UTSLoadingScreenWidget::SetMap(const FText& DisplayName, UTexture2D* Thumbnail)
{
	Txt_MapName->SetText(DisplayName);
	if (Thumbnail)
	{
		// Takes the picture's own shape, so the Blueprint's ScaleBox can fill its space without stretching it.
		Img_Map->SetBrushFromTexture(Thumbnail, true);
	}
	Img_Map->SetVisibility(Thumbnail ? ESlateVisibility::HitTestInvisible : ESlateVisibility::Collapsed);
}

void UTSLoadingScreenWidget::SetJoining(bool bJoining)
{
	Txt_Badge->SetText(FText::FromString(bJoining ? TEXT("JOIN") : TEXT("HOST")));
	Txt_Step1->SetText(FText::FromString(bJoining ? TEXT("Session found") : TEXT("Session created")));
	Txt_Step2->SetText(FText::FromString(TEXT("Loading assets")));
	Txt_Step3->SetText(FText::FromString(TEXT("Loading map")));
	Txt_Step4->SetText(FText::FromString(bJoining ? TEXT("Connecting") : TEXT("Opening map")));
}

void UTSLoadingScreenWidget::SetProgress(float Fraction, int32 RunningStep)
{
	Bar_Loading->SetPercent(Fraction);
	Txt_Percent->SetText(FText::FromString(FString::Printf(TEXT("%d%%"), FMath::FloorToInt(Fraction * 100.f))));

	UWidgetSwitcher* Dots[] = { Switch_Step1, Switch_Step2, Switch_Step3, Switch_Step4 };
	UTextBlock* Labels[] = { Txt_Step1, Txt_Step2, Txt_Step3, Txt_Step4 };
	for (int32 Step = 0; Step < UE_ARRAY_COUNT(Dots); ++Step)
	{
		Dots[Step]->SetActiveWidgetIndex(Step < RunningStep ? 2 : (Step == RunningStep ? 1 : 0));
		// Waiting rows are dimmed; the colours stay the Widget Blueprint's.
		Labels[Step]->SetRenderOpacity(Step <= RunningStep ? 1.f : 0.45f);
	}
}
