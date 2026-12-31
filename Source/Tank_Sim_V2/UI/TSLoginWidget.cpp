#include "UI/TSLoginWidget.h"

#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/Button.h"
#include "Components/ButtonSlot.h"
#include "Components/EditableTextBox.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/ScrollBox.h"
#include "Components/ScrollBoxSlot.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Engine/GameInstance.h"
#include "Player/TSLocalPlayer.h"
#include "Player/TSTankPlayerController.h"

#define LOCTEXT_NAMESPACE "TSLoginWidget"

namespace TSLoginUI
{
	void Show(UWidget* Widget, bool bShow)
	{
		if (Widget)
		{
			Widget->SetVisibility(bShow ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
		}
	}

	FString WhenText(const FDateTime& Utc)
	{
		if (Utc.GetTicks() <= 0)
		{
			return TEXT("never logged in");
		}
		const FDateTime Local = Utc + (FDateTime::Now() - FDateTime::UtcNow());
		return TEXT("last login ") + Local.ToFormattedString(TEXT("%d %b %Y, %H:%M"));
	}
}

void UTSUserRowClickProxy::HandlePassword()
{
	if (UTSLoginWidget* Login = Owner.Get())
	{
		Login->BeginNewPassword(UserName);
	}
}

void UTSUserRowClickProxy::HandleRemove()
{
	if (!bRemoveArmed)
	{
		bRemoveArmed = true;
		if (UTextBlock* Label = RemoveLabel.Get())
		{
			Label->SetText(FText::FromString(TEXT("SURE?")));
		}
		return;
	}
	if (UTSLoginWidget* Login = Owner.Get())
	{
		Login->RemoveUser(UserName);
	}
}

UTSLocalPlayer* UTSLoginWidget::GetTSLocalPlayer() const
{
	// A WBP created without an Owning Player has no owning local player; fall back to the primary one
	// (the same player UTSSessionSubsystem hosts/joins with).
	ULocalPlayer* LocalPlayer = GetOwningLocalPlayer();
	if (!LocalPlayer && GetGameInstance())
	{
		LocalPlayer = GetGameInstance()->GetFirstGamePlayer();
	}
	return Cast<UTSLocalPlayer>(LocalPlayer);
}

bool UTSLoginWidget::UsesAccounts() const
{
	const UTSAccountSubsystem* Accounts = GetAccounts();
	return PasswordBox && Accounts && Accounts->RequiresLogin();
}

void UTSLoginWidget::NativeOnInitialized()
{
	Super::NativeOnInitialized();

	// Before the Slate widgets exist: a child inserted later would land at the end of the column.
	const UTSAccountSubsystem* Accounts = GetAccounts();
	if (Accounts && Accounts->RequiresLogin())
	{
		BuildAccountUI();
	}
}

UTextBlock* UTSLoginWidget::MakeLabel(FName WidgetName, const FString& Text)
{
	UTextBlock* Label = WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), WidgetName);
	Label->SetText(FText::FromString(Text));
	Label->SetColorAndOpacity(FSlateColor(Style.AccentColor));
	TSLobbyConsoleUI::SetFont(Label, Style.FontSize - 1, true, 150);
	return Label;
}

UButton* UTSLoginWidget::MakeButton(FName WidgetName, const FString& Label, const FLinearColor& Color, UTextBlock** OutLabel)
{
	UButton* Button = WidgetTree->ConstructWidget<UButton>(UButton::StaticClass(), WidgetName);
	UTSRoleDebugRowWidget::MakeButtonNonFocusable(Button);
	TSLobbyConsoleUI::ApplyButtonColor(Button, Color, Style);

	UTextBlock* Text = WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass());
	Text->SetText(FText::FromString(Label));
	Text->SetColorAndOpacity(FSlateColor(Style.TextColor));
	TSLobbyConsoleUI::SetFont(Text, Style.FontSize - 3, true, 60);
	Text->SetJustification(ETextJustify::Center);
	Button->SetContent(Text);
	if (OutLabel)
	{
		*OutLabel = Text;
	}
	return Button;
}

