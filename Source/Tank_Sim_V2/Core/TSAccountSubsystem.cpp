#include "Core/TSAccountSubsystem.h"

#include "Dom/JsonObject.h"
#include "Engine/GameInstance.h"
#include "HAL/FileManager.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Player/TSLocalPlayer.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Tank_Sim_V2.h"

#if PLATFORM_WINDOWS
#include "Windows/AllowWindowsPlatformTypes.h"
#include <bcrypt.h>
#include "Windows/HideWindowsPlatformTypes.h"
#endif

namespace TSAccounts
{
	// OWASP's figure for PBKDF2-HMAC-SHA256. Stored per user, so raising it later breaks nobody.
	constexpr int32 HashIterations = 600000;
	constexpr int32 MaxIterations = 5000000;
	constexpr int32 SaltBytes = 16;
	constexpr int32 HashBytes = 32;

	FTSAccount* Find(TArray<FTSAccount>& Users, const FString& Name)
	{
		const FString Wanted = Name.TrimStartAndEnd();
		return Users.FindByPredicate([&Wanted](const FTSAccount& User) { return User.Name.Equals(Wanted, ESearchCase::IgnoreCase); });
	}
}

UTSAccountSubsystem* UTSAccountSubsystem::Get(const UGameInstance* GameInstance)
{
	return GameInstance ? GameInstance->GetSubsystem<UTSAccountSubsystem>() : nullptr;
}

FString UTSAccountSubsystem::GetUsersFile() const
{
	FString Folder = AccountsFolder;
#if !UE_BUILD_SHIPPING
	// Test runs keep away from the real users.
	FParse::Value(FCommandLine::Get(), TEXT("TSAccountsDir="), Folder);
#endif
	return FPaths::Combine(Folder.IsEmpty() ? FPaths::ProjectSavedDir() / TEXT("Accounts") : Folder, TEXT("users.json"));
}

bool UTSAccountSubsystem::HashPassword(const FString& Password, const TArray<uint8>& Salt, int32 Iterations, TArray<uint8>& OutHash)
{
	OutHash.Reset();
#if PLATFORM_WINDOWS
	BCRYPT_ALG_HANDLE Algorithm = nullptr;
	if (BCryptOpenAlgorithmProvider(&Algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, BCRYPT_ALG_HANDLE_HMAC_FLAG) < 0)
	{
		return false;
	}
	const FTCHARToUTF8 Utf8(*Password);
	OutHash.SetNumZeroed(TSAccounts::HashBytes);
	const bool bOk = BCryptDeriveKeyPBKDF2(Algorithm,
		reinterpret_cast<PUCHAR>(const_cast<ANSICHAR*>(Utf8.Get())), Utf8.Length(),
		const_cast<PUCHAR>(Salt.GetData()), Salt.Num(), Iterations, OutHash.GetData(), OutHash.Num(), 0) >= 0;
	BCryptCloseAlgorithmProvider(Algorithm, 0);
	if (!bOk)
	{
		OutHash.Reset();
	}
	return bOk;
#else
	// No other platform is built. Refuse rather than fall back to something weaker.
	return false;
#endif
}

bool UTSAccountSubsystem::SetHash(FTSAccount& Account, const FString& Password)
{
#if PLATFORM_WINDOWS
	Account.Salt.SetNumZeroed(TSAccounts::SaltBytes);
	if (BCryptGenRandom(nullptr, Account.Salt.GetData(), Account.Salt.Num(), BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0)
	{
		return false;
	}
	Account.Iterations = TSAccounts::HashIterations;
	return HashPassword(Password, Account.Salt, Account.Iterations, Account.Hash);
#else
	return false;
#endif
}

bool UTSAccountSubsystem::Load(TArray<FTSAccount>& Out) const
{
	Out.Reset();
	const FString File = GetUsersFile();
	if (!IFileManager::Get().FileExists(*File))
	{
		return true;
	}

	FString Text;
	TSharedPtr<FJsonObject> Root;
	const TArray<TSharedPtr<FJsonValue>>* List = nullptr;
	bool bOk = FFileHelper::LoadFileToString(Text, *File)
		&& FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Root) && Root.IsValid()
		&& Root->TryGetArrayField(TEXT("users"), List) && List->Num() > 0;
	for (int32 Index = 0; bOk && Index < List->Num(); ++Index)
	{
		const TSharedPtr<FJsonObject>* Entry = nullptr;
		FString Salt, Hash, InRole, Last;
		FTSAccount User;
		bOk = (*List)[Index]->TryGetObject(Entry)
			&& (*Entry)->TryGetStringField(TEXT("name"), User.Name) && !User.Name.IsEmpty()
			&& (*Entry)->TryGetStringField(TEXT("role"), InRole)
			&& (*Entry)->TryGetStringField(TEXT("salt"), Salt) && Salt.Len() == TSAccounts::SaltBytes * 2
			&& (*Entry)->TryGetStringField(TEXT("hash"), Hash) && Hash.Len() == TSAccounts::HashBytes * 2
			&& (*Entry)->TryGetNumberField(TEXT("iterations"), User.Iterations)
			&& User.Iterations > 0 && User.Iterations <= TSAccounts::MaxIterations;
		if (bOk)
		{
			User.UserRole = InRole == RoleToString(ETSUserRole::Instructor) ? ETSUserRole::Instructor : ETSUserRole::Trainee;
			User.Salt.SetNumZeroed(TSAccounts::SaltBytes);
			User.Hash.SetNumZeroed(TSAccounts::HashBytes);
			HexToBytes(Salt, User.Salt.GetData());
			HexToBytes(Hash, User.Hash.GetData());
			if ((*Entry)->TryGetStringField(TEXT("lastLogin"), Last))
			{
				FDateTime::ParseIso8601(*Last, User.LastLogin);
			}
			Out.Add(MoveTemp(User));
		}
	}

	if (!bOk)
	{
		Out.Reset();
		UE_LOG(LogTankSim, Warning, TEXT("[Account] The user file '%s' cannot be read. Nobody can log in until it is repaired or removed."), *File);
	}
	return bOk;
}

