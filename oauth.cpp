// OAuth/OAuth.cpp
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <windows.h>

#include "oauth.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <bcrypt.h>
#include <shellapi.h>
#include <wincred.h>
#include <winhttp.h>

#include <cstring>
#include <cwctype>
#include <string>
#include <vector>

// ---- Text helpers ----

namespace
{
constexpr wchar_t kAuthorizeUrl[] = L"https://accounts.google.com/o/oauth2/v2/auth";
constexpr wchar_t kTokenUrl[] = L"https://oauth2.googleapis.com/token";

// The "consumers" tenant issues tokens for personal Microsoft accounts only, which
// is the kind of Microsoft account this console asks for.
constexpr wchar_t kMicrosoftAuthorizeUrl[] =
    L"https://login.microsoftonline.com/consumers/oauth2/v2.0/authorize";
constexpr wchar_t kMicrosoftTokenUrl[] =
    L"https://login.microsoftonline.com/consumers/oauth2/v2.0/token";
constexpr ULONGLONG kTimeoutMs = 5 * 60 * 1000;

std::string ToUtf8(const std::wstring &text);   // defined below

std::string LowerAscii(std::string text)
{
    for (char &ch : text)
        ch = (char)tolower((unsigned char)ch);
    return text;
}

std::wstring EnvValue(const wchar_t *name)
{
    DWORD need = GetEnvironmentVariableW(name, nullptr, 0);
    if (need == 0)
        return {};
    std::wstring value(need, (wchar_t)0);
    const DWORD written = GetEnvironmentVariableW(name, value.data(), need);
    if (written == 0)
        return {};
    value.resize(written);
    return value;
}

struct Endpoint
{
    std::string scheme;
    std::string host;
    INTERNET_PORT port = 443;
    std::string path = "/";
    bool loopback = false;   // plain HTTP on 127.0.0.1: only a test provider does that
};

Endpoint ParseEndpoint(const std::wstring &url)
{
    Endpoint e{};
    const std::string text = ToUtf8(url);
    const size_t schemeEnd = text.find("://");
    if (schemeEnd == std::string::npos)
        return e;
    e.scheme = LowerAscii(text.substr(0, schemeEnd));
    const size_t at = schemeEnd + 3;
    const size_t pathStart = text.find('/', at);
    const std::string authority =
        text.substr(at, pathStart == std::string::npos ? std::string::npos : pathStart - at);
    e.path = pathStart == std::string::npos ? "/" : text.substr(pathStart);
    const size_t colon = authority.find(':');
    e.host = LowerAscii(authority.substr(0, colon));
    e.port = colon == std::string::npos ? (e.scheme == "https" ? 443 : 80)
                                        : (INTERNET_PORT)strtoul(authority.c_str() + colon + 1,
                                                                 nullptr, 10);
    e.loopback = e.scheme == "http" && (e.host == "127.0.0.1" || e.host == "localhost");
    return e;
}

// Where a sign-in goes: the provider's own endpoints, unless a local test provider is
// configured. The overrides are honoured only when both URLs are plain HTTP on
// loopback, and the client may then come from the environment too. Nothing else can
// redirect a real sign-in, so a stray variable in a user's environment changes nothing.
struct Endpoints
{
    std::wstring authorize;
    Endpoint token;
    std::wstring clientId;
    std::wstring clientSecret;
    std::wstring browserFile;   // when set, the URL is written here instead of opened
    bool stub = false;
};

Endpoints StubEndpoints(const wchar_t *authorizeVar, const wchar_t *tokenVar,
                        const wchar_t *clientVar, const wchar_t *clientSecretVar,
                        const wchar_t *browserVar, const wchar_t *authorizeDefault,
                        const wchar_t *tokenDefault)
{
    Endpoints out;
    out.authorize = authorizeDefault;
    out.token = ParseEndpoint(tokenDefault);
    const std::wstring authorizeUrl = EnvValue(authorizeVar);
    const std::wstring tokenUrl = EnvValue(tokenVar);
    const Endpoint authorize = ParseEndpoint(authorizeUrl);
    const Endpoint token = ParseEndpoint(tokenUrl);
    if (!authorize.loopback || !token.loopback)
        return out;
    out.stub = true;
    out.authorize = authorizeUrl;
    out.token = token;
    out.clientId = EnvValue(clientVar);
    out.clientSecret = EnvValue(clientSecretVar);
    out.browserFile = EnvValue(browserVar);
    return out;
}

const Endpoints &Current(bool microsoft)
{
    static const Endpoints google = StubEndpoints(
        L"KOPAC_OAUTH_AUTHORIZE", L"KOPAC_OAUTH_TOKEN", L"KOPAC_OAUTH_CLIENT_ID",
        L"KOPAC_OAUTH_CLIENT_SECRET", L"KOPAC_OAUTH_BROWSER_FILE", kAuthorizeUrl, kTokenUrl);
    static const Endpoints microsoftAccount = StubEndpoints(
        L"KOPAC_MSOAUTH_AUTHORIZE", L"KOPAC_MSOAUTH_TOKEN", L"KOPAC_MSOAUTH_CLIENT_ID",
        L"KOPAC_MSOAUTH_CLIENT_SECRET", L"KOPAC_MSOAUTH_BROWSER_FILE", kMicrosoftAuthorizeUrl,
        kMicrosoftTokenUrl);
    return microsoft ? microsoftAccount : google;
}

std::string ToUtf8(const std::wstring &text)
{
    if (text.empty())
        return {};
    const int need = WideCharToMultiByte(CP_UTF8, 0, text.data(), (int)text.size(), nullptr, 0,
                                         nullptr, nullptr);
    std::string out(need > 0 ? need : 0, '\0');
    if (need > 0)
        WideCharToMultiByte(CP_UTF8, 0, text.data(), (int)text.size(), out.data(), need, nullptr,
                            nullptr);
    return out;
}

std::wstring FromUtf8(const std::string &text)
{
    if (text.empty())
        return {};
    const int need = MultiByteToWideChar(CP_UTF8, 0, text.data(), (int)text.size(), nullptr, 0);
    std::wstring out(need > 0 ? need : 0, L'\0');
    if (need > 0)
        MultiByteToWideChar(CP_UTF8, 0, text.data(), (int)text.size(), out.data(), need);
    return out;
}

std::wstring Trim(const std::wstring &text)
{
    size_t a = 0, b = text.size();
    while (a < b && iswspace(text[a]))
        ++a;
    while (b > a && iswspace(text[b - 1]))
        --b;
    return text.substr(a, b - a);
}

std::string Base64Url(const unsigned char *bytes, size_t size)
{
    static const char table[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    std::string out;
    size_t i = 0;
    for (; i + 2 < size; i += 3)
    {
        const unsigned v = (bytes[i] << 16) | (bytes[i + 1] << 8) | bytes[i + 2];
        out += table[(v >> 18) & 63];
        out += table[(v >> 12) & 63];
        out += table[(v >> 6) & 63];
        out += table[v & 63];
    }
    if (i < size)
    {
        unsigned v = bytes[i] << 16;
        if (i + 1 < size)
            v |= bytes[i + 1] << 8;
        out += table[(v >> 18) & 63];
        out += table[(v >> 12) & 63];
        if (i + 1 < size)
            out += table[(v >> 6) & 63];
    }
    return out; // RFC 7636 and JWTs use base64url without padding
}

std::string Base64UrlDecode(const std::string &text)
{
    auto value = [](char c) -> int
    {
        if (c >= 'A' && c <= 'Z')
            return c - 'A';
        if (c >= 'a' && c <= 'z')
            return c - 'a' + 26;
        if (c >= '0' && c <= '9')
            return c - '0' + 52;
        if (c == '-' || c == '+')
            return 62;
        if (c == '_' || c == '/')
            return 63;
        return -1;
    };
    std::string out;
    unsigned buffer = 0;
    int bits = 0;
    for (char c : text)
    {
        const int v = value(c);
        if (v < 0)
            continue;
        buffer = (buffer << 6) | (unsigned)v;
        bits += 6;
        if (bits >= 8)
        {
            bits -= 8;
            out += (char)((buffer >> bits) & 0xFF);
        }
    }
    return out;
}

std::string UrlEncode(const std::string &text)
{
    static const char hex[] = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : text)
    {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~')
            out += (char)c;
        else
        {
            out += '%';
            out += hex[c >> 4];
            out += hex[c & 15];
        }
    }
    return out;
}

std::string UrlDecode(const std::string &text)
{
    std::string out;
    for (size_t i = 0; i < text.size(); ++i)
    {
        if (text[i] == '+')
            out += ' ';
        else if (text[i] == '%' && i + 2 < text.size())
        {
            out += (char)strtol(text.substr(i + 1, 2).c_str(), nullptr, 16);
            i += 2;
        }
        else
            out += text[i];
    }
    return out;
}

/// Value of `name` in a query string such as "state=a&code=b".
std::string QueryValue(const std::string &query, const std::string &name)
{
    size_t start = 0;
    while (start <= query.size())
    {
        size_t end = query.find('&', start);
        if (end == std::string::npos)
            end = query.size();
        const std::string pair = query.substr(start, end - start);
        const size_t eq = pair.find('=');
        if (eq != std::string::npos && pair.substr(0, eq) == name)
            return UrlDecode(pair.substr(eq + 1));
        start = end + 1;
    }
    return {};
}

/// String value of a top-level key in a flat JSON object. Enough for Google's
/// token response and ID-token claims, which are flat and ASCII-escaped.
std::string JsonString(const std::string &json, const std::string &key)
{
    const std::string quoted = "\"" + key + "\"";
    size_t at = json.find(quoted);
    if (at == std::string::npos)
        return {};
    at = json.find(':', at + quoted.size());
    if (at == std::string::npos)
        return {};
    at = json.find_first_not_of(" \t\r\n", at + 1);
    if (at == std::string::npos)
        return {};
    if (json[at] != '"')
    {
        const size_t end = json.find_first_of(",}\r\n", at);
        return json.substr(at, end == std::string::npos ? std::string::npos : end - at);
    }
    std::string out;
    for (size_t i = at + 1; i < json.size(); ++i)
    {
        const char c = json[i];
        if (c == '"')
            return out;
        if (c == '\\' && i + 1 < json.size())
        {
            const char e = json[++i];
            if (e == 'u' && i + 4 < json.size())
            {
                const unsigned code = (unsigned)strtoul(json.substr(i + 1, 4).c_str(), nullptr, 16);
                out += ToUtf8(std::wstring(1, (wchar_t)code));
                i += 4;
            }
            else if (e == 'n')
                out += '\n';
            else if (e == 't')
                out += '\t';
            else
                out += e;
        }
        else
            out += c;
    }
    return out;
}

bool Random(void *buffer, size_t size)
{
    return BCRYPT_SUCCESS(BCryptGenRandom(nullptr, (PUCHAR)buffer, (ULONG)size,
                                          BCRYPT_USE_SYSTEM_PREFERRED_RNG));
}

bool Sha256(const std::string &data, unsigned char digest[32])
{
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0)))
        return false;
    const NTSTATUS status = BCryptHash(algorithm, nullptr, 0, (PUCHAR)data.data(),
                                       (ULONG)data.size(), digest, 32);
    BCryptCloseAlgorithmProvider(algorithm, 0);
    return BCRYPT_SUCCESS(status);
}

