// auth.h - local accounts for KOPAC colibry, plus Google identities confirmed by OAuth.
//
// Everything lives on this PC: %LOCALAPPDATA%\KOPAC colibry\accounts.txt is a DPAPI
// blob for this Windows user holding PBKDF2-HMAC-SHA256 hashes with a random
// per-account salt, never a password, and its DACL names that user alone. A file that
// will not open (edited outside the app, damaged, sealed for someone else) is reported
// rather than read as "no accounts". A remembered account keeps its address in
// remembered.txt and its password in Windows Credential Manager, and "Keep me signed
// in" is sealed the same way as the store.
//
// Failed sign-ins are counted per address in attempts.txt, so the throttle survives a
// restart of the app. Credential failures are deliberately indistinguishable: an
// unknown address costs the same work and earns the same sentence as a wrong password.
#pragma once

#include <windows.h>

#include <string>
#include <vector>

namespace kopac {

/// How a person signed in. A local account is an email and password kept on this PC; a
/// Google or Microsoft account is an address the provider confirmed through OAuth.
enum class AccountKind { Local, Google, Microsoft };

struct Account {
    AccountKind kind = AccountKind::Local;
    std::wstring name;   // the local email, or the address the provider confirmed
};

enum class AuthStatus {
    Ok,
    EmptyEmail,
    EmailSyntax,        // shape is wrong: no @, empty parts, bad label
    EmailTooLong,
    EmailLocalTooLong,
    EmailNonAscii,
    EmailDisposable,    // throwaway mailbox provider
    EmailUnknownTld,    // last label is not a real-looking TLD
    PasswordTooShort,
    PasswordTooLong,
    PasswordTooCommon,
    PasswordIsEmail,
    NameTaken,
    BadCredentials,     // one answer for "no such account" and "wrong password"
    TooManyAttempts,    // throttled; the caller may pass retryAfterSeconds
    StorageError
};

constexpr int kMinPasswordLength = 10;
constexpr int kMaxPasswordLength = 128;

/// Seconds a person must wait after `failures` consecutive failures: none for the
/// first four, then 30 s doubling per failure, capped at 15 minutes.
int AuthRetryDelay(int failures) noexcept;

/// A sentence for the sign-in screen. Never empty for a failure.
const wchar_t* AuthStatusMessage(AuthStatus status) noexcept;

/// Trims, folds to lower case and drops a trailing dot. An address is stored and
/// compared in this form, so capitalisation never makes a second account.
std::wstring NormalizeEmail(const std::wstring& raw);

/// Empty when the address is acceptable, otherwise the reason.
AuthStatus ValidateEmail(const std::wstring& raw);

/// "did you mean gmial.com -> gmail.com" when a common domain typo is recognised,
/// otherwise empty. The UI offers it as one click.
std::wstring SuggestEmailFix(const std::wstring& raw);

/// Empty when the password is acceptable.
AuthStatus ValidatePassword(const std::wstring& email, const std::wstring& password);

/// %LOCALAPPDATA%\KOPAC colibry\accounts.txt, or $KOPAC_AUTH_DIR\accounts.txt
/// when that variable is set (the headless tests use a scratch folder).
std::wstring AuthStorePath();

AuthStatus AuthCreateLocalAccount(const std::wstring& email, const std::wstring& password);

/// Signs in. `retryAfterSeconds`, when given, receives the remaining wait after a
/// failure that crossed the throttle (0 otherwise). Credential failures always
/// report BadCredentials, whether or not the address exists on this PC.
AuthStatus AuthSignInLocal(const std::wstring& email, const std::wstring& password, Account& out,
                           int* retryAfterSeconds = nullptr);

/// Replaces the password after proving the current one.
AuthStatus AuthChangePassword(const std::wstring& email, const std::wstring& currentPassword,
                              const std::wstring& newPassword);

/// Deletes the account from this PC after proving the password (a Google profile
/// has no password to prove). Files and settings are untouched.
AuthStatus AuthRemoveAccount(const std::wstring& email, const std::wstring& password);

/// Deletes the account with no proof. Only the "forgot everything" reset uses it:
/// a local store has no recovery channel, so this is a reset by the person at the
/// keyboard, not a security boundary (it refuses when the store will not open).
AuthStatus AuthResetAccount(const std::wstring& email);

/// Records an address Google has verified and fills `out`. A write failure does not
/// fail the sign-in; the identity is already proven by the token.
AuthStatus AuthRecordGoogleAccount(const std::wstring& email, Account& out);

/// Records an address Microsoft has verified. Only a personal Microsoft account gets
/// this far, because the sign-in runs on the consumers tenant.
AuthStatus AuthRecordMicrosoftAccount(const std::wstring& email, Account& out);

/// True when this PC already has an account for `email` (any kind).
bool AuthHasAccount(const std::wstring& email);

// ---- Remembered accounts ----
//
// "Remember me on this PC" keeps local accounts for one-press sign-in. The names live
// in %LOCALAPPDATA%\KOPAC colibry\remembered.txt, most recently used first, at most
// eight; each password lives in Windows Credential Manager sealed for this Windows
// user, never in a file. A provider account has no password to keep here.

struct RememberedAccount {
    std::wstring name;
    bool hasPassword = false;
};

/// Remembered accounts, most recently used first.
std::vector<RememberedAccount> AuthRememberedAccounts();

/// Remembers a local account after a successful sign-in: stores the password in
/// Credential Manager and moves the address to the front of the list.
AuthStatus AuthRememberLocalAccount(const std::wstring& email, const std::wstring& password);

/// The password saved for a remembered account; false when none is stored, so the
/// person types it as usual.
bool AuthSavedPassword(const std::wstring& email, std::wstring& outPassword);

/// Forgets the account: deletes the saved password and drops the address.
void AuthForgetAccount(const std::wstring& email);

/// The session kept between launches. Signing in with "Keep me signed in" writes one -
/// sealed with DPAPI for this Windows user, holding the address and a fingerprint of the
/// account record, never the password - so the console opens signed in until the person
/// signs out. Changing the password rewrites the salt and the hash, and removing the
/// account deletes the record, so either makes the session stale and the card comes back.
bool AuthKeepSession(const std::wstring& email);
/// The account a kept session names, still valid on this PC. False when there is no
/// session, when it was signed out, or when the account behind it changed.
bool AuthSessionAccount(Account& out);
void AuthEndSession();

std::wstring AuthUtcNow();

}  // namespace kopac
