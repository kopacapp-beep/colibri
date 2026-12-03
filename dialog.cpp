// dialog.cpp - one small modal card: a sentence, the action's own name on the button
// that goes ahead, and Cancel where the keyboard starts. Same custom-control
// framework as the console, so a question never drops the app into stock Win32.
#include "dialog.h"

#include <dwmapi.h>
#include <objidl.h>
#include <gdiplus.h>

#include <algorithm>
#include <string>
#include <vector>

#include "ui.h"

namespace kopac {
namespace {

constexpr int kDesignW = 460;
constexpr int kPad = 24;
constexpr int kTitleTop = 20;
constexpr int kTitleSize = 18;
constexpr int kBodyTop = 54;
constexpr int kBodySize = 13;
constexpr int kLineH = 21;
constexpr int kBtnGap = 26;
constexpr int kBtnH = 40;
constexpr int kGoW = 170;
constexpr int kCancelW = 104;
constexpr int kBottomPad = 22;
constexpr DWORD kStyle = WS_POPUP | WS_CAPTION | WS_SYSMENU;

UINT DpiOf(HWND hwnd) {
    using GetDpiFn = UINT(WINAPI*)(HWND);
    auto fn = (GetDpiFn)GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow");
    if (hwnd && fn) {
        const UINT dpi = fn(hwnd);
        if (dpi) return dpi;
    }
    return (UINT)(96.f * g_scale + 0.5f);
}

// The frame a dialog needs to show a client of clientW x clientH at the DPI it opens on.
void FrameSize(HWND like, DWORD style, int clientW, int clientH, int& w, int& h) {
    RECT r{0, 0, clientW, clientH};
    using AdjustFn = BOOL(WINAPI*)(LPRECT, DWORD, BOOL, DWORD, UINT);
    auto fn = (AdjustFn)GetProcAddress(GetModuleHandleW(L"user32.dll"), "AdjustWindowRectExForDpi");
    if (fn) fn(&r, style, FALSE, 0, DpiOf(like));
    else AdjustWindowRectEx(&r, style, FALSE, 0);
    w = r.right - r.left;
    h = r.bottom - r.top;
}

// The sentence, broken to the card's width: on the newlines the caller wrote, and on the
// spaces between words. One long word is kept whole and ellipsized when it is painted.
std::vector<std::wstring> Wrap(HWND like, const std::wstring& text, float width) {
    std::vector<std::wstring> lines;
    HDC dc = GetDC(like);
    if (!dc) return lines;
    {
        Gdiplus::Graphics g(dc);
        size_t at = 0;
        for (;;) {
            size_t end = text.find(L'\n', at);
            if (end == std::wstring::npos) end = text.size();
            const std::wstring paragraph = text.substr(at, end - at);
            std::wstring current;
            size_t p = 0;
            while (p < paragraph.size()) {
                while (p < paragraph.size() && (paragraph[p] == L' ' || paragraph[p] == L'\t')) ++p;
                size_t q = p;
                while (q < paragraph.size() && paragraph[q] != L' ' && paragraph[q] != L'\t') ++q;
                if (q == p) break;
                const std::wstring word = paragraph.substr(p, q - p);
                const std::wstring probe = current.empty() ? word : current + L' ' + word;
                if (!current.empty() && Ms(g, probe, S(kBodySize)).Width > width) {
                    lines.push_back(current);
                    current = word;
                } else {
                    current = probe;
                }
                p = q;
            }
            lines.push_back(current);   // a paragraph's last line, even when it is empty
            if (end >= text.size()) break;
            at = end + 1;
        }
    }
    ReleaseDC(like, dc);
    return lines;
}

class AskDialog {
public:
    AskDialog(HINSTANCE instance, std::wstring title, std::wstring text, std::wstring action,
              bool danger)
        : m_instance(instance), m_title(std::move(title)), m_text(std::move(text)),
          m_action(std::move(action)), m_danger(danger) {}

    bool Run(HWND owner);
    static LRESULT CALLBACK Proc(HWND, UINT, WPARAM, LPARAM);

private:
    void Build();
    void Layout();
    void Close(bool answer);
    LRESULT Paint();