std::string RandomToken(size_t bytes)
{
    std::vector<unsigned char> buffer(bytes);
    if (!Random(buffer.data(), buffer.size()))
        return {};
    return Base64Url(buffer.data(), buffer.size());
}

struct Client
{
    std::wstring id;
    std::wstring secret;
};

/// The stored client for a provider: the test provider's when one is configured, the
/// Credential Manager entry otherwise. A Microsoft desktop client is public, so its
/// entry has no secret.
bool LoadClient(bool microsoft, Client &client)
{
    const Endpoints &endpoints = Current(microsoft);
    if (endpoints.stub && !endpoints.clientId.empty())
    {
        client.id = endpoints.clientId;
        client.secret = endpoints.clientSecret;
        return true;
    }
    PCREDENTIALW credential = nullptr;
    const wchar_t *target = microsoft ? kMicrosoftCredentialTarget : kGoogleCredentialTarget;
    if (!CredReadW(target, CRED_TYPE_GENERIC, 0, &credential) || !credential)
        return false;
    if (credential->UserName)
        client.id = credential->UserName;
    if (credential->CredentialBlob && credential->CredentialBlobSize >= sizeof(wchar_t))
        client.secret.assign((const wchar_t *)credential->CredentialBlob,
                             credential->CredentialBlobSize / sizeof(wchar_t));
    CredFree(credential);
    return !client.id.empty();
}