bool UTSAccountSubsystem::Save(const TArray<FTSAccount>& Users) const
{
	TArray<TSharedPtr<FJsonValue>> List;
	for (const FTSAccount& User : Users)
	{
		const TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
		Entry->SetStringField(TEXT("name"), User.Name);
		Entry->SetStringField(TEXT("role"), RoleToString(User.UserRole));
		Entry->SetStringField(TEXT("salt"), BytesToHex(User.Salt.GetData(), User.Salt.Num()));
		Entry->SetStringField(TEXT("hash"), BytesToHex(User.Hash.GetData(), User.Hash.Num()));
		Entry->SetNumberField(TEXT("iterations"), User.Iterations);
		if (User.LastLogin.GetTicks() > 0)
		{
			Entry->SetStringField(TEXT("lastLogin"), User.LastLogin.ToIso8601());
		}
		List.Add(MakeShared<FJsonValueObject>(Entry));
	}
	const TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
	Root->SetArrayField(TEXT("users"), List);

	FString Text;
	const FString File = GetUsersFile();
	const FString Temp = File + TEXT(".tmp");
	// Written beside the old file and swapped in, so a crash half way leaves the old list.
	const bool bOk = FJsonSerializer::Serialize(Root, TJsonWriterFactory<>::Create(&Text))
		&& FFileHelper::SaveStringToFile(Text, *Temp, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM)
		&& IFileManager::Get().Move(*File, *Temp, true);
	if (!bOk)
	{
		UE_LOG(LogTankSim, Warning, TEXT("[Account] Could not write the user file '%s'."), *File);
	}
	return bOk;
}

bool UTSAccountSubsystem::NeedsFirstUser() const
{
	return !IFileManager::Get().FileExists(*GetUsersFile());
}

ETSAccountResult UTSAccountSubsystem::SignIn(const FString& Name, const FString& Password)
{
	TArray<FTSAccount> Users;
	if (!Load(Users))
	{
		return ETSAccountResult::FileError;
	}

	FTSAccount* User = TSAccounts::Find(Users, Name);
	// An unknown name costs the same time as a wrong password, so neither gives away who exists.
	FTSAccount Nobody;
	Nobody.Salt.SetNumZeroed(TSAccounts::SaltBytes);
	Nobody.Hash.SetNumZeroed(TSAccounts::HashBytes);
	Nobody.Iterations = TSAccounts::HashIterations;
	const FTSAccount& Check = User ? *User : Nobody;

	TArray<uint8> Hash;
	if (!HashPassword(Password, Check.Salt, Check.Iterations, Hash))
	{
		return ETSAccountResult::FileError;
	}
	uint8 Difference = 0;
	for (int32 Index = 0; Index < TSAccounts::HashBytes; ++Index)
	{
		Difference |= Hash[Index] ^ Check.Hash[Index];
	}
	if (!User || Difference != 0)
	{
		UE_LOG(LogTankSim, Log, TEXT("[Account] Login refused."));
		return ETSAccountResult::WrongNameOrPassword;
	}

	UserName = User->Name;
	UserRole = User->UserRole;
	User->LastLogin = FDateTime::UtcNow();
	Save(Users); // Only the last-login time; a read-only list must not lock anybody out.

	// The name everybody in the session sees.
	if (UTSLocalPlayer* LocalPlayer = Cast<UTSLocalPlayer>(GetGameInstance()->GetFirstGamePlayer()))
	{
		LocalPlayer->SetPlayerDisplayName(UserName);
	}
	UE_LOG(LogTankSim, Log, TEXT("[Account] '%s' logged in as %s."), *UserName, *RoleToString(UserRole));
	return ETSAccountResult::Ok;
}

