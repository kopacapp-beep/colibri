// auth.cpp - see auth.h. Account storage follows the KOPAC PAD reference module:
// one record per line, fields separated by '|', hashes only.
#include "auth.h"

#include <aclapi.h>
#include <bcrypt.h>
#include <dpapi.h>
#include <shlobj.h>
#include <wincred.h>

#include <algorithm>
#include <ctime>
#include <cwctype>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>


namespace kopac {
namespace {

constexpr ULONG kDefaultIterations = 210000;
constexpr size_t kSaltBytes = 16;
constexpr size_t kHashBytes = 32;
constexpr size_t kMaxEmailLength = 254;
constexpr size_t kMaxRemembered = 8;

/// The work factor belongs in the stored record, but tests would take minutes at
/// 210 000 rounds, so $KOPAC_AUTH_ITER may lower it for a scratch store only.
ULONG Iterations()
{
    static const ULONG value = [] {
        wchar_t buffer[16] = {0};
        if (GetEnvironmentVariableW(L"KOPAC_AUTH_ITER", buffer, 16) > 0) {
            const ULONG parsed = (ULONG)wcstoul(buffer, nullptr, 10);
            if (parsed >= 1 && parsed <= 1000000)
                return parsed;
        }
        return kDefaultIterations;
    }();
    return value;
}

long long NowUnix() { return (long long)time(nullptr); }

std::string ToUtf8(const std::wstring& text)
{
    if (text.empty())
        return {};
    const int need = WideCharToMultiByte(CP_UTF8, 0, text.data(), (int)text.size(), nullptr, 0,
                                         nullptr, nullptr);
    std::string out(need > 0 ? (size_t)need : 0, '\0');
    if (need > 0)
        WideCharToMultiByte(CP_UTF8, 0, text.data(), (int)text.size(), out.data(), need, nullptr,
                            nullptr);
    return out;
}

std::wstring FromUtf8(const std::string& text)
{
    if (text.empty())
        return {};
    const int need = MultiByteToWideChar(CP_UTF8, 0, text.data(), (int)text.size(), nullptr, 0);
    std::wstring out(need > 0 ? (size_t)need : 0, L'\0');
    if (need > 0)
        MultiByteToWideChar(CP_UTF8, 0, text.data(), (int)text.size(), out.data(), need);
    return out;
}

std::wstring Lower(std::wstring text)
{
    for (wchar_t& c : text)
        c = (wchar_t)towlower(c);
    return text;
}

std::wstring Trim(const std::wstring& text)
{
    size_t a = 0, b = text.size();
    while (a < b && iswspace(text[a]))
        ++a;
    while (b > a && iswspace(text[b - 1]))
        --b;
    return text.substr(a, b - a);
}

std::string Hex(const std::vector<unsigned char>& bytes)
{
    static const char digits[] = "0123456789abcdef";
    std::string out;
    for (unsigned char b : bytes) {
        out += digits[b >> 4];
        out += digits[b & 15];
    }
    return out;
}

std::vector<unsigned char> Unhex(const std::string& text)
{
    std::vector<unsigned char> out;
    const auto value = [](char c) -> int {
        if (c >= '0' && c <= '9')
            return c - '0';
        if (c >= 'a' && c <= 'f')
            return c - 'a' + 10;
        if (c >= 'A' && c <= 'F')
            return c - 'A' + 10;
        return -1;
    };
    if (text.size() % 2)
        return out;
    for (size_t i = 0; i + 1 < text.size(); i += 2) {
        const int hi = value(text[i]), lo = value(text[i + 1]);
        if (hi < 0 || lo < 0)
            return {};
        out.push_back((unsigned char)(hi * 16 + lo));
    }
    return out;
}

bool Random(void* buffer, size_t bytes)
{
    return BCryptGenRandom(nullptr, (PUCHAR)buffer, (ULONG)bytes,
                           BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0;
}

bool DeriveHash(const std::wstring& password, const std::vector<unsigned char>& salt,
                ULONG iterations, std::vector<unsigned char>& hash)
{
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr,
                                    BCRYPT_ALG_HANDLE_HMAC_FLAG) != 0)
        return false;
    hash.assign(kHashBytes, 0);
    // PBKDF2 needs the password as UTF-8 bytes, so non-ASCII passwords hash the
    // same way on every machine.
    const std::string utf8 = ToUtf8(password);
    const NTSTATUS status = BCryptDeriveKeyPBKDF2(
        algorithm, (PUCHAR)utf8.data(), (ULONG)utf8.size(), (PUCHAR)salt.data(), (ULONG)salt.size(),
        iterations, hash.data(), (ULONG)hash.size(), 0);
    BCryptCloseAlgorithmProvider(algorithm, 0);
    return status == 0;
}

bool SameBytes(const std::vector<unsigned char>& a, const std::vector<unsigned char>& b)
{
    if (a.size() != b.size())
        return false;
    unsigned char diff = 0;
    for (size_t i = 0; i < a.size(); ++i)
        diff |= (unsigned char)(a[i] ^ b[i]);
    return diff == 0;
}

// ---- Address rules ----

bool IsAsciiLetter(wchar_t c) { return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z'); }
bool IsDigit(wchar_t c) { return c >= L'0' && c <= L'9'; }

/// RFC 5322 atext, minus quoting: the characters a plain address may use before
/// the '@'. Letters from any script are allowed so an international address can
/// still be typed; spaces and symbols outside this set are not.
bool IsLocalChar(wchar_t c)
{
    if (IsAsciiLetter(c) || IsDigit(c))
        return true;
    switch (c) {
    case L'.': case L'!': case L'#': case L'$': case L'%': case L'&': case L'\'':
    case L'*': case L'+': case L'-': case L'/': case L'=': case L'?': case L'^':
    case L'_': case L'`': case L'{': case L'|': case L'}': case L'~':
        return true;
    default:
        return c > 127 && iswalnum(c) != 0;
    }
}

/// A domain label: letters, digits and inner hyphens. Underscores, leading or
/// trailing hyphens and empty labels are rejected, as the DNS requires.
bool IsValidLabel(const std::wstring& label)
{
    if (label.empty() || label.size() > 63)
        return false;
    if (label.front() == L'-' || label.back() == L'-')
        return false;
    for (wchar_t c : label) {
        if (c == L'-' || IsAsciiLetter(c) || IsDigit(c))
            continue;
        if (c > 127 && iswalnum(c) != 0)
            continue;
        return false;
    }
    return true;
}

/// The last label: at least two characters and no digits at all, which is what
/// every real top-level domain looks like ("co", "com", "xn--p1ai" aside).
bool IsValidTld(const std::wstring& tld)
{
    if (tld.size() < 2)
        return false;
    for (wchar_t c : tld) {
        if (IsDigit(c) || c == L'-')
            return false;
        if (!(IsAsciiLetter(c) || (c > 127 && iswalnum(c) != 0)))
            return false;
    }
    return true;
}

const wchar_t* const kDisposableDomains[] = {
    L"mailinator.com", L"guerrillamail.com", L"10minutemail.com", L"tempmail.com",
    L"throwawaymail.com", L"yopmail.com", L"sharklasers.com", L"trashmail.com",
    L"getnada.com", L"dispostable.com", L"maildrop.cc", L"fakeinbox.com",
    L"temp-mail.org", L"spam4.me", L"mintemail.com", L"mailnesia.com",
};

struct TypoFix {
    const wchar_t* wrong;
    const wchar_t* right;
};

const TypoFix kDomainTypos[] = {
    {L"gmial.com", L"gmail.com"},    {L"gmai.com", L"gmail.com"},
    {L"gamil.com", L"gmail.com"},    {L"gmail.co", L"gmail.com"},
    {L"gmail.con", L"gmail.com"},    {L"gmail.cm", L"gmail.com"},
    {L"gmail.comm", L"gmail.com"},   {L"gnail.com", L"gmail.com"},
    {L"hotmial.com", L"hotmail.com"}, {L"hotmai.com", L"hotmail.com"},
    {L"hotmal.com", L"hotmail.com"}, {L"hotmail.co", L"hotmail.com"},
    {L"outlok.com", L"outlook.com"}, {L"outllook.com", L"outlook.com"},
    {L"outlook.co", L"outlook.com"}, {L"yaho.com", L"yahoo.com"},
    {L"yahooo.com", L"yahoo.com"},   {L"yahoo.co", L"yahoo.com"},
    {L"icloud.co", L"icloud.com"},   {L"iclod.com", L"icloud.com"},
    {L"prtonmail.com", L"protonmail.com"}, {L"protonmai.com", L"protonmail.com"},
};

const wchar_t* const kCommonPasswords[] = {
    L"password", L"password1", L"password123", L"passw0rd", L"1234567890", L"123456789",
    L"12345678", L"qwertyuiop", L"qwerty123", L"iloveyou", L"admin123", L"letmein",
    L"welcome", L"monkey", L"dragon", L"abc123", L"11111111", L"football", L"baseball",
    L"sunshine", L"princess", L"superman", L"trustno1", L"1q2w3e4r", L"changeme",
};

// ---- Account store ----
//
// accounts.txt is a DPAPI blob for this Windows user, not a text file: the records
// inside are the same lines as before, but another account on the PC cannot read them,
// and nobody can edit them without the seal failing. The file also carries a DACL that
// names only this user, with inheritance removed.
//
// Two limits are deliberate and documented in the README: an administrator can still
// take ownership of the file, and the "forgot the password" reset deletes a record on
// the word of whoever is at the keyboard.

struct Record {
    std::vector<std::string> fields;
};

std::mutex s_storeLock;

// The entropy ties a blob to this store: a sealed file from somewhere else - another
// app, another PC - will not open here even for the same Windows user.
const wchar_t kStoreEntropy[] = L"KOPAC colibry accounts";

bool ReadBytes(const std::wstring& path, std::string& out)
{
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return false;
    out.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    return true;
}

bool WriteBytes(const std::wstring& path, const std::string& bytes)
{
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file)
        return false;
    file.write(bytes.data(), (std::streamsize)bytes.size());
    const bool ok = file.good();
    file.close();
    return ok;
}

bool SealStore(const std::string& text, std::string& sealed)
{
    DATA_BLOB entropy = {(DWORD)(wcslen(kStoreEntropy) * sizeof(wchar_t)), (BYTE*)kStoreEntropy};
    DATA_BLOB in = {(DWORD)text.size(), (BYTE*)(text.empty() ? "" : text.data())};
    DATA_BLOB out = {};
    if (!CryptProtectData(&in, L"KOPAC colibry accounts", &entropy, nullptr, nullptr,
                          CRYPTPROTECT_UI_FORBIDDEN, &out))
        return false;
    sealed.assign((const char*)out.pbData, out.cbData);
    LocalFree(out.pbData);
    return true;
}

bool OpenStore(const std::string& sealed, std::string& text)
{
    DATA_BLOB entropy = {(DWORD)(wcslen(kStoreEntropy) * sizeof(wchar_t)), (BYTE*)kStoreEntropy};
    DATA_BLOB in = {(DWORD)sealed.size(), (BYTE*)sealed.data()};
    DATA_BLOB out = {};
    if (!CryptUnprotectData(&in, nullptr, &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out))
        return false;
    text.assign((const char*)out.pbData, out.cbData);
    LocalFree(out.pbData);
    return true;
}

/// A sealed store starts with DPAPI's version DWORD (1); the text file this app wrote
/// before it starts with '#'. One byte tells them apart, which is what lets a damaged
/// or foreign store be reported instead of being read as "no accounts here".
bool LooksSealed(const std::string& bytes)
{
    return !bytes.empty() && (unsigned char)bytes[0] == 0x01;
}

/// Only this Windows user gets access, and only to this file: the folder's inherited
/// entries (SYSTEM, Administrators, whatever a domain hands out) are dropped.
bool RestrictToOwner(const std::wstring& path)
{
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return false;
    DWORD needed = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &needed);
    std::vector<unsigned char> buffer(needed ? needed : 1);
    const bool have = needed > 0 &&
                      GetTokenInformation(token, TokenUser, buffer.data(), needed, &needed) != FALSE;
    CloseHandle(token);
    if (!have)
        return false;

