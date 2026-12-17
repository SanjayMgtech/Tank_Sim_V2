#include "Environment/TSEnvironmentComponent.h"

#include "EngineUtils.h"
#include "Engine/World.h"
#include "GameFramework/GameStateBase.h"
#include "Net/UnrealNetwork.h"
#include "Tank_Sim_V2.h"
#include "TimerManager.h"

namespace TSEnvironment
{
	bool CallActorFunction(AActor* Actor, FName FunctionName, const FString* Arg, UObject* ObjectArg, const double* NumberArg)
	{
		UFunction* Function = (Actor && !FunctionName.IsNone()) ? Actor->FindFunction(FunctionName) : nullptr;
		if (!Function)
		{
			return false;
		}

		uint8* Params = nullptr;
		if (Function->ParmsSize > 0)
		{
			Params = static_cast<uint8*>(FMemory_Alloca_Aligned(Function->ParmsSize, Function->GetMinAlignment()));
			FMemory::Memzero(Params, Function->ParmsSize);
			bool bArgUsed = false, bObjectUsed = false, bNumberUsed = false;
			for (TFieldIterator<FProperty> It(Function); It && It->HasAnyPropertyFlags(CPF_Parm); ++It)
			{
				FProperty* Param = *It;
				Param->InitializeValue_InContainer(Params);
				if (Param->HasAnyPropertyFlags(CPF_ReturnParm | CPF_OutParm))
				{
					continue;
				}
				if (Arg && !bArgUsed)
				{
					Param->ImportText_InContainer(**Arg, Params, nullptr, PPF_None);
					bArgUsed = true;
				}
				else if (ObjectArg && !bObjectUsed && CastField<FObjectPropertyBase>(Param))
				{
					CastField<FObjectPropertyBase>(Param)->SetObjectPropertyValue_InContainer(Params, ObjectArg);
					bObjectUsed = true;
				}
				else if (NumberArg && !bNumberUsed && CastField<FNumericProperty>(Param))
				{
					FNumericProperty* Numeric = CastField<FNumericProperty>(Param);
					void* Value = Numeric->ContainerPtrToValuePtr<void>(Params);
					if (Numeric->IsFloatingPoint())
					{
						Numeric->SetFloatingPointPropertyValue(Value, *NumberArg);
					}
					else
					{
						Numeric->SetIntPropertyValue(Value, static_cast<int64>(*NumberArg));
					}
					bNumberUsed = true;
				}
			}
		}

		Actor->ProcessEvent(Function, Params);

		if (Params)
		{
			for (TFieldIterator<FProperty> It(Function); It && It->HasAnyPropertyFlags(CPF_Parm); ++It)
			{
				It->DestroyValue_InContainer(Params);
			}
		}
		return true;
	}
}

UTSEnvironmentComponent::UTSEnvironmentComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
	SetIsReplicatedByDefault(true);
}

UTSEnvironmentComponent* UTSEnvironmentComponent::Get(const UObject* WorldContext)
{
	const UWorld* World = WorldContext ? WorldContext->GetWorld() : nullptr;
	const AGameStateBase* GameState = World ? World->GetGameState() : nullptr;
	return GameState ? GameState->FindComponentByClass<UTSEnvironmentComponent>() : nullptr;
}

void UTSEnvironmentComponent::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(UTSEnvironmentComponent, Settings);
}

void UTSEnvironmentComponent::BeginPlay()
{
	Super::BeginPlay();
	ApplySettings(true);
	if (ReapplyCount > 0 && GetWorld())
	{
		GetWorld()->GetTimerManager().SetTimer(ReapplyTimer, this, &UTSEnvironmentComponent::HandleReapplyTimer, ReapplyInterval, true);
	}
}

void UTSEnvironmentComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (GetWorld())
	{
		GetWorld()->GetTimerManager().ClearTimer(ReapplyTimer);
	}
	Super::EndPlay(EndPlayReason);
}

void UTSEnvironmentComponent::HandleReapplyTimer()
{
	if (Settings.Num() > 0)
	{
		ApplySettings(true);
	}
	if (++ReapplyRuns >= ReapplyCount && GetWorld())
	{
		GetWorld()->GetTimerManager().ClearTimer(ReapplyTimer);
	}
}

