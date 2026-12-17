// Editor-only: when Play-In-Editor opens 2 or more instances in their own windows, tile those windows
// across the primary monitor's work area: 2 = left/right halves, 4 = 2x2 grid, other N = N equal columns.
//
// Runs once per PIE start (one deferred ticker callback, then it unregisters) - nothing runs per frame.
// Single-window PIE and in-viewport PIE are left alone. Only in-process instances can be moved: with
// "Run Under One Process" off, the extra clients are separate processes this editor does not own.
// Compiled out of every non-editor build.
#if WITH_EDITOR

#include "Containers/Ticker.h"
#include "Editor.h"
#include "Editor/EditorEngine.h"
#include "Framework/Application/SlateApplication.h"
#include "Misc/DelayedAutoRegister.h"
#include "PlayInEditorDataTypes.h"
#include "Tank_Sim_V2.h"
#include "Widgets/SWindow.h"

namespace TSPIEWindowTiler
{
	static void TilePIEWindows()
	{
		if (!GEditor || !GEditor->PlayWorld || !FSlateApplication::IsInitialized())
		{
			return;
		}

		// Collect the floating PIE windows, ordered by PIE instance so the server / first client is leftmost.
		TArray<TPair<int32, TSharedRef<SWindow>>> Windows;
		for (const FWorldContext& Context : GEngine->GetWorldContexts())
		{
			if (Context.WorldType != EWorldType::PIE)
			{
				continue;
			}
			// SlatePlayInEditorWindow is only set when the instance plays in its own window, so this skips
			// in-viewport PIE and windowless (dedicated server) instances.
			if (const FSlatePlayInEditorInfo* Info = GEditor->SlatePlayInEditorMap.Find(Context.ContextHandle))
			{
				if (TSharedPtr<SWindow> Window = Info->SlatePlayInEditorWindow.Pin())
				{
					Windows.Emplace(Context.PIEInstance, Window.ToSharedRef());
				}
			}
		}

		if (Windows.Num() < 2)
		{
			return;
		}
		Windows.Sort([](const auto& A, const auto& B) { return A.Key < B.Key; });

		FDisplayMetrics Metrics;
		FSlateApplication::Get().GetCachedDisplayMetrics(Metrics);
		const FPlatformRect& WorkArea = Metrics.PrimaryDisplayWorkAreaRect;
		const int32 AreaWidth = WorkArea.Right - WorkArea.Left;
		const int32 AreaHeight = WorkArea.Bottom - WorkArea.Top;
		const int32 Count = Windows.Num();

		// 4 windows = 2x2 grid (left-to-right, then top-to-bottom); any other count = one row of columns.
		const int32 Cols = (Count == 4) ? 2 : Count;
		const int32 Rows = (Count == 4) ? 2 : 1;

		for (int32 Index = 0; Index < Count; ++Index)
		{
			const TSharedRef<SWindow>& Window = Windows[Index].Value;
			if (Window->IsWindowMaximized())
			{
				Window->Restore();
			}
			const int32 Col = Index % Cols;
			const int32 Row = Index / Cols;
			// Integer cell edges so the cells cover the work area exactly with no gaps.
			const int32 Left = WorkArea.Left + AreaWidth * Col / Cols;
			const int32 Right = WorkArea.Left + AreaWidth * (Col + 1) / Cols;
			const int32 Top = WorkArea.Top + AreaHeight * Row / Rows;
			const int32 Bottom = WorkArea.Top + AreaHeight * (Row + 1) / Rows;
			// ReshapeWindow takes the outer window size (title bar and border included).
			Window->ReshapeWindow(FVector2D(Left, Top), FVector2D(Right - Left, Bottom - Top));
		}

		UE_LOG(LogTankSim, Log, TEXT("PIE window tiler: arranged %d PIE windows into a %dx%d grid."), Count, Cols, Rows);
	}

	static void OnPostPIEStarted(bool bIsSimulating)
	{
		if (bIsSimulating)
		{
			return;
		}
		// The PIE windows exist by now, but give Slate one frame to show them and settle their native
		// size before reshaping. Returning false makes this a one-shot.
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([](float)
		{
			TilePIEWindows();
			return false;
		}));
	}
}

static FDelayedAutoRegisterHelper GTSPIEWindowTilerRegistration(EDelayedRegisterRunPhase::EndOfEngineInit, []()
{
	if (GIsEditor)
	{
		FEditorDelegates::PostPIEStarted.AddStatic(&TSPIEWindowTiler::OnPostPIEStarted);
	}
});

#endif // WITH_EDITOR