    EXPLICIT_ACCESSW entry = {};
    entry.grfAccessPermissions = FILE_ALL_ACCESS;
    entry.grfAccessMode = SET_ACCESS;
    entry.grfInheritance = NO_INHERITANCE;
    entry.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    entry.Trustee.TrusteeType = TRUSTEE_IS_USER;
    entry.Trustee.ptstrName = (LPWSTR)((TOKEN_USER*)buffer.data())->User.Sid;

    PACL acl = nullptr;
    if (SetEntriesInAclW(1, &entry, nullptr, &acl) != ERROR_SUCCESS)
        return false;
    const DWORD code = SetNamedSecurityInfoW((LPWSTR)path.c_str(), SE_FILE_OBJECT,
                                             DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                                             nullptr, nullptr, acl, nullptr);
    LocalFree(acl);
    return code == ERROR_SUCCESS;
}

bool SaveRecords(const std::vector<Record>& records);

/// False means the file is there but does not open as this store: changed outside the
/// app, damaged, or sealed for another Windows user. Callers report that instead of
/// treating it as an empty store, so a mangled file cannot quietly become "no accounts".
bool LoadRecords(std::vector<Record>& records)
{
    records.clear();
    std::string bytes;
    if (!ReadBytes(AuthStorePath(), bytes))
        return true;   // no store yet: a fresh PC, not a broken one
    std::string text;
    bool legacy = false;
    if (LooksSealed(bytes)) {
        if (!OpenStore(bytes, text))
            return false;
    } else {
        text = bytes;
        legacy = true;
    }

    std::stringstream lines(text);
    std::string line;
    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty() || line[0] == '#')
            continue;
        Record record;
        std::stringstream parts(line);
        std::string field;
        while (std::getline(parts, field, '|'))
            record.fields.push_back(field);
        records.push_back(record);
    }

    // A store written by a build before sealing is rewritten sealed on the first read,
    // so the plain-text window closes without waiting for the next account change.
    if (legacy && !records.empty())
        SaveRecords(records);
    return true;
}

