#include "Tank/TSShakerSubsystem.h"

#include "Tank_Sim_V2.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "HAL/Event.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformProcess.h"
#include "HAL/Runnable.h"
#include "HAL/RunnableThread.h"
#include "Misc/App.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Player/TSTankPlayerController.h"
#include "Tank/TSDriverControlsComponent.h"
#include "Tank/TSTankControllerBase.h"
#include "Tank/TSTankWeaponComponent.h"

#if PLATFORM_WINDOWS
#include "Windows/AllowWindowsPlatformTypes.h"
#include <mmsystem.h>
// Unreal's sound code has its own PlaySound.
#undef PlaySound
#include "Windows/HideWindowsPlatformTypes.h"
#endif

namespace
{
	// 10 ms per block, 40 ms queued: short enough to feel in step, long enough not to crackle at a low frame rate.
	constexpr int32 BlockFrames = 480;
	constexpr int32 NumBlocks = 4;

	constexpr float ReconnectSeconds = 2.f;
	constexpr float FadeOutSeconds = 0.1f;
	constexpr int32 MaxWavSeconds = 600;

	// Without news from the game for this long the seat goes still.
	constexpr float StaleSeconds = 0.5f;

	const TCHAR* const WavDevice = TEXT("wav");
	const TCHAR* const SettingsSection = TEXT("TSShaker");

	float Share(float Value, float Start, float Full)
	{
		return FMath::Clamp((Value - Start) / FMath::Max(Full - Start, 0.01f), 0.f, 1.f);
	}

	float NextSine(double& Phase, float Hz)
	{
		Phase = FMath::Frac(Phase + Hz / FTSShakerSynth::SampleRate);
		return static_cast<float>(FMath::Sin(Phase * UE_DOUBLE_TWO_PI));
	}
}

void FTSShakerSynth::SetLevels(const FTSShakerLevels& InLevels)
{
	FScopeLock Guard(&Lock);
	Wanted = InLevels;
	SamplesSinceLevels = 0;
}

void FTSShakerSynth::SetStrength(float InStrength)
{
	FScopeLock Guard(&Lock);
	WantedStrength = FMath::Clamp(InStrength, 0.f, 1.f);
}

void FTSShakerSynth::AddJolt(float Level, float Hz, float Seconds)
{
	FScopeLock Guard(&Lock);
	if (Jolts.Num() >= 8)
	{
		Jolts.RemoveAt(0);
	}
	FJolt& Jolt = Jolts.AddDefaulted_GetRef();
	Jolt.Level = Level;
	Jolt.Hz = Hz;
	// Down to 1 % after Seconds.
	Jolt.Fade = FMath::Pow(0.01f, 1.f / FMath::Max(Seconds * SampleRate, 1.f));
}

void FTSShakerSynth::StartSweep(float Seconds)
{
	FScopeLock Guard(&Lock);
	SweepSample = 0;
	SweepSamples = FMath::RoundToInt(Seconds * SampleRate);
}

float FTSShakerSynth::TakePeak()
{
	FScopeLock Guard(&Lock);
	const float Result = Peak;
	Peak = 0.f;
	return Result;
}