void UTSAccountSubsystem::SignOut()
{
	if (!IsSignedIn())
	{
		return;
	}
	UE_LOG(LogTankSim, Log, TEXT("[Account] '%s' logged out."), *UserName);
	UserName.Reset();
	UserRole = ETSUserRole::Trainee;
	if (UTSLocalPlayer* LocalPlayer = Cast<UTSLocalPlayer>(GetGameInstance()->GetFirstGamePlayer()))
	{
		LocalPlayer->SetPlayerDisplayName(FString());
	}
}

ETSAccountResult UTSAccountSubsystem::CreateUser(const FString& Name, const FString& Password, ETSUserRole NewUserRole)
{
	const bool bFirst = NeedsFirstUser();
	if (!bFirst && !IsInstructor())
	{
		return ETSAccountResult::NotAllowed;
	}

	FTSAccount User;
	User.Name = Name.TrimStartAndEnd();
	User.UserRole = bFirst ? ETSUserRole::Instructor : NewUserRole;
	// The same rule the network name has, so what is typed is what everybody sees.
	if (User.Name.IsEmpty() || UTSLocalPlayer::SanitizePlayerName(User.Name) != User.Name)
	{
		return ETSAccountResult::BadName;
	}
	if (Password.Len() < MinPasswordLength)
	{
		return ETSAccountResult::PasswordTooShort;
	}

	TArray<FTSAccount> Users;
	if (!Load(Users))
	{
		return ETSAccountResult::FileError;
	}
	if (TSAccounts::Find(Users, User.Name))
	{
		return ETSAccountResult::NameTaken;
	}
	if (!SetHash(User, Password))
	{
		return ETSAccountResult::FileError;
	}
	UE_LOG(LogTankSim, Log, TEXT("[Account] Adding %s '%s'."), *RoleToString(User.UserRole), *User.Name);
	Users.Add(MoveTemp(User));
	return Save(Users) ? ETSAccountResult::Ok : ETSAccountResult::FileError;
}

ETSAccountResult UTSAccountSubsystem::SetPassword(const FString& Name, const FString& Password)
{
	if (!IsInstructor())
	{
		return ETSAccountResult::NotAllowed;
	}
	if (Password.Len() < MinPasswordLength)
	{
		return ETSAccountResult::PasswordTooShort;
	}
	TArray<FTSAccount> Users;
	if (!Load(Users))
	{
		return ETSAccountResult::FileError;
	}
	FTSAccount* User = TSAccounts::Find(Users, Name);
	if (!User)
	{
		return ETSAccountResult::UnknownUser;
	}
	return SetHash(*User, Password) && Save(Users) ? ETSAccountResult::Ok : ETSAccountResult::FileError;
}

ETSAccountResult UTSAccountSubsystem::RemoveUser(const FString& Name)
{
	if (!IsInstructor())
	{
		return ETSAccountResult::NotAllowed;
	}
	TArray<FTSAccount> Users;
	if (!Load(Users))
	{
		return ETSAccountResult::FileError;
	}
	const FTSAccount* User = TSAccounts::Find(Users, Name);
	if (!User)
	{
		return ETSAccountResult::UnknownUser;
	}
	// Also what keeps at least one instructor in the list.
	if (User->Name.Equals(UserName, ESearchCase::IgnoreCase))
	{
		return ETSAccountResult::OwnAccount;
	}
	UE_LOG(LogTankSim, Log, TEXT("[Account] Removing '%s'."), *User->Name);
	Users.RemoveAt(static_cast<int32>(User - Users.GetData()));
	return Save(Users) ? ETSAccountResult::Ok : ETSAccountResult::FileError;
}

ETSAccountResult UTSAccountSubsystem::GetUsers(TArray<FTSAccount>& OutUsers) const
{
	OutUsers.Reset();
	if (!IsInstructor())
	{
		return ETSAccountResult::NotAllowed;
	}
	return Load(OutUsers) ? ETSAccountResult::Ok : ETSAccountResult::FileError;
}

FText UTSAccountSubsystem::Describe(ETSAccountResult Result)
{
	switch (Result)
	{
	case ETSAccountResult::Ok: return FText::GetEmpty();
	case ETSAccountResult::WrongNameOrPassword: return FText::FromString(TEXT("Wrong name or password."));
	case ETSAccountResult::BadName: return FText::FromString(FString::Printf(TEXT("A name has 1 to %d characters, without ? # or =."), UTSLocalPlayer::MaxPlayerNameLength));
	case ETSAccountResult::NameTaken: return FText::FromString(TEXT("That name is already used."));
	case ETSAccountResult::PasswordTooShort: return FText::FromString(FString::Printf(TEXT("The password needs at least %d characters."), MinPasswordLength));
	case ETSAccountResult::UnknownUser: return FText::FromString(TEXT("That user no longer exists."));
	case ETSAccountResult::OwnAccount: return FText::FromString(TEXT("You cannot remove your own account."));
	case ETSAccountResult::NotAllowed: return FText::FromString(TEXT("Only an instructor can do that."));
	default: return FText::FromString(TEXT("The user list on this PC cannot be read or saved."));
	}
}