bool SaveRecords(const std::vector<Record>& records)
{
    const std::wstring path = AuthStorePath();
    const std::wstring folder = path.substr(0, path.find_last_of(L'\\'));
    CreateDirectoryW(folder.c_str(), nullptr);

    std::string text = "# KOPAC colibry accounts. Passwords are stored as PBKDF2-SHA256 hashes only.\n";
    for (const Record& record : records) {
        for (size_t i = 0; i < record.fields.size(); ++i) {
            if (i)
                text += '|';
            text += record.fields[i];
        }
        text += '\n';
    }

    std::string sealed;
    if (!SealStore(text, sealed))
        return false;
    const std::wstring temp = path + L".tmp";
    if (!WriteBytes(temp, sealed))
        return false;
    // A scanner can hold the file it has just seen written, so the swap retries.
    for (int attempt = 0; attempt < 20; ++attempt) {
        if (MoveFileExW(temp.c_str(), path.c_str(),
                        MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED |
                            MOVEFILE_WRITE_THROUGH)) {
            RestrictToOwner(path);
            return true;
        }
        const DWORD error = GetLastError();
        if (error != ERROR_SHARING_VIOLATION && error != ERROR_ACCESS_DENIED &&
            error != ERROR_LOCK_VIOLATION)
            break;
        Sleep(50);
    }
    DeleteFileW(temp.c_str());
    return false;
}

Record* FindRecord(std::vector<Record>& records, const char* kind, const std::wstring& name)
{
    const std::string key = ToUtf8(Lower(name));
    for (Record& record : records) {
        if (record.fields.size() >= 2 && record.fields[0] == kind &&
            ToUtf8(Lower(FromUtf8(record.fields[1]))) == key)
            return &record;
    }
    return nullptr;
}

std::wstring DataFolder()
{
    // Tests point the store at a scratch folder instead of the real one.
    wchar_t forced[MAX_PATH] = {0};
    if (GetEnvironmentVariableW(L"KOPAC_AUTH_DIR", forced, MAX_PATH) > 0 && forced[0])
        return forced;

    PWSTR local = nullptr;
    std::wstring path;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local)) && local)
        path = local;
    CoTaskMemFree(local);
    if (path.empty())
        path = L".";
    return path + L"\\KOPAC colibry";
}

}  // namespace

// ---- Messages ----

const wchar_t* AuthStatusMessage(AuthStatus status) noexcept
{
    switch (status) {
    case AuthStatus::Ok:
        return L"";
    case AuthStatus::EmptyEmail:
        return L"Type the email address you want to use.";
    case AuthStatus::EmailSyntax:
        return L"That email address is not complete. Use the form name@example.com.";
    case AuthStatus::EmailTooLong:
        return L"That email address is longer than 254 characters.";
    case AuthStatus::EmailLocalTooLong:
        return L"The part before @ can be at most 64 characters.";
    case AuthStatus::EmailNonAscii:
        return L"Use letters, digits and the usual . _ + - in the name before @.";
    case AuthStatus::EmailDisposable:
        return L"Throwaway mailboxes cannot be used. Sign in with a mailbox you keep.";
    case AuthStatus::EmailUnknownTld:
        return L"That last part after the dot does not look like a domain ending.";
    case AuthStatus::PasswordTooShort:
        return L"Use at least 10 characters for the password.";
    case AuthStatus::PasswordTooLong:
        return L"Keep the password under 128 characters.";
    case AuthStatus::PasswordTooCommon:
        return L"That password is one of the first ones anyone tries. Pick another.";
    case AuthStatus::PasswordIsEmail:
        return L"The password cannot be your email address.";
    case AuthStatus::NameTaken:
        return L"An account with that address already exists on this PC. Sign in instead.";
    case AuthStatus::BadCredentials:
        // One sentence for both causes on purpose: it must not say who has an account.
        return L"That email and password do not match. Check both and try again.";
    case AuthStatus::TooManyAttempts:
        return L"Too many attempts. Wait a moment before trying again.";
    case AuthStatus::StorageError:
        return L"The account store could not be read or written. If accounts.txt in "
               L"%LOCALAPPDATA%\\KOPAC colibry was damaged or changed by another program, "
               L"delete it to start over: the accounts in it are unreadable either way.";
    }
    return L"";
}

