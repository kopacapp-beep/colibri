// account_dialog.h - the two small modal cards behind the Settings page:
// change this PC's password, or remove the account.
#pragma once

#include <windows.h>

#include "auth.h"

namespace kopac {

/// Returns true when the password was replaced.
bool RunChangePassword(HWND owner, const Account& account);

/// Returns true when the account was removed (its password is required for a local
/// account; a Google profile is removed after a plain confirmation).
bool RunRemoveAccount(HWND owner, const Account& account);

}  // namespace kopac
