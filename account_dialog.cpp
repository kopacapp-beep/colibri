// account_dialog.cpp - modal cards for changing the password and removing the
// account. Same custom-control framework as the sign-in window, so a Settings
// action never drops the app back into stock Win32 controls.
#include "account_dialog.h"

#include <dwmapi.h>
#include <objidl.h>
#include <gdiplus.h>

#include "ui.h"

#include <string>
#include <vector>

namespace kopac {
namespace {


constexpr int kDesignW = 440;
constexpr int kChangeH = 452;
constexpr int kRemoveH = 352;

// Layout() and Paint() read the same rows, so a label cannot drift off its field.
struct FieldRows {
    int inX, inW, fieldH;
    int first;    // y of the first field
    int gap;      // field height plus the space before the next label
    int errorY;   // the one error line, above the buttons
    int rowY;     // buttons: Save on the right, Cancel on the left
};

FieldRows Rows(int W, int H, bool remove) {
    FieldRows r{};
    r.inX = S(24);
    r.inW = W - S(48);
    r.fieldH = S(38);
    // Remove mode draws two warning lines above its single field, so it starts lower.
    r.first = remove ? S(170) : S(106);
    r.gap = r.fieldH + S(34);
    r.errorY = H - S(96);
    r.rowY = H - S(58);
    return r;
}

enum class Kind { ChangePassword, Remove };

class AccountDialog {
public:
    AccountDialog(HINSTANCE instance, Kind kind, const Account& account)
        : m_instance(instance), m_kind(kind), m_account(account) {}

    bool Run(HWND owner);
    bool Done() const { return m_done; }

    static LRESULT CALLBACK Proc(HWND, UINT, WPARAM, LPARAM);

private:
    void BuildControls();
    void Layout();
    LRESULT Paint();
    void Submit();
    void Close();

    HINSTANCE m_instance = nullptr;
    Kind m_kind = Kind::ChangePassword;
    Account m_account;
    HWND m_owner = nullptr;
    HWND m_hwnd = nullptr;
    bool m_done = false;