// ---- Winsock lifetime ----

class WinsockSession
{
public:
    WinsockSession() { m_ok = WSAStartup(MAKEWORD(2, 2), &m_data) == 0; }
    ~WinsockSession()
    {
        if (m_ok)
            WSACleanup();
    }
    WinsockSession(const WinsockSession &) = delete;
    WinsockSession &operator=(const WinsockSession &) = delete;
    bool Ok() const { return m_ok; }

private:
    WSADATA m_data = {};
    bool m_ok = false;
};

/// Owns a socket; closes it on destruction.
class SocketHandle
{
public:
    explicit SocketHandle(SOCKET s = INVALID_SOCKET) : m_socket(s) {}
    ~SocketHandle() { Reset(); }
    SocketHandle(const SocketHandle &) = delete;
    SocketHandle &operator=(const SocketHandle &) = delete;
    SOCKET Get() const { return m_socket; }
    void Reset(SOCKET s = INVALID_SOCKET)
    {
        if (m_socket != INVALID_SOCKET)
            closesocket(m_socket);
        m_socket = s;
    }

private:
    SOCKET m_socket;
};

// ---- Loopback redirect ----

const char kPageTemplate[] =
    "<!doctype html><html><head><meta charset=\"utf-8\"><title>KOPAC colibry</title>"
    "<style>body{font-family:Segoe UI,sans-serif;background:#0b0d10;color:#eef0f3;"
    "display:flex;align-items:center;justify-content:center;height:100vh;margin:0}"
    "div{text-align:center}h1{color:#38bdf8;font-size:22px;font-weight:600}"
    "p{color:#aab0b8}</style></head><body><div><h1>%TITLE%</h1><p>%TEXT%</p></div></body></html>";

