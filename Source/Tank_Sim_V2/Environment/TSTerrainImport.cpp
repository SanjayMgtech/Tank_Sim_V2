// Editor-only: builds a real-world landscape in the open level from prepared height / layer files.
//
//   TSImportTerrain <folder> <asset path for layer infos> [material path]
//   TSImportMesh <file.bin> </Game/... mesh asset> [material path]
//   TSSetSimpleCollision <mesh> trunk <radius cm> | hull
//   TSBuildGrass
//
// The folder holds height.r16, layer_<Name>.r8 and info.json (see docs/claude/terrain.md). The engine
// has no scripted way to create a landscape, so this does what the New Landscape panel does.
// Compiled out of every non-editor build.
#if WITH_EDITOR

#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetCompilingManager.h"
#include "Dom/JsonObject.h"
#include "Editor.h"
#include "Engine/StaticMesh.h"
#include "HAL/IConsoleManager.h"
#include "Landscape.h"
#include "LandscapeComponent.h"
#include "LandscapeGrassType.h"
#include "LandscapeInfo.h"
#include "LandscapeLayerInfoObject.h"
#include "LandscapeSubsystem.h"
#include "Materials/MaterialInterface.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "PhysicsEngine/BodySetup.h"
#include "StaticMeshAttributes.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Tank_Sim_V2.h"

namespace TSTerrainImport
{
	constexpr int32 SectionsPerComponent = 2;
	constexpr int32 QuadsPerSection = 63;

	ULandscapeLayerInfoObject* FindOrCreateLayerInfo(const FString& AssetFolder, const FName LayerName)
	{
		const FString AssetName = FString::Printf(TEXT("LI_%s"), *LayerName.ToString());
		const FString PackageName = AssetFolder / AssetName;
		if (ULandscapeLayerInfoObject* Existing = LoadObject<ULandscapeLayerInfoObject>(nullptr, *(PackageName + TEXT(".") + AssetName), nullptr, LOAD_NoWarn | LOAD_Quiet))
		{
			return Existing;
		}

		UPackage* Package = CreatePackage(*PackageName);
		ULandscapeLayerInfoObject* LayerInfo = NewObject<ULandscapeLayerInfoObject>(Package, *AssetName, RF_Public | RF_Standalone);
		LayerInfo->SetLayerName(LayerName, /*bInModify*/ false);
		FAssetRegistryModule::AssetCreated(LayerInfo);
		Package->MarkPackageDirty();
		return LayerInfo;
	}

	void Run(const TArray<FString>& Args)
	{
		UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
		if (!World || Args.Num() < 2)
		{
			UE_LOG(LogTankSim, Error, TEXT("TSImportTerrain <folder> </Game/... folder for layer infos> [material]"));
			return;
		}

		const FString Folder = Args[0];
		FString InfoText;
		TSharedPtr<FJsonObject> Info;
		if (!FFileHelper::LoadFileToString(InfoText, *(Folder / TEXT("info.json")))
			|| !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(InfoText), Info) || !Info.IsValid())
		{
			UE_LOG(LogTankSim, Error, TEXT("TSImportTerrain: no readable info.json in %s"), *Folder);
			return;
		}

		const int32 Size = Info->GetIntegerField(TEXT("Size"));
		const double CellCm = Info->GetNumberField(TEXT("CellCm"));
		const double ActorZ = Info->GetNumberField(TEXT("ActorZCm"));
		constexpr int32 QuadsPerComponent = SectionsPerComponent * QuadsPerSection;
		if (Size < 2 || (Size - 1) % QuadsPerComponent != 0)
		{
			UE_LOG(LogTankSim, Error, TEXT("TSImportTerrain: size %d does not fit %d-quad components"), Size, QuadsPerComponent);
			return;
		}

		TArray<uint8> Bytes;
		if (!FFileHelper::LoadFileToArray(Bytes, *(Folder / TEXT("height.r16"))) || Bytes.Num() != Size * Size * 2)
		{
			UE_LOG(LogTankSim, Error, TEXT("TSImportTerrain: height.r16 is missing or not %d x %d"), Size, Size);
			return;
		}
		TArray<uint16> Heights;
		Heights.SetNumUninitialized(Size * Size);
		FMemory::Memcpy(Heights.GetData(), Bytes.GetData(), Bytes.Num());

