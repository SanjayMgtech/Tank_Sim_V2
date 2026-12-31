// Loads a map's assets in the background behind a loading screen, and only then lets the caller open it,
// so the game does not sit frozen on the menu.
//
// Progress is counted package by package: the engine's own GetAsyncLoadPercentage always answers -1 in
// this engine version. Cooked builds need [AssetRegistry] bSerializeDependencies=true for that list.
#pragma once

#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "Engine/EngineBaseTypes.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "UObject/UObjectGlobals.h"
#include "TSMapLoadSubsystem.generated.h"

class UTexture2D;
class UTSLoadingScreenWidget;
class UNetDriver;

UCLASS(Config = Game)
class UTSMapLoadSubsystem : public UGameInstanceSubsystem
{
	GENERATED_BODY()

public:
	virtual void Deinitialize() override;

	// Name and picture for the next load. Without it the screen shows the map's asset name.
	void SetMapPresentation(const FText& DisplayName, const TSoftObjectPtr<UTexture2D>& Thumbnail);

	// Shows the screen, loads MapPath's assets, then calls Open. Calls Open at once if there is no screen.
	void LoadThenOpen(const FString& MapPath, bool bJoining, TFunction<void()> Open);

private:
	// The Widget Blueprint (WBP_LoadingScreen), set in DefaultGame.ini.
	UPROPERTY(Config)
	TSoftClassPtr<UTSLoadingScreenWidget> LoadingScreenClass;

	UPROPERTY(Transient)
	TObjectPtr<UTSLoadingScreenWidget> Screen;

	// Keeps what was loaded alive until the new map is up: opening a map garbage collects first.
	UPROPERTY(Transient)
	TArray<TObjectPtr<UObject>> LoadedObjects;

	// Added straight to the viewport, so it stays up through the map change.
	TSharedPtr<SWidget> ScreenSlate;

	FText PendingName;
	TSoftObjectPtr<UTexture2D> PendingThumbnail;

	FString PendingMap;
	TFunction<void()> PendingOpen;
	FTSTicker::FDelegateHandle TickHandle;
	FDelegateHandle PostLoadMapHandle;
	FDelegateHandle TravelFailureHandle;
	FDelegateHandle NetworkFailureHandle;

	int32 PackagesTotal = 0;
	int32 PackagesDone = 0;
	bool bMapRequested = false;
	bool bMapLoaded = false;
	bool bOpened = false;
	bool bArrived = false;
	float Shown = 0.f;
	float Held = 0.f;

	bool Tick(float DeltaTime);
	void RequestPackage(const FString& PackageName);
	void HandlePackageLoaded(const FName& PackageName, UPackage* Package, EAsyncLoadingResult::Type Result);
	void HandlePostLoadMap(UWorld* World);
	// A join that fails leaves the player on the menu with no new map, so the screen comes down here.
	void HandleTravelFailure(UWorld* World, ETravelFailure::Type FailureType, const FString& Error);
	void HandleNetworkFailure(UWorld* World, UNetDriver* NetDriver, ENetworkFailure::Type FailureType, const FString& Error);
	void Finish();
};