    HINSTANCE m_instance = nullptr;
    HWND m_owner = nullptr;
    HWND m_hwnd = nullptr;
    std::wstring m_title, m_text, m_action;
    bool m_danger = false;
    bool m_done = false;
    std::vector<std::wstring> m_lines;
    Button* m_go = nullptr;
    Button* m_cancel = nullptr;
};

bool AskDialog::Run(HWND owner) {
    m_owner = owner;
    SetScaleFromWindow(owner);
    EnsureClass(L"KOPACColibryAsk", AskDialog::Proc);

    const int clientW = S(kDesignW);
    m_lines = Wrap(owner, m_text, (float)(clientW - S(kPad) * 2));
    if (m_lines.empty()) m_lines.push_back(L"");
    const int clientH = S(kBodyTop) + (int)m_lines.size() * S(kLineH) + S(kBtnGap) + S(kBtnH) +
                        S(kBottomPad);
    int w = 0, h = 0;
    FrameSize(owner, kStyle, clientW, clientH, w, h);
    RECT o{};
    GetWindowRect(owner, &o);
    const int x = o.left + ((o.right - o.left) - w) / 2;
    const int y = o.top + ((o.bottom - o.top) - h) / 2;

    m_hwnd = CreateWindowExW(WS_EX_DLGMODALFRAME, L"KOPACColibryAsk", m_title.c_str(), kStyle, x, y, w,
                             h, owner, nullptr, m_instance, this);
    if (!m_hwnd) return false;
    ApplyWindowTheme(m_hwnd);
    Build();
    Layout();

    EnableWindow(owner, FALSE);
    ShowWindow(m_hwnd, SW_SHOW);
    ApplyWindowTheme(m_hwnd);
    UpdateWindow(m_hwnd);
    SetFocus(m_cancel->hWnd);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    EnableWindow(owner, TRUE);
    SetForegroundWindow(owner);
    return m_done;
}

void AskDialog::Build() {
    // The button that goes ahead is named after what it does, so it cannot be mistaken
    // for the safe answer the way a bare "Yes" can.
    m_go = Button::Create(m_hwnd, m_action, m_danger ? Button::Danger : Button::Accent,
                          [this] { Close(true); });
    m_go->tabStop = true;
    m_cancel = Button::Create(m_hwnd, L"Cancel", Button::Ghost, [this] { Close(false); });
    m_cancel->tabStop = true;
    m_cancel->bg = c.Canvas;
    m_cancel->hasBg = true;
}

void AskDialog::Layout() {
    // WM_SIZE can arrive while the window is still being created, before the controls.
    if (!m_hwnd || !m_go) return;
    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    const int rowY = S(kBodyTop) + (int)m_lines.size() * S(kLineH) + S(kBtnGap);
    m_go->SetBounds(rc.right - S(kPad) - S(kGoW), rowY, S(kGoW), S(kBtnH));
    m_cancel->SetBounds(S(kPad), rowY, S(kCancelW), S(kBtnH));
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void AskDialog::Close(bool answer) {
    m_done = answer;
    if (m_hwnd) DestroyWindow(m_hwnd);
}

LRESULT AskDialog::Paint() {
    HWND hWnd = m_hwnd;
    PAINT_BEGIN
    const int W = pc.rc.right;
    PaintWindowBackground(m_hwnd, g, W, pc.rc.bottom, c.Canvas);
    const float width = (float)W - SF(kPad * 2);
    DT(g, Fit(g, m_title, S(kTitleSize), width, true), S(kTitleSize),
       Gdiplus::PointF(SF(kPad), SF(kTitleTop)), c.TextPrimary, true);
    int y = S(kBodyTop);
    for (const auto& line : m_lines) {
        DTC(g, Fit(g, line, S(kBodySize), width), S(kBodySize),
            Gdiplus::RectF(SF(kPad), (float)y, width, SF(kLineH)), c.TextSecondary, false, false);
        y += S(kLineH);
    }
    PAINT_END
}

LRESULT CALLBACK AskDialog::Proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* self = (AskDialog*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (msg == WM_NCCREATE) {
        auto* cs = (CREATESTRUCTW*)lp;
        self = (AskDialog*)cs->lpCreateParams;
        self->m_hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)self);
        return TRUE;
    }
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
        case WM_PAINT:
            return self->Paint();
        case WM_ERASEBKGND:
            return 1;
        case WM_SIZE:
            self->Layout();
            return 0;
        case WM_SETTINGCHANGE:
            // Light or dark was switched while the question is up.
            if (lp && wcscmp((const wchar_t*)lp, L"ImmersiveColorSet") == 0 &&
                FollowSystemTheme(hwnd))
                InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case WM_GETMINMAXINFO: {
            // One size: the card is as tall as its sentence needs and does not resize.
            auto* info = (MINMAXINFO*)lp;
            RECT r{};
            GetWindowRect(hwnd, &r);
            info->ptMinTrackSize.x = r.right - r.left;
            info->ptMinTrackSize.y = r.bottom - r.top;
            info->ptMaxTrackSize = info->ptMinTrackSize;
            return 0;
        }
        case WM_KOPAC_TAB: {
            // Cancel is the default landing place: Tab out of the action button goes back to
            // it, and Tab from anywhere else (the frame, the cards) starts there too.
            HWND cancel = self->m_cancel ? self->m_cancel->hWnd : nullptr;
            HWND go = self->m_go ? self->m_go->hWnd : nullptr;
            SetFocus(GetFocus() == cancel ? go : cancel);
            return 0;
        }
        case WM_KOPAC_ESCAPE:
        case WM_KOPAC_ENTER:
            self->Close(false);   // Escape and Enter both take the safe answer
            return 0;
        case WM_CLOSE:
            self->Close(false);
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

bool ConfirmAction(HWND owner, const std::wstring& title, const std::wstring& text,
                   const std::wstring& action, bool danger) {
    AskDialog dialog(GetModuleHandleW(nullptr), title, text, action, danger);
    return dialog.Run(owner);
}

}  // namespace kopac
