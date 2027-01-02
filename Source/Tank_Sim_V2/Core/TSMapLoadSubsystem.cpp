#include "Core/TSMapLoadSubsystem.h"

#include "AssetRegistry/IAssetRegistry.h"
#include "Blueprint/UserWidget.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/GameViewportClient.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "Misc/PackageName.h"
#include "Tank_Sim_V2.h"
#include "UI/TSLoadingScreenWidget.h"
#include "UObject/UObjectHash.h"
#include "Widgets/Layout/SDPIScaler.h"
#include "Widgets/SViewport.h"

namespace
{
	// How the bar is shared: the assets first, then the map file itself.
	constexpr float AssetShare = 0.8f;
	// A full bar is left on screen this long, so it is seen before the map opens.
	constexpr float FullBarSeconds = 0.3f;
	// After the new map reports in, so its first frames draw behind the screen.
	constexpr float ArrivedSeconds = 0.5f;
	// A travel that never arrives must not leave the screen up for good.
	constexpr float TravelTimeoutSeconds = 60.f;
}

void UTSMapLoadSubsystem::Deinitialize()
{
	Finish();
	Super::Deinitialize();
}

void UTSMapLoadSubsystem::SetMapPresentation(const FText& DisplayName, const TSoftObjectPtr<UTexture2D>& Thumbnail)
{
	PendingName = DisplayName;
	PendingThumbnail = Thumbnail;
}

void UTSMapLoadSubsystem::LoadThenOpen(const FString& MapPath, bool bJoining, TFunction<void()> Open)
{
	if (ScreenSlate.IsValid())
	{
		UE_LOG(LogTankSim, Warning, TEXT("[Loading] Already loading %s, ignoring %s"), *PendingMap, *MapPath);
		return;
	}

	UGameViewportClient* Viewport = GetGameInstance()->GetGameViewportClient();
	UClass* ScreenClass = LoadingScreenClass.LoadSynchronous();
	Screen = (Viewport && ScreenClass) ? CreateWidget<UTSLoadingScreenWidget>(GetGameInstance(), ScreenClass) : nullptr;
	if (!Screen)
	{
		UE_LOG(LogTankSim, Warning, TEXT("[Loading] No loading screen (check LoadingScreenClass in DefaultGame.ini), opening %s directly"), *MapPath);
		Open();
		return;
	}

	PendingMap = MapPath;
	PendingOpen = MoveTemp(Open);
	PackagesTotal = PackagesDone = 0;
	bMapRequested = bMapLoaded = bOpened = bArrived = false;
	Shown = Held = 0.f;

	// Content added straight to the viewport gets no DPI scaling of its own, unlike AddToViewport. The scale
	// comes from the viewport's size in Slate units, so the design is never larger than the window on either
	// axis; the longer axis gets extra room, which the Widget Blueprint's fill slots take up.
	ScreenSlate = SNew(SDPIScaler)
		.DPIScale_Lambda([WeakViewport = TWeakObjectPtr<UGameViewportClient>(Viewport)]()
		{
			const TSharedPtr<SViewport> Widget = WeakViewport.IsValid() ? WeakViewport->GetGameViewportWidget() : nullptr;
			const FVector2D Size = Widget ? FVector2D(Widget->GetCachedGeometry().GetLocalSize()) : FVector2D::ZeroVector;
			const float Scale = static_cast<float>(FMath::Min(Size.X / 1920.0, Size.Y / 1080.0));
			return Scale > 0.f ? Scale : 1.f;
		})
		[
			Screen->TakeWidget()
		];
	// Above the menu and the session browser's own status badge.
	Viewport->AddViewportWidgetContent(ScreenSlate.ToSharedRef(), 2000);
	Screen->SetMap(PendingName.IsEmpty() ? FText::FromString(FPackageName::GetShortName(MapPath)) : PendingName,
		PendingThumbnail.LoadSynchronous());
	Screen->SetJoining(bJoining);
	Screen->SetProgress(0.f, 1);

	IAssetRegistry& Registry = IAssetRegistry::GetChecked();
#if WITH_EDITOR
	// Running uncooked, the background scan may not have reached the map yet.
	FString MapFile;
	if (FPackageName::DoesPackageExist(MapPath, &MapFile))
	{
		Registry.ScanFilesSynchronous({ MapFile });
	}
#endif

	TArray<FName> Dependencies;
	Registry.GetDependencies(FName(*MapPath), Dependencies, UE::AssetRegistry::EDependencyCategory::Package,
		UE::AssetRegistry::FDependencyQuery(UE::AssetRegistry::EDependencyQuery::Hard | UE::AssetRegistry::EDependencyQuery::Game));
	Dependencies.RemoveAll([](const FName& Name) { return Name.ToString().StartsWith(TEXT("/Script/")); });

	PackagesTotal = Dependencies.Num();
	for (const FName& Dependency : Dependencies)
	{
		RequestPackage(Dependency.ToString());
	}
	UE_LOG(LogTankSim, Log, TEXT("[Loading] %s: loading %d asset packages"), *MapPath, PackagesTotal);

	TickHandle = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateUObject(this, &UTSMapLoadSubsystem::Tick));
}

