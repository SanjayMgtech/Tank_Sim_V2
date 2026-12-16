// A dropdown in the house look (docs/claude/ui-style.md): idle-button field, card-coloured list, the
// current row green. A subclass only because UComboBoxString's construction-time setters (font,
// foreground, focusable) are protected. Call ApplyConsoleStyle before the widget is first built.
#pragma once

#include "CoreMinimal.h"
#include "Components/ComboBoxString.h"
#include "UI/TSRoleDebugRowWidget.h"
#include "TSConsoleDropdown.generated.h"

UCLASS()
class UTSConsoleDropdown : public UComboBoxString
{
	GENERATED_BODY()

public:
	// Not focusable, for the same WASD reason as every console button
	// (UTSRoleDebugRowWidget::MakeButtonNonFocusable).
	void ApplyConsoleStyle(const FTSLobbyConsoleStyle& Style, int32 FontSize);
};
