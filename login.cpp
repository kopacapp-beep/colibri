// login.cpp - the sign-in window: brand header, email/password card, the Google and
// Microsoft buttons, and the provider setup and reset cards. See login.h.
//
// Design notes, learned the hard way from the first version:
//   * an error belongs under the field that caused it, and that field's border
//     turns red, so the eye never has to hunt for the sentence at the bottom;
//   * the card is exactly as tall as the mode needs, so sign-in is compact and
//     sign-up has room for the confirmation and the strength meter;
//   * the primary button shows what it is doing and cannot be pressed twice;
//   * "forgot password" is honest about a local store: no email link exists, the
//     account is removed and made again;
//   * a remembered account arrives filled in, so a return visit is one Enter.
#include "login.h"

#include <dwmapi.h>
#include <objidl.h>
#include <gdiplus.h>

#include <cmath>
#include <cwctype>

#include "oauth.h"
#include "ui.h"

#include <atomic>
#include <memory>
#include <string>
#include <thread>
#include <vector>


namespace kopac {
namespace {

constexpr int kDesignW = 460;
constexpr int kSignInH = 694;
constexpr int kCreateH = 770;
constexpr int kOverlayH = 300;    // provider card: the browser is doing the work
constexpr int kResetH = 356;      // reset card: one more label row
constexpr int kSetupH = 448;      // Sign-in setup: one client per provider

// Layout() places the child windows and Paint() places the labels, messages and
// dividers around them. They read the same rows from here, so a control can never
// move without its label.
struct FormLayout {
    int cardX, cardW, inX, inW, fieldH;
    int email, password, confirm;
    int note, strength, remember, primary, google, microsoft, toggle;
    int emailError, passwordError, confirmError;
};

FormLayout FormRows(int W, bool create) {
    FormLayout f{};
    f.cardX = S(28);
    f.cardW = W - 2 * f.cardX;
    f.inX = f.cardX + S(24);
    f.inW = f.cardW - S(48);
    f.fieldH = S(40);
    f.email = S(206);
    f.password = S(290);
    f.confirm = S(392);
    f.note = create ? S(438) : S(340);
    f.strength = S(340);
    f.remember = create ? S(452) : S(364);
    f.primary = create ? S(470) : S(394);
    f.google = create ? S(558) : S(482);
    f.microsoft = f.google + S(48);
    f.toggle = f.microsoft + S(54);
    f.emailError = f.email + S(42);
    // Sign-up has a confirm field under the password, so the password message takes
    // the strength meter's row instead of the note row.
    f.passwordError = create ? f.strength : f.note;
    f.confirmError = f.confirm + S(42);
    return f;
}

struct OverlayLayout {
    int x, y, w, h;
    int googleClient, googleSecret, googleSave;
    int microsoftClient, microsoftSave;
    int resetEmail, resetRemove, cancel;
};

OverlayLayout OverlayRows(int W, int H, int heightDesign) {
    OverlayLayout o{};
    o.w = std::min(W - S(72), S(392));
    o.h = S(heightDesign);
    o.x = (W - o.w) / 2;
    o.y = (H - o.h) / 2;
    o.googleClient = o.y + S(126);
    o.googleSecret = o.y + S(170);
    o.googleSave = o.y + S(214);
    o.microsoftClient = o.y + S(264);
    o.microsoftSave = o.y + S(308);
    o.resetEmail = o.y + S(158);
    o.resetRemove = o.y + S(212);
    o.cancel = o.y + o.h - S(56);
    return o;
}
constexpr UINT WM_PROVIDERDONE = WM_APP + 60;

enum class Mode { SignIn, Create };
enum class Overlay { None, Provider, Setup, Reset };
enum class Provider { Google, Microsoft };

const wchar_t* ProviderName(Provider provider) {
    return provider == Provider::Microsoft ? L"Microsoft" : L"Google";
}

/// What a provider sign-in thread hands back to the window.
struct ProviderWork {
    std::shared_ptr<std::atomic<int>> cancel;
    std::atomic<bool> done{false};
    Provider provider = Provider::Google;
    bool ok = false;
    std::wstring email;
    std::wstring name;
    std::wstring error;
};

/// 0..4: length, length again, mixed case, digit, symbol.
int StrengthScore(const std::wstring& password)
{
    if (password.empty())
        return 0;
    bool lower = false, upper = false, digit = false, symbol = false;
    for (wchar_t c : password) {
        if (iswlower(c))
            lower = true;
        else if (iswupper(c))
            upper = true;
        else if (iswdigit(c))
            digit = true;
        else
            symbol = true;
    }
    int score = 0;
    if (password.size() >= kMinPasswordLength)
        ++score;
    if (password.size() >= 14)
        ++score;
    if (lower && upper)
        ++score;
    if (digit)
        ++score;
    if (symbol)
        ++score;
    return score > 4 ? 4 : score;
}

class LoginWindow {
public:
    explicit LoginWindow(HINSTANCE instance) : m_instance(instance) {}
    ~LoginWindow();

    bool Create(int show);
    bool SignedIn() const { return m_outcome.signedIn; }
    const Account& SignedAccount() const { return m_outcome.account; }

    static LRESULT CALLBACK Proc(HWND, UINT, WPARAM, LPARAM);

private:
    void BuildControls();
    void Layout();
    LRESULT Paint();
    void SetMode(Mode mode);
    void ApplyModeHeight();
    void Submit();
    void StartProvider(Provider provider);
    void OpenReset();
    void ShowOverlay(Overlay overlay);
    void ApplySetup(Provider provider);
    void CancelOverlay();
    void ResetAccount();
    void Finish(const Account& account);
    void ClearErrors();
    void RefreshSuggestion();
    void FillSavedPassword(const std::wstring& email);
    int OverlayHeight() const {
        return m_overlay == Overlay::Setup ? kSetupH
               : m_overlay == Overlay::Reset ? kResetH
                                             : kOverlayH;
    }
    std::vector<CustomControl*> TabStops() const;

