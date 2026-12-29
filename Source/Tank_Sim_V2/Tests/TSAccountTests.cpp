// User accounts (UTSAccountSubsystem): first user, sign-in, roles, passwords on disk, damaged file.
//
//     editor_query run_automation_tests  {"prefix": "TankSim.Accounts"}

#include "Misc/AutomationTest.h"

#include "Core/TSAccountSubsystem.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/Paths.h"

#if WITH_DEV_AUTOMATION_TESTS

struct FTSAccountTestAccess
{
	static UTSAccountSubsystem* Make(const FString& Folder)
	{
		UTSAccountSubsystem* Accounts = NewObject<UTSAccountSubsystem>(NewObject<UGameInstance>(GEngine));
		Accounts->AccountsFolder = Folder;
		Accounts->bRequireLogin = true;
		return Accounts;
	}
	static FString Hash(const FString& Password, const FString& Salt, int32 Iterations)
	{
		const FTCHARToUTF8 Utf8(*Salt);
		TArray<uint8> SaltBytes(reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length());
		TArray<uint8> Out;
		UTSAccountSubsystem::HashPassword(Password, SaltBytes, Iterations, Out);
		return BytesToHex(Out.GetData(), Out.Num()).ToLower();
	}
};

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTSAccountTest, "TankSim.Accounts.Users",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FTSAccountTest::RunTest(const FString& Parameters)
{
	using R = ETSAccountResult;
	using Access = FTSAccountTestAccess;
	auto Is = [this](const TCHAR* What, R Actual, R Expected) { TestEqual(What, static_cast<int32>(Actual), static_cast<int32>(Expected)); };

	// Published PBKDF2-HMAC-SHA256 vectors.
	TestEqual(TEXT("PBKDF2, 1 round"), Access::Hash(TEXT("password"), TEXT("salt"), 1), FString(TEXT("120fb6cffcf8b32c43e7225256c4f837a86548c92ccc35480805987cb70be17b")));
	TestEqual(TEXT("PBKDF2, 4096 rounds"), Access::Hash(TEXT("password"), TEXT("salt"), 4096), FString(TEXT("c5e478d59288c841aa530db6845c4c8d962893a001ce4e11a4963873aa98134a")));

	const FString Folder = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("AccountTest_") + FGuid::NewGuid().ToString());
	UTSAccountSubsystem* A = Access::Make(Folder);
	const FString File = A->GetUsersFile();

	TestTrue(TEXT("a new PC asks for its first user"), A->NeedsFirstUser());
	Is(TEXT("nobody can log in yet"), A->SignIn(TEXT("Asha"), TEXT("")), R::WrongNameOrPassword);
	Is(TEXT("short password"), A->CreateUser(TEXT("Asha"), TEXT("1234567"), ETSUserRole::Instructor), R::PasswordTooShort);
	Is(TEXT("empty name"), A->CreateUser(TEXT("  "), TEXT("test-pass-1"), ETSUserRole::Instructor), R::BadName);
	Is(TEXT("name that breaks the join address"), A->CreateUser(TEXT("a?b"), TEXT("test-pass-1"), ETSUserRole::Instructor), R::BadName);
	Is(TEXT("first user"), A->CreateUser(TEXT("Asha"), TEXT("test-pass-1"), ETSUserRole::Trainee), R::Ok);
	Is(TEXT("a second one needs an instructor"), A->CreateUser(TEXT("Eve"), TEXT("test-pass-2"), ETSUserRole::Instructor), R::NotAllowed);
	TestFalse(TEXT("not logged in: cannot host"), A->CanHostSession());
	TestFalse(TEXT("not logged in: cannot join"), A->CanJoinSession());

	Is(TEXT("wrong password"), A->SignIn(TEXT("Asha"), TEXT("Test-pass-1")), R::WrongNameOrPassword);
	Is(TEXT("unknown name"), A->SignIn(TEXT("Bob"), TEXT("test-pass-1")), R::WrongNameOrPassword);
	TestFalse(TEXT("still logged out"), A->IsSignedIn());
	Is(TEXT("login, any case and spaces in the name"), A->SignIn(TEXT(" ASHA "), TEXT("test-pass-1")), R::Ok);
	TestTrue(TEXT("the first user is an instructor"), A->IsInstructor() && A->CanHostSession());
	TestEqual(TEXT("name as created"), A->GetUserName(), FString(TEXT("Asha")));

	const FString Hindi = TEXT("\u0930\u0935\u093F");
	Is(TEXT("add a trainee"), A->CreateUser(Hindi, TEXT("test-pass-2"), ETSUserRole::Trainee), R::Ok);
	Is(TEXT("same name twice"), A->CreateUser(TEXT("asha"), TEXT("test-pass-2"), ETSUserRole::Trainee), R::NameTaken);
	Is(TEXT("cannot remove yourself"), A->RemoveUser(TEXT("asha")), R::OwnAccount);

	FString Text;
	FFileHelper::LoadFileToString(Text, *File);
	TestFalse(TEXT("no password in the file"), Text.Contains(TEXT("test-pass")));

	// A second copy of the simulator reads the same list.
	UTSAccountSubsystem* B = Access::Make(Folder);
	TestFalse(TEXT("list is kept"), B->NeedsFirstUser());
	Is(TEXT("trainee logs in"), B->SignIn(Hindi, TEXT("test-pass-2")), R::Ok);
	TestTrue(TEXT("trainee joins but does not host"), B->CanJoinSession() && !B->CanHostSession());
	Is(TEXT("trainee cannot add"), B->CreateUser(TEXT("Eve"), TEXT("test-pass-3"), ETSUserRole::Instructor), R::NotAllowed);
	Is(TEXT("trainee cannot change a password"), B->SetPassword(TEXT("Asha"), TEXT("test-pass-3")), R::NotAllowed);
	Is(TEXT("trainee cannot remove"), B->RemoveUser(TEXT("Asha")), R::NotAllowed);
	TArray<FTSAccount> Users;
	Is(TEXT("trainee cannot list"), B->GetUsers(Users), R::NotAllowed);
	B->SignOut();
	TestFalse(TEXT("logged out"), B->IsSignedIn() || B->CanJoinSession());

	Is(TEXT("instructor sets a password"), A->SetPassword(Hindi, TEXT("test-pass-4")), R::Ok);
	Is(TEXT("old one stops working"), B->SignIn(Hindi, TEXT("test-pass-2")), R::WrongNameOrPassword);
	Is(TEXT("new one works"), B->SignIn(Hindi, TEXT("test-pass-4")), R::Ok);
	Is(TEXT("list"), A->GetUsers(Users), R::Ok);
	TestTrue(TEXT("two users with their own salt and a login time"), Users.Num() == 2 && Users[0].Salt != Users[1].Salt && Users[1].LastLogin.GetTicks() > 0);
	Is(TEXT("remove"), A->RemoveUser(Hindi), R::Ok);
	Is(TEXT("removed user is out"), B->SignIn(Hindi, TEXT("test-pass-4")), R::WrongNameOrPassword);

	// A damaged list must neither open the door nor be replaced by an empty one.
	AddExpectedMessagePlain(TEXT("cannot be read"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 0);
	for (const TCHAR* Broken : { TEXT(""), TEXT("{\"users\":[]}"), TEXT("{\"users\":[{\"name\":\"Asha\"}]}") })
	{
		FFileHelper::SaveStringToFile(Broken, *File);
		UTSAccountSubsystem* C = Access::Make(Folder);
		TestFalse(TEXT("damaged file is not a new PC"), C->NeedsFirstUser());
		Is(TEXT("damaged file: no login"), C->SignIn(TEXT("Asha"), TEXT("test-pass-1")), R::FileError);
		Is(TEXT("damaged file: no new instructor"), C->CreateUser(TEXT("Eve"), TEXT("test-pass-3"), ETSUserRole::Instructor), R::NotAllowed);
	}

	IFileManager::Get().DeleteDirectory(*Folder, false, true);
	return true;
}

#endif