const UTSEnvironmentCatalog* UTSEnvironmentComponent::GetCatalog() const
{
	if (!LoadedCatalog)
	{
		// The config value lives on the class defaults; read it from there in case this instance was
		// created before config loaded.
		const TSoftObjectPtr<UTSEnvironmentCatalog>& Path = !Catalog.IsNull() ? Catalog : GetDefault<UTSEnvironmentComponent>()->Catalog;
		LoadedCatalog = Path.LoadSynchronous();
		if (!LoadedCatalog)
		{
			UE_LOG(LogTankSim, Warning, TEXT("Environment: no catalog. Set [/Script/Tank_Sim_V2.TSEnvironmentComponent] Catalog in DefaultGame.ini to DA_EnvironmentCatalog."));
		}
	}
	return LoadedCatalog;
}

AActor* UTSEnvironmentComponent::FindTargetActor(ETSEnvTarget Target) const
{
	const int32 Index = static_cast<int32>(Target);
	if (AActor* Cached = CachedTargets[Index].Get())
	{
		return Cached;
	}
	const UTSEnvironmentCatalog* Cat = GetCatalog();
	UClass* Class = Cat ? Cat->GetTargetClass(Target).LoadSynchronous() : nullptr;
	if (!Class || !GetWorld())
	{
		return nullptr;
	}
	for (TActorIterator<AActor> It(GetWorld(), Class); It; ++It)
	{
		CachedTargets[Index] = *It;
		return *It;
	}
	if (!bWarnedMissing[Index])
	{
		bWarnedMissing[Index] = true;
		UE_LOG(LogTankSim, Warning, TEXT("Environment: this map has no %s actor (%s). Drag one into the level for the instructor's ENVIRONMENT panel to work."),
			Target == ETSEnvTarget::Sky ? TEXT("Ultra Dynamic Sky") : TEXT("Ultra Dynamic Weather"), *Class->GetName());
	}
	return nullptr;
}

bool UTSEnvironmentComponent::ReadValue(ETSEnvTarget Target, FName Property, FString& OutValue) const
{
	AActor* Actor = FindTargetActor(Target);
	const FProperty* Prop = Actor ? Actor->GetClass()->FindPropertyByName(Property) : nullptr;
	if (!Prop)
	{
		return false;
	}
	OutValue.Reset();
	Prop->ExportTextItem_InContainer(OutValue, Actor, nullptr, nullptr, PPF_None);
	return true;
}

UObject* UTSEnvironmentComponent::ReadWeatherPreset() const
{
	const UTSEnvironmentCatalog* Cat = GetCatalog();
	AActor* Actor = FindTargetActor(ETSEnvTarget::Weather);
	const FObjectPropertyBase* Prop = (Cat && Actor) ? CastField<FObjectPropertyBase>(Actor->GetClass()->FindPropertyByName(Cat->WeatherPresetProperty)) : nullptr;
	return Prop ? Prop->GetObjectPropertyValue_InContainer(Actor) : nullptr;
}

FString UTSEnvironmentComponent::MakeKey(ETSEnvTarget Target, FName Property)
{
	return FString::Printf(TEXT("%d:%s"), static_cast<int32>(Target), *Property.ToString());
}

void UTSEnvironmentComponent::AuthSetValue(ETSEnvTarget Target, FName Property, const FString& Value)
{
	if (!GetOwner() || !GetOwner()->HasAuthority() || Property.IsNone())
	{
		return;
	}
	FTSEnvSetting* Existing = Settings.FindByPredicate([Target, Property](const FTSEnvSetting& S)
	{
		return S.Target == Target && S.Property == Property;
	});
	if (Existing)
	{
		Existing->Value = Value;
	}
	else
	{
		Settings.Add({ Target, Property, Value });
	}
	// The listen server gets no OnRep for its own change.
	ApplySettings(false);
}