void FTSShakerSynth::Render(TArrayView<float> Out)
{
	FScopeLock Guard(&Lock);

	// 30 ms glide on every value, so a new number from the game is never a click.
	constexpr float Glide = 1.f / (0.03f * SampleRate);
	// White noise through two low-pass stages at 45 Hz and one high-pass at 20 Hz, scaled back to about +-1.
	constexpr float LowPass = UE_TWO_PI * 45.f / SampleRate;
	constexpr float HighPass = UE_TWO_PI * 20.f / SampleRate;
	const float NoiseScale = 0.5f / FMath::Sqrt(LowPass / 12.f);

	for (float& Sample : Out)
	{
		if (SamplesSinceLevels < StaleSeconds * SampleRate)
		{
			++SamplesSinceLevels;
		}
		else
		{
			Wanted.EngineLevel = Wanted.TrackLevel = Wanted.RoughLevel = 0.f;
		}
		// A silent sine takes the new pitch at once; a running one glides to it.
		Now.EngineHz = Now.EngineLevel < 0.001f ? Wanted.EngineHz : Now.EngineHz + (Wanted.EngineHz - Now.EngineHz) * Glide;
		Now.TrackHz = Now.TrackLevel < 0.001f ? Wanted.TrackHz : Now.TrackHz + (Wanted.TrackHz - Now.TrackHz) * Glide;
		Now.EngineLevel += (Wanted.EngineLevel - Now.EngineLevel) * Glide;
		Now.TrackLevel += (Wanted.TrackLevel - Now.TrackLevel) * Glide;
		Now.RoughLevel += (Wanted.RoughLevel - Now.RoughLevel) * Glide;
		Strength += (WantedStrength - Strength) * Glide;

		NoiseA += (Random.FRandRange(-1.f, 1.f) - NoiseA) * LowPass;
		NoiseB += (NoiseA - NoiseB) * LowPass;
		NoiseLow += (NoiseB - NoiseLow) * HighPass;

		float Sum = Now.EngineLevel * NextSine(EnginePhase, Now.EngineHz) + Now.TrackLevel * NextSine(TrackPhase, Now.TrackHz)
			+ Now.RoughLevel * (NoiseB - NoiseLow) * NoiseScale;

		for (FJolt& Jolt : Jolts)
		{
			Sum += Jolt.Level * NextSine(Jolt.Phase, Jolt.Hz);
			Jolt.Level *= Jolt.Fade;
		}
		if (SweepSample < SweepSamples)
		{
			// Fades in and out over the first and last tenth.
			const float Alpha = static_cast<float>(SweepSample++) / SweepSamples;
			Sum += 0.6f * FMath::Min(1.f, 10.f * FMath::Min(Alpha, 1.f - Alpha)) * NextSine(SweepPhase, FMath::Lerp(20.f, 80.f, Alpha));
		}

		// Soft limit: several things at once press harder but never clip.
		Sample = FMath::Tanh(Sum) * Strength;
		Peak = FMath::Max(Peak, FMath::Abs(Sample));
	}
	Jolts.RemoveAll([](const FJolt& Jolt) { return Jolt.Level < 0.001f; });
}

// Feeds the synth to one Windows sound output from its own thread, and reopens the output if it is unplugged.
class FTSShakerOutput : public FRunnable
{
public:
	explicit FTSShakerOutput(const FString& InDevice) : Device(InDevice)
	{
		Thread.Reset(FRunnableThread::Create(this, TEXT("TSShaker"), 0, TPri_AboveNormal));
	}

	virtual ~FTSShakerOutput() override
	{
		// Run() fades out before it returns, so the seat does not knock.
		Synth.SetStrength(0.f);
		bStop = true;
		if (Thread)
		{
			Thread->WaitForCompletion();
		}
	}

	virtual uint32 Run() override
	{
		if (Device.Equals(WavDevice, ESearchCase::IgnoreCase))
		{
			RunWav();
		}
		else
		{
			RunDevice();
		}
		return 0;
	}

	FTSShakerSynth Synth;
	const FString Device;
	std::atomic<bool> bPlaying{ false };
	std::atomic<uint32> BlocksPlayed{ 0 };

private:
	void RenderBlock(int16* Stereo)
	{
		float Mono[BlockFrames];
		Synth.Render(MakeArrayView(Mono, BlockFrames));
		for (int32 i = 0; i < BlockFrames; ++i)
		{
			Stereo[i * 2] = Stereo[i * 2 + 1] = static_cast<int16>(FMath::Clamp(Mono[i], -1.f, 1.f) * 32767.f);
		}
		++BlocksPlayed;
	}

