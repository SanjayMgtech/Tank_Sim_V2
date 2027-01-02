// Editor-only: makes the fractured version (Geometry Collection) of a building mesh.
//
//   TSFractureBuilding </Game/... static mesh> </Game/... new Geometry Collection> [pieces]
//
// Then list the pair in Project Settings > Game > Destructible Buildings.
#if WITH_EDITOR

#include "AssetRegistry/AssetRegistryModule.h"
#include "Dataflow/DataflowSelection.h"
#include "Engine/StaticMesh.h"
#include "FractureEngineFracturing.h"
#include "GeometryCollection/GeometryCollection.h"
#include "GeometryCollection/GeometryCollectionEngineConversion.h"
#include "GeometryCollection/GeometryCollectionObject.h"
#include "HAL/IConsoleManager.h"
#include "Materials/MaterialInterface.h"
#include "Tank_Sim_V2.h"
#include "UObject/SavePackage.h"

namespace TSFractureBuilding
{
	bool Save(UObject* Asset)
	{
		UPackage* Package = Asset->GetOutermost();
		FSavePackageArgs SaveArgs;
		SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
		return UPackage::SavePackage(Package, Asset,
			*FPackageName::LongPackageNameToFilename(Package->GetName(), FPackageName::GetAssetPackageExtension()), SaveArgs);
	}

	void Run(const TArray<FString>& Args)
	{
		UStaticMesh* Mesh = Args.Num() >= 2 ? LoadObject<UStaticMesh>(nullptr, *Args[0]) : nullptr;
		if (!Mesh)
		{
			UE_LOG(LogTankSim, Error, TEXT("TSFractureBuilding <static mesh> <new /Game/... asset> [pieces]"));
			return;
		}
		if (FPackageName::DoesPackageExist(Args[1]))
		{
			UE_LOG(LogTankSim, Error, TEXT("TSFractureBuilding: %s already exists - delete it first"), *Args[1]);
			return;
		}
		const int32 Pieces = Args.Num() > 2 ? FMath::Clamp(FCString::Atoi(*Args[2]), 2, 400) : 80;

		UPackage* Package = CreatePackage(*Args[1]);
		UGeometryCollection* Collection = NewObject<UGeometryCollection>(Package, *FPackageName::GetShortName(Args[1]), RF_Public | RF_Standalone);

		TArray<UMaterialInterface*> Materials;
		for (const FStaticMaterial& Slot : Mesh->GetStaticMaterials())
		{
			Materials.Add(Slot.MaterialInterface);
		}
		if (!FGeometryCollectionEngineConversion::AppendStaticMesh(Mesh, Materials, FTransform::Identity, Collection))
		{
			UE_LOG(LogTankSim, Error, TEXT("TSFractureBuilding: could not convert %s"), *Mesh->GetName());
			return;
		}
		Collection->GeometrySource.Emplace(FSoftObjectPath(Mesh), FTransform::Identity, TArray<TObjectPtr<UMaterialInterface>>(Materials));

		const FBox Bounds = Mesh->GetBoundingBox();
		FRandomStream Random(1);
		TArray<FVector> Sites;
		for (int32 Index = 0; Index < Pieces; ++Index)
		{
			Sites.Emplace(Random.FRandRange(Bounds.Min.X, Bounds.Max.X), Random.FRandRange(Bounds.Min.Y, Bounds.Max.Y),
				Random.FRandRange(Bounds.Min.Z, Bounds.Max.Z));
		}

		FGeometryCollection& Geometry = *Collection->GetGeometryCollection();
		FDataflowTransformSelection Selection;
		Selection.InitializeFromCollection(Geometry, true);
		FFractureEngineFracturing::VoronoiFracture(Geometry, Selection, Sites, FTransform::Identity, /*Seed*/ 1,
			/*Chance*/ 1.f, /*SplitIslands*/ true, /*Grout*/ 0.f, /*Amplitude*/ 0.f, /*Frequency*/ 0.1f, /*Persistence*/ 0.5f,
			/*Lacunarity*/ 2.f, /*Octaves*/ 4, /*PointSpacing*/ 1000.f, /*CollisionSamples*/ false, /*SampleSpacing*/ 50.f); // no noise, so coarse cut faces; convex needs no extra points

		// Loose pieces shrink away once they have lain still, so rubble neither costs frames nor traps a tank.
		// Edit these on the asset (Removal category).
		Collection->bRemoveOnMaxSleep = true;
		Collection->bScaleOnRemoval = true;
		Collection->MaximumSleepTime = FVector2D(6.0, 10.0);
		Collection->RemovalDuration = FVector2D(2.0, 3.0);
		Collection->InitializeMaterials();
		Collection->InvalidateCollection();
		Collection->CreateSimulationData();
		Collection->RebuildRenderData();

		// The house materials need the Geometry Collection shader usage, or the pieces draw with the grey default.
		for (UMaterialInterface* Material : Materials)
		{
			if (Material && Material->CheckMaterialUsage(MATUSAGE_GeometryCollections) && Material->GetMaterial()->GetOutermost()->IsDirty())
			{
				Save(Material->GetMaterial());
			}
		}

		FAssetRegistryModule::AssetCreated(Collection);
		Package->MarkPackageDirty();
		UE_LOG(LogTankSim, Log, TEXT("TSFractureBuilding: %s, %d geometry pieces, saved %d"), *Args[1],
			Geometry.NumElements(FGeometryCollection::GeometryGroup), Save(Collection) ? 1 : 0);
	}
}

static FAutoConsoleCommand GTSFractureBuildingCommand(
	TEXT("TSFractureBuilding"),
	TEXT("Editor only: TSFractureBuilding <static mesh> <new Geometry Collection> [pieces]"),
	FConsoleCommandWithArgsDelegate::CreateStatic(&TSFractureBuilding::Run));

#endif