// ---- Address rules ----

std::wstring NormalizeEmail(const std::wstring& raw)
{
    // Every provider treats the address as case-insensitive, so the whole thing
    // is folded to lower case: Ada@Example.com and ada@example.com are one account.
    std::wstring text = Lower(Trim(raw));
    while (!text.empty() && text.back() == L'.')
        text.pop_back();
    return text;
}

AuthStatus ValidateEmail(const std::wstring& raw)
{
    const std::wstring text = NormalizeEmail(raw);
    if (text.empty())
        return AuthStatus::EmptyEmail;
    if (text.size() > kMaxEmailLength)
        return AuthStatus::EmailTooLong;
    const size_t at = text.find(L'@');
    if (at == std::wstring::npos || at == 0 || text.find(L'@', at + 1) != std::wstring::npos)
        return AuthStatus::EmailSyntax;

    const std::wstring local = text.substr(0, at);
    const std::wstring domain = text.substr(at + 1);
    if (local.size() > 64)
        return AuthStatus::EmailLocalTooLong;
    if (local.front() == L'.' || local.back() == L'.' || local.find(L"..") != std::wstring::npos)
        return AuthStatus::EmailSyntax;
    for (wchar_t c : local) {
        if (c == L' ' || c == L'\t')
            return AuthStatus::EmailSyntax;
        if (!IsLocalChar(c))
            return AuthStatus::EmailNonAscii;
    }

    if (domain.empty() || domain.front() == L'.' || domain.back() == L'.' ||
        domain.find(L"..") != std::wstring::npos)
        return AuthStatus::EmailSyntax;
    if (domain.find(L'.') == std::wstring::npos)
        return AuthStatus::EmailSyntax;  // a mailbox host always has a dot

    std::wstring tld;
    size_t start = 0;
    for (;;) {
        const size_t dot = domain.find(L'.', start);
        const std::wstring label =
            domain.substr(start, dot == std::wstring::npos ? std::wstring::npos : dot - start);
        if (!IsValidLabel(label))
            return AuthStatus::EmailSyntax;
        if (dot == std::wstring::npos) {
            tld = label;
            break;
        }
        start = dot + 1;
        if (start >= domain.size())
            return AuthStatus::EmailSyntax;
    }
    if (!IsValidTld(tld))
        return AuthStatus::EmailUnknownTld;

    for (const wchar_t* known : kDisposableDomains) {
        if (domain == known)
            return AuthStatus::EmailDisposable;
    }
    return AuthStatus::Ok;
}

std::wstring SuggestEmailFix(const std::wstring& raw)
{
    const std::wstring text = NormalizeEmail(raw);
    const size_t at = text.rfind(L'@');
    if (at == std::wstring::npos || at + 1 >= text.size())
        return {};
    const std::wstring local = text.substr(0, at);
    const std::wstring domain = text.substr(at + 1);
    for (const TypoFix& fix : kDomainTypos) {
        if (domain == fix.wrong) {
            const std::wstring fixed = local + L"@" + fix.right;
            if (ValidateEmail(fixed) == AuthStatus::Ok)
                return NormalizeEmail(fixed);
        }
    }
    return {};
}

AuthStatus ValidatePassword(const std::wstring& email, const std::wstring& password)
{
    if ((int)password.size() < kMinPasswordLength)
        return AuthStatus::PasswordTooShort;
    if ((int)password.size() > kMaxPasswordLength)
        return AuthStatus::PasswordTooLong;
    if (!email.empty() && Lower(password) == Lower(NormalizeEmail(email)))
        return AuthStatus::PasswordIsEmail;
    const std::wstring lowered = Lower(password);
    for (const wchar_t* common : kCommonPasswords) {
        if (lowered == common)
            return AuthStatus::PasswordTooCommon;
    }
    return AuthStatus::Ok;
}

// ---- Store ----

std::wstring AuthStorePath() { return DataFolder() + L"\\accounts.txt"; }

std::wstring AuthUtcNow()
{
    SYSTEMTIME now = {};
    GetSystemTime(&now);
    wchar_t buffer[32];
    swprintf_s(buffer, L"%04u-%02u-%02uT%02u:%02u:%02uZ", now.wYear, now.wMonth, now.wDay,
               now.wHour, now.wMinute, now.wSecond);
    return buffer;
}

AuthStatus AuthCreateLocalAccount(const std::wstring& rawEmail, const std::wstring& password)
{
    const std::wstring email = NormalizeEmail(rawEmail);
    if (const AuthStatus check = ValidateEmail(email); check != AuthStatus::Ok)
        return check;
    if (const AuthStatus check = ValidatePassword(email, password); check != AuthStatus::Ok)
        return check;
    std::lock_guard<std::mutex> lock(s_storeLock);
    std::vector<Record> records;
    if (!LoadRecords(records))
        return AuthStatus::StorageError;
    if (FindRecord(records, "local", email))
        return AuthStatus::NameTaken;
    std::vector<unsigned char> salt(kSaltBytes), hash;
    if (!Random(salt.data(), salt.size()) || !DeriveHash(password, salt, Iterations(), hash))
        return AuthStatus::StorageError;
    Record record;
    record.fields = {"local", ToUtf8(email), std::to_string(Iterations()), Hex(salt), Hex(hash),
                     ToUtf8(AuthUtcNow())};
    records.push_back(record);
    return SaveRecords(records) ? AuthStatus::Ok : AuthStatus::StorageError;
}