	void RunWav()
	{
		TArray<int16> Samples;
		bPlaying = true;
		const double Start = FPlatformTime::Seconds();
		int32 FadeBlocks = FMath::CeilToInt(FadeOutSeconds * FTSShakerSynth::SampleRate / BlockFrames);
		while ((!bStop || FadeBlocks-- > 0) && Samples.Num() < MaxWavSeconds * FTSShakerSynth::SampleRate * 2)
		{
			RenderBlock(&Samples[Samples.AddUninitialized(BlockFrames * 2)]);
			const double Due = Start + static_cast<double>(Samples.Num() / 2) / FTSShakerSynth::SampleRate;
			FPlatformProcess::Sleep(static_cast<float>(FMath::Max(0.0, Due - FPlatformTime::Seconds())));
		}
		bPlaying = false;

		const uint32 Bytes = Samples.Num() * sizeof(int16);
		TArray<uint8> File;
		auto Put = [&File](const void* Data, int32 Size) { File.Append(static_cast<const uint8*>(Data), Size); };
		auto Put32 = [&Put](uint32 Value) { Put(&Value, 4); };
		auto Put16 = [&Put](uint16 Value) { Put(&Value, 2); };
		Put("RIFF", 4); Put32(36 + Bytes); Put("WAVEfmt ", 8);
		Put32(16); Put16(1); Put16(2); Put32(FTSShakerSynth::SampleRate); Put32(FTSShakerSynth::SampleRate * 4); Put16(4); Put16(16);
		Put("data", 4); Put32(Bytes); Put(Samples.GetData(), Bytes);
		const FString Path = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("Shaker.wav"));
		const bool bSaved = FFileHelper::SaveArrayToFile(File, *Path);
		UE_LOG(LogTankSim, Log, TEXT("TSShaker: %s %s."), bSaved ? TEXT("wrote") : TEXT("could not write"), *Path);
	}

	void RunDevice()
	{
#if PLATFORM_WINDOWS
		HANDLE Ready = CreateEventW(nullptr, 0, 0, nullptr);
		while (!bStop)
		{
			const int32 Index = UTSShakerSubsystem::FindOutput(UTSShakerSubsystem::ListOutputs(), Device);
			if (Index != INDEX_NONE)
			{
				PlayOn(Index, Ready);
			}
			for (float Waited = 0.f; !bStop && Waited < ReconnectSeconds; Waited += 0.1f)
			{
				FPlatformProcess::Sleep(0.1f);
			}
		}
		CloseHandle(Ready);
#endif
	}

#if PLATFORM_WINDOWS
	// Returns when stopped or when the output goes away.
	void PlayOn(int32 Index, HANDLE Ready)
	{
		WAVEFORMATEX Format = {};
		Format.wFormatTag = WAVE_FORMAT_PCM;
		Format.nChannels = 2;
		Format.nSamplesPerSec = FTSShakerSynth::SampleRate;
		Format.wBitsPerSample = 16;
		Format.nBlockAlign = 4;
		Format.nAvgBytesPerSec = FTSShakerSynth::SampleRate * 4;

		HWAVEOUT Wave = nullptr;
		if (waveOutOpen(&Wave, Index, &Format, reinterpret_cast<DWORD_PTR>(Ready), 0, CALLBACK_EVENT) != MMSYSERR_NOERROR)
		{
			return;
		}
		int16 Data[NumBlocks][BlockFrames * 2];
		WAVEHDR Headers[NumBlocks] = {};
		bool bOk = true;
		for (int32 i = 0; i < NumBlocks; ++i)
		{
			Headers[i].lpData = reinterpret_cast<LPSTR>(Data[i]);
			Headers[i].dwBufferLength = sizeof(Data[i]);
			bOk &= waveOutPrepareHeader(Wave, &Headers[i], sizeof(WAVEHDR)) == MMSYSERR_NOERROR;
			Headers[i].dwFlags |= WHDR_DONE;
		}
		bPlaying = bOk;
		UE_LOG(LogTankSim, Log, TEXT("TSShaker: output '%s' %s."), *Device, bOk ? TEXT("playing") : TEXT("failed to start"));

		int32 FadeBlocks = FMath::CeilToInt(FadeOutSeconds * FTSShakerSynth::SampleRate / BlockFrames);
		double LastDone = FPlatformTime::Seconds();
		while (bOk && FadeBlocks > 0)
		{
			for (int32 i = 0; i < NumBlocks && bOk; ++i)
			{
				if (Headers[i].dwFlags & WHDR_DONE)
				{
					RenderBlock(Data[i]);
					bOk = waveOutWrite(Wave, &Headers[i], sizeof(WAVEHDR)) == MMSYSERR_NOERROR;
					LastDone = FPlatformTime::Seconds();
					FadeBlocks -= bStop ? 1 : 0;
				}
			}
			WaitForSingleObject(Ready, 100);
			// Some drivers report nothing when unplugged and just stop taking blocks.
			bOk &= FPlatformTime::Seconds() - LastDone < 1.0;
		}
		if (bOk)
		{
			// Let the end of the fade play.
			FPlatformProcess::Sleep(0.05f);
		}
		else
		{
			UE_LOG(LogTankSim, Warning, TEXT("TSShaker: lost the output '%s', trying again."), *Device);
		}
		bPlaying = false;
		waveOutReset(Wave);
		for (WAVEHDR& Header : Headers)
		{
			waveOutUnprepareHeader(Wave, &Header, sizeof(WAVEHDR));
		}
		waveOutClose(Wave);
	}