void UTSEnvironmentComponent::AuthChangeWeather(UObject* Preset, bool bRandom, float TransitionSeconds)
{
	if (!GetOwner() || !GetOwner()->HasAuthority())
	{
		return;
	}
	const UTSEnvironmentCatalog* Cat = GetCatalog();
	AActor* Weather = FindTargetActor(ETSEnvTarget::Weather);
	if (!Cat || !Weather)
	{
		return;
	}
	const double Seconds = FMath::Max(0.f, TransitionSeconds);
	const FName Function = bRandom ? Cat->RandomWeatherFunction : Cat->ChangeWeatherFunction;
	const bool bCalled = bRandom
		? TSEnvironment::CallActorFunction(Weather, Function, nullptr, nullptr, &Seconds)
		: TSEnvironment::CallActorFunction(Weather, Function, nullptr, Preset, &Seconds);
	UE_LOG(LogTankSim, Log, TEXT("Environment: weather -> %s over %.1fs (%s)"),
		bRandom ? TEXT("RANDOM") : *GetNameSafe(Preset), Seconds, bCalled ? TEXT("ok") : TEXT("UDW has no such function"));
}

void UTSEnvironmentComponent::OnRep_Settings()
{
	ApplySettings(false);
}

void UTSEnvironmentComponent::ApplySettings(bool bForce)
{
	TSet<FName> Refresh[2];
	for (const FTSEnvSetting& Setting : Settings)
	{
		const FString Key = MakeKey(Setting.Target, Setting.Property);
		const FString* Done = Applied.Find(Key);
		if (!bForce && Done && *Done == Setting.Value)
		{
			continue;
		}
		if (ApplyOne(Setting, Refresh))
		{
			Applied.Add(Key, Setting.Value);
		}
	}
	RunRefresh(Refresh);
}

bool UTSEnvironmentComponent::ApplyOne(const FTSEnvSetting& Setting, TSet<FName> (&OutRefresh)[2])
{
	AActor* Actor = FindTargetActor(Setting.Target);
	if (!Actor)
	{
		return false;
	}
	const UTSEnvironmentCatalog* Cat = GetCatalog();
	const FTSEnvPropertyEntry* Entry = Cat ? Cat->FindEntry(Setting.Target, Setting.Property) : nullptr;
	const int32 Index = static_cast<int32>(Setting.Target);

	// A UDS setter applies the value the way UDS wants (e.g. as a weather override); prefer it.
	if (Entry && !Entry->SetterFunction.IsNone()
		&& TSEnvironment::CallActorFunction(Actor, Entry->SetterFunction, &Setting.Value))
	{
		return true;
	}

	FProperty* Prop = Actor->GetClass()->FindPropertyByName(Setting.Property);
	if (!Prop)
	{
		UE_LOG(LogTankSim, Warning, TEXT("Environment: %s has no variable '%s'."), *Actor->GetClass()->GetName(), *Setting.Property.ToString());
		return true;	// nothing will ever apply it; do not retry
	}
	Prop->ImportText_InContainer(*Setting.Value, Actor, Actor, PPF_None);

	if (Entry && !Entry->RefreshFunction.IsNone())
	{
		OutRefresh[Index].Add(Entry->RefreshFunction);
	}
	else if (Cat)
	{
		OutRefresh[Index].Add(Setting.Target == ETSEnvTarget::Sky ? Cat->SkyFallbackRefresh : Cat->WeatherFallbackRefresh);
	}
	return true;
}

void UTSEnvironmentComponent::RunRefresh(const TSet<FName> (&Refresh)[2])
{
	const UTSEnvironmentCatalog* Cat = GetCatalog();
	for (int32 Index = 0; Index < 2; ++Index)
	{
		if (Refresh[Index].Num() == 0)
		{
			continue;
		}
		const ETSEnvTarget Target = static_cast<ETSEnvTarget>(Index);
		AActor* Actor = FindTargetActor(Target);
		if (!Actor)
		{
			continue;
		}
		for (const FName& Function : Refresh[Index])
		{
			TSEnvironment::CallActorFunction(Actor, Function);
		}
		if (Cat)
		{
			for (const FName& Function : (Target == ETSEnvTarget::Sky ? Cat->SkyAfterChangeFunctions : Cat->WeatherAfterChangeFunctions))
			{
				if (!Refresh[Index].Contains(Function))	// already run above
				{
					TSEnvironment::CallActorFunction(Actor, Function);
				}
			}
		}
	}
}
