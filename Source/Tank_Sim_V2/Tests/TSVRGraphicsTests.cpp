#include "HAL/IConsoleManager.h"
#include "Misc/AutomationTest.h"
#include "Player/TSVRModeLibrary.h"
#include "Materials/Material.h"
#include "Tank/TSTankControllerBase.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTSVRGraphicsTest, "TankSim.VR.GraphicsProfile",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FTSVRGraphicsTest::RunTest(const FString& Parameters)
{
	IConsoleVariable* Method = IConsoleManager::Get().FindConsoleVariable(TEXT("r.AntiAliasingMethod"));
	IConsoleVariable* Occlusion = IConsoleManager::Get().FindConsoleVariable(TEXT("r.AmbientOcclusionLevels"));
	if (!TestNotNull(TEXT("anti-aliasing setting"), Method) || !TestNotNull(TEXT("occlusion setting"), Occlusion))
	{
		return false;
	}
	IConsoleVariable* Headlights = IConsoleManager::Get().FindConsoleVariable(TEXT("TSHeadlightShadows"));
	if (!TestNotNull(TEXT("headlight shadow setting"), Headlights))
	{
		return false;
	}
	UTSVRModeLibrary::ApplyVRGraphics(false);
	const FString OldMethod = Method->GetString();
	const FString OldOcclusion = Occlusion->GetString();

	UTSVRModeLibrary::ApplyVRGraphics(true);
	UTSVRModeLibrary::ApplyVRGraphics(true); // a second pawn asking again must not overwrite the saved values
	TestEqual(TEXT("VR uses TAA"), Method->GetInt(), 2);
	TestEqual(TEXT("VR has no screen-space occlusion"), Occlusion->GetInt(), 0);
	TestFalse(TEXT("VR headlights cast no shadows"), Headlights->GetBool());

	UTSVRModeLibrary::ApplyVRGraphics(false);
	TestTrue(TEXT("headlight shadows are back"), Headlights->GetBool());
	TestEqual(TEXT("anti-aliasing is back"), Method->GetString(), OldMethod);
	TestEqual(TEXT("occlusion is back"), Occlusion->GetString(), OldOcclusion);
	return true;
}

// The T-72 driver looks out only through the periscope glass: the settings that keep it cheap and free of smears.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTSPeriscopeSetupTest, "TankSim.VR.PeriscopeSetup",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FTSPeriscopeSetupTest::RunTest(const FString& Parameters)
{
	UClass* TankClass = LoadClass<ATSTankControllerBase>(nullptr,
		TEXT("/Game/YI_TankCollection/Blueprint/Tank_T72/Controller/BP_T72_Controller_Chaos.BP_T72_Controller_Chaos_C"));
	const UMaterial* Glass = LoadObject<UMaterial>(nullptr,
		TEXT("/Game/TankSimulation/Mesh/Tank_interior/T72_Driver/M_T72_Periscope.M_T72_Periscope"));
	if (!TestNotNull(TEXT("T-72"), TankClass) || !TestNotNull(TEXT("periscope glass"), Glass))
	{
		return false;
	}
	TestTrue(TEXT("T-72 driver's cabin is closed"), GetDefault<ATSTankControllerBase>(TankClass)->bDriverCabinIsClosed);
	TestTrue(TEXT("periscope glass does not blend with old frames"),
		Glass->BlendMode == BLEND_Translucent && Glass->bEnableResponsiveAA);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