#endif

	std::atomic<bool> bStop{ false };
	TUniquePtr<FRunnableThread> Thread;
};

TArray<FString> UTSShakerSubsystem::ListOutputs()
{
	TArray<FString> Names;
#if PLATFORM_WINDOWS
	for (uint32 i = 0; i < waveOutGetNumDevs(); ++i)
	{
		WAVEOUTCAPSW Caps = {};
		// Windows cuts these names at 31 letters.
		Names.Add(waveOutGetDevCapsW(i, &Caps, sizeof(Caps)) == MMSYSERR_NOERROR ? FString(Caps.szPname) : FString());
	}
#endif
	return Names;
}

int32 UTSShakerSubsystem::FindOutput(const TArray<FString>& Outputs, const FString& PartOfName)
{
	return PartOfName.IsEmpty() ? INDEX_NONE : Outputs.IndexOfByPredicate([&](const FString& Name) { return Name.Contains(PartOfName); });
}

FTSShakerLevels UTSShakerSubsystem::ComputeLevels(float EngineRPM, float SpeedKmh, float VerticalAcceleration, float BrakeAcceleration,
	const FTSShakerTuning& Tuning)
{
	FTSShakerLevels Result;
	Result.EngineHz = FMath::Clamp(EngineRPM / 60.f * Tuning.EngineShakesPerTurn, Tuning.MinHz, Tuning.MaxHz);
	if (EngineRPM > 1.f)
	{
		Result.EngineLevel = FMath::Lerp(Tuning.EngineIdleLevel, Tuning.EngineFullLevel, Share(EngineRPM, 0.f, Tuning.EngineFullRPM));
	}
	const float SpeedCm = FMath::Abs(SpeedKmh) / 0.036f;
	Result.TrackHz = FMath::Clamp(SpeedCm / FMath::Max(Tuning.TrackLinkCm, 1.f), Tuning.MinHz, Tuning.MaxHz);
	Result.TrackLevel = Tuning.TrackFullLevel * Share(FMath::Abs(SpeedKmh), 0.5f, Tuning.TrackFullSpeedKmh);
	Result.RoughLevel = FMath::Max(Tuning.RoughFullLevel * Share(FMath::Abs(VerticalAcceleration), Tuning.RoughStart, Tuning.RoughFull),
		Tuning.BrakeFullLevel * Share(BrakeAcceleration, Tuning.BrakeStart, Tuning.BrakeFull));
	return Result;
}

void UTSShakerSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	bool bOn = false;
	GConfig->GetString(SettingsSection, TEXT("Device"), SavedDevice, GGameUserSettingsIni);
	GConfig->GetFloat(SettingsSection, TEXT("Strength"), Strength, GGameUserSettingsIni);
	GConfig->GetBool(SettingsSection, TEXT("On"), bOn, GGameUserSettingsIni);
	if (bOn && FApp::CanEverRenderAudio() && !IsRunningDedicatedServer())
	{
		StartShaker(SavedDevice);
	}
}

void UTSShakerSubsystem::Deinitialize()
{
	Output.Reset();
	Super::Deinitialize();
}

ETickableTickType UTSShakerSubsystem::GetTickableTickType() const
{
	return IsTemplate() ? ETickableTickType::Never : ETickableTickType::Conditional;
}

TStatId UTSShakerSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UTSShakerSubsystem, STATGROUP_Tickables);
}

