// Copyright Epic Games, Inc. All Rights Reserved.

#include "Tank_Sim_V2.h"
#include "Modules/ModuleManager.h"
#include "Player/TSWheelInputSubsystem.h"

DEFINE_LOG_CATEGORY(LogTankSim);

class FTankSimModule : public FDefaultGameModuleImpl
{
	virtual void StartupModule() override
	{
		FTSWheelKeys::Register();
	}
};

IMPLEMENT_PRIMARY_GAME_MODULE( FTankSimModule, Tank_Sim_V2, "Tank_Sim_V2" );