void Reply(SOCKET client, const std::string &title, const std::string &text)
{
    std::string page = kPageTemplate;
    page.replace(page.find("%TITLE%"), 7, title);
    page.replace(page.find("%TEXT%"), 6, text);
    const std::string response = "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\n"
                                 "Cache-Control: no-store\r\nConnection: close\r\n"
                                 "Content-Length: " +
                                 std::to_string(page.size()) + "\r\n\r\n" + page;
    send(client, response.data(), (int)response.size(), 0);
}

/// Waits for the browser to come back to the listener and returns the query
/// string of the redirect, or false on timeout, cancel or a broken request.
bool AwaitRedirect(SOCKET listener, std::string &query, SOCKET &answered, volatile LONG *cancel,
                   const std::wstring &provider, std::wstring &error)
{
    const ULONGLONG deadline = GetTickCount64() + kTimeoutMs;
    for (;;)
    {
        if (cancel && InterlockedCompareExchange(cancel, 0, 0))
        {
            error = L"Sign-in was cancelled.";
            return false;
        }
        if (GetTickCount64() > deadline)
        {
            error = provider + L" sign-in timed out. Try again.";
            return false;
        }
        fd_set ready;
        FD_ZERO(&ready);
        FD_SET(listener, &ready);
        timeval wait = {0, 250000};
        if (select(0, &ready, nullptr, nullptr, &wait) <= 0)
            continue;
        SOCKET client = accept(listener, nullptr, nullptr);
        if (client == INVALID_SOCKET)
            continue;
        const DWORD timeoutMs = 5000;
        setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, (const char *)&timeoutMs, sizeof(timeoutMs));
        std::string request;
        char buffer[4096];
        while (request.find("\r\n\r\n") == std::string::npos && request.size() < 16384)
        {
            const int got = recv(client, buffer, sizeof(buffer), 0);
            if (got <= 0)
                break;
            request.append(buffer, (size_t)got);
        }
        // Browsers also ask for /favicon.ico; only the redirect to "/" counts.
        if (request.compare(0, 6, "GET /?") != 0)
        {
            const std::string notFound =
                "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
            send(client, notFound.data(), (int)notFound.size(), 0);
            closesocket(client);
            continue;
        }
        const size_t end = request.find(' ', 6);
        query = request.substr(6, end == std::string::npos ? std::string::npos : end - 6);
        answered = client;
        return true;
    }
}

