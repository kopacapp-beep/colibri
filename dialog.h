// dialog.h - the console's own question card. A stock message box would leave the
// palette and label its buttons Yes and No; this one is drawn from the same controls
// as the rest of the app, and the button that goes ahead carries the action's name.
#pragma once

#include <windows.h>

#include <string>

namespace kopac {

/// Asks a yes/no question over `owner` and returns true when the action was chosen.
/// `action` is that button's label ("Delete model", "Quit", "Add folder"); `danger`
/// paints it in the danger colour. Cancel, Escape and the close box all answer no,
/// and the keyboard starts on Cancel.
bool ConfirmAction(HWND owner, const std::wstring& title, const std::wstring& text,
                   const std::wstring& action, bool danger = false);

}  // namespace kopac