		TArray<FLandscapeImportLayerInfo> Layers;
		for (const TSharedPtr<FJsonValue>& Value : Info->GetArrayField(TEXT("Layers")))
		{
			FLandscapeImportLayerInfo& Layer = Layers.Emplace_GetRef(FName(*Value->AsString()));
			if (!FFileHelper::LoadFileToArray(Layer.LayerData, *(Folder / FString::Printf(TEXT("layer_%s.r8"), *Value->AsString())))
				|| Layer.LayerData.Num() != Size * Size)
			{
				UE_LOG(LogTankSim, Error, TEXT("TSImportTerrain: layer %s is missing or the wrong size"), *Value->AsString());
				return;
			}
			Layer.LayerInfo = FindOrCreateLayerInfo(Args[1], Layer.LayerName);
		}

		const double Half = (Size - 1) * CellCm * 0.5;
		ALandscape* Landscape = World->SpawnActor<ALandscape>(FVector(-Half, -Half, ActorZ), FRotator::ZeroRotator);
		Landscape->SetActorRelativeScale3D(FVector(CellCm, CellCm, 100.0));
		if (Args.Num() > 2)
		{
			Landscape->LandscapeMaterial = LoadObject<UMaterialInterface>(nullptr, *Args[2]);
			if (!Landscape->LandscapeMaterial)
			{
				UE_LOG(LogTankSim, Warning, TEXT("TSImportTerrain: material %s not found"), *Args[2]);
			}
		}
		Landscape->StaticLightingLOD = 2;

		TMap<FGuid, TArray<uint16>> HeightData;
		HeightData.Add(FGuid(), MoveTemp(Heights));
		TMap<FGuid, TArray<FLandscapeImportLayerInfo>> LayerData;
		LayerData.Add(FGuid(), Layers);
		Landscape->Import(FGuid::NewGuid(), 0, 0, Size - 1, Size - 1, SectionsPerComponent, QuadsPerSection, HeightData, nullptr,
			LayerData, ELandscapeImportAlphamapType::Additive, TArrayView<const FLandscapeLayer>());

		ULandscapeInfo* LandscapeInfo = Landscape->GetLandscapeInfo();
		LandscapeInfo->UpdateLayerInfoMap(Landscape);
		for (const FLandscapeImportLayerInfo& Layer : Layers)
		{
			Landscape->AddTargetLayer(Layer.LayerName, FLandscapeTargetLayerSettings(Layer.LayerInfo));
			const int32 Index = LandscapeInfo->GetLayerInfoIndex(Layer.LayerName);
			if (Index != INDEX_NONE)
			{
				LandscapeInfo->Layers[Index].LayerInfoObj = Layer.LayerInfo;
			}
		}
		Landscape->SetActorLabel(TEXT("Terrain"));
		Landscape->MarkPackageDirty();
		UE_LOG(LogTankSim, Log, TEXT("TSImportTerrain: %d x %d, %d components, %d layers"), Size, Size,
			Landscape->LandscapeComponents.Num(), Layers.Num());
	}
}