// ---- Token exchange ----

bool PostForm(const Endpoint &endpoint, const std::wstring &provider, const std::string &body,
              DWORD &status, std::string &response, std::wstring &error)
{
    HINTERNET session = WinHttpOpen(L"KOPAC colibry", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                     WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session)
        session = WinHttpOpen(L"KOPAC colibry", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                              WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session)
    {
        error = L"Windows could not start an HTTPS session.";
        return false;
    }
    bool ok = false;
    const std::wstring host = FromUtf8(endpoint.host);
    const std::wstring path = FromUtf8(endpoint.path);
    const DWORD flags = endpoint.scheme == "https" ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET connection = WinHttpConnect(session, host.c_str(), endpoint.port, 0);
    HINTERNET request = connection ? WinHttpOpenRequest(connection, L"POST", path.c_str(), nullptr,
                                                        WINHTTP_NO_REFERER,
                                                        WINHTTP_DEFAULT_ACCEPT_TYPES, flags)
                                   : nullptr;
    if (request)
    {
        static const wchar_t headers[] = L"Content-Type: application/x-www-form-urlencoded\r\n";
        if (WinHttpSendRequest(request, headers, (DWORD)-1L, (LPVOID)body.data(),
                               (DWORD)body.size(), (DWORD)body.size(), 0) &&
            WinHttpReceiveResponse(request, nullptr))
        {
            DWORD size = sizeof(status);
            WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                WINHTTP_HEADER_NAME_BY_INDEX, &status, &size,
                                WINHTTP_NO_HEADER_INDEX);
            for (;;)
            {
                DWORD available = 0;
                if (!WinHttpQueryDataAvailable(request, &available) || available == 0)
                    break;
                std::string chunk(available, '\0');
                DWORD read = 0;
                if (!WinHttpReadData(request, chunk.data(), available, &read) || read == 0)
                    break;
                response.append(chunk.data(), read);
            }
            ok = true;
        }
        else
            error = L"Could not reach " + provider +
                    L" to finish signing in. Check the internet connection.";
        WinHttpCloseHandle(request);
    }
    else
        error = L"Could not reach " + provider + L" to finish signing in.";
    if (connection)
        WinHttpCloseHandle(connection);
    WinHttpCloseHandle(session);
    return ok;
}
} // namespace

// ---- Client registration ----

bool GoogleClientConfigured() noexcept
{
    Client client;
    if (!LoadClient(false, client))
        return false;
    // Google's exchange sends the secret, so a client saved without one is not usable.
    return !client.secret.empty();
}

std::wstring GoogleClientId()
{
    Client client;
    LoadClient(false, client);
    SecureZeroMemory(client.secret.data(), client.secret.size() * sizeof(wchar_t));
    return client.id;
}

bool MicrosoftClientConfigured() noexcept
{
    Client client;
    return LoadClient(true, client);
}

std::wstring MicrosoftClientId()
{
    Client client;
    LoadClient(true, client);
    return client.id;
}

bool MicrosoftSaveClient(const std::wstring &rawId)
{
    const std::wstring id = Trim(rawId);
    // An Azure application ID is a GUID; anything else is a mis-paste, and the
    // placeholder hint is not a GUID either.
    if (id.size() != 36)
        return false;
    for (size_t i = 0; i < id.size(); ++i)
    {
        const wchar_t c = id[i];
        const bool dash = (i == 8 || i == 13 || i == 18 || i == 23);
        if (dash ? c != L'-' : !iswxdigit((wint_t)c))
            return false;
    }
    // A desktop app is a public client, so only the ID is kept: there is no secret to
    // store or send.
    CREDENTIALW credential = {};
    credential.Type = CRED_TYPE_GENERIC;
    credential.TargetName = const_cast<LPWSTR>(kMicrosoftCredentialTarget);
    credential.UserName = const_cast<LPWSTR>(id.c_str());
    credential.Persist = CRED_PERSIST_LOCAL_MACHINE;
    return CredWriteW(&credential, 0) != FALSE;
}