// ---- Failure throttle ----
//
// One line per address: email|failures|unix-second-when-the-next-try-is-allowed.
// The file is as private as the account list, and it is what makes a restart of the
// app no help to someone guessing a password.
namespace {

struct Attempt {
    std::wstring email;
    int failures = 0;
    long long until = 0;
};

std::wstring AttemptsPath() { return DataFolder() + L"\\attempts.txt"; }

std::vector<Attempt> LoadAttempts()
{
    std::vector<Attempt> attempts;
    std::ifstream file(AttemptsPath(), std::ios::binary);
    if (!file)
        return attempts;
    std::string line;
    while (std::getline(file, line)) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty() || line[0] == '#')
            continue;
        std::stringstream parts(line);
        std::string email, failures, until;
        if (!std::getline(parts, email, '|') || !std::getline(parts, failures, '|') ||
            !std::getline(parts, until, '|'))
            continue;
        Attempt attempt;
        attempt.email = Lower(FromUtf8(email));
        attempt.failures = (int)strtol(failures.c_str(), nullptr, 10);
        attempt.until = (long long)strtoll(until.c_str(), nullptr, 10);
        attempts.push_back(attempt);
    }
    return attempts;
}

void SaveAttempts(const std::vector<Attempt>& attempts)
{
    CreateDirectoryW(DataFolder().c_str(), nullptr);
    const std::wstring path = AttemptsPath();
    const std::wstring temp = path + L".tmp";
    {
        std::ofstream file(temp, std::ios::binary | std::ios::trunc);
        if (!file)
            return;
        file << "# KOPAC colibry sign-in throttle. Delete this file to clear a lockout.\n";
        for (const Attempt& attempt : attempts) {
            if (attempt.until > 0 && attempt.until < NowUnix() - 86400)
                continue;   // stale rows are dropped as the file is rewritten
            file << ToUtf8(attempt.email) << '|' << attempt.failures << '|' << attempt.until
                 << '\n';
        }
    }
    MoveFileExW(temp.c_str(), path.c_str(),
                MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED | MOVEFILE_WRITE_THROUGH);
}

}  // namespace

int AuthRetryDelay(int failures) noexcept
{
    if (failures < 5)
        return 0;
    const int doublings = failures - 5;
    if (doublings >= 5)
        return 900;
    return 30 * (1 << doublings);   // 30, 60, 120, 240, 480 … capped at 900
}

AuthStatus AuthSignInLocal(const std::wstring& rawEmail, const std::wstring& password, Account& out,
                           int* retryAfterSeconds)
{
    if (retryAfterSeconds)
        *retryAfterSeconds = 0;
    const std::wstring email = NormalizeEmail(rawEmail);
    std::vector<Record> records;
    std::vector<Attempt> attempts;
    bool readable = true;
    {
        std::lock_guard<std::mutex> lock(s_storeLock);
        readable = LoadRecords(records);
        attempts = LoadAttempts();
    }
    if (!readable)
        return AuthStatus::StorageError;

    const long long now = NowUnix();
    for (const Attempt& attempt : attempts) {
        if (attempt.email == email && attempt.until > now) {
            if (retryAfterSeconds)
                *retryAfterSeconds = (int)(attempt.until - now);
            return AuthStatus::TooManyAttempts;
        }
    }

    Record* record = FindRecord(records, "local", email);
    bool matches = false;
    if (record && record->fields.size() >= 5) {
        const ULONG iterations = (ULONG)strtoul(record->fields[2].c_str(), nullptr, 10);
        const std::vector<unsigned char> salt = Unhex(record->fields[3]);
        const std::vector<unsigned char> stored = Unhex(record->fields[4]);
        std::vector<unsigned char> hash;
        if (iterations == 0 || salt.empty() || stored.empty() ||
            !DeriveHash(password, salt, iterations, hash))
            return AuthStatus::StorageError;
        matches = SameBytes(hash, stored);
        if (matches) {
            out.kind = AccountKind::Local;
            out.name = FromUtf8(record->fields[1]);
        }
    } else {
        // Same work for an address this PC has never seen, so the clock cannot say
        // which addresses are registered.
        std::vector<unsigned char> salt(kSaltBytes, 0x5a), hash;
        DeriveHash(password, salt, Iterations(), hash);
    }

    if (!matches) {
        int failures = 1;
        for (Attempt& attempt : attempts) {
            if (attempt.email == email) {
                failures = attempt.failures + 1;
                attempt.failures = failures;
                attempt.until = now + AuthRetryDelay(failures);
            }
        }
        if (failures == 1) {
            Attempt fresh;
            fresh.email = email;
            fresh.failures = 1;
            fresh.until = now;
            attempts.push_back(fresh);
        }
        {
            std::lock_guard<std::mutex> lock(s_storeLock);
            SaveAttempts(attempts);
        }
        const int wait = AuthRetryDelay(failures);
        if (wait > 0) {
            if (retryAfterSeconds)
                *retryAfterSeconds = wait;
            return AuthStatus::TooManyAttempts;
        }
        return AuthStatus::BadCredentials;
    }

    // A good password clears the record of failures for this address.
    const size_t before = attempts.size();
    attempts.erase(std::remove_if(attempts.begin(), attempts.end(),
                                  [&email](const Attempt& a) { return a.email == email; }),
                   attempts.end());
    if (attempts.size() != before) {
        std::lock_guard<std::mutex> lock(s_storeLock);
        SaveAttempts(attempts);
    }
    return AuthStatus::Ok;
}