void UTSLoginWidget::BuildAccountUI()
{
	UVerticalBox* Body = PlayerNameTextBox ? Cast<UVerticalBox>(PlayerNameTextBox->GetParent()) : nullptr;
	if (!Body || !WidgetTree || PasswordBox)
	{
		return;
	}
	if (const ATSTankPlayerController* PC = Cast<ATSTankPlayerController>(GetOwningPlayer()))
	{
		Style = PC->GetLobbyConsoleStyle();
	}

	auto InsertAt = [Body](int32 Index, UWidget* Widget, const FMargin& InPadding)
	{
		if (UVerticalBoxSlot* BoxSlot = Cast<UVerticalBoxSlot>(Body->InsertChildAt(Index, Widget)))
		{
			BoxSlot->SetPadding(InPadding);
		}
	};
	const FMargin LabelPadding(0.f, 0.f, 0.f, 6.f);
	const FMargin BoxPadding(0.f, 0.f, 0.f, 12.f);

	auto MakePasswordBox = [this](FName WidgetName)
	{
		UEditableTextBox* Box = WidgetTree->ConstructWidget<UEditableTextBox>(UEditableTextBox::StaticClass(), WidgetName);
		Box->SetWidgetStyle(PlayerNameTextBox->GetWidgetStyle());
		Box->SetIsPassword(true);
		Box->OnTextCommitted.AddDynamic(this, &UTSLoginWidget::HandlePasswordCommitted);
		return Box;
	};

	int32 Index = Body->GetChildIndex(PlayerNameTextBox) + 1;
	PasswordLabel = MakeLabel(TEXT("Txt_Password"), TEXT("PASSWORD"));
	InsertAt(Index++, PasswordLabel, LabelPadding);
	PasswordBox = MakePasswordBox(TEXT("PasswordTextBox"));
	InsertAt(Index++, PasswordBox, BoxPadding);
	ConfirmLabel = MakeLabel(TEXT("Txt_Confirm"), TEXT("PASSWORD AGAIN"));
	InsertAt(Index++, ConfirmLabel, LabelPadding);
	ConfirmBox = MakePasswordBox(TEXT("ConfirmTextBox"));
	InsertAt(Index++, ConfirmBox, BoxPadding);

	RoleRow = WidgetTree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass(), TEXT("RoleRow"));
	TraineeButton = MakeButton(TEXT("Btn_RoleTrainee"), TEXT("TRAINEE"), Style.ButtonSelectedColor);
	TraineeButton->OnClicked.AddDynamic(this, &UTSLoginWidget::HandleTraineeClicked);
	InstructorButton = MakeButton(TEXT("Btn_RoleInstructor"), TEXT("INSTRUCTOR"), Style.ButtonIdleColor);
	InstructorButton->OnClicked.AddDynamic(this, &UTSLoginWidget::HandleInstructorClicked);
	for (UButton* Button : { TraineeButton.Get(), InstructorButton.Get() })
	{
		if (UHorizontalBoxSlot* BoxSlot = RoleRow->AddChildToHorizontalBox(Button))
		{
			BoxSlot->SetPadding(FMargin(0.f, 0.f, 8.f, 0.f));
		}
	}
	InsertAt(Index++, RoleRow, BoxPadding);

	MessageText = WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), TEXT("Txt_Message"));
	MessageText->SetAutoWrapText(true);
	TSLobbyConsoleUI::SetFont(MessageText, Style.FontSize, true);
	InsertAt(Index++, MessageText, BoxPadding);

	UTextBlock* LogOutLabel = nullptr;
	LogOutButton = MakeButton(TEXT("Btn_LogOut"), TEXT("LOG OUT"), Style.ButtonIdleColor, &LogOutLabel);
	// As large as the two designer buttons above it.
	TSLobbyConsoleUI::SetFont(LogOutLabel, Style.FontSize + 2, true, 120);
	Cast<UButtonSlot>(LogOutLabel->Slot)->SetPadding(FMargin(8.f, 6.f));
	LogOutButton->OnClicked.AddDynamic(this, &UTSLoginWidget::HandleLogOutClicked);
	if (UVerticalBoxSlot* BoxSlot = Body->AddChildToVerticalBox(LogOutButton))
	{
		BoxSlot->SetPadding(FMargin(0.f, 8.f, 0.f, 0.f));
	}

	UserListSection = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass(), TEXT("UserListSection"));
	if (UVerticalBoxSlot* BoxSlot = UserListSection->AddChildToVerticalBox(MakeLabel(TEXT("Txt_Users"), TEXT("USERS"))))
	{
		BoxSlot->SetPadding(LabelPadding);
	}
	USizeBox* ListSize = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass(), TEXT("UserListSize"));
	ListSize->SetMaxDesiredHeight(230.f);
	UserList = WidgetTree->ConstructWidget<UScrollBox>(UScrollBox::StaticClass(), TEXT("UserList"));
	ListSize->AddChild(UserList);
	UserListSection->AddChildToVerticalBox(ListSize);
	InsertAt(0, UserListSection, BoxPadding);
}