namespace TSTerrainImport
{
	// File: int32 vertices, int32 triangles, float XYZ per vertex (world cm), int32 x3 per triangle, seen from above.
	// Flat surfaces only (water): every normal points up and the UVs are world metres / 10.
	void RunMesh(const TArray<FString>& Args)
	{
		TArray<uint8> Bytes;
		if (Args.Num() < 2 || !FFileHelper::LoadFileToArray(Bytes, *Args[0]) || Bytes.Num() < 8)
		{
			UE_LOG(LogTankSim, Error, TEXT("TSImportMesh <file.bin> </Game/... mesh asset> [material]"));
			return;
		}
		const int32* Counts = reinterpret_cast<const int32*>(Bytes.GetData());
		const int32 NumVertices = Counts[0];
		const int32 NumTriangles = Counts[1];
		if (NumVertices <= 0 || NumTriangles <= 0 || Bytes.Num() != 8 + (int64)NumVertices * 12 + (int64)NumTriangles * 12)
		{
			UE_LOG(LogTankSim, Error, TEXT("TSImportMesh: %s has the wrong size"), *Args[0]);
			return;
		}
		const FVector3f* Positions = reinterpret_cast<const FVector3f*>(Bytes.GetData() + 8);
		const int32* Indices = reinterpret_cast<const int32*>(Positions + NumVertices);

		FMeshDescription Mesh;
		FStaticMeshAttributes Attributes(Mesh);
		Attributes.Register();
		Mesh.ReserveNewVertices(NumVertices);
		Mesh.ReserveNewVertexInstances(NumVertices);
		Mesh.ReserveNewTriangles(NumTriangles);
		const FPolygonGroupID Group = Mesh.CreatePolygonGroup();
		Attributes.GetPolygonGroupMaterialSlotNames()[Group] = TEXT("Surface");
		TArray<FVertexInstanceID> Corners;
		Corners.Reserve(NumVertices);
		for (int32 Index = 0; Index < NumVertices; ++Index)
		{
			const FVertexID Vertex = Mesh.CreateVertex();
			Attributes.GetVertexPositions()[Vertex] = Positions[Index];
			const FVertexInstanceID Corner = Mesh.CreateVertexInstance(Vertex);
			Attributes.GetVertexInstanceNormals()[Corner] = FVector3f::UpVector;
			Attributes.GetVertexInstanceTangents()[Corner] = FVector3f::ForwardVector;
			Attributes.GetVertexInstanceBinormalSigns()[Corner] = 1.f;
			Attributes.GetVertexInstanceUVs().Set(Corner, 0, FVector2f(Positions[Index].X, Positions[Index].Y) * 0.001f);
			Corners.Add(Corner);
		}
		for (int32 Index = 0; Index < NumTriangles * 3; Index += 3)
		{
			for (int32 Corner = 0; Corner < 3; ++Corner)
			{
				if (!Corners.IsValidIndex(Indices[Index + Corner]))
				{
					UE_LOG(LogTankSim, Error, TEXT("TSImportMesh: bad index in %s"), *Args[0]);
					return;
				}
			}
			// Turned over: collision is one-sided and the tank looks for the surface from above.
			Mesh.CreateTriangle(Group, {Corners[Indices[Index]], Corners[Indices[Index + 2]], Corners[Indices[Index + 1]]});
		}

		const FString AssetName = FPackageName::GetShortName(Args[1]);
		UPackage* Package = CreatePackage(*Args[1]);
		Package->FullyLoad();
		UStaticMesh* Asset = FindObject<UStaticMesh>(Package, *AssetName);
		const bool bNew = !Asset;
		if (bNew)
		{
			Asset = NewObject<UStaticMesh>(Package, *AssetName, RF_Public | RF_Standalone);
		}
		UMaterialInterface* Material = Args.Num() > 2 ? LoadObject<UMaterialInterface>(nullptr, *Args[2]) : nullptr;
		Asset->SetStaticMaterials({FStaticMaterial(Material, TEXT("Surface"), TEXT("Surface"))});
		Asset->SetNumSourceModels(1);
		FMeshBuildSettings& Build = Asset->GetSourceModel(0).BuildSettings;
		Build.bRecomputeNormals = false;
		Build.bRecomputeTangents = false;
		Build.bGenerateLightmapUVs = false;
		Asset->CreateMeshDescription(0, MoveTemp(Mesh));
		Asset->CommitMeshDescription(0);
		Asset->CreateBodySetup();
		// Traces have to find the surface itself, so the triangles are the collision.
		Asset->GetBodySetup()->CollisionTraceFlag = CTF_UseComplexAsSimple;
		Asset->Build(/*bSilent*/ true);
		Asset->PostEditChange();
		// The collision is cooked from the finished triangles; what was cooked before the build is empty and stays cached.
		Asset->GetBodySetup()->InvalidatePhysicsData();
		Asset->GetBodySetup()->CreatePhysicsMeshes();
		UE_LOG(LogTankSim, Log, TEXT("TSImportMesh: %d collision meshes"), Asset->GetBodySetup()->TriMeshGeometries.Num());
		if (bNew)
		{
			FAssetRegistryModule::AssetCreated(Asset);
		}
		Package->MarkPackageDirty();
		UE_LOG(LogTankSim, Log, TEXT("TSImportMesh: %s, %d triangles"), *Args[1], NumTriangles);
	}
}

namespace TSTerrainImport
{
	// Replaces a plant's simple collision: a thin upright capsule in its middle (trunk), or its bounding box shrunk a little (hull).
	void RunCollision(const TArray<FString>& Args)
	{
		UStaticMesh* Asset = Args.Num() > 1 ? LoadObject<UStaticMesh>(nullptr, *Args[0]) : nullptr;
		if (!Asset)
		{
			UE_LOG(LogTankSim, Error, TEXT("TSSetSimpleCollision <mesh> trunk <radius cm> | hull"));
			return;
		}
		if (!Asset->GetBodySetup())
		{
			Asset->CreateBodySetup();
		}
		UBodySetup* Body = Asset->GetBodySetup();
		Body->Modify();
		Body->RemoveSimpleCollision();
		const FBox Box = Asset->GetBoundingBox();
		const FVector Size = Box.GetSize();
		if (Args[1] == TEXT("trunk"))
		{
			const float Radius = FMath::Min(Args.Num() > 2 ? FCString::Atof(*Args[2]) : 25.f, FMath::Max(Size.X, Size.Y) * 0.5f);
			FKSphylElem Trunk(Radius, FMath::Max(Size.Z - Radius * 2.f, 1.f));
			Trunk.Center = Box.GetCenter();
			Body->AggGeom.SphylElems.Add(Trunk);
		}
		else
		{
			FKBoxElem Hull(Size.X * 0.75f, Size.Y * 0.75f, Size.Z * 0.85f);
			Hull.Center = Box.GetCenter() - FVector(0.f, 0.f, Size.Z * 0.075f);
			Body->AggGeom.BoxElems.Add(Hull);
		}
		Body->CollisionTraceFlag = CTF_UseSimpleAndComplex;
		Body->InvalidatePhysicsData();
		Body->CreatePhysicsMeshes();
		Asset->SetCustomizedCollision(true);
		Asset->MarkPackageDirty();
	}