AuthStatus AuthChangePassword(const std::wstring& rawEmail, const std::wstring& currentPassword,
                              const std::wstring& newPassword)
{
    const std::wstring email = NormalizeEmail(rawEmail);
    Account account;
    if (const AuthStatus proved = AuthSignInLocal(email, currentPassword, account);
        proved != AuthStatus::Ok)
        return proved;
    if (const AuthStatus check = ValidatePassword(email, newPassword); check != AuthStatus::Ok)
        return check;

    std::vector<unsigned char> salt(kSaltBytes), hash;
    if (!Random(salt.data(), salt.size()) || !DeriveHash(newPassword, salt, Iterations(), hash))
        return AuthStatus::StorageError;

    std::lock_guard<std::mutex> lock(s_storeLock);
    std::vector<Record> records;
    if (!LoadRecords(records))
        return AuthStatus::StorageError;
    Record* record = FindRecord(records, "local", email);
    if (!record || record->fields.size() < 5)
        return AuthStatus::BadCredentials;
    record->fields[2] = std::to_string(Iterations());
    record->fields[3] = Hex(salt);
    record->fields[4] = Hex(hash);
    if (!SaveRecords(records))
        return AuthStatus::StorageError;
    // A remembered account offers the password it will accept next time; leaving the old
    // one in Credential Manager would fill the card with a password that no longer works.
    std::wstring saved;
    if (AuthSavedPassword(email, saved)) {
        SecureZeroMemory(saved.data(), saved.size() * sizeof(wchar_t));
        AuthRememberLocalAccount(email, newPassword);
    }
    return AuthStatus::Ok;
}

AuthStatus AuthRemoveAccount(const std::wstring& rawEmail, const std::wstring& password)
{
    const std::wstring email = NormalizeEmail(rawEmail);
    bool local = false;
    {
        std::lock_guard<std::mutex> lock(s_storeLock);
        std::vector<Record> records;
        if (!LoadRecords(records))
            return AuthStatus::StorageError;
        local = FindRecord(records, "local", email) != nullptr;
    }
    if (local) {
        Account account;
        if (const AuthStatus proved = AuthSignInLocal(email, password, account);
            proved != AuthStatus::Ok)
            return proved;
    }

    std::lock_guard<std::mutex> lock(s_storeLock);
    std::vector<Record> records;
    if (!LoadRecords(records))
        return AuthStatus::StorageError;
    const size_t before = records.size();
    records.erase(std::remove_if(records.begin(), records.end(),
                                 [&email](const Record& record) {
                                     return record.fields.size() >= 2 &&
                                            (record.fields[0] == "local" ||
                                             record.fields[0] == "google" ||
                                             record.fields[0] == "microsoft") &&
                                            ToUtf8(Lower(FromUtf8(record.fields[1]))) ==
                                                ToUtf8(email);
                                 }),
                  records.end());
    if (records.size() == before)
        return AuthStatus::BadCredentials;
    if (!SaveRecords(records))
        return AuthStatus::StorageError;
    std::vector<Attempt> attempts = LoadAttempts();
    attempts.erase(std::remove_if(attempts.begin(), attempts.end(),
                                  [&email](const Attempt& a) { return a.email == email; }),
                   attempts.end());
    SaveAttempts(attempts);
    AuthForgetAccount(email);
    // The console is signed in as the account being removed, so the session that opened it
    // goes with it: the next launch shows the card, not a store with nothing behind it.
    AuthEndSession();
    return AuthStatus::Ok;
}

AuthStatus AuthResetAccount(const std::wstring& rawEmail)
{
    const std::wstring email = NormalizeEmail(rawEmail);
    if (email.empty())
        return AuthStatus::EmptyEmail;
    std::lock_guard<std::mutex> lock(s_storeLock);
    std::vector<Record> records;
    if (!LoadRecords(records))
        return AuthStatus::StorageError;
    const size_t before = records.size();
    records.erase(std::remove_if(records.begin(), records.end(),
                                 [&email](const Record& record) {
                                     return record.fields.size() >= 2 &&
                                            (record.fields[0] == "local" ||
                                             record.fields[0] == "google" ||
                                             record.fields[0] == "microsoft") &&
                                            ToUtf8(Lower(FromUtf8(record.fields[1]))) ==
                                                ToUtf8(email);
                                 }),
                  records.end());
    if (records.size() == before)
        return AuthStatus::BadCredentials;
    if (!SaveRecords(records))
        return AuthStatus::StorageError;
    std::vector<Attempt> attempts = LoadAttempts();
    attempts.erase(std::remove_if(attempts.begin(), attempts.end(),
                                  [&email](const Attempt& a) { return a.email == email; }),
                   attempts.end());
    SaveAttempts(attempts);
    AuthForgetAccount(email);
    // The console is signed in as the account being removed, so the session that opened it
    // goes with it: the next launch shows the card, not a store with nothing behind it.
    AuthEndSession();
    return AuthStatus::Ok;
}

namespace {

/// Creates or refreshes the record of an address a provider confirmed. The address is
/// stored lower case and becomes the console's identity; the provider's token is not
/// kept, because nothing here needs it again.
AuthStatus RecordProviderAccount(const char* kind, AccountKind accountKind,
                                 const std::wstring& rawEmail, Account& out)
{
    const std::wstring email = NormalizeEmail(rawEmail);
    std::lock_guard<std::mutex> lock(s_storeLock);
    std::vector<Record> records;
    if (!LoadRecords(records))
        return AuthStatus::StorageError;
    const std::string now = ToUtf8(AuthUtcNow());
    if (Record* record = FindRecord(records, kind, email)) {
        record->fields.resize(4);
        record->fields[3] = now;
    } else {
        Record fresh;
        fresh.fields = {kind, ToUtf8(email), now, now};
        records.push_back(fresh);
    }
    out.kind = accountKind;
    out.name = email;
    return SaveRecords(records) ? AuthStatus::Ok : AuthStatus::StorageError;
}

}  // namespace

