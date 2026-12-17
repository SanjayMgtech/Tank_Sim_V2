#include "Environment/TSEnvironmentCatalog.h"

#include "Tank_Sim_V2.h"

#if WITH_EDITOR
#include "AssetRegistry/AssetRegistryModule.h"
#include "UObject/UnrealType.h"
#endif

TArray<FString> UTSEnvironmentCatalog::GetCategories() const
{
	TArray<FString> Out;
	for (const FTSEnvPropertyEntry& Entry : Entries)
	{
		Out.AddUnique(Entry.Category);
	}
	return Out;
}

const FTSEnvPropertyEntry* UTSEnvironmentCatalog::FindEntry(ETSEnvTarget Target, FName PropertyName) const
{
	return Entries.FindByPredicate([Target, PropertyName](const FTSEnvPropertyEntry& E)
	{
		return E.Target == Target && E.PropertyName == PropertyName;
	});
}

FString UTSEnvironmentCatalog::CleanCategory(const FString& Raw)
{
	// UDS prefixes every category with a styled letter/number and a middle dot: drop up to the dot.
	FString Clean = Raw;
	int32 Dot = INDEX_NONE;
	if (Clean.FindChar(TCHAR(0x00B7), Dot))
	{
		Clean.RightChopInline(Dot + 1);
	}
	Clean.TrimStartAndEndInline();
	Clean.ReplaceInline(TEXT("|"), TEXT(" / "));
	return Clean.IsEmpty() ? FString(TEXT("General")) : Clean;
}

#if WITH_EDITOR

namespace TSEnvironmentCatalogBuild
{
	// A function the class can call with exactly one input and no outputs.
	bool IsOneInputFunction(const UFunction* Function)
	{
		if (!Function)
		{
			return false;
		}
		int32 Inputs = 0;
		for (TFieldIterator<FProperty> It(Function); It && It->HasAnyPropertyFlags(CPF_Parm); ++It)
		{
			if (It->HasAnyPropertyFlags(CPF_ReturnParm | CPF_OutParm))
			{
				return false;
			}
			++Inputs;
		}
		return Inputs == 1;
	}

	bool IsNoInputFunction(const UFunction* Function)
	{
		return Function && Function->NumParms == 0;
	}

	bool ReadRange(const FProperty* Prop, float& OutMin, float& OutMax)
	{
		auto ReadPair = [Prop, &OutMin, &OutMax](const TCHAR* MinKey, const TCHAR* MaxKey)
		{
			if (Prop->HasMetaData(MinKey) && Prop->HasMetaData(MaxKey))
			{
				OutMin = FCString::Atof(*Prop->GetMetaData(MinKey));
				OutMax = FCString::Atof(*Prop->GetMetaData(MaxKey));
				return OutMax > OutMin;
			}
			return false;
		};
		return ReadPair(TEXT("UIMin"), TEXT("UIMax")) || ReadPair(TEXT("ClampMin"), TEXT("ClampMax"));
	}
}