    HINSTANCE m_instance = nullptr;
    HWND m_hwnd = nullptr;
    Mode m_mode = Mode::SignIn;
    LoginOutcome m_outcome;
    bool m_closing = false;
    bool m_busy = false;

    TextField* m_email = nullptr;
    TextField* m_password = nullptr;
    TextField* m_confirm = nullptr;
    Button* m_show = nullptr;
    Button* m_forgot = nullptr;
    Toggle* m_remember = nullptr;
    Button* m_primary = nullptr;
    Button* m_google = nullptr;
    Button* m_microsoft = nullptr;
    Button* m_switch = nullptr;
    Button* m_suggestion = nullptr;
    std::wstring m_suggested;

    std::wstring m_emailError;
    std::wstring m_passwordError;
    std::wstring m_confirmError;
    std::wstring m_hint;

    Overlay m_overlay = Overlay::None;
    Provider m_provider = Provider::Google;   // the provider whose card is up
    bool m_waiting = false;                   // the browser round trip is running
    std::wstring m_overlayStatus;
    std::shared_ptr<ProviderWork> m_work;
    TextField* m_gClient = nullptr;
    TextField* m_gSecret = nullptr;
    TextField* m_msClient = nullptr;
    TextField* m_rEmail = nullptr;
    Button* m_gSave = nullptr;
    Button* m_msSave = nullptr;
    Button* m_gCancel = nullptr;
    Button* m_rRemove = nullptr;
    Button* m_rCancel = nullptr;
};

LoginWindow::~LoginWindow()
{
    if (m_work && m_work->cancel)
        m_work->cancel->store(1);
}

// ---------------------------------------------------------------- construction

bool LoginWindow::Create(int show)
{
    EnsureClass(L"KOPACColibryLogin", LoginWindow::Proc);
    SetScaleFromWindow(nullptr);

    RECT box{0, 0, S(kDesignW), S(kSignInH)};
    AdjustWindowRectEx(&box, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, FALSE, 0);
    const int w = box.right - box.left;
    const int h = box.bottom - box.top;

    HMONITOR monitor = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO info{sizeof(info)};
    GetMonitorInfoW(monitor, &info);
    const int x = info.rcWork.left + ((info.rcWork.right - info.rcWork.left) - w) / 2;
    const int y = info.rcWork.top + ((info.rcWork.bottom - info.rcWork.top) - h) / 2;

    m_hwnd = CreateWindowExW(0, L"KOPACColibryLogin", L"KOPAC colibry",
                             WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, x, y, w, h, nullptr,
                             nullptr, m_instance, this);
    if (!m_hwnd)
        return false;

    ApplyWindowTheme(m_hwnd);
    SetScaleFromWindow(m_hwnd);

    HICON bigIcon = (HICON)LoadImageW(m_instance, MAKEINTRESOURCEW(101), IMAGE_ICON, S(32), S(32), 0);
    HICON smallIcon = (HICON)LoadImageW(m_instance, MAKEINTRESOURCEW(101), IMAGE_ICON, S(16), S(16), 0);
    if (!bigIcon) bigIcon = MakeAppIcon(S(32));
    if (!smallIcon) smallIcon = MakeAppIcon(S(16));
    SendMessageW(m_hwnd, WM_SETICON, ICON_BIG, (LPARAM)bigIcon);
    SendMessageW(m_hwnd, WM_SETICON, ICON_SMALL, (LPARAM)smallIcon);

    BuildControls();
    // A screen reader names a window by its text, and this window draws its own
    // caption, so say who it is here rather than leaving it nameless.
    SetWindowTextW(m_hwnd, L"KOPAC colibry");

    // A remembered account comes back filled in: the most recent address, its saved
    // password and the toggle on, so a return visit is one Enter press.
    const std::vector<RememberedAccount> saved = AuthRememberedAccounts();
    const std::wstring remembered = saved.empty() ? std::wstring() : saved.front().name;
    if (!remembered.empty()) {
        m_email->SetText(remembered);
        FillSavedPassword(remembered);
    }

    Layout();
    ShowWindow(m_hwnd, show);
    // DWM only honours the caption attribute reliably once the frame exists.
    ApplyWindowTheme(m_hwnd);
    UpdateWindow(m_hwnd);
    if (!m_password->GetText().empty())
        SetFocus(m_primary->hWnd);   // nothing left to type
    else if (!remembered.empty())
        SetFocus(m_password->hWnd);
    else
        SetFocus(m_email->hWnd);
    return true;
}

void LoginWindow::BuildControls()
{
    const auto field = [this](const std::wstring& hint, bool password) {
        TextField* f = TextField::Create(m_hwnd, L"", hint);
        f->password = password;
        f->tabStop = true;
        f->Changed = [this, f](const std::wstring&) {
            ClearErrors();
            RefreshSuggestion();
            // Another remembered account typed in gets its saved password filled in, the
            // way a list of remembered names would when one is chosen.
            if (f == m_email && m_password && m_mode == Mode::SignIn &&
                m_password->GetText().empty()) {
                const std::wstring typed = NormalizeEmail(m_email->GetText());
                if (!typed.empty())
                    FillSavedPassword(typed);
            }
            Layout();
        };
        return f;
    };

    m_email = field(L"name@example.com", false);
    m_email->a11yName = L"Email address";
    m_email->maxLength = 254;

    m_password = field(L"at least 10 characters", true);
    m_password->a11yName = L"Password";
    m_password->maxLength = kMaxPasswordLength;

    m_confirm = field(L"the same password again", true);
    m_confirm->a11yName = L"Confirm password";
    m_confirm->maxLength = kMaxPasswordLength;

    m_show = Button::Create(m_hwnd, L"Show", Button::Link, [this] {
        const bool show = m_password->password;
        m_password->password = !show;
        m_confirm->password = !show;
        m_show->SetText(show ? L"Hide" : L"Show");
        m_password->Invalidate();
        m_confirm->Invalidate();
    });
    m_show->tabStop = true;

    m_forgot = Button::Create(m_hwnd, L"Forgot password?", Button::Link, [this] { OpenReset(); });
    m_forgot->tabStop = true;

    m_suggestion = Button::Create(m_hwnd, L"", Button::Link, [this] {
        if (m_suggested.empty())
            return;
        m_email->SetText(m_suggested);
        ClearErrors();
        RefreshSuggestion();
        Layout();
        SetFocus(m_password->hWnd);
    });
    m_suggestion->tabStop = true;

    m_remember = Toggle::Create(m_hwnd, L"Keep me signed in on this PC", true, nullptr);
    m_remember->tabStop = true;
    m_remember->bg = c.Card;
    m_remember->hasBg = true;

    m_primary = Button::Create(m_hwnd, L"Sign in", Button::Accent, [this] { Submit(); });
    m_primary->tabStop = true;

    m_google = Button::Create(m_hwnd, L"Sign in with Google", Button::Standard,
                              [this] { StartProvider(Provider::Google); });
    m_google->googleMark = true;
    m_google->tabStop = true;

    m_microsoft = Button::Create(m_hwnd, L"Sign in with Microsoft", Button::Standard,
                                 [this] { StartProvider(Provider::Microsoft); });
    m_microsoft->windowsMark = true;
    m_microsoft->tabStop = true;

    m_switch = Button::Create(m_hwnd, L"Create an account instead", Button::Link,
                              [this] { SetMode(m_mode == Mode::SignIn ? Mode::Create : Mode::SignIn); });
    m_switch->tabStop = true;

    // Sign-in setup: one client per provider, each with its own Save so one can be set
    // up without the other.
    m_gClient = TextField::Create(m_hwnd, L"", kGoogleClientIdPlaceholder);
    m_gClient->a11yName = L"Google client ID";
    m_gClient->maxLength = 200;
    m_gClient->tabStop = true;
    m_gSecret = TextField::Create(m_hwnd, L"", L"GOCSPX-... from the same client");
    m_gSecret->a11yName = L"Google client secret";
    m_gSecret->password = true;
    m_gSecret->maxLength = 200;
    m_gSecret->tabStop = true;
    m_gSave = Button::Create(m_hwnd, L"Save Google", Button::Accent,
                             [this] { ApplySetup(Provider::Google); });
    m_gSave->tabStop = true;
    m_msClient = TextField::Create(m_hwnd, L"", kMicrosoftClientIdPlaceholder);
    m_msClient->a11yName = L"Microsoft client ID";
    m_msClient->maxLength = 64;
    m_msClient->tabStop = true;
    m_msSave = Button::Create(m_hwnd, L"Save Microsoft", Button::Accent,
                              [this] { ApplySetup(Provider::Microsoft); });
    m_msSave->tabStop = true;
    m_gCancel = Button::Create(m_hwnd, L"Close", Button::Ghost, [this] { CancelOverlay(); });
    m_gCancel->tabStop = true;

    // reset card
    m_rEmail = TextField::Create(m_hwnd, L"", L"the address on this PC");
    m_rEmail->a11yName = L"Account to reset";
    m_rEmail->maxLength = 254;
    m_rEmail->tabStop = true;
    m_rRemove = Button::Create(m_hwnd, L"Remove this account", Button::Danger,
                               [this] { ResetAccount(); });
    m_rRemove->tabStop = true;
    m_rCancel = Button::Create(m_hwnd, L"Keep my account", Button::Ghost,
                               [this] { CancelOverlay(); });
    m_rCancel->tabStop = true;

    // Link and ghost buttons sit on the card, so they carry its colour.
    for (Button* b : {m_show, m_forgot, m_suggestion, m_switch, m_gCancel, m_rCancel}) {
        b->bg = c.Card;
        b->hasBg = true;
    }

    ShowOverlay(Overlay::None);
    SetMode(Mode::SignIn);
}

// ---------------------------------------------------------------- layout

void LoginWindow::Layout()
{
    // WM_SIZE can arrive before BuildControls has made the children.
    if (!m_hwnd || !m_primary)
        return;
    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    const int W = rc.right, H = rc.bottom;

    const bool create = m_mode == Mode::Create;
    const FormLayout f = FormRows(W, create);

    m_email->SetBounds(f.inX, f.email, f.inW, f.fieldH);
    m_suggestion->SetBounds(f.inX, f.email + f.fieldH + S(2), f.inW, S(20));
    m_suggestion->Show(!m_suggested.empty() && m_overlay == Overlay::None);

    m_password->SetBounds(f.inX, f.password, f.inW - S(64), f.fieldH);
    if (create)
        m_confirm->SetBounds(f.inX, f.confirm, f.inW - S(64), f.fieldH);
    // Both links sit on the label row, which ends exactly where the field starts.
    m_show->SetBounds(f.inX + f.inW - S(56), f.password - S(20), S(56), S(20));
    m_forgot->SetBounds(f.inX + f.inW - S(200), f.password - S(20), S(140), S(20));

    m_remember->SetBounds(f.inX, f.remember, f.inW, S(24));
    m_primary->SetBounds(f.inX, f.primary, f.inW, S(44));
    m_google->SetBounds(f.inX, f.google, f.inW, S(42));
    m_microsoft->SetBounds(f.inX, f.microsoft, f.inW, S(42));
    m_switch->SetBounds(f.inX, f.toggle, f.inW, S(24));

    m_primary->SetText(m_busy ? (create ? L"Creating account…" : L"Signing in…")
                              : (create ? L"Create account" : L"Sign in"));
    m_primary->enabled = !m_busy;

    // Overlay cards float over the form, centred.
    const OverlayLayout o = OverlayRows(W, H, OverlayHeight());
    m_gClient->SetBounds(o.x + S(24), o.googleClient, o.w - S(48), S(38));
    m_gSecret->SetBounds(o.x + S(24), o.googleSecret, o.w - S(48), S(38));
    m_gSave->SetBounds(o.x + S(24), o.googleSave, o.w - S(48), S(36));
    m_msClient->SetBounds(o.x + S(24), o.microsoftClient, o.w - S(48), S(38));
    m_msSave->SetBounds(o.x + S(24), o.microsoftSave, o.w - S(48), S(36));
    m_gCancel->SetBounds(o.x + S(24), o.cancel, o.w - S(48), S(36));
    m_rEmail->SetBounds(o.x + S(24), o.resetEmail, o.w - S(48), S(38));
    m_rRemove->SetBounds(o.x + S(24), o.resetRemove, o.w - S(48), S(40));
    m_rCancel->SetBounds(o.x + S(24), o.cancel, o.w - S(48), S(36));

    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void LoginWindow::ApplyModeHeight()
{
    if (!m_hwnd)
        return;
    RECT wr{};
    GetWindowRect(m_hwnd, &wr);
    RECT box{0, 0, S(kDesignW), S(m_mode == Mode::Create ? kCreateH : kSignInH)};
    AdjustWindowRectEx(&box, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, FALSE, 0);
    int w = box.right - box.left, h = box.bottom - box.top;
    SetWindowPos(m_hwnd, nullptr, wr.left, wr.top, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
}

void LoginWindow::ShowOverlay(Overlay overlay)
{
    m_overlay = overlay;
    const bool setup = overlay == Overlay::Setup;
    const bool reset = overlay == Overlay::Reset;

    m_gClient->Show(setup);
    m_gSecret->Show(setup);
    m_gSave->Show(setup);
    m_msClient->Show(setup);
    m_msSave->Show(setup);
    m_gCancel->Show(setup || overlay == Overlay::Provider);
    m_rEmail->Show(reset);
    m_rRemove->Show(reset);
    m_rCancel->Show(reset);

    for (CustomControl* ctl : {static_cast<CustomControl*>(m_email),
                               static_cast<CustomControl*>(m_password),
                               static_cast<CustomControl*>(m_confirm),
                               static_cast<CustomControl*>(m_show),
                               static_cast<CustomControl*>(m_forgot),
                               static_cast<CustomControl*>(m_remember),
                               static_cast<CustomControl*>(m_primary),
                               static_cast<CustomControl*>(m_google),
                               static_cast<CustomControl*>(m_microsoft),
                               static_cast<CustomControl*>(m_switch),
                               static_cast<CustomControl*>(m_suggestion)})
        ctl->Show(overlay == Overlay::None);

    if (overlay != Overlay::None)
        Layout();

    if (setup)
        SetFocus(m_gClient->hWnd);
    else if (overlay == Overlay::Provider)
        SetFocus(m_gCancel->hWnd);
    else if (reset)
        SetFocus(m_rEmail->hWnd);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

// ---------------------------------------------------------------- behaviour

void LoginWindow::SetMode(Mode mode)
{
    m_mode = mode;
    m_busy = false;
    ClearErrors();
    m_hint.clear();
    m_password->password = true;
    m_confirm->password = true;
    m_show->SetText(L"Show");
    m_confirm->Show(mode == Mode::Create);
    m_switch->SetText(mode == Mode::Create ? L"I already have an account"
                                           : L"Create an account instead");
    m_forgot->Show(mode == Mode::SignIn);
    m_remember->Show(mode == Mode::SignIn);
    ApplyModeHeight();
    Layout();
}

void LoginWindow::ClearErrors()
{
    m_emailError.clear();
    m_passwordError.clear();
    m_confirmError.clear();
    m_email->invalid = false;
    m_password->invalid = false;
    m_confirm->invalid = false;
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

/// Puts a remembered account's saved password into the password box. With nothing
/// stored the box is left alone, and the person types the password as usual.
void LoginWindow::FillSavedPassword(const std::wstring& email)
{
    std::wstring password;
    if (!AuthSavedPassword(email, password))
        return;
    m_password->SetText(password);
    m_remember->SetOn(true);
    SecureZeroMemory(password.data(), password.size() * sizeof(wchar_t));
}

void LoginWindow::RefreshSuggestion()
{
    m_suggested = SuggestEmailFix(m_email->GetText());
    if (m_suggested.empty())
        return;
    m_suggestion->SetText(L"Did you mean " + m_suggested + L"?");
    Layout();
}

void LoginWindow::Submit()
{
    if (m_overlay != Overlay::None || m_busy)
        return;
    ClearErrors();
    m_hint.clear();

    const std::wstring email = NormalizeEmail(m_email->GetText());
    const std::wstring password = m_password->GetText();

    if (m_mode == Mode::Create) {
        if (const AuthStatus check = ValidateEmail(email); check != AuthStatus::Ok) {
            m_emailError = AuthStatusMessage(check);
            m_email->invalid = true;
        }
        if (const AuthStatus check = ValidatePassword(email, password); check != AuthStatus::Ok) {
            m_passwordError = AuthStatusMessage(check);
            m_password->invalid = true;
        } else if (m_confirm->GetText() != password) {
            m_confirmError = L"Both passwords must be the same.";
            m_confirm->invalid = true;
        }
        if (!m_emailError.empty()) {
            InvalidateRect(m_hwnd, nullptr, FALSE);
            SetFocus(m_email->hWnd);
            return;
        }
        if (!m_passwordError.empty()) {
            InvalidateRect(m_hwnd, nullptr, FALSE);
            SetFocus(m_password->hWnd);
            return;
        }
        if (!m_confirmError.empty()) {
            InvalidateRect(m_hwnd, nullptr, FALSE);
            SetFocus(m_confirm->hWnd);
            return;
        }
    } else if (email.empty() || ValidateEmail(email) != AuthStatus::Ok) {
        m_emailError = email.empty() ? L"Type the email address of your account."
                                     : AuthStatusMessage(ValidateEmail(email));
        m_email->invalid = true;
        InvalidateRect(m_hwnd, nullptr, FALSE);
        SetFocus(m_email->hWnd);
        return;
    }

    // The key derivation takes a moment; say so before it starts, and block a
    // second click while it runs.
    m_busy = true;
    Layout();
    UpdateWindow(m_hwnd);

    if (m_mode == Mode::Create) {
        if (const AuthStatus created = AuthCreateLocalAccount(email, password);
            created != AuthStatus::Ok) {
            m_busy = false;
            if (created == AuthStatus::NameTaken) {
                m_emailError = AuthStatusMessage(created);
                m_email->invalid = true;
            } else {
                m_passwordError = AuthStatusMessage(created);
                m_password->invalid = true;
            }
            Layout();
            return;
        }
    }

    Account account;
    int retryAfter = 0;
    const AuthStatus status = AuthSignInLocal(email, password, account, &retryAfter);
    m_busy = false;
    if (status != AuthStatus::Ok) {
        if (status == AuthStatus::BadCredentials) {
            m_passwordError = AuthStatusMessage(status);
            m_password->invalid = true;
        } else if (status == AuthStatus::TooManyAttempts) {
            m_passwordError = retryAfter > 0
                                  ? L"Too many attempts. Try again in " +
                                        std::to_wstring(retryAfter) + L" seconds."
                                  : AuthStatusMessage(status);
            m_password->invalid = true;
        } else {
            m_passwordError = AuthStatusMessage(status);
        }
        Layout();
        SetFocus(m_password->hWnd);
        return;
    }

    if (m_remember->on)
    {
        // The password is still in hand here, so "remember me" keeps it in Credential
        // Manager for the next start. The session needs no password: it is sealed.
        AuthRememberLocalAccount(account.name, password);
        AuthKeepSession(account.name);
    }
    else
    {
        AuthForgetAccount(account.name);   // an unchecked box forgets a saved account
        AuthEndSession();
    }
    Finish(account);
}

void LoginWindow::OpenReset()
{
    m_overlayStatus.clear();
    m_rEmail->SetText(NormalizeEmail(m_email->GetText()));
    ShowOverlay(Overlay::Reset);
    Layout();
}

void LoginWindow::ResetAccount()
{
    const std::wstring email = NormalizeEmail(m_rEmail->GetText());
    if (ValidateEmail(email) != AuthStatus::Ok) {
        m_overlayStatus = L"Type the whole address of the account on this PC.";
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    if (!AuthHasAccount(email)) {
        m_overlayStatus = L"No account on this PC uses that address.";
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    if (const AuthStatus status = AuthResetAccount(email); status != AuthStatus::Ok) {
        m_overlayStatus = AuthStatusMessage(status);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    ShowOverlay(Overlay::None);
    m_password->SetText(L"");
    m_confirm->SetText(L"");
    m_email->SetText(email);
    SetMode(Mode::Create);
    m_hint = L"Account removed. Create it again with a new password.";
    InvalidateRect(m_hwnd, nullptr, FALSE);
    SetFocus(m_password->hWnd);
}

void LoginWindow::Finish(const Account& account)
{
    if (m_closing)
        return;
    m_outcome.signedIn = true;
    m_outcome.account = account;
    m_closing = true;
    DestroyWindow(m_hwnd);
}

void LoginWindow::StartProvider(Provider provider)
{
    m_provider = provider;
    m_overlayStatus.clear();
    const bool configured = provider == Provider::Microsoft ? MicrosoftClientConfigured()
                                                            : GoogleClientConfigured();
    if (!configured) {
        // No client for this provider on this PC yet: say what to paste, with both
        // providers on one card so either can be set up here.
        m_waiting = false;
        m_gClient->SetText(GoogleClientId());
        m_gSecret->SetText(L"");
        m_msClient->SetText(MicrosoftClientId());
        ShowOverlay(Overlay::Setup);
        return;
    }
    ShowOverlay(Overlay::Provider);
    if (m_waiting)
        return;   // a round trip is already under way; the card just came back
    m_work = std::make_shared<ProviderWork>();
    m_work->cancel = std::make_shared<std::atomic<int>>(0);
    m_work->provider = provider;
    auto work = m_work;
    const HWND hwnd = m_hwnd;
    m_waiting = true;
    InvalidateRect(m_hwnd, nullptr, FALSE);
    std::thread([work, hwnd] {
        std::wstring error;
        if (work->provider == Provider::Microsoft) {
            MicrosoftIdentity identity;
            work->ok = MicrosoftSignIn(identity, error, (volatile LONG*)work->cancel.get());
            work->email = identity.email;
            work->name = identity.name;
        } else {
            GoogleIdentity identity;
            work->ok = GoogleSignIn(identity, error, (volatile LONG*)work->cancel.get());
            work->email = identity.email;
            work->name = identity.name;
        }
        if (!work->ok)
            work->error = error;
        work->done = true;
        PostMessageW(hwnd, WM_PROVIDERDONE, 0, 0);
    }).detach();
}

void LoginWindow::ApplySetup(Provider provider)
{
    const bool saved = provider == Provider::Microsoft
                           ? MicrosoftSaveClient(m_msClient->GetText())
                           : GoogleSaveClient(m_gClient->GetText(), m_gSecret->GetText());
    m_gSecret->SetText(L"");   // the secret is never shown again
    const std::wstring name = ProviderName(provider);
    if (!saved) {
        m_overlayStatus =
            provider == Provider::Microsoft
                ? L"Paste the Application (client) ID from the Azure app registration."
                : L"Paste the Client ID ending in .apps.googleusercontent.com and its secret.";
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    // Saving the client that was asked for goes straight on into that sign-in; saving
    // the other one leaves the card up so the second client can be pasted too.
    if (provider == m_provider) {
        StartProvider(provider);
        return;
    }
    m_overlayStatus = name + L" sign-in is set up.";
    m_gClient->SetText(GoogleClientId());
    m_msClient->SetText(MicrosoftClientId());
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void LoginWindow::CancelOverlay()
{
    if (m_work && m_work->cancel)
        m_work->cancel->store(1);
    m_waiting = false;
    m_work.reset();
    m_overlayStatus.clear();
    ShowOverlay(Overlay::None);
    SetFocus(m_primary->hWnd);
}

std::vector<CustomControl*> LoginWindow::TabStops() const
{
    std::vector<CustomControl*> stops;
    const auto add = [&stops](CustomControl* ctl) {
        if (ctl && ctl->tabStop && IsWindowVisible(ctl->hWnd) && ctl->enabled)
            stops.push_back(ctl);
    };
    if (m_overlay == Overlay::Setup) {
        add(m_gClient);
        add(m_gSecret);
        add(m_gSave);
        add(m_msClient);
        add(m_msSave);
        add(m_gCancel);
        return stops;
    }
    if (m_overlay == Overlay::Provider) {
        add(m_gCancel);
        return stops;
    }
    if (m_overlay == Overlay::Reset) {
        add(m_rEmail);
        add(m_rRemove);
        add(m_rCancel);
        return stops;
    }
    add(m_email);
    add(m_password);
    add(m_show);
    add(m_forgot);
    if (m_mode == Mode::Create)
        add(m_confirm);
    add(m_remember);
    add(m_primary);
    add(m_google);
    add(m_microsoft);
    add(m_switch);
    return stops;
}

// ---------------------------------------------------------------- painting

LRESULT LoginWindow::Paint()
{
    HWND hWnd = m_hwnd;   // PAINT_BEGIN names its window hWnd, as the controls do
    PAINT_BEGIN
    const int W = pc.rc.right, H = pc.rc.bottom;
    PaintWindowBackground(m_hwnd, g, W, H, c.Canvas);

    // Brand header: the K mark from the KOPAC artwork, set in the accent colour.
    Gdiplus::RectF badge(SF(28), SF(26), SF(42), SF(42));
    RR(g, badge, SF(10), c.Accent);
    DTC(g, L"K", S(26), badge, c.OnAccent, true, true);

    DT(g, L"KOPAC colibry", S(21), Gdiplus::PointF(SF(82), SF(28)), c.TextPrimary, true);
    DT(g, L"tiny engine, immense model", S(11), Gdiplus::PointF(SF(83), SF(56)), c.TextMuted);

    const bool create = m_mode == Mode::Create;
    const FormLayout f = FormRows(W, create);

    Gdiplus::RectF card(SF((float)f.cardX), SF(96), (float)f.cardW, (float)(H - S(144)));
    RR(g, card, SF(12), c.Card, c.Stroke, 1.f);

    const float inX = card.X + SF(24);
    const float inW = card.Width - SF(48);
    DTC(g, create ? L"Create your account" : L"Welcome back", S(24),
        Gdiplus::RectF(inX, SF(118), inW, SF(34)), c.TextPrimary, true, false);
    DTC(g, create ? L"One account for this PC. Nothing leaves the machine."
                  : L"Sign in to the console on this PC.",
        S(12), Gdiplus::RectF(inX, SF(152), inW, SF(20)), c.TextSecondary, false, false);

    const auto label = [&g, &inX, &inW](const wchar_t* text, int y, const Gdiplus::Color& col) {
        DTC(g, text, S(10), Gdiplus::RectF(inX, (float)y, inW, SF(16)), col, false, false);
    };
    label(L"EMAIL", f.email - S(18), c.TextMuted);
    label(L"PASSWORD", f.password - S(18), c.TextMuted);
    if (create)
        label(L"CONFIRM PASSWORD", f.confirm - S(18), c.TextMuted);

    const auto fieldError = [&g, &inX, &inW](const std::wstring& text, int y) {
        if (text.empty())
            return;
        DTC(g, Fit(g, text, S(11), inW), S(11), Gdiplus::RectF(inX, (float)y, inW, SF(18)),
            c.Danger, false, false);
    };
    fieldError(m_emailError, f.emailError);
    fieldError(m_passwordError, f.passwordError);
    fieldError(m_confirmError, f.confirmError);

    // Strength meter, sign-up only: five qualities compressed into four bars.
    if (create && m_passwordError.empty()) {
        const int score = StrengthScore(m_password->GetText());
        const float barW = SF(46), gap = SF(4);
        for (int i = 0; i < 4; ++i) {
            const Gdiplus::Color col = i >= score ? c.SurfacePressed
                                                  : (score >= 3 ? c.Success
                                                                : (score == 2 ? c.Warning : c.Danger));
            RR(g, Gdiplus::RectF(inX + i * (barW + gap), (float)f.strength, barW, SF(4)), SF(2), col);
        }
        static const wchar_t* names[5] = {L"", L"Weak", L"Fair", L"Good", L"Strong"};
        if (score > 0)
            DT(g, names[score], S(10),
               Gdiplus::PointF(inX + 4 * (barW + gap) + SF(6), (float)f.strength - SF(6)),
               score >= 3 ? c.Success : (score == 2 ? c.Warning : c.Danger));
    }

    // Caps Lock is the single most common reason a correct password fails.
    if (m_passwordError.empty() && !m_hint.empty()) {
        DTC(g, Fit(g, m_hint, S(11), inW), S(11),
            Gdiplus::RectF(inX, (float)f.passwordError, inW, SF(18)), c.Success, false, false);
    }
    if ((GetKeyState(VK_CAPITAL) & 1) != 0) {
        HWND focus = GetFocus();
        const bool inPassword = focus == m_password->hWnd || focus == m_confirm->hWnd;
        if (inPassword)
            DTC(g, L"Caps Lock is on.", S(11),
                Gdiplus::RectF(inX, (float)f.passwordError, inW, SF(18)), c.Warning, false, false);
    }

    // "or" divider
    const float midY = (float)f.google - SF(20);
    Ln(g, inX, midY, inX + inW / 2 - SF(24), midY, c.Divider, 1.f);
    Ln(g, inX + inW / 2 + SF(24), midY, inX + inW, midY, c.Divider, 1.f);
    DTC(g, L"or", S(11), Gdiplus::RectF(inX + inW / 2 - SF(20), midY - SF(9), SF(40), SF(18)),
        c.TextMuted, false, true);

    DTC(g, L"PBKDF2-SHA256  ·  accounts stay in %LOCALAPPDATA%", S(10),
        Gdiplus::RectF(SF(28), (float)H - SF(34), (float)W - SF(56), SF(18)), c.TextMuted, false,
        true);
    if (m_overlay == Overlay::None)
        return 0;

    // ---- overlay card
    Gdiplus::SolidBrush scrim(Gdiplus::Color(205, 9, 10, 12));
    g.FillRectangle(&scrim, 0, 0, W, H);
    const OverlayLayout o = OverlayRows(W, H, OverlayHeight());
    const int gW = o.w, gH = o.h, gX = o.x, gY = o.y;
    Gdiplus::RectF gcard((float)gX, (float)gY, (float)gW, (float)gH);
    RR(g, gcard, SF(12), c.Card, c.Stroke, 1.f);

    // The card's mark: Google's G in its own colours, Microsoft's four squares, a K for
    // the setup card, or the reset card's warning sign.
    const bool providerCard = m_overlay == Overlay::Provider || m_overlay == Overlay::Setup;
    const float gcx = (float)gX + SF(38), gcy = (float)gY + SF(40);
    if (m_overlay == Overlay::Setup) {
        El(g, gcx - SF(13), gcy - SF(13), SF(26), SF(26), c.Accent);
        DTC(g, L"K", S(15), Gdiplus::RectF(gcx - SF(13), gcy - SF(14), SF(26), SF(26)), c.OnAccent,
            true, true);
    } else if (providerCard && m_provider == Provider::Google) {
        El(g, gcx - SF(13), gcy - SF(13), SF(26), SF(26), Gdiplus::Color(255, 255, 255));
        DTC(g, L"G", S(16), Gdiplus::RectF(gcx - SF(13), gcy - SF(14), SF(26), SF(26)),
            Gdiplus::Color(255, 66, 133, 244), true, true);
    } else if (providerCard) {
        // Microsoft's mark, white on the dark card.
        const float d = SF(24), half = (d - SF(2)) / 2;
        const float mx = gcx - d / 2, my = gcy - d / 2;
        const Gdiplus::Color tile(255, 255, 255);
        RR(g, Gdiplus::RectF(mx, my, half, half), SF(1), tile);
        RR(g, Gdiplus::RectF(mx + half + SF(2), my, half, half), SF(1), tile);
        RR(g, Gdiplus::RectF(mx, my + half + SF(2), half, half), SF(1), tile);
        RR(g, Gdiplus::RectF(mx + half + SF(2), my + half + SF(2), half, half), SF(1), tile);
    } else {
        El(g, gcx - SF(13), gcy - SF(13), SF(26), SF(26), c.Warning);
        DTC(g, L"!", S(17), Gdiplus::RectF(gcx - SF(13), gcy - SF(14), SF(26), SF(26)), c.OnAccent,
            true, true);
    }
    const wchar_t* title =
        m_overlay == Overlay::Setup
            ? L"Sign-in setup"
            : m_overlay == Overlay::Provider
                  ? (m_provider == Provider::Google ? L"Sign in with Google"
                                                    : L"Sign in with Microsoft")
                  : L"Reset this PC's account";
    DTC(g, title, S(18),
        Gdiplus::RectF((float)gX + SF(62), (float)gY + SF(22), (float)gW - SF(86), SF(28)),
        c.TextPrimary, true, false);

    std::vector<std::wstring> lines;
    // The status line can be a whole sentence ("Google refused the sign-in: ..."), so
    // it wraps onto a second row instead of losing its end to the card width.
    const auto pushStatus = [&lines](const std::wstring& status) {
        if (status.empty())
            return;
        constexpr size_t kLimit = 42;
        if (status.size() <= kLimit) {
            lines.push_back(status);
            return;
        }
        size_t cut = status.rfind(L' ', kLimit);
        if (cut == std::wstring::npos)
            cut = kLimit;
        lines.push_back(status.substr(0, cut));
        lines.push_back(L"   " + status.substr(cut + 1));
    };
    if (m_overlay == Overlay::Setup) {
        lines = {L"One client per provider; nothing is compiled into the program.",
                 L"Google needs its secret too. Microsoft's desktop client does not."};
        // The status sits under the buttons instead of in this block: the card is tall,
        // so a long sentence there cannot run into a field's label.
        if (!m_overlayStatus.empty())
            DTC(g, Fit(g, m_overlayStatus, S(11), (float)gW - SF(48)), S(11),
                Gdiplus::RectF((float)gX + SF(24), (float)o.microsoftSave + SF(44),
                               (float)gW - SF(48), SF(18)),
                c.TextSecondary, false, false);
    } else if (providerCard) {
        const std::wstring name = ProviderName(m_provider);
        lines = {m_waiting ? L"Finish in your browser: choose your " + name + L" account."
                           : name + L" sign-in did not finish.",
                 m_waiting ? L"This window closes by itself when " + name + L" answers."
                           : L"Try again, or sign in with an email account."};
        pushStatus(m_overlayStatus);
    } else {
        lines = {L"Accounts are local files: no email reset link exists.",
                 L"Remove it here, then create it again.",
                 L"Models, folders and settings are not touched."};
        pushStatus(m_overlayStatus);
    }
    float ty = (float)gY + SF(58);
    for (const std::wstring& line : lines) {
        if (line.empty())
            continue;
        DTC(g, Fit(g, line, S(11), (float)gW - SF(48)), S(11),
            Gdiplus::RectF((float)gX + SF(24), ty, (float)gW - SF(48), SF(20)), c.TextSecondary,
            false, false);
        ty += SF(20);
    }

    const auto overlayLabel = [&g, &gX, &gW](const wchar_t* text, int y) {
        DTC(g, text, S(10), Gdiplus::RectF((float)gX + SF(24), (float)y - SF(20), (float)gW - SF(48), SF(16)),
            c.TextMuted, false, false);
    };
    if (m_overlay == Overlay::Reset)
        overlayLabel(L"EMAIL ON THIS PC", o.resetEmail);
    if (m_overlay == Overlay::Setup) {
        overlayLabel(L"GOOGLE CLIENT ID", o.googleClient);
        overlayLabel(L"GOOGLE CLIENT SECRET", o.googleSecret);
        overlayLabel(L"MICROSOFT APPLICATION (CLIENT) ID", o.microsoftClient);
    }

    if (m_overlay == Overlay::Provider && m_waiting) {
        const DWORD tick = GetTickCount();
        for (int i = 0; i < 3; ++i) {
            const float phase = (float)((tick / 4 + i * 60) % 360) * 3.14159f / 180.f;
            const BYTE a = (BYTE)(90 + 150 * (0.5f + 0.5f * sinf(phase)));
            El(g, (float)gX + SF(24) + i * SF(16), (float)gY + SF(96) + SF(4) * sinf(phase), SF(8),
               SF(8), Gdiplus::Color(a, 56, 189, 248));
        }
        SetTimer(m_hwnd, 7, 40, nullptr);
    } else {
        KillTimer(m_hwnd, 7);
    }

    PAINT_END
}

// ---------------------------------------------------------------- messages

LRESULT CALLBACK LoginWindow::Proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    auto* self = (LoginWindow*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (msg == WM_NCCREATE) {
        auto* cs = (CREATESTRUCTW*)lp;
        self = (LoginWindow*)cs->lpCreateParams;
        self->m_hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)self);
        return TRUE;
    }
    if (!self)
        return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
    case WM_PAINT:
        return self->Paint();
    case WM_ERASEBKGND:
        return 1;
    case WM_GETMINMAXINFO: {
        auto* info = (MINMAXINFO*)lp;
        RECT box{0, 0, S(kDesignW), S(self->m_mode == Mode::Create ? kCreateH : kSignInH)};
        AdjustWindowRectEx(&box, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, FALSE, 0);
        info->ptMinTrackSize.x = box.right - box.left;
        info->ptMinTrackSize.y = box.bottom - box.top;
        info->ptMaxTrackSize = info->ptMinTrackSize;
        return 0;
    }
    case WM_SIZE:
        self->Layout();
        return 0;
    case WM_SETTINGCHANGE:
        // Light or dark was switched while the card is up: follow it, the palette is
        // one struct.
        if (lp && wcscmp((const wchar_t*)lp, L"ImmersiveColorSet") == 0 && FollowSystemTheme(hwnd))
            InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_DPICHANGED: {
        // Per-monitor v2: the card keeps its design size at the new scale.
        SetScaleFromWindow(hwnd);
        auto* rect = (RECT*)lp;
        SetWindowPos(hwnd, nullptr, rect->left, rect->top, rect->right - rect->left,
                     rect->bottom - rect->top, SWP_NOZORDER | SWP_NOACTIVATE);
        self->Layout();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_SETFOCUS:
        // Focus a child instead of sitting on the frame, so typing starts at once.
        if (self->m_overlay == Overlay::None)
            SetFocus(self->m_email->hWnd);
        return 0;
    case WM_KOPAC_TAB: {
        auto stops = self->TabStops();
        if (stops.empty())
            return 0;
        HWND focused = GetFocus();
        int at = -1;
        for (size_t i = 0; i < stops.size(); ++i)
            if (stops[i]->hWnd == focused)
                at = (int)i;
        const int step = wp ? -1 : 1;
        const int next = at < 0 ? 0 : ((int)at + step + (int)stops.size()) % (int)stops.size();
        SetFocus(stops[next]->hWnd);
        return 0;
    }
    case WM_KOPAC_ESCAPE:
        if (self->m_overlay != Overlay::None)
            self->CancelOverlay();
        else
            PostMessageW(hwnd, WM_CLOSE, 0, 0);
        return 0;
    case WM_KOPAC_ENTER:
        if (self->m_overlay == Overlay::Setup) {
            self->ApplySetup(self->m_provider);
        } else if (self->m_overlay == Overlay::Reset) {
            self->ResetAccount();
        } else {
            self->Submit();
        }
        return 0;
    case WM_TIMER:
        if (wp == 7)
            InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_KEYDOWN:
    case WM_KEYUP:
        // Caps Lock and the strength meter change without the text changing.
        InvalidateRect(hwnd, nullptr, FALSE);
        break;
    case WM_PROVIDERDONE: {
        auto work = self->m_work;
        if (!work || !work->done)
            return 0;
        self->m_waiting = false;
        KillTimer(hwnd, 7);
        if (work->ok) {
            Account account;
            if (work->provider == Provider::Microsoft)
                AuthRecordMicrosoftAccount(work->email, account);
            else
                AuthRecordGoogleAccount(work->email, account);
            // A provider account keeps no password here, so "remember me" can only keep
            // the session; the address itself stays with the provider.
            if (self->m_remember->on)
                AuthKeepSession(account.name);
            else
                AuthEndSession();
            self->Finish(account);
            return 0;
        }
        self->m_overlayStatus = work->error.empty()
                                    ? std::wstring(ProviderName(work->provider)) +
                                          L" sign-in was cancelled."
                                    : work->error;
        self->m_work.reset();
        InvalidateRect(hwnd, nullptr, FALSE);
        SetFocus(self->m_gCancel->hWnd);
        return 0;
    }
    case WM_CLOSE:
        if (self->m_work && self->m_work->cancel)
            self->m_work->cancel->store(1);
        self->m_closing = true;
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace

LoginOutcome RunLogin(HINSTANCE instance)
{
    // Signed in on this PC and not signed out since: the console opens on that account
    // instead of asking again. Sign out in Settings clears the session, and so does changing
    // the password or removing the account.
    Account kept;
    if (AuthSessionAccount(kept))
    {
        LoginOutcome resumed;
        resumed.signedIn = true;
        resumed.account = kept;
        return resumed;
    }

    LoginWindow window(instance);
    if (!window.Create(SW_SHOW)) {
        LoginOutcome failed;
        return failed;
    }
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    LoginOutcome outcome;
    if (window.SignedIn()) {
        outcome.signedIn = true;
        outcome.account = window.SignedAccount();
    }
    return outcome;
}

}  // namespace kopac
