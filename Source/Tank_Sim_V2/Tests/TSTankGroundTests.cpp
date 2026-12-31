#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "PhysicalMaterials/PhysicalMaterial.h"
#include "Tank/TSTankGroundComponent.h"
#include "Tank/TSTankWaterComponent.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTSTankGroundTest, "TankSim.Ground.Resistance",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTSTankGroundTest::RunTest(const FString& Parameters)
{
	const auto Force = [](float Rolling, float SpeedCmS, float Depth)
	{
		return UTSTankGroundComponent::ComputeRollingNewtons(41500.f, Rolling, SpeedCmS)
			+ UTSTankWaterComponent::ComputeDragNewtons(SpeedCmS, Depth, 1.1f, 340.f, 220.f);
	};
	TestEqual(TEXT("tarmac adds nothing"), Force(0.f, 1000.f, 0.f), 0.f);
	TestEqual(TEXT("a standing tank is not pushed"), Force(0.2f, 0.f, 120.f), 0.f);
	TestTrue(TEXT("sand: a tenth of the weight"), FMath::IsNearlyEqual(Force(0.1f, 500.f, 0.f), 40711.f, 10.f));
	TestTrue(TEXT("reverse is resisted the same"), FMath::IsNearlyEqual(Force(0.1f, -500.f, 0.f), Force(0.1f, 500.f, 0.f)));
	TestTrue(TEXT("1.2 m of water at 5 m/s"), FMath::IsNearlyEqual(Force(0.f, 500.f, 120.f), 56100.f, 10.f));
	TestTrue(TEXT("twice as deep, twice the drag"), FMath::IsNearlyEqual(Force(0.f, 500.f, 100.f), 2.f * Force(0.f, 500.f, 50.f), 1.f));
	TestEqual(TEXT("no more drag once the hull is under"), Force(0.f, 500.f, 220.f), Force(0.f, 500.f, 900.f));

	UTSGroundSurfaceSet* Set = NewObject<UTSGroundSurfaceSet>();
	UPhysicalMaterial* Sand = NewObject<UPhysicalMaterial>();
	Set->Surfaces.AddDefaulted_GetRef().PhysicalMaterial = Sand;
	TestNotNull(TEXT("known ground is found"), Set->Find(Sand));
	TestNull(TEXT("unknown ground changes nothing"), Set->Find(NewObject<UPhysicalMaterial>()));
	TestNull(TEXT("no ground changes nothing"), Set->Find(nullptr));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