void UTSMapLoadSubsystem::RequestPackage(const FString& PackageName)
{
	LoadPackageAsync(PackageName, FLoadPackageAsyncDelegate::CreateUObject(this, &UTSMapLoadSubsystem::HandlePackageLoaded));
}

void UTSMapLoadSubsystem::HandlePackageLoaded(const FName& PackageName, UPackage* Package, EAsyncLoadingResult::Type Result)
{
	if (Package)
	{
		ForEachObjectWithPackage(Package, [this](UObject* Object)
		{
			LoadedObjects.Add(Object);
			return true;
		}, false);
	}

	if (PackageName == FName(*PendingMap))
	{
		UWorld::WorldTypePreLoadMap.Remove(PackageName);
		bMapLoaded = true;
	}
	else
	{
		// A failed package still counts: opening the map is what reports a real problem.
		++PackagesDone;
	}
}

bool UTSMapLoadSubsystem::Tick(float DeltaTime)
{
	// The frame after a blocking map load reports the whole load as its length.
	const float Step = FMath::Min(DeltaTime, 0.1f);

	if (bOpened)
	{
		Held += Step;
		if (Held >= (bArrived ? ArrivedSeconds : TravelTimeoutSeconds))
		{
			Finish();
			return false;
		}
		return true;
	}

	const bool bAssetsDone = PackagesDone >= PackagesTotal;
	if (bAssetsDone && !bMapRequested)
	{
		bMapRequested = true;
		// Play In Editor opens its own copy of the map, so loading the editor's one would be wasted.
		const UWorld* World = GetGameInstance()->GetWorld();
		if (World && World->WorldType == EWorldType::Game)
		{
			// As seamless travel does: tells the world's PostLoad it is going to be a game world.
			UWorld::WorldTypePreLoadMap.FindOrAdd(FName(*PendingMap)) = EWorldType::Game;
			RequestPackage(PendingMap);
		}
		else
		{
			bMapLoaded = true;
		}
	}

	if (bMapLoaded)
	{
		Shown = FMath::FInterpConstantTo(Shown, 1.f, Step, 1.5f);
	}
	else if (bAssetsDone)
	{
		// The map file is one package with no progress of its own: creep towards, never reach, the end.
		Shown = FMath::Max(Shown, FMath::FInterpTo(Shown, 0.98f, Step, 0.15f));
	}
	else
	{
		Shown = FMath::Max(Shown, FMath::FInterpTo(Shown, AssetShare * PackagesDone / PackagesTotal, Step, 6.f));
	}

	Screen->SetProgress(Shown, Shown >= 1.f ? 3 : (bAssetsDone ? 2 : 1));

	if (Shown >= 1.f)
	{
		Held += Step;
		if (Held >= FullBarSeconds)
		{
			bOpened = true;
			Held = 0.f;
			PostLoadMapHandle = FCoreUObjectDelegates::PostLoadMapWithWorld.AddUObject(this, &UTSMapLoadSubsystem::HandlePostLoadMap);
			TravelFailureHandle = GEngine->OnTravelFailure().AddUObject(this, &UTSMapLoadSubsystem::HandleTravelFailure);
			NetworkFailureHandle = GEngine->OnNetworkFailure().AddUObject(this, &UTSMapLoadSubsystem::HandleNetworkFailure);
			TFunction<void()> Open = MoveTemp(PendingOpen);
			Open();
		}
	}
	return true;
}

void UTSMapLoadSubsystem::HandlePostLoadMap(UWorld* World)
{
	bArrived = true;
	Held = 0.f;
}

void UTSMapLoadSubsystem::HandleTravelFailure(UWorld* World, ETravelFailure::Type FailureType, const FString& Error)
{
	Finish();
}

void UTSMapLoadSubsystem::HandleNetworkFailure(UWorld* World, UNetDriver* NetDriver, ENetworkFailure::Type FailureType, const FString& Error)
{
	Finish();
}

void UTSMapLoadSubsystem::Finish()
{
	if (GEngine)
	{
		GEngine->OnTravelFailure().Remove(TravelFailureHandle);
		GEngine->OnNetworkFailure().Remove(NetworkFailureHandle);
	}
	FTSTicker::GetCoreTicker().RemoveTicker(TickHandle);
	FCoreUObjectDelegates::PostLoadMapWithWorld.Remove(PostLoadMapHandle);
	if (ScreenSlate.IsValid())
	{
		if (UGameViewportClient* Viewport = GetGameInstance()->GetGameViewportClient())
		{
			Viewport->RemoveViewportWidgetContent(ScreenSlate.ToSharedRef());
		}
	}
	ScreenSlate.Reset();
	Screen = nullptr;
	LoadedObjects.Reset();
	PendingOpen.Reset();
	PendingName = FText();
	PendingThumbnail.Reset();
}