void UTSLoginWidget::NativeConstruct()
{
	Super::NativeConstruct();

	if (!PlayerNameTextBox)
	{
		UE_LOG(LogTemp, Warning, TEXT("UTSLoginWidget: no Editable Text Box named 'PlayerNameTextBox' - players will use their PC name."));
		return;
	}
	PlayerNameTextBox->OnTextChanged.AddUniqueDynamic(this, &UTSLoginWidget::HandlePlayerNameChanged);

	if (UsesAccounts())
	{
		const UTSAccountSubsystem* Accounts = GetAccounts();
		// Runs again when the menu moves onto the VR panel: stay on the page that was open.
		if (Accounts->IsSignedIn())
		{
			ShowPage(Page == EPage::Users && Accounts->IsInstructor() ? EPage::Users : EPage::SignedIn);
		}
		else
		{
			ShowPage(Accounts->NeedsFirstUser() ? EPage::FirstUser : EPage::LogIn);
		}
		return;
	}

	if (const UTSAccountSubsystem* Accounts = GetAccounts(); Accounts && Accounts->RequiresLogin())
	{
		UE_LOG(LogTemp, Error, TEXT("UTSLoginWidget: 'PlayerNameTextBox' is not in a Vertical Box, so the password fields cannot be shown and nobody can log in."));
	}

	if (const UTSLocalPlayer* LocalPlayer = GetTSLocalPlayer())
	{
		// Returning to the login screen keeps the name typed last time.
		PlayerNameTextBox->SetText(FText::FromString(LocalPlayer->GetPlayerDisplayName()));
	}
	else
	{
		UE_LOG(LogTemp, Error, TEXT("UTSLoginWidget: local player is not a UTSLocalPlayer - check LocalPlayerClassName in DefaultEngine.ini and restart the editor."));
	}

	if (PlayerNameTextBox->GetHintText().IsEmpty())
	{
		PlayerNameTextBox->SetHintText(LOCTEXT("PlayerNameHint", "Player name (blank = PC name)"));
	}
}

void UTSLoginWidget::NativeDestruct()
{
	if (PlayerNameTextBox)
	{
		PlayerNameTextBox->OnTextChanged.RemoveDynamic(this, &UTSLoginWidget::HandlePlayerNameChanged);
	}

	Super::NativeDestruct();
}

void UTSLoginWidget::SetLabel(FName WidgetName, const FString& Text)
{
	if (UTextBlock* Label = Cast<UTextBlock>(GetWidgetFromName(WidgetName)))
	{
		Label->SetText(FText::FromString(Text));
	}
}

void UTSLoginWidget::ShowMessage(const FText& Text, bool bError)
{
	MessageText->SetText(Text);
	MessageText->SetColorAndOpacity(FSlateColor(bError ? Style.DangerColor : Style.TextColor));
	MessageText->SetVisibility(Text.IsEmpty() ? ESlateVisibility::Collapsed : ESlateVisibility::HitTestInvisible);
}

void UTSLoginWidget::ClearFields()
{
	PlayerNameTextBox->SetText(FText::GetEmpty());
	PasswordBox->SetText(FText::GetEmpty());
	ConfirmBox->SetText(FText::GetEmpty());
}

void UTSLoginWidget::SetNewUserRole(ETSUserRole NewRole)
{
	NewUserRole = NewRole;
	TSLobbyConsoleUI::ApplyButtonColor(TraineeButton, NewRole == ETSUserRole::Trainee ? Style.ButtonSelectedColor : Style.ButtonIdleColor, Style);
	TSLobbyConsoleUI::ApplyButtonColor(InstructorButton, NewRole == ETSUserRole::Instructor ? Style.ButtonSelectedColor : Style.ButtonIdleColor, Style);
}