void UTSEnvironmentCatalog::RebuildFromUltraDynamicSky()
{
	using namespace TSEnvironmentCatalogBuild;

	Modify();
	Entries.Reset();
	// Raw UDS categories start with a styled "A1", "B1"... so sorting by them keeps UDS's own order.
	TArray<TPair<FString, FTSEnvPropertyEntry>> Found;

	const TPair<ETSEnvTarget, TSoftClassPtr<AActor>> Targets[] = {
		{ ETSEnvTarget::Sky, SkyClass },
		{ ETSEnvTarget::Weather, WeatherClass },
	};

	UClass* PresetClass = nullptr;

	for (const TPair<ETSEnvTarget, TSoftClassPtr<AActor>>& Target : Targets)
	{
		UClass* Class = Target.Value.LoadSynchronous();
		if (!Class)
		{
			UE_LOG(LogTankSim, Warning, TEXT("Environment catalog %s: %s class is not set or failed to load."),
				*GetName(), Target.Key == ETSEnvTarget::Sky ? TEXT("Sky") : TEXT("Weather"));
			continue;
		}

		for (TFieldIterator<FProperty> It(Class, EFieldIteratorFlags::IncludeSuper); It; ++It)
		{
			FProperty* Prop = *It;
			const UClass* Owner = Prop->GetOwnerClass();
			// Only the Blueprint's own variables; the engine's AActor properties are not environment.
			if (!Owner || Owner->HasAnyClassFlags(CLASS_Native))
			{
				continue;
			}
			// "Exposed" = Instance Editable in the Blueprint.
			if (!Prop->HasAnyPropertyFlags(CPF_Edit) || Prop->HasAnyPropertyFlags(CPF_DisableEditOnInstance | CPF_EditConst))
			{
				continue;
			}

			const FString RawCategory = Prop->GetMetaData(TEXT("Category"));
			const bool bExcluded = ExcludedCategoryWords.ContainsByPredicate([&RawCategory](const FString& Word)
			{
				return !Word.IsEmpty() && RawCategory.Contains(Word, ESearchCase::IgnoreCase);
			});
			if (bExcluded)
			{
				continue;
			}

			if (Target.Key == ETSEnvTarget::Weather && Prop->GetFName() == WeatherPresetProperty)
			{
				if (const FObjectPropertyBase* ObjProp = CastField<FObjectPropertyBase>(Prop))
				{
					PresetClass = ObjProp->PropertyClass;
				}
				continue;	// the WEATHER dropdown handles it
			}

			FTSEnvPropertyEntry Entry;
			Entry.Target = Target.Key;
			Entry.PropertyName = Prop->GetFName();
			Entry.DisplayName = Prop->HasMetaData(TEXT("DisplayName")) ? Prop->GetMetaData(TEXT("DisplayName")) : Prop->GetAuthoredName();
			Entry.Category = CleanCategory(RawCategory);
			Entry.Tooltip = Prop->GetMetaData(TEXT("ToolTip")).Replace(TEXT("\n"), TEXT(" "));

			bool bSupported = true;
			if (CastField<FBoolProperty>(Prop))
			{
				Entry.Kind = ETSEnvValueKind::Bool;
			}
			else if (CastField<FFloatProperty>(Prop) || CastField<FDoubleProperty>(Prop))
			{
				Entry.Kind = ETSEnvValueKind::Float;
				Entry.bHasRange = ReadRange(Prop, Entry.Min, Entry.Max);
			}
			else if (CastField<FIntProperty>(Prop))
			{
				Entry.Kind = ETSEnvValueKind::Int;
				Entry.bHasRange = ReadRange(Prop, Entry.Min, Entry.Max);
			}
			else if (const UEnum* Enum = CastField<FByteProperty>(Prop) ? CastField<FByteProperty>(Prop)->Enum.Get()
				: (CastField<FEnumProperty>(Prop) ? CastField<FEnumProperty>(Prop)->GetEnum() : static_cast<UEnum*>(nullptr)))
			{
				Entry.Kind = ETSEnvValueKind::Enum;
				for (int32 i = 0; i < Enum->NumEnums() - 1; ++i)	// the last is the hidden _MAX
				{
					if (Enum->HasMetaData(TEXT("Hidden"), i))
					{
						continue;
					}
					Entry.EnumNames.Add(Enum->GetNameStringByIndex(i));
					Entry.EnumDisplayNames.Add(Enum->GetDisplayNameTextByIndex(i).ToString());
				}
			}
			else if (CastField<FByteProperty>(Prop))
			{
				Entry.Kind = ETSEnvValueKind::Int;
				Entry.bHasRange = true;
				Entry.Min = 0.f;
				Entry.Max = 255.f;
			}
			else if (const FStructProperty* StructProp = CastField<FStructProperty>(Prop))
			{
				if (StructProp->Struct == TBaseStructure<FLinearColor>::Get() || StructProp->Struct == TBaseStructure<FColor>::Get())
				{
					Entry.Kind = ETSEnvValueKind::Color;
				}
				else if (StructProp->Struct == TBaseStructure<FVector>::Get() || StructProp->Struct == TBaseStructure<FRotator>::Get()
					|| StructProp->Struct == TBaseStructure<FVector2D>::Get())
				{
					Entry.Kind = ETSEnvValueKind::Text;
				}
				else
				{
					bSupported = false;
				}
			}
			else if (CastField<FNameProperty>(Prop) || CastField<FStrProperty>(Prop))
			{
				Entry.Kind = ETSEnvValueKind::Text;
			}
			else
			{
				bSupported = false;	// objects, arrays, maps, curves: not something to type in a panel
			}
			if (!bSupported)
			{
				continue;
			}

			// A proper runtime setter, when UDS has one.
			FName Setter = NAME_None;
			if (const FName* Override = SetterOverrides.Find(Entry.PropertyName))
			{
				Setter = *Override;
			}
			else
			{
				Setter = FName(*(FString(TEXT("Set ")) + Entry.PropertyName.ToString()));
			}
			if (IsOneInputFunction(Class->FindFunctionByName(Setter)))
			{
				Entry.SetterFunction = Setter;
			}

			// The group's static-properties function, when there is one.
			FString TopCategory = Entry.Category;
			TopCategory.Split(TEXT(" / "), &TopCategory, nullptr);
			const FName Refresh(*(FString(TEXT("Static Properties - ")) + TopCategory));
			if (const FName* RefreshOverride = RefreshOverrides.Find(Entry.PropertyName))
			{
				Entry.RefreshFunction = *RefreshOverride;
			}
			else if (IsNoInputFunction(Class->FindFunctionByName(Refresh)))
			{
				Entry.RefreshFunction = Refresh;
			}

			Found.Emplace(RawCategory, MoveTemp(Entry));
		}
	}

	// Each class's categories together, in UDS's own category order.
	Found.StableSort([](const TPair<FString, FTSEnvPropertyEntry>& A, const TPair<FString, FTSEnvPropertyEntry>& B)
	{
		if (A.Value.Target != B.Value.Target)
		{
			return A.Value.Target < B.Value.Target;
		}
		return A.Key < B.Key;
	});
	for (TPair<FString, FTSEnvPropertyEntry>& Pair : Found)
	{
		Entries.Add(MoveTemp(Pair.Value));
	}

	// Every weather preset asset in the project.
	if (PresetClass)
	{
		WeatherPresets.Reset();
		const IAssetRegistry& Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
		TArray<FAssetData> Assets;
		Registry.GetAssetsByClass(PresetClass->GetClassPathName(), Assets, true);
		Assets.Sort([](const FAssetData& A, const FAssetData& B) { return A.AssetName.LexicalLess(B.AssetName); });
		for (const FAssetData& Asset : Assets)
		{
			WeatherPresets.Add(TSoftObjectPtr<UObject>(Asset.GetSoftObjectPath()));
		}
	}

	MarkPackageDirty();
	UE_LOG(LogTankSim, Log, TEXT("Environment catalog %s rebuilt: %d variables in %d categories, %d weather presets."),
		*GetName(), Entries.Num(), GetCategories().Num(), WeatherPresets.Num());
}

#endif