	// The map stores where grass grows. After the ground material changes that data is stale until it is built again.
	void RunGrass()
	{
		UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
		ULandscapeSubsystem* Landscapes = World ? World->GetSubsystem<ULandscapeSubsystem>() : nullptr;
		if (!Landscapes)
		{
			UE_LOG(LogTankSim, Error, TEXT("TSBuildGrass: no level with a landscape is open"));
			return;
		}
		// A material that is still compiling draws the default material, and the grass comes out wrong.
		FAssetCompilingManager::Get().FinishAllCompilation();
		GEditor->Exec(World, TEXT("grass.GrassMap.EvictAll"));
		PRAGMA_DISABLE_DEPRECATION_WARNINGS
		Landscapes->BuildGrassMaps();
		PRAGMA_ENABLE_DEPRECATION_WARNINGS
		int32 Outdated = 0;
		for (TObjectIterator<ULandscapeComponent> It; It; ++It)
		{
			if (It->GetWorld() == World && (!It->CanRenderGrassMap() || It->GrassData->GenerationHash != It->ComputeGrassMapGenerationHash()))
			{
				++Outdated;
			}
		}
		if (Outdated > 0)
		{
			// Usually the ground material's grass shader does not compile; the log has its error. Do not save the level.
			UE_LOG(LogTankSim, Error, TEXT("TSBuildGrass: FAILED, %d pieces of ground are still out of date"), Outdated);
			return;
		}

		TMap<FString, double> Sums;
		int32 Built = 0;
		for (TObjectIterator<ULandscapeComponent> It; It; ++It)
		{
			if (It->GetWorld() != World || It->GrassData->NumElements < 0)
			{
				continue;
			}
			++Built;
			const FLandscapeComponentGrassData& Data = It->GrassData.Get();
			for (const TPair<TObjectPtr<ULandscapeGrassType>, int32>& Offset : Data.WeightOffsets)
			{
				double Sum = 0.0;
				for (int32 Index = 0; Index < Data.NumElements && Data.HeightWeightData.IsValidIndex(Offset.Value + Index); ++Index)
				{
					Sum += Data.HeightWeightData[Offset.Value + Index] / 255.0;
				}
				Sums.FindOrAdd(GetNameSafe(Offset.Key)) += Sum / FMath::Max(Data.NumElements, 1);
			}
		}
		for (const TPair<FString, double>& Sum : Sums)
		{
			UE_LOG(LogTankSim, Log, TEXT("TSBuildGrass: %s average cover %.3f over %d pieces of ground"), *Sum.Key, Sum.Value / FMath::Max(Built, 1), Built);
		}
	}
}

static FAutoConsoleCommand GTSBuildGrassCommand(
	TEXT("TSBuildGrass"),
	TEXT("Editor only: TSBuildGrass - works out again where grass grows in the open level."),
	FConsoleCommandDelegate::CreateStatic(&TSTerrainImport::RunGrass));

static FAutoConsoleCommand GTSSetSimpleCollisionCommand(
	TEXT("TSSetSimpleCollision"),
	TEXT("Editor only: TSSetSimpleCollision <mesh> trunk <radius cm> | hull - what a tank hits on a plant or rock."),
	FConsoleCommandWithArgsDelegate::CreateStatic(&TSTerrainImport::RunCollision));

static FAutoConsoleCommand GTSImportMeshCommand(
	TEXT("TSImportMesh"),
	TEXT("Editor only: TSImportMesh <file.bin> </Game mesh asset> [material] - makes a flat (water) mesh."),
	FConsoleCommandWithArgsDelegate::CreateStatic(&TSTerrainImport::RunMesh));

static FAutoConsoleCommand GTSImportTerrainCommand(
	TEXT("TSImportTerrain"),
	TEXT("Editor only: TSImportTerrain <folder> </Game folder for layer infos> [material] - builds a landscape in the open level."),
	FConsoleCommandWithArgsDelegate::CreateStatic(&TSTerrainImport::Run));

#endif // WITH_EDITOR