void UTSLoginWidget::ShowPage(EPage NewPage)
{
	const UTSAccountSubsystem* Accounts = GetAccounts();
	Page = NewPage;
	PasswordUser.Reset();
	ClearFields();
	ShowMessage(FText::GetEmpty(), false);

	const bool bFields = Page != EPage::SignedIn;
	const bool bNewPassword = Page == EPage::FirstUser || Page == EPage::Users;
	TSLoginUI::Show(GetWidgetFromName(TEXT("Txt_NameHeader")), bFields);
	TSLoginUI::Show(PlayerNameTextBox, bFields);
	PlayerNameTextBox->SetIsReadOnly(false);
	PlayerNameTextBox->SetHintText(LOCTEXT("AccountNameHint", "Name"));
	TSLoginUI::Show(PasswordLabel, bFields);
	TSLoginUI::Show(PasswordBox, bFields);
	TSLoginUI::Show(ConfirmLabel, bNewPassword);
	TSLoginUI::Show(ConfirmBox, bNewPassword);
	TSLoginUI::Show(UserListSection, Page == EPage::Users);
	TSLoginUI::Show(RoleRow, Page == EPage::Users);
	TSLoginUI::Show(LogOutButton, Page == EPage::SignedIn);
	TSLoginUI::Show(GetWidgetFromName(TEXT("Btn_Continue")), Page == EPage::LogIn || Page == EPage::Users || (Page == EPage::SignedIn && Accounts->IsInstructor()));
	SetLabel(TEXT("Txt_NameHeader"), TEXT("NAME"));

	switch (Page)
	{
	case EPage::FirstUser:
		SetLabel(TEXT("Txt_Subtitle"), TEXT("No users on this PC yet. Create the first instructor account."));
		SetLabel(TEXT("Txt_Login"), TEXT("CREATE INSTRUCTOR"));
		break;
	case EPage::LogIn:
		SetLabel(TEXT("Txt_Subtitle"), TEXT("Log in with the account your instructor gave you."));
		SetLabel(TEXT("Txt_Login"), TEXT("LOG IN"));
		SetLabel(TEXT("Txt_Continue"), TEXT("MANAGE USERS"));
		break;
	case EPage::SignedIn:
		SetLabel(TEXT("Txt_Subtitle"), FString::Printf(TEXT("Logged in \u00B7 %s"), Accounts->IsInstructor() ? TEXT("Instructor") : TEXT("Trainee")));
		SetLabel(TEXT("Txt_Login"), TEXT("CONTINUE"));
		SetLabel(TEXT("Txt_Continue"), TEXT("MANAGE USERS"));
		ShowMessage(FText::FromString(Accounts->GetUserName()), false);
		break;
	case EPage::Users:
		SetLabel(TEXT("Txt_Subtitle"), TEXT("Users who can log in on this PC."));
		SetLabel(TEXT("Txt_NameHeader"), TEXT("ADD USER"));
		SetLabel(TEXT("Txt_Login"), TEXT("ADD USER"));
		SetLabel(TEXT("Txt_Continue"), TEXT("BACK"));
		SetNewUserRole(ETSUserRole::Trainee);
		RefreshUserList();
		break;
	}
}