bool GoogleSaveClient(const std::wstring &rawId, const std::wstring &rawSecret)
{
    const std::wstring id = Trim(rawId);
    std::wstring secret = Trim(rawSecret);
    if (id.empty() || id.find(L".apps.googleusercontent.com") == std::wstring::npos ||
        id == kGoogleClientIdPlaceholder || id.rfind(L"YOUR_", 0) == 0 || secret.empty() ||
        secret.rfind(L"YOUR_", 0) == 0)
    {
        // Google's token endpoint rejects Desktop app exchanges without the
        // secret, so a client is only stored together with one.
        SecureZeroMemory(secret.data(), secret.size() * sizeof(wchar_t));
        return false;
    }
    CREDENTIALW credential = {};
    credential.Type = CRED_TYPE_GENERIC;
    credential.TargetName = const_cast<LPWSTR>(kGoogleCredentialTarget);
    credential.UserName = const_cast<LPWSTR>(id.c_str());
    credential.CredentialBlob = (LPBYTE)secret.data();
    credential.CredentialBlobSize = (DWORD)(secret.size() * sizeof(wchar_t));
    credential.Persist = CRED_PERSIST_LOCAL_MACHINE;
    const bool ok = CredWriteW(&credential, 0) != FALSE;
    SecureZeroMemory(secret.data(), secret.size() * sizeof(wchar_t));
    return ok;
}

// ---- Authorization code flow ----
//
// Google and Microsoft both use the authorization code flow of RFC 6749 with PKCE
// (RFC 7636) and a one-shot loopback listener. Only the endpoints, the scopes and the
// token body differ, so the round trip lives here once.