AuthStatus AuthRecordGoogleAccount(const std::wstring& email, Account& out)
{
    return RecordProviderAccount("google", AccountKind::Google, email, out);
}

AuthStatus AuthRecordMicrosoftAccount(const std::wstring& email, Account& out)
{
    return RecordProviderAccount("microsoft", AccountKind::Microsoft, email, out);
}

bool AuthHasAccount(const std::wstring& rawEmail)
{
    const std::wstring email = NormalizeEmail(rawEmail);
    std::lock_guard<std::mutex> lock(s_storeLock);
    std::vector<Record> records;
    if (!LoadRecords(records))
        return false;
    return FindRecord(records, "local", email) || FindRecord(records, "google", email) ||
           FindRecord(records, "microsoft", email);
}

// ---- Remembered accounts ----
//
// remembered.txt holds one address per line, most recently used first, and carries the
// DACL that names only this Windows user - an address is nobody else's business
// either. The password is never written there: it lives in Windows Credential Manager
// under "KOPAC colibry/Account/<address>", sealed for the Windows account that saved
// it, which is why only a local account can be remembered.

namespace {

constexpr wchar_t kAccountCredentialPrefix[] = L"KOPAC colibry/Account/";

std::wstring RememberedPath() { return DataFolder() + L"\\remembered.txt"; }

std::wstring CredentialTarget(const std::wstring& email)
{
    return kAccountCredentialPrefix + email;
}

/// A build before this one remembered a single address, DPAPI-sealed, in remember.dat.
/// Its address is taken over once so an upgrade keeps the prefill the person had.
std::wstring LegacyRemembered()
{
    std::ifstream file(DataFolder() + L"\\remember.dat", std::ios::binary);
    if (!file)
        return {};
    std::string bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    if (bytes.empty())
        return {};
    DATA_BLOB in = {(DWORD)bytes.size(), (BYTE*)bytes.data()};
    DATA_BLOB plain = {};
    if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN,
                            &plain))
        return {};
    std::wstring text((const wchar_t*)plain.pbData, plain.cbData / sizeof(wchar_t));
    LocalFree(plain.pbData);
    return NormalizeEmail(text);
}

std::vector<std::wstring> LoadRemembered()
{
    std::vector<std::wstring> names;
    std::ifstream file(RememberedPath(), std::ios::binary);
    if (!file) {
        const std::wstring legacy = LegacyRemembered();
        if (!legacy.empty())
            names.push_back(legacy);
        return names;
    }
    std::string line;
    while (std::getline(file, line) && names.size() < kMaxRemembered) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty() || line[0] == '#')
            continue;
        const std::wstring email = NormalizeEmail(FromUtf8(line));
        if (email.empty())
            continue;
        bool seen = false;
        for (const std::wstring& existing : names)
            seen = seen || existing == email;
        if (!seen)
            names.push_back(email);   // one entry per address, whatever the file says
    }
    return names;
}

bool SaveRemembered(const std::vector<std::wstring>& names)
{
    CreateDirectoryW(DataFolder().c_str(), nullptr);
    const std::wstring path = RememberedPath();
    const std::wstring temp = path + L".tmp";
    {
        std::ofstream file(temp, std::ios::binary | std::ios::trunc);
        if (!file)
            return false;
        file << "# Accounts remembered on this PC. Passwords are kept in Windows Credential "
                "Manager.\n";
        for (const std::wstring& name : names)
            file << ToUtf8(name) << '\n';
        if (!file.good())
            return false;
    }
    if (!MoveFileExW(temp.c_str(), path.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED | MOVEFILE_WRITE_THROUGH))
        return false;
    RestrictToOwner(path);
    // The one-address file this replaced has been taken over; it has no further use.
    DeleteFileW((DataFolder() + L"\\remember.dat").c_str());
    return true;
}

bool StorePassword(const std::wstring& email, const std::wstring& password)
{
    const std::wstring target = CredentialTarget(email);
    std::wstring secret = password;   // CredWriteW never edits it, but it wants a buffer
    CREDENTIALW credential = {};
    credential.Type = CRED_TYPE_GENERIC;
    credential.TargetName = const_cast<LPWSTR>(target.c_str());
    credential.UserName = const_cast<LPWSTR>(email.c_str());
    credential.CredentialBlob = (LPBYTE)secret.data();
    credential.CredentialBlobSize = (DWORD)(secret.size() * sizeof(wchar_t));
    credential.Persist = CRED_PERSIST_LOCAL_MACHINE;
    const bool ok = CredWriteW(&credential, 0) != FALSE;
    SecureZeroMemory(secret.data(), secret.size() * sizeof(wchar_t));
    return ok;
}

bool ReadPassword(const std::wstring& email, std::wstring& password)
{
    PCREDENTIALW credential = nullptr;
    const std::wstring target = CredentialTarget(email);
    if (!CredReadW(target.c_str(), CRED_TYPE_GENERIC, 0, &credential) || !credential)
        return false;
    bool ok = false;
    if (credential->CredentialBlob && credential->CredentialBlobSize >= sizeof(wchar_t)) {
        password.assign((const wchar_t*)credential->CredentialBlob,
                        credential->CredentialBlobSize / sizeof(wchar_t));
        ok = true;
    }
    CredFree(credential);
    return ok;
}

bool HasPassword(const std::wstring& email)
{
    std::wstring ignored;
    const bool ok = ReadPassword(email, ignored);
    SecureZeroMemory(ignored.data(), ignored.size() * sizeof(wchar_t));
    return ok;
}

void DeletePassword(const std::wstring& email)
{
    CredDeleteW(CredentialTarget(email).c_str(), CRED_TYPE_GENERIC, 0);
}

}  // namespace

