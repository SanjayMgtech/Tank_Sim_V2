// User accounts on this PC: sign in, sign out, and (instructors only) add users, remove them and set
// passwords. The list is one JSON file; passwords are only ever stored as salted PBKDF2-SHA256 hashes.
// Being a GameInstance subsystem, a sign-in lasts through map changes until sign-out or quitting.
//
// Each PC checks its own list. The server is told the user's name (UTSLocalPlayer), not the password,
// and does not verify it. See docs/claude/accounts.md.
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "TSAccountSubsystem.generated.h"

UENUM(BlueprintType)
enum class ETSUserRole : uint8
{
	Trainee,
	// May host sessions and manage users.
	Instructor
};

enum class ETSAccountResult : uint8
{
	Ok,
	WrongNameOrPassword,
	BadName,
	NameTaken,
	PasswordTooShort,
	UnknownUser,
	OwnAccount,
	NotAllowed,
	// The file could not be read or written. An unreadable list is never treated as "no users yet".
	FileError
};

struct FTSAccount
{
	FString Name;
	ETSUserRole UserRole = ETSUserRole::Trainee;
	TArray<uint8> Salt;
	TArray<uint8> Hash;
	int32 Iterations = 0;
	// UTC; zero ticks = never signed in.
	FDateTime LastLogin = FDateTime(0);
};

UCLASS(Config = Game)
class UTSAccountSubsystem : public UGameInstanceSubsystem
{
	GENERATED_BODY()

public:
	static constexpr int32 MinPasswordLength = 8;

	static UTSAccountSubsystem* Get(const UGameInstance* GameInstance);

	// False = the old behaviour: type any name, nothing is checked (bRequireLogin in DefaultGame.ini).
	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Account")
	bool RequiresLogin() const { return bRequireLogin; }

	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Account")
	bool IsSignedIn() const { return !UserName.IsEmpty(); }

	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Account")
	bool IsInstructor() const { return IsSignedIn() && UserRole == ETSUserRole::Instructor; }

	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Account")
	const FString& GetUserName() const { return UserName; }

	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Account")
	bool CanHostSession() const { return !bRequireLogin || IsInstructor(); }

	UFUNCTION(BlueprintPure, Category = "Tank Simulation|Account")
	bool CanJoinSession() const { return !bRequireLogin || IsSignedIn(); }

	// True only when this PC has no user file at all: the first account is then made on screen.
	bool NeedsFirstUser() const;

	ETSAccountResult SignIn(const FString& Name, const FString& Password);

	UFUNCTION(BlueprintCallable, Category = "Tank Simulation|Account")
	void SignOut();

	// The first user is always an instructor. After that only a signed-in instructor may do these.
	ETSAccountResult CreateUser(const FString& Name, const FString& Password, ETSUserRole NewUserRole);
	ETSAccountResult SetPassword(const FString& Name, const FString& Password);
	ETSAccountResult RemoveUser(const FString& Name);
	ETSAccountResult GetUsers(TArray<FTSAccount>& OutUsers) const;

	static FText Describe(ETSAccountResult Result);
	static FString RoleToString(ETSUserRole InRole) { return InRole == ETSUserRole::Instructor ? TEXT("INSTRUCTOR") : TEXT("TRAINEE"); }

	FString GetUsersFile() const;

protected:
	UPROPERTY(Config)
	bool bRequireLogin = true;

	// Folder of users.json. Empty = Saved/Accounts on this PC.
	UPROPERTY(Config)
	FString AccountsFolder;

private:
	friend struct FTSAccountTestAccess;

	// The file is read again for every operation, so two copies of the simulator on one PC (or two Play
	// windows) never overwrite each other's users with an old list.
	bool Load(TArray<FTSAccount>& Out) const;
	bool Save(const TArray<FTSAccount>& Users) const;

	static bool HashPassword(const FString& Password, const TArray<uint8>& Salt, int32 Iterations, TArray<uint8>& OutHash);
	static bool SetHash(FTSAccount& Account, const FString& Password);

	FString UserName;
	ETSUserRole UserRole = ETSUserRole::Trainee;
};