bool UTSShakerSubsystem::StartShaker(const FString& Device)
{
	if (Device.IsEmpty())
	{
		UE_LOG(LogTankSim, Warning, TEXT("TSShaker: say which sound output, for example: TSShaker on USB. Outputs: %s"),
			*FString::Join(ListOutputs(), TEXT(", ")));
		return false;
	}
	SavedDevice = Device;
	Output.Reset();
	Output = MakeShared<FTSShakerOutput>(Device);
	Output->Synth.SetStrength(Strength);
	LastTank.Reset();
	if (Device.Equals(WavDevice, ESearchCase::IgnoreCase))
	{
		return true;
	}
	const TArray<FString> Outputs = ListOutputs();
	const int32 Index = FindOutput(Outputs, Device);
	if (Index == INDEX_NONE)
	{
		UE_LOG(LogTankSim, Warning, TEXT("TSShaker: no sound output called '%s' now, waiting for it. Outputs: %s"), *Device,
			*FString::Join(Outputs, TEXT(", ")));
		return false;
	}
	UE_LOG(LogTankSim, Log, TEXT("TSShaker: using '%s'."), *Outputs[Index]);
	return true;
}

void UTSShakerSubsystem::StopShaker()
{
	Output.Reset();
}

void UTSShakerSubsystem::SetStrength(float InStrength)
{
	Strength = FMath::Clamp(InStrength, 0.f, 1.f);
	if (Output)
	{
		Output->Synth.SetStrength(Strength);
	}
}

void UTSShakerSubsystem::SaveChoice() const
{
	GConfig->SetString(SettingsSection, TEXT("Device"), *SavedDevice, GGameUserSettingsIni);
	GConfig->SetFloat(SettingsSection, TEXT("Strength"), Strength, GGameUserSettingsIni);
	GConfig->SetBool(SettingsSection, TEXT("On"), Output.IsValid(), GGameUserSettingsIni);
	GConfig->Flush(false, GGameUserSettingsIni);
}

void UTSShakerSubsystem::PlayTest()
{
	if (Output)
	{
		Output->Synth.StartSweep(8.f);
		Output->Synth.AddJolt(Tuning.CannonJolt, 35.f, 0.5f);
	}
}

const ATSTankControllerBase* UTSShakerSubsystem::FindLocalTank() const
{
	const ATSTankPlayerController* Controller = Cast<ATSTankPlayerController>(GetGameInstance()->GetFirstLocalPlayerController(GetWorld()));
	return Controller ? Cast<ATSTankControllerBase>(Controller->GetAssignedTank()) : nullptr;
}

void UTSShakerSubsystem::Tick(float DeltaTime)
{
	const ATSTankControllerBase* Tank = FindLocalTank();
	const UWorld* World = GetWorld();
	if (Tank && World && !World->IsPaused() && DeltaTime > UE_KINDA_SMALL_NUMBER)
	{
		ReadTank(*Tank, DeltaTime);
	}
	else
	{
		LastTank.Reset();
		Levels = FTSShakerLevels();
	}
	Output->Synth.SetLevels(Levels);
}

void UTSShakerSubsystem::ReadTank(const ATSTankControllerBase& Tank, float DeltaTime)
{
	const FVector Velocity = Tank.GetVelocity();
	const float RPM = Tank.GetInteriorGaugeValue(ETSInteriorGaugeSource::EngineRPM);
	const int32 Gear = Tank.GetEngineGear();
	const UTSTankWeaponComponent* Weapon = Tank.FindComponentByClass<UTSTankWeaponComponent>();
	const int32 CannonAmmo = Weapon ? Weapon->GetMainCannonAmmo() : 0;
	const int32 MachineGunAmmo = Weapon ? Weapon->GetMachineGunAmmo() : 0;

	if (LastTank.Get() != &Tank)
	{
		LastTank = &Tank;
		SmoothedAcceleration = FVector::ZeroVector;
		RoughAcceleration = 0.f;
		SmoothedRPM = RPM;
	}
	else
	{
		SmoothedAcceleration += ((Velocity - LastVelocity) / DeltaTime - SmoothedAcceleration) * (DeltaTime / (DeltaTime + 0.05f));

		// Gear 0 is the moment between two gears; the jolt belongs to the gear going in.
		if (Gear != LastGear && Gear != 0)
		{
			++GearJolts;
			Output->Synth.AddJolt(Tuning.GearJolt, 30.f, 0.2f);
		}
		// Ammo reaches every machine, and only goes down by a shot.
		if (CannonAmmo < LastCannonAmmo)
		{
			++CannonJolts;
			Output->Synth.AddJolt(Tuning.CannonJolt, 35.f, 0.5f);
		}
		if (MachineGunAmmo < LastMachineGunAmmo)
		{
			Output->Synth.AddJolt(Tuning.MachineGunJolt, 50.f, 0.08f);
		}
	}
	const UTSDriverControlsComponent* Controls = Tank.GetDriverControls();
	const bool bShudder = Controls && Controls->GetEngineShudder() != 0.f;
	if (bShudder && !bLastShudder)
	{
		Output->Synth.AddJolt(Tuning.EngineJolt, 25.f, 0.5f);
	}
	bLastShudder = bShudder;
	LastVelocity = Velocity;
	LastGear = Gear != 0 ? Gear : LastGear;
	LastCannonAmmo = CannonAmmo;
	LastMachineGunAmmo = MachineGunAmmo;

	// Speed replicates in steps of 10 rpm.
	SmoothedRPM = RPM > 0.f ? FMath::FInterpTo(SmoothedRPM, RPM, DeltaTime, 10.f) : 0.f;
	// A bump is over in a few frames; hold it long enough to feel.
	RoughAcceleration = FMath::Max(FMath::Abs(static_cast<float>(SmoothedAcceleration.Z)), RoughAcceleration * FMath::Exp(-DeltaTime / 0.15f));

	const float ForwardSpeed = static_cast<float>(FVector::DotProduct(Velocity, Tank.GetActorForwardVector()));
	const float Brake = -FMath::Sign(ForwardSpeed) * static_cast<float>(FVector::DotProduct(SmoothedAcceleration, Tank.GetActorForwardVector()));
	Levels = ComputeLevels(SmoothedRPM, ForwardSpeed * 0.036f, RoughAcceleration, Brake, Tuning);
}