std::vector<RememberedAccount> AuthRememberedAccounts()
{
    std::vector<RememberedAccount> accounts;
    for (const std::wstring& name : LoadRemembered()) {
        RememberedAccount account;
        account.name = name;
        account.hasPassword = HasPassword(name);
        accounts.push_back(account);
    }
    return accounts;
}

AuthStatus AuthRememberLocalAccount(const std::wstring& rawEmail, const std::wstring& password)
{
    const std::wstring email = NormalizeEmail(rawEmail);
    if (email.empty() || password.empty())
        return AuthStatus::StorageError;
    std::vector<std::wstring> names = LoadRemembered();
    names.erase(std::remove(names.begin(), names.end(), email), names.end());
    names.insert(names.begin(), email);
    if (names.size() > kMaxRemembered)
        names.resize(kMaxRemembered);
    if (!StorePassword(email, password))
        return AuthStatus::StorageError;
    return SaveRemembered(names) ? AuthStatus::Ok : AuthStatus::StorageError;
}

bool AuthSavedPassword(const std::wstring& rawEmail, std::wstring& outPassword)
{
    return ReadPassword(NormalizeEmail(rawEmail), outPassword);
}

void AuthForgetAccount(const std::wstring& rawEmail)
{
    const std::wstring email = NormalizeEmail(rawEmail);
    if (email.empty())
        return;
    DeletePassword(email);
    std::vector<std::wstring> names = LoadRemembered();
    const size_t before = names.size();
    names.erase(std::remove(names.begin(), names.end(), email), names.end());
    if (names.size() != before)
        SaveRemembered(names);
}

// ---- The session between launches ----
//
// The address and a fingerprint of the account, sealed with DPAPI for this Windows user.
// The password is not in it, and the file cannot be read by another account on this PC.

std::wstring SessionPath() { return DataFolder() + L"\\session.dat"; }

// FNV-1a over the record's fields: a change detector, not a secret. A password change
// rewrites the salt and the hash, so the fingerprint stops matching and the session goes
// stale by itself, without anyone having to remember to delete it.
std::string RecordFingerprint(const Record& record)
{
    unsigned long long hash = 1469598103934665603ull;
    for (const auto& field : record.fields)
    {
        for (const unsigned char byte : field)
        {
            hash ^= byte;
            hash *= 1099511628211ull;
        }
        hash ^= 0xffu;   // a separator no field can contain
        hash *= 1099511628211ull;
    }
    std::vector<unsigned char> bytes;
    for (int i = 0; i < 8; ++i)
        bytes.push_back((unsigned char)((hash >> (8 * i)) & 0xffu));
    return Hex(bytes);
}

bool SealToFile(const std::wstring& path, const wchar_t* entropyText, const std::wstring& text)
{
    CreateDirectoryW(DataFolder().c_str(), nullptr);
    DATA_BLOB in = {(DWORD)(text.size() * sizeof(wchar_t)), (BYTE*)text.data()};
    DATA_BLOB sealed = {};
    if (!CryptProtectData(&in, entropyText, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &sealed))
        return false;
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    const bool ok = file && file.write((const char*)sealed.pbData, sealed.cbData).good();
    LocalFree(sealed.pbData);
    if (ok)
    {
        file.close();
        RestrictToOwner(path);
    }
    return ok;
}

bool UnsealFromFile(const std::wstring& path, std::wstring& text)
{
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return false;
    std::string bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    if (bytes.empty())
        return false;
    DATA_BLOB in = {(DWORD)bytes.size(), (BYTE*)bytes.data()};
    DATA_BLOB plain = {};
    if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &plain))
        return false;
    text.assign((const wchar_t*)plain.pbData, plain.cbData / sizeof(wchar_t));
    LocalFree(plain.pbData);
    return true;
}

bool AuthKeepSession(const std::wstring& rawEmail)
{
    const std::wstring email = NormalizeEmail(rawEmail);
    if (email.empty())
        return false;
    std::lock_guard<std::mutex> lock(s_storeLock);
    std::vector<Record> records;
    if (!LoadRecords(records))
        return false;
    const Record* record = FindRecord(records, "local", email);
    if (!record)
        record = FindRecord(records, "google", email);
    if (!record)
        record = FindRecord(records, "microsoft", email);
    if (!record || record->fields.size() < 2)
        return false;
    const std::wstring text = L"kopac-session 1\n" + FromUtf8(record->fields[0]) + L"\n" + email + L"\n" +
                              FromUtf8(RecordFingerprint(*record));
    return SealToFile(SessionPath(), L"KOPAC colibry session", text);
}

bool AuthSessionAccount(Account& out)
{
    std::wstring text;
    if (!UnsealFromFile(SessionPath(), text))
        return false;
    std::vector<std::wstring> lines;
    size_t at = 0;
    while (at <= text.size())
    {
        const size_t end = text.find(L'\n', at);
        lines.push_back(text.substr(at, end == std::wstring::npos ? std::wstring::npos : end - at));
        if (end == std::wstring::npos)
            break;
        at = end + 1;
    }
    if (lines.size() < 4 || lines[0] != L"kopac-session 1")
        return false;
    const std::wstring kind = Trim(lines[1]);
    const std::wstring email = NormalizeEmail(lines[2]);
    const std::string fingerprint = ToUtf8(Trim(lines[3]));
    if ((kind != L"local" && kind != L"google" && kind != L"microsoft") || email.empty() ||
        fingerprint.empty())
        return false;
    std::lock_guard<std::mutex> lock(s_storeLock);
    std::vector<Record> records;
    if (!LoadRecords(records))
        return false;
    const Record* record = FindRecord(records, ToUtf8(kind).c_str(), email);
    if (!record || RecordFingerprint(*record) != fingerprint)
        return false;
    out.kind = kind == L"google"      ? AccountKind::Google
               : kind == L"microsoft" ? AccountKind::Microsoft
                                      : AccountKind::Local;
    out.name = email;
    return true;
}

void AuthEndSession() { DeleteFileW(SessionPath().c_str()); }

}  // namespace kopac
