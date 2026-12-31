// Login/main flow (Section 11). Session logic belongs to UTSSessionSubsystem, reached via the
// SessionBrowser widget; the accounts belong to UTSAccountSubsystem. This is only their screen.
//
// WBP_Login supplies the panel, one name box and two buttons (Btn_Login -> NotifyLogin, Btn_Continue ->
// NotifyContinue). The rest (password boxes, message, user list) is added here in the same style, and
// the two buttons are relabelled per page:
//   first run  -> create the first instructor       signed in -> CONTINUE / MANAGE USERS / LOG OUT
//   log in     -> name + password / MANAGE USERS    users     -> list, add user, new password
// With bRequireLogin off it is what it was before: type a name, nothing is checked.
#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "Core/TSAccountSubsystem.h"
#include "Core/TSGameInstance.h"
#include "Networking/TSSessionSubsystem.h"
#include "UI/TSRoleDebugRowWidget.h"
#include "TSLoginWidget.generated.h"

class UButton;
class UEditableTextBox;
class UHorizontalBox;
class UScrollBox;
class UTextBlock;
class UTSLocalPlayer;
class UVerticalBox;

DECLARE_DYNAMIC_MULTICAST_DELEGATE(FTSOnLoginEvent);
DECLARE_DYNAMIC_MULTICAST_DELEGATE(FTSOnContinueEvent);

// Click target for one user in the list (UButton::OnClicked carries no payload).
UCLASS()
class UTSUserRowClickProxy : public UObject
{
	GENERATED_BODY()

public:
	FString UserName;
	TWeakObjectPtr<class UTSLoginWidget> Owner;
	TWeakObjectPtr<UTextBlock> RemoveLabel;
	bool bRemoveArmed = false;

	UFUNCTION()
	void HandlePassword();

	// Two clicks: the first only turns the label into SURE?.
	UFUNCTION()
	void HandleRemove();
};

UCLASS()
class UTSLoginWidget : public UUserWidget
{
	GENERATED_BODY()

public:
	virtual void NativeOnInitialized() override;
	virtual void NativeConstruct() override;
	virtual void NativeDestruct() override;

	UPROPERTY(BlueprintAssignable, Category = "Tank Simulation|UI")
	FTSOnLoginEvent OnLogin;

	UPROPERTY(BlueprintAssignable, Category = "Tank Simulation|UI")
	FTSOnContinueEvent OnContinue;

	// The main button. OnLogin only fires once somebody is logged in.
	UFUNCTION(BlueprintCallable, Category = "Tank Simulation|UI")
	void NotifyLogin();

	// The second button (MANAGE USERS / BACK). OnContinue only fires when no login is required.
	UFUNCTION(BlueprintCallable, Category = "Tank Simulation|UI")
	void NotifyContinue();

	UFUNCTION(BlueprintCallable, Category = "Tank Simulation|UI")
	UTSSessionSubsystem* GetSessionSubsystem() const
	{
		if (UTSGameInstance* TSGI = Cast<UTSGameInstance>(GetGameInstance()))
		{
			return TSGI->GetSessionSubsystem();
		}
		return GetGameInstance() ? GetGameInstance()->GetSubsystem<UTSSessionSubsystem>() : nullptr;
	}

	// Only without login: pushes the text box's current contents to the local player. With login the
	// account's own name is used and this does nothing.
	UFUNCTION(BlueprintCallable, Category = "Tank Simulation|UI")
	void CommitPlayerName();

	void BeginNewPassword(const FString& UserName);
	void RemoveUser(const FString& UserName);

protected:
	// Add an Editable Text Box named exactly "PlayerNameTextBox" to WBP_Login.
	UPROPERTY(BlueprintReadOnly, meta = (BindWidgetOptional), Category = "Tank Simulation|UI")
	TObjectPtr<UEditableTextBox> PlayerNameTextBox;

private:
	enum class EPage : uint8 { FirstUser, LogIn, SignedIn, Users };

	UTSLocalPlayer* GetTSLocalPlayer() const;
	UTSAccountSubsystem* GetAccounts() const { return UTSAccountSubsystem::Get(GetGameInstance()); }
	bool UsesAccounts() const;

	void BuildAccountUI();
	UTextBlock* MakeLabel(FName WidgetName, const FString& Text);
	UButton* MakeButton(FName WidgetName, const FString& Label, const FLinearColor& Color, UTextBlock** OutLabel = nullptr);
	void ShowPage(EPage NewPage);
	void RefreshUserList();
	void ClearFields();
	void ShowMessage(const FText& Text, bool bError);
	void SetLabel(FName WidgetName, const FString& Text);
	void SetNewUserRole(ETSUserRole NewRole);

	// Signs in with the name and password boxes; on failure says why and returns false.
	bool SignInFromFields();

	// Creates or updates from the two password boxes, after checking that they match.
	void SubmitNewUser(bool bFirstUser);

	UFUNCTION()
	void HandlePlayerNameChanged(const FText& Text);

	UFUNCTION()
	void HandlePasswordCommitted(const FText& Text, ETextCommit::Type CommitMethod);

	UFUNCTION()
	void HandleTraineeClicked() { SetNewUserRole(ETSUserRole::Trainee); }

	UFUNCTION()
	void HandleInstructorClicked() { SetNewUserRole(ETSUserRole::Instructor); }

	UFUNCTION()
	void HandleLogOutClicked();

	EPage Page = EPage::LogIn;
	ETSUserRole NewUserRole = ETSUserRole::Trainee;
	// Users page: set while typing a new password for this user, empty while adding one.
	FString PasswordUser;
	FTSLobbyConsoleStyle Style;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> PasswordLabel;
	UPROPERTY(Transient)
	TObjectPtr<UEditableTextBox> PasswordBox;
	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> ConfirmLabel;
	UPROPERTY(Transient)
	TObjectPtr<UEditableTextBox> ConfirmBox;
	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> MessageText;
	UPROPERTY(Transient)
	TObjectPtr<UVerticalBox> UserListSection;
	UPROPERTY(Transient)
	TObjectPtr<UScrollBox> UserList;
	UPROPERTY(Transient)
	TObjectPtr<UHorizontalBox> RoleRow;
	UPROPERTY(Transient)
	TObjectPtr<UButton> TraineeButton;
	UPROPERTY(Transient)
	TObjectPtr<UButton> InstructorButton;
	UPROPERTY(Transient)
	TObjectPtr<UButton> LogOutButton;
	UPROPERTY(Transient)
	TArray<TObjectPtr<UTSUserRowClickProxy>> RowProxies;
};