void UTSLoginWidget::RefreshUserList()
{
	UserList->ClearChildren();
	RowProxies.Reset();

	const UTSAccountSubsystem* Accounts = GetAccounts();
	TArray<FTSAccount> Users;
	const ETSAccountResult Result = Accounts->GetUsers(Users);
	if (Result != ETSAccountResult::Ok)
	{
		ShowMessage(UTSAccountSubsystem::Describe(Result), true);
		return;
	}

	for (const FTSAccount& User : Users)
	{
		UTSUserRowClickProxy* Proxy = NewObject<UTSUserRowClickProxy>(this);
		Proxy->UserName = User.Name;
		Proxy->Owner = this;
		RowProxies.Add(Proxy);

		UBorder* Card = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass());
		Card->SetBrush(TSLobbyConsoleUI::MakeRoundedBrush(Style.CardColor, Style.CornerRadius));
		Card->SetPadding(FMargin(12.f, 8.f));
		UHorizontalBox* Row = WidgetTree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass());
		Card->SetContent(Row);

		UVerticalBox* Texts = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());
		UTextBlock* NameText = WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass());
		NameText->SetText(FText::FromString(User.Name));
		NameText->SetColorAndOpacity(FSlateColor(Style.TextColor));
		TSLobbyConsoleUI::SetFont(NameText, Style.FontSize, true);
		Texts->AddChildToVerticalBox(NameText);
		UTextBlock* Detail = WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass());
		Detail->SetText(FText::FromString(FString::Printf(TEXT("%s \u00B7 %s"),
			User.UserRole == ETSUserRole::Instructor ? TEXT("Instructor") : TEXT("Trainee"), *TSLoginUI::WhenText(User.LastLogin))));
		Detail->SetColorAndOpacity(FSlateColor(Style.MutedTextColor));
		TSLobbyConsoleUI::SetFont(Detail, Style.FontSize - 3, false);
		Texts->AddChildToVerticalBox(Detail);
		if (UHorizontalBoxSlot* BoxSlot = Row->AddChildToHorizontalBox(Texts))
		{
			BoxSlot->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
			BoxSlot->SetVerticalAlignment(VAlign_Center);
		}

		UButton* PasswordButton = MakeButton(NAME_None, TEXT("PASSWORD"), Style.ButtonIdleColor);
		PasswordButton->OnClicked.AddDynamic(Proxy, &UTSUserRowClickProxy::HandlePassword);
		if (UHorizontalBoxSlot* BoxSlot = Row->AddChildToHorizontalBox(PasswordButton))
		{
			BoxSlot->SetVerticalAlignment(VAlign_Center);
		}

		// Your own account cannot be removed, so it has no button for it.
		if (!User.Name.Equals(Accounts->GetUserName(), ESearchCase::IgnoreCase))
		{
			UTextBlock* Label = nullptr;
			UButton* RemoveButton = MakeButton(NAME_None, TEXT("REMOVE"), Style.ButtonBlockedColor, &Label);
			Proxy->RemoveLabel = Label;
			RemoveButton->OnClicked.AddDynamic(Proxy, &UTSUserRowClickProxy::HandleRemove);
			if (UHorizontalBoxSlot* BoxSlot = Row->AddChildToHorizontalBox(RemoveButton))
			{
				BoxSlot->SetPadding(FMargin(6.f, 0.f, 0.f, 0.f));
				BoxSlot->SetVerticalAlignment(VAlign_Center);
			}
		}

		if (UScrollBoxSlot* CardSlot = Cast<UScrollBoxSlot>(UserList->AddChild(Card)))
		{
			CardSlot->SetPadding(FMargin(0.f, 0.f, 0.f, 6.f));
		}
	}
}

void UTSLoginWidget::BeginNewPassword(const FString& UserName)
{
	ShowPage(EPage::Users);
	PasswordUser = UserName;
	PlayerNameTextBox->SetText(FText::FromString(UserName));
	PlayerNameTextBox->SetIsReadOnly(true);
	TSLoginUI::Show(RoleRow, false);
	SetLabel(TEXT("Txt_NameHeader"), TEXT("NEW PASSWORD FOR"));
	SetLabel(TEXT("Txt_Login"), TEXT("SAVE PASSWORD"));
	// BACK returns to ADD USER first.
	SetLabel(TEXT("Txt_Continue"), TEXT("CANCEL"));
}

void UTSLoginWidget::RemoveUser(const FString& UserName)
{
	const ETSAccountResult Result = GetAccounts()->RemoveUser(UserName);
	ShowPage(EPage::Users);
	const bool bOk = Result == ETSAccountResult::Ok;
	ShowMessage(bOk ? FText::FromString(UserName + TEXT(" removed.")) : UTSAccountSubsystem::Describe(Result), !bOk);
}

void UTSLoginWidget::SubmitNewUser(bool bFirstUser)
{
	UTSAccountSubsystem* Accounts = GetAccounts();
	const FString Name = PlayerNameTextBox->GetText().ToString().TrimStartAndEnd();
	const FString Password = PasswordBox->GetText().ToString();
	if (Password != ConfirmBox->GetText().ToString())
	{
		ShowMessage(FText::FromString(TEXT("The two passwords are not the same.")), true);
		return;
	}

	const bool bChange = !PasswordUser.IsEmpty();
	ETSAccountResult Result = bChange ? Accounts->SetPassword(PasswordUser, Password) : Accounts->CreateUser(Name, Password, NewUserRole);
	if (Result == ETSAccountResult::Ok && bFirstUser)
	{
		Result = Accounts->SignIn(Name, Password);
	}
	if (Result != ETSAccountResult::Ok)
	{
		ShowMessage(UTSAccountSubsystem::Describe(Result), true);
		return;
	}
	ShowPage(bFirstUser ? EPage::SignedIn : EPage::Users);
	if (!bFirstUser)
	{
		ShowMessage(FText::FromString(Name + (bChange ? TEXT(": password changed.") : TEXT(" added."))), false);
	}
}