namespace
{
struct CodeFlow
{
    const wchar_t *provider = L"";
    const Endpoints *endpoints = nullptr;
    std::wstring clientId;
    std::wstring clientSecret;   // empty for a public client, which sends none
    const wchar_t *scope = L"";
    std::string idToken;         // out: the raw OpenID Connect ID token
};

bool RunCodeFlow(CodeFlow &flow, std::wstring &error, volatile LONG *cancel)
{
    const std::wstring provider = flow.provider;
    const Endpoints &endpoints = *flow.endpoints;
    WinsockSession winsock;
    if (!winsock.Ok())
    {
        error = L"Windows networking is not available.";
        return false;
    }

    // One-shot listener on a free loopback port. Both providers accept any port for
    // http://127.0.0.1 redirects of desktop clients.
    SocketHandle listener(socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
    sockaddr_in address = {};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = 0;
    int length = sizeof(address);
    if (listener.Get() == INVALID_SOCKET ||
        bind(listener.Get(), (sockaddr *)&address, sizeof(address)) != 0 ||
        listen(listener.Get(), 4) != 0 ||
        getsockname(listener.Get(), (sockaddr *)&address, &length) != 0)
    {
        error = L"KOPAC colibry could not open a local port to receive " + provider + L"'s answer.";
        return false;
    }
    const std::string redirect = "http://127.0.0.1:" + std::to_string(ntohs(address.sin_port));

    const std::string verifier = RandomToken(48);
    const std::string state = RandomToken(24);
    unsigned char digest[32];
    if (verifier.empty() || state.empty() || !Sha256(verifier, digest))
    {
        error = L"Windows could not generate the sign-in keys.";
        return false;
    }
    const std::string challenge = Base64Url(digest, sizeof(digest));
    const std::string url = ToUtf8(endpoints.authorize) + "?client_id=" +
                            UrlEncode(ToUtf8(flow.clientId)) +
                            "&redirect_uri=" + UrlEncode(redirect) +
                            "&response_type=code&scope=" + UrlEncode(ToUtf8(flow.scope)) +
                            "&code_challenge=" + challenge +
                            "&code_challenge_method=S256&state=" + state +
                            "&prompt=select_account";
    const std::wstring urlWide = FromUtf8(url);
    if (!endpoints.browserFile.empty())
    {
        // Test hook: hand the URL to whoever is standing in for the browser.
        HANDLE file = CreateFileW(endpoints.browserFile.c_str(), GENERIC_WRITE, FILE_SHARE_READ,
                                  nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
        {
            error = L"Could not record the sign-in URL for the test provider.";
            return false;
        }
        DWORD wrote = 0;
        WriteFile(file, urlWide.data(), (DWORD)(urlWide.size() * sizeof(wchar_t)), &wrote, nullptr);
        CloseHandle(file);
    }
    else if ((INT_PTR)ShellExecuteW(nullptr, L"open", urlWide.c_str(), nullptr, nullptr,
                                    SW_SHOWNORMAL) <= 32)
    {
        error = L"Windows could not open the web browser for " + provider + L" sign-in.";
        return false;
    }

    std::string query;
    SOCKET answered = INVALID_SOCKET;
    if (!AwaitRedirect(listener.Get(), query, answered, cancel, provider, error))
        return false;
    SocketHandle browser(answered);

    if (QueryValue(query, "state") != state)
    {
        Reply(browser.Get(), "Sign-in not completed", "This answer did not match the request. "
                                                     "Return to KOPAC colibry and try again.");
        error = provider + L"'s answer did not match this sign-in. Try again.";
        return false;
    }
    const std::string denied = QueryValue(query, "error");
    const std::string code = QueryValue(query, "code");
    if (!denied.empty() || code.empty())
    {
        Reply(browser.Get(), "Sign-in cancelled", "You can close this tab and return to KOPAC colibry.");
        error = denied == "access_denied"
                    ? provider + L" sign-in was cancelled in the browser."
                    : provider + L" did not complete the sign-in (" + FromUtf8(denied) + L").";
        return false;
    }

    std::string body = "code=" + UrlEncode(code) + "&client_id=" + UrlEncode(ToUtf8(flow.clientId)) +
                       "&code_verifier=" + verifier + "&redirect_uri=" + UrlEncode(redirect) +
                       "&grant_type=authorization_code";
    if (!flow.clientSecret.empty())
        body += "&client_secret=" + UrlEncode(ToUtf8(flow.clientSecret));
    SecureZeroMemory(flow.clientSecret.data(), flow.clientSecret.size() * sizeof(wchar_t));
    DWORD status = 0;
    std::string response;
    const bool posted = PostForm(endpoints.token, provider, body, status, response, error);
    SecureZeroMemory(body.data(), body.size());
    if (!posted)
    {
        Reply(browser.Get(), "Sign-in not completed", "Return to KOPAC colibry for details.");
        return false;
    }
    const std::string idToken = JsonString(response, "id_token");
    if (status != 200 || idToken.empty())
    {
        Reply(browser.Get(), "Sign-in not completed", "Return to KOPAC colibry for details.");
        const std::string reason = JsonString(response, "error_description").empty()
                                       ? JsonString(response, "error")
                                       : JsonString(response, "error_description");
        error = provider + L" refused the sign-in: " +
                (reason.empty() ? std::wstring(L"HTTP ") + std::to_wstring(status)
                                : FromUtf8(reason)) +
                L". Check the client in Sign-in setup.";
        return false;
    }

    Reply(browser.Get(), "Signed in to KOPAC colibry", "You can close this tab and return to KOPAC colibry.");
    flow.idToken = idToken;
    return true;
}
}  // namespace

// ---- Claim reading ----
//
// Both providers return the OpenID Connect ID token in the token response, and it
// arrives over verified TLS, so the payload is read without checking the signature
// (OpenID Connect Core 3.1.3.7). Issuer, audience and the address are always checked;
// a server this app might talk to later must verify the signature against the
// provider's public keys instead.

namespace
{
/// The payload of a JWT, decoded from the middle segment; empty when the token is not
/// shaped like one.
std::string IdTokenClaims(const std::string &idToken)
{
    const size_t first = idToken.find('.');
    const size_t second = idToken.find('.', first + 1);
    return (first != std::string::npos && second != std::string::npos)
               ? Base64UrlDecode(idToken.substr(first + 1, second - first - 1))
               : std::string();
}

/// A plain address, so an opaque guest identifier can never become the identity of the
/// session.
bool LooksLikeAddress(const std::string &text)
{
    const size_t at = text.find('@');
    return at != std::string::npos && at > 0 && at + 1 < text.size() &&
           text.find('@', at + 1) == std::string::npos && text.find('.', at) != std::string::npos;
}
}  // namespace

// ---- Google ----

bool GoogleSignIn(GoogleIdentity &identity, std::wstring &error, volatile LONG *cancel)
{
    Client client;
    if (!LoadClient(false, client))
    {
        error = L"Google sign-in is not set up on this PC yet. Choose Sign-in setup.";
        return false;
    }
    if (client.secret.empty())
    {
        // Saved by an earlier version that allowed it; Google would refuse the exchange
        // after the browser round trip, so say so up front.
        error = L"Google setup is missing the client secret. Choose Sign-in setup and paste it.";
        return false;
    }
    CodeFlow flow;
    flow.provider = L"Google";
    flow.endpoints = &Current(false);
    flow.clientId = client.id;
    flow.clientSecret = client.secret;
    flow.scope = L"openid email profile";
    if (!RunCodeFlow(flow, error, cancel))
        return false;

    const std::string claims = IdTokenClaims(flow.idToken);
    const std::string issuer = JsonString(claims, "iss");
    const std::string audience = JsonString(claims, "aud");
    const std::string email = JsonString(claims, "email");
    const std::string verified = JsonString(claims, "email_verified");
    if ((issuer != "https://accounts.google.com" && issuer != "accounts.google.com") ||
        audience != ToUtf8(client.id) || !LooksLikeAddress(email) || verified != "true")
    {
        error = L"Google's answer did not include a verified email address.";
        return false;
    }
    identity.email = FromUtf8(email);
    identity.name = FromUtf8(JsonString(claims, "name"));
    return true;
}

// ---- Microsoft ----

/// The tenant every personal Microsoft account belongs to. The "consumers" endpoint
/// issues tokens for it only, so it also rules out a work account reached through a
/// different tenant.
constexpr char kMsaTenant[] = "9188040d-6c67-4c5b-b112-36a304b66dad";

bool MicrosoftSignIn(MicrosoftIdentity &identity, std::wstring &error, volatile LONG *cancel)
{
    Client client;
    if (!LoadClient(true, client))
    {
        error = L"Microsoft sign-in is not set up on this PC yet. Choose Sign-in setup.";
        return false;
    }
    CodeFlow flow;
    flow.provider = L"Microsoft";
    flow.endpoints = &Current(true);
    flow.clientId = client.id;
    flow.scope = L"openid profile email";   // no offline_access: no token is kept
    if (!RunCodeFlow(flow, error, cancel))
        return false;

    const std::string claims = IdTokenClaims(flow.idToken);
    static const std::string issuerPrefix = "https://login.microsoftonline.com/";
    const std::string issuer = JsonString(claims, "iss");
    const std::string audience = JsonString(claims, "aud");
    const std::string tenant = JsonString(claims, "tid");
    // Personal accounts put the address in preferred_username; some send it as email.
    std::string email = JsonString(claims, "email");
    if (!LooksLikeAddress(email))
        email = JsonString(claims, "preferred_username");
    const bool issuerOk = issuer.size() > issuerPrefix.size() + 5 &&
                          issuer.compare(0, issuerPrefix.size(), issuerPrefix) == 0 &&
                          issuer.compare(issuer.size() - 5, 5, "/v2.0") == 0;
    if (!issuerOk || audience != ToUtf8(client.id) ||
        (!tenant.empty() && tenant != kMsaTenant) || !LooksLikeAddress(email))
    {
        error = L"Microsoft's answer was not an address on a personal Microsoft account.";
        return false;
    }
    identity.email = FromUtf8(email);
    identity.name = FromUtf8(JsonString(claims, "name"));
    return true;
}
