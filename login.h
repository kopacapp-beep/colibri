// login.h - the sign-in window that stands in front of the console.
//
// Accounts are local to this PC (see auth.h). "Continue with Google" runs
// Google's installed-app OAuth flow in the system browser and returns through a
// popup card, so no password ever passes through this program.
#pragma once

#include <windows.h>

#include "auth.h"

namespace kopac {

struct LoginOutcome {
    bool signedIn = false;
    Account account;
};

/// Shows the sign-in window and blocks until it closes. On success the outcome
/// carries the account; on cancel or close it carries nothing.
LoginOutcome RunLogin(HINSTANCE instance);

}  // namespace kopac