void UTSLoginWidget::NotifyLogin()
{
	if (!UsesAccounts())
	{
		CommitPlayerName();
		OnLogin.Broadcast();
		return;
	}

	switch (Page)
	{
	case EPage::FirstUser:
		SubmitNewUser(true);
		break;
	case EPage::Users:
		SubmitNewUser(false);
		break;
	case EPage::SignedIn:
		OnLogin.Broadcast();
		break;
	case EPage::LogIn:
		if (SignInFromFields())
		{
			ShowPage(EPage::SignedIn);
			// A trainee has nothing to choose here. An instructor may want MANAGE USERS first.
			if (!GetAccounts()->IsInstructor())
			{
				OnLogin.Broadcast();
			}
		}
		break;
	}
}

bool UTSLoginWidget::SignInFromFields()
{
	const ETSAccountResult Result = GetAccounts()->SignIn(PlayerNameTextBox->GetText().ToString(), PasswordBox->GetText().ToString());
	if (Result != ETSAccountResult::Ok)
	{
		PasswordBox->SetText(FText::GetEmpty());
		ShowMessage(UTSAccountSubsystem::Describe(Result), true);
		return false;
	}
	return true;
}

void UTSLoginWidget::NotifyContinue()
{
	if (!UsesAccounts())
	{
		CommitPlayerName();
		OnContinue.Broadcast();
		return;
	}

	if (Page == EPage::LogIn)
	{
		// Managing users from the login screen still takes an instructor's name and password.
		if (SignInFromFields())
		{
			if (GetAccounts()->IsInstructor())
			{
				ShowPage(EPage::Users);
			}
			else
			{
				GetAccounts()->SignOut();
				ShowPage(EPage::LogIn);
				ShowMessage(FText::FromString(TEXT("Only an instructor can manage users.")), true);
			}
		}
	}
	else if (Page == EPage::SignedIn && GetAccounts()->IsInstructor())
	{
		ShowPage(EPage::Users);
	}
	else if (Page == EPage::Users)
	{
		ShowPage(PasswordUser.IsEmpty() ? EPage::SignedIn : EPage::Users);
	}
}

void UTSLoginWidget::HandleLogOutClicked()
{
	GetAccounts()->SignOut();
	ShowPage(EPage::LogIn);
}

void UTSLoginWidget::HandlePasswordCommitted(const FText& Text, ETextCommit::Type CommitMethod)
{
	// Enter in the last visible password box presses the main button.
	const bool bHasConfirm = ConfirmBox->GetVisibility() == ESlateVisibility::Visible;
	if (CommitMethod == ETextCommit::OnEnter && (!bHasConfirm || !ConfirmBox->GetText().IsEmpty()))
	{
		NotifyLogin();
	}
}

void UTSLoginWidget::CommitPlayerName()
{
	const UTSAccountSubsystem* Accounts = GetAccounts();
	if (!PlayerNameTextBox || (Accounts && Accounts->RequiresLogin()))
	{
		return;
	}

	if (UTSLocalPlayer* LocalPlayer = GetTSLocalPlayer())
	{
		LocalPlayer->SetPlayerDisplayName(PlayerNameTextBox->GetText().ToString());
	}
}

void UTSLoginWidget::HandlePlayerNameChanged(const FText& Text)
{
	// Hard cap while typing so the player sees exactly what will be sent (the server clamps too).
	const FString Typed = Text.ToString();
	if (Typed.Len() > UTSLocalPlayer::MaxPlayerNameLength)
	{
		PlayerNameTextBox->SetText(FText::FromString(Typed.Left(UTSLocalPlayer::MaxPlayerNameLength)));
	}

	CommitPlayerName();
}

#undef LOCTEXT_NAMESPACE
