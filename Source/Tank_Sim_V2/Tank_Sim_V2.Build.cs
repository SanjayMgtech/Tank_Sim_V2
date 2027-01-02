// Copyright Epic Games, Inc. All Rights Reserved.

using UnrealBuildTool;

public class Tank_Sim_V2 : ModuleRules
{
	public Tank_Sim_V2(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		// Lets code under Core/, Player/, Tank/, etc. #include its own siblings as "Core/TSTypes.h"
		// relative to the module root, matching the Section 14 folder layout.
		PublicIncludePaths.Add(ModuleDirectory);

		PublicDependencyModuleNames.AddRange(new string[] { "Core", "CoreUObject", "Engine", "InputCore", "EnhancedInput", "ChaosVehicles", "PhysicsCore", "NavigationSystem", "DeveloperSettings" });

		PrivateDependencyModuleNames.AddRange(new string[]
		{
			"Slate",
			"SlateCore",
			// IPlatformInputDeviceMapper, for the steering wheel keys.
			"ApplicationCore",
			"UMG",
			// Splashes (Tank/TSTankWaterComponent).
			"Niagara",
			"Sockets",
			"OnlineSubsystem",
			"OnlineSubsystemUtils",
			"HeadMountedDisplay",
			// UHeadMountedDisplayFunctionLibrary moved into the XRBase PLUGIN in UE5; only the
			// types (EHMDTrackingOrigin, ...) still live in the HeadMountedDisplay module above.
			// Both are needed - one for the enum, one for the calls.
			"XRBase",
			// The user account list (Core/TSAccountSubsystem).
			"Json",
			// Breaking buildings (Environment/TSDestruction).
			"Chaos",
			"GeometryCollectionEngine",
			"FieldSystemEngine",
		});

		// Joystick API for the steering wheel (Player/TSWheelInputSubsystem).
		if (Target.Platform == UnrealTargetPlatform.Win64)
		{
			PublicSystemLibraries.Add("winmm.lib");
			// Password hashing (Core/TSAccountSubsystem).
			PublicSystemLibraries.Add("bcrypt.lib");
		}

		// The VoiceChat module is header-only (interfaces resolved at runtime via IModularFeatures) and
		// is ClientOnly, so it is referenced as an include path rather than a normal link dependency -
		// this matches Epic's own EOSVoiceChat.Build.cs.
		PrivateIncludePathModuleNames.AddRange(new string[] { "VoiceChat" });

		// Editor builds only: Tests/TSEditorPlayCommands.cpp starts Play > VR Preview from the console.
		if (Target.bBuildEditor)
		{
			PrivateDependencyModuleNames.Add("UnrealEd");
			// Environment/TSFractureBuilding.cpp.
			PrivateDependencyModuleNames.AddRange(new string[] { "FractureEngine", "PlanarCut", "DataflowCore" });
			// UTSEnvironmentCatalog::RebuildFromUltraDynamicSky finds the weather presets.
			PrivateDependencyModuleNames.Add("AssetRegistry");
			// Environment/TSTerrainImport.cpp builds landscapes from prepared height files.
			PrivateDependencyModuleNames.AddRange(new string[] { "Landscape", "MeshDescription", "StaticMeshDescription" });
		}

		// To include OnlineSubsystemSteam, add it to the plugins section in your uproject file with the Enabled attribute set to true
	}
}