FString UTSShakerSubsystem::DescribeStatus() const
{
	if (!Output)
	{
		return FString::Printf(TEXT("off, strength %.2f"), Strength);
	}
	return FString::Printf(TEXT("'%s' %s, strength %.2f, tank %s, engine %.0f Hz %.2f, tracks %.0f Hz %.2f, rough %.2f, gear jolts %d, cannon jolts %d, peak %.2f, %u blocks"),
		*Output->Device, Output->bPlaying ? TEXT("playing") : TEXT("not playing (starting, or not plugged in)"), Strength, LastTank.IsValid() ? *LastTank->GetName() : TEXT("none"),
		Levels.EngineHz, Levels.EngineLevel, Levels.TrackHz, Levels.TrackLevel, Levels.RoughLevel, GearJolts, CannonJolts,
		Output->Synth.TakePeak(), Output->BlocksPlayed.load());
}

static FAutoConsoleCommandWithWorldAndArgs GTSShakerCommand(
	TEXT("TSShaker"),
	TEXT("Bass shaker: TSShaker list | on [part of the output's name] | off | status | strength 0..1 | test"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		UGameInstance* Instance = World ? World->GetGameInstance() : nullptr;
		UTSShakerSubsystem* Shaker = Instance ? Instance->GetSubsystem<UTSShakerSubsystem>() : nullptr;
		if (!Shaker)
		{
			UE_LOG(LogTankSim, Warning, TEXT("TSShaker: only works while playing."));
			return;
		}
		const FString Verb = Args.Num() > 0 ? Args[0].ToLower() : TEXT("status");
		if (Verb == TEXT("list"))
		{
			for (const FString& Name : UTSShakerSubsystem::ListOutputs())
			{
				UE_LOG(LogTankSim, Log, TEXT("TSShaker: output '%s'"), *Name);
			}
			return;
		}
		if (Verb == TEXT("on"))
		{
			const FString Name = FString::Join(TArrayView<const FString>(Args).RightChop(1), TEXT(" "));
			Shaker->StartShaker(Name.IsEmpty() ? Shaker->GetSavedDevice() : Name.TrimQuotes());
			Shaker->SaveChoice();
		}
		else if (Verb == TEXT("off"))
		{
			Shaker->StopShaker();
			Shaker->SaveChoice();
		}
		else if (Verb == TEXT("strength") && Args.Num() > 1)
		{
			Shaker->SetStrength(FCString::Atof(*Args[1]));
			Shaker->SaveChoice();
		}
		else if (Verb == TEXT("test"))
		{
			Shaker->PlayTest();
		}
		UE_LOG(LogTankSim, Log, TEXT("TSShaker: %s."), *Shaker->DescribeStatus());
	}));