    TextField* m_current = nullptr;
    TextField* m_fresh = nullptr;
    TextField* m_confirm = nullptr;
    Button* m_primary = nullptr;
    Button* m_cancel = nullptr;
    std::wstring m_error;
};

bool AccountDialog::Run(HWND owner)
{
    m_owner = owner;
    if (!m_hwnd) {
        EnsureClass(L"KOPACColibryAccount", AccountDialog::Proc);
        SetScaleFromWindow(owner);

        RECT box{0, 0, S(kDesignW), S(m_kind == Kind::Remove ? kRemoveH : kChangeH)};
        AdjustWindowRectEx(&box, WS_POPUP | WS_CAPTION | WS_SYSMENU, FALSE, 0);
        const int w = box.right - box.left, h = box.bottom - box.top;

        RECT o{};
        GetWindowRect(owner, &o);
        const int x = o.left + ((o.right - o.left) - w) / 2;
        const int y = o.top + ((o.bottom - o.top) - h) / 2;
        m_hwnd = CreateWindowExW(WS_EX_DLGMODALFRAME, L"KOPACColibryAccount",
                                 m_kind == Kind::Remove ? L"Remove account" : L"Change password",
                                 WS_POPUP | WS_CAPTION | WS_SYSMENU, x, y, w, h, owner, nullptr,
                                 m_instance, this);
        if (!m_hwnd)
            return false;
        ApplyWindowTheme(m_hwnd);
        BuildControls();
        Layout();
    }

    EnableWindow(owner, FALSE);
    ShowWindow(m_hwnd, SW_SHOW);
    ApplyWindowTheme(m_hwnd);
    UpdateWindow(m_hwnd);
    SetFocus((m_current && IsWindowVisible(m_current->hWnd)) ? m_current->hWnd : m_primary->hWnd);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    EnableWindow(owner, TRUE);
    SetForegroundWindow(owner);
    return m_done;
}

namespace {

// The sign-in card answers both causes with one sentence about the address and the
// password. This dialog has no address field, so it says what is actually wrong.
std::wstring FieldMessage(AuthStatus status, bool remove)
{
    if (status == AuthStatus::BadCredentials)
        return remove ? L"That password is not right." : L"Your current password is not right.";
    return AuthStatusMessage(status);
}

} // namespace

void AccountDialog::BuildControls()
{
    const auto field = [this](const std::wstring& hint) {
        TextField* f = TextField::Create(m_hwnd, L"", hint);
        f->password = true;
        f->tabStop = true;
        f->maxLength = kMaxPasswordLength;
        f->Changed = [this](const std::wstring&) {
            m_error.clear();
            InvalidateRect(m_hwnd, nullptr, FALSE);
        };
        return f;
    };

    if (m_kind == Kind::ChangePassword) {
        m_current = field(L"your current password");
        m_fresh = field(L"at least 10 characters");
        m_confirm = field(L"the new password again");
    } else if (m_account.kind == AccountKind::Local) {
        m_current = field(L"your password");
    }

    m_primary = Button::Create(m_hwnd,
                               m_kind == Kind::Remove ? L"Remove account" : L"Save password",
                               m_kind == Kind::Remove ? Button::Danger : Button::Accent,
                               [this] { Submit(); });
    m_primary->tabStop = true;
    m_cancel = Button::Create(m_hwnd, L"Cancel", Button::Ghost, [this] { Close(); });
    m_cancel->tabStop = true;
    m_cancel->bg = c.Canvas;
    m_cancel->hasBg = true;
}

void AccountDialog::Layout()
{
    // WM_SIZE arrives while the window is still being created, before the controls.
    if (!m_hwnd || !m_primary)
        return;
    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    const bool remove = m_kind == Kind::Remove;
    const FieldRows r = Rows(rc.right, rc.bottom, remove);

    int y = r.first;
    for (TextField* f : {m_current, m_fresh, m_confirm}) {
        if (!f)
            continue;
        f->SetBounds(r.inX, y, r.inW, r.fieldH);
        y += r.gap;
    }

    // Save on the right, Cancel on the left, on one row: the shape every modern
    // form uses, and it leaves room for the error line above it.
    m_primary->SetBounds(r.inX + r.inW - S(190), r.rowY, S(190), S(40));
    m_cancel->SetBounds(r.inX, r.rowY, S(104), S(40));
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void AccountDialog::Submit()
{
    if (m_kind == Kind::ChangePassword) {
        const std::wstring current = m_current->GetText();
        const std::wstring fresh = m_fresh->GetText();
        m_current->invalid = false;
        m_fresh->invalid = false;
        m_confirm->invalid = false;

        if (m_confirm->GetText() != fresh) {
            m_error = L"Both new passwords must be the same.";
            m_confirm->invalid = true;
            InvalidateRect(m_hwnd, nullptr, FALSE);
            SetFocus(m_confirm->hWnd);
            return;
        }
        const AuthStatus status = AuthChangePassword(m_account.name, current, fresh);
        if (status != AuthStatus::Ok) {
            m_error = FieldMessage(status, false);
            if (status == AuthStatus::BadCredentials || status == AuthStatus::TooManyAttempts)
                m_current->invalid = true;
            else
                m_fresh->invalid = true;
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
        // Still signed in: a session that was kept is refreshed for the new salt and hash,
        // so the next launch stays signed in instead of going stale over this change.
        Account kept;
        if (AuthSessionAccount(kept)) AuthKeepSession(m_account.name);
        m_done = true;
        Close();
        return;
    }

    const std::wstring password = m_current ? m_current->GetText() : std::wstring();
    const AuthStatus status = AuthRemoveAccount(m_account.name, password);
    if (status != AuthStatus::Ok) {
        m_error = FieldMessage(status, true);
        if (m_current)
            m_current->invalid = true;
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    m_done = true;
    Close();
}

void AccountDialog::Close()
{
    if (m_hwnd)
        DestroyWindow(m_hwnd);
}

LRESULT AccountDialog::Paint()
{
    HWND hWnd = m_hwnd;
    PAINT_BEGIN
    const int W = pc.rc.right, H = pc.rc.bottom;
    PaintWindowBackground(m_hwnd, g, W, H, c.Canvas);

    const bool remove = m_kind == Kind::Remove;
    DT(g, remove ? L"Remove this account" : L"Change your password", S(20),
       Gdiplus::PointF(SF(24), SF(22)), c.TextPrimary, true);
    DT(g, m_account.name, S(11), Gdiplus::PointF(SF(25), SF(54)), c.TextMuted);

    const FieldRows rows = Rows(W, pc.rc.bottom, remove);
    const auto label = [&g, &W](const wchar_t* text, int at, const Gdiplus::Color& col) {
        DTC(g, text, S(10), Gdiplus::RectF(SF(24), (float)at, (float)W - SF(48), SF(16)), col,
            false, false);
    };

    if (remove) {
        DTC(g, L"The account is deleted from this PC. Models, folders and settings stay,", S(11),
            Gdiplus::RectF(SF(24), SF(84), (float)W - SF(48), SF(18)), c.TextSecondary, false,
            false);
        DTC(g, L"and a new account can be created at the next sign-in.", S(11),
            Gdiplus::RectF(SF(24), SF(104), (float)W - SF(48), SF(18)), c.TextSecondary, false,
            false);
        if (m_current)
            label(L"YOUR PASSWORD", rows.first - S(18), c.TextMuted);
    } else {
        static const wchar_t* names[3] = {L"CURRENT PASSWORD", L"NEW PASSWORD", L"NEW PASSWORD AGAIN"};
        for (int i = 0; i < 3; ++i)
            label(names[i], rows.first + i * rows.gap - S(18), c.TextMuted);
    }

    if (!m_error.empty())
        DTC(g, Fit(g, m_error, S(11), (float)W - SF(48)), S(11),
            Gdiplus::RectF(SF(24), (float)rows.errorY, (float)W - SF(48), SF(18)), c.Danger,
            false, false);

    PAINT_END
}

LRESULT CALLBACK AccountDialog::Proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    auto* self = (AccountDialog*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (msg == WM_NCCREATE) {
        auto* cs = (CREATESTRUCTW*)lp;
        self = (AccountDialog*)cs->lpCreateParams;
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
    case WM_SIZE:
        self->Layout();
        return 0;
    case WM_SETTINGCHANGE:
        // Light or dark was switched while the dialog is open.
        if (lp && wcscmp((const wchar_t*)lp, L"ImmersiveColorSet") == 0 && FollowSystemTheme(hwnd))
            InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_GETMINMAXINFO: {
        auto* info = (MINMAXINFO*)lp;
        RECT box{0, 0, S(kDesignW), S(self->m_kind == Kind::Remove ? kRemoveH : kChangeH)};
        AdjustWindowRectEx(&box, WS_POPUP | WS_CAPTION | WS_SYSMENU, FALSE, 0);
        info->ptMinTrackSize.x = box.right - box.left;
        info->ptMinTrackSize.y = box.bottom - box.top;
        info->ptMaxTrackSize = info->ptMinTrackSize;
        return 0;
    }
    case WM_KOPAC_TAB: {
        std::vector<CustomControl*> stops;
        for (CustomControl* ctl : {static_cast<CustomControl*>(self->m_current),
                                   static_cast<CustomControl*>(self->m_fresh),
                                   static_cast<CustomControl*>(self->m_confirm),
                                   static_cast<CustomControl*>(self->m_primary),
                                   static_cast<CustomControl*>(self->m_cancel)})
            if (ctl && ctl->tabStop && IsWindowVisible(ctl->hWnd))
                stops.push_back(ctl);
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
        self->Close();
        return 0;
    case WM_KOPAC_ENTER:
        self->Submit();
        return 0;
    case WM_CLOSE:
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

bool RunChangePassword(HWND owner, const Account& account)
{
    AccountDialog dialog(GetModuleHandleW(nullptr), Kind::ChangePassword, account);
    return dialog.Run(owner);
}

bool RunRemoveAccount(HWND owner, const Account& account)
{
    AccountDialog dialog(GetModuleHandleW(nullptr), Kind::Remove, account);
    return dialog.Run(owner);
}

}  // namespace kopac
