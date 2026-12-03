// ui.cpp - the custom-control framework: theme, drawing tools, control base and
// the controls the window is made of. GDI+ only, no stock Win32 controls.
#include "ui.h"

#include <commctrl.h>   // the tooltip control a clipped path uses
#include <dwmapi.h>

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <cwctype>

#include "core.h"   // SystemPrefersDarkTheme: the palette follows the Windows setting


namespace kopac {

Theme c;
bool g_dark = true;
float g_scale = 1.0f;

namespace {

Gdiplus::Color Rgb(BYTE r, BYTE g, BYTE b) { return Gdiplus::Color(255, r, g, b); }

// The cache is allocated once and never freed on purpose: a function-local static would be
// destroyed after WinMain has already called GdiplusShutdown, and deleting a FontFamily
// against a shut-down GDI+ faults inside GdipDeleteFontFamily.
Gdiplus::Font* FontAt(int size, bool bold) {
    static Gdiplus::FontFamily* family = new Gdiplus::FontFamily(L"Segoe UI");
    static Gdiplus::FontFamily* mono = new Gdiplus::FontFamily(L"Consolas");
    static auto* cache = new std::unordered_map<int, Gdiplus::Font*>();
    int key = (size << 1) | (bold ? 1 : 0) | (size < 0 ? 0x40000000 : 0);
    auto it = cache->find(key);
    if (it != cache->end()) return it->second;
    int px = size < 0 ? -size : size;
    bool monoFace = size < 0;
    auto* f = new Gdiplus::Font(monoFace ? mono : family, (Gdiplus::REAL)px,
                                bold ? Gdiplus::FontStyleBold : Gdiplus::FontStyleRegular,
                                Gdiplus::UnitPixel);
    (*cache)[key] = f;
    return f;
}

void SetupText(Gdiplus::StringFormat& fmt, bool center) {
    fmt.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap | Gdiplus::StringFormatFlagsMeasureTrailingSpaces);
    fmt.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
    fmt.SetAlignment(center ? Gdiplus::StringAlignmentCenter : Gdiplus::StringAlignmentNear);
    fmt.SetLineAlignment(Gdiplus::StringAlignmentCenter);
}

}  // namespace

// The KOPAC PAD palette, twice: the dark table is near-black surfaces with a trace of
// the Sky accent (RGB 56,189,248), the same values Theme/Theme.cpp uses in the
// reference. The light table is the same design on white cards: the accent darkens to
// keep white on it readable, and the greys carry the same three steps of emphasis.
Theme::Theme(bool dark) {
    if (dark) {
        Canvas = Rgb(10, 14, 17);
        Sidebar = Rgb(20, 28, 32);
        Card = Rgb(30, 37, 43);
        Surface = Rgb(38, 48, 55);
        SurfaceHover = Rgb(42, 54, 63);
        SurfacePressed = Rgb(54, 71, 82);
        Stroke = Rgb(65, 87, 101);
        Divider = Rgb(44, 56, 64);
        TextPrimary = Rgb(238, 240, 243);
        TextSecondary = Rgb(170, 176, 184);
        TextMuted = Rgb(114, 120, 130);
        Accent = Rgb(56, 189, 248);
        AccentHover = Rgb(125, 211, 252);
        AccentPressed = Rgb(14, 165, 233);
        OnAccent = Rgb(9, 12, 15);
        Success = Rgb(74, 222, 128);
        Warning = Rgb(251, 191, 36);
        Danger = Rgb(229, 72, 77);
        Selection = Gdiplus::Color(60, 56, 189, 248);
        return;
    }
    Canvas = Rgb(246, 248, 250);
    Sidebar = Rgb(233, 238, 243);
    Card = Rgb(255, 255, 255);
    Surface = Rgb(241, 245, 249);
    SurfaceHover = Rgb(233, 239, 245);
    SurfacePressed = Rgb(219, 228, 236);
    Stroke = Rgb(199, 210, 220);
    Divider = Rgb(224, 231, 237);
    TextPrimary = Rgb(17, 24, 32);
    TextSecondary = Rgb(82, 94, 106);
    TextMuted = Rgb(100, 112, 124);   // still quiet, but 4.8:1 on a white card
    Accent = Rgb(3, 130, 200);
    AccentHover = Rgb(2, 110, 173);
    AccentPressed = Rgb(6, 88, 138);
    OnAccent = Rgb(255, 255, 255);
    Success = Rgb(21, 128, 61);
    Warning = Rgb(180, 83, 9);
    Danger = Rgb(185, 28, 28);
    Selection = Gdiplus::Color(46, 3, 130, 200);
}

void ApplyTheme(bool dark) {
    c = Theme(dark);
    g_dark = dark;
}

void ApplyWindowTheme(HWND hwnd) {
    if (!hwnd) return;
    BOOL dark = g_dark ? TRUE : FALSE;
    // 20 is DWMWA_USE_IMMERSIVE_DARK_MODE; 19 is the same attribute on Windows 10 before
    // 20H1, and a build that does not know one of them simply refuses it, so try both.
    if (FAILED(DwmSetWindowAttribute(hwnd, 20, &dark, sizeof(dark))))
        DwmSetWindowAttribute(hwnd, 19, &dark, sizeof(dark));
    // Windows 11 can colour the caption itself, which is the only way the frame matches a
    // palette that does not match the system's (the KOPAC_THEME hook). An older build
    // refuses it and keeps the attribute above.
    COLORREF caption = RGB(c.Sidebar.GetR(), c.Sidebar.GetG(), c.Sidebar.GetB());
    DwmSetWindowAttribute(hwnd, 34 /* DWMWA_CAPTION_COLOR */, &caption, sizeof(caption));
    // The caption is the frame's, so ask it to be drawn again in the new colour.
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                 SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

bool FollowSystemTheme(HWND hwnd) {
    const bool dark = SystemPrefersDarkTheme();
    if (dark == g_dark) return false;
    ApplyTheme(dark);
    ApplyWindowTheme(hwnd);
    return true;
}

Gdiplus::Color Mix(const Gdiplus::Color& a, const Gdiplus::Color& b, float t) {
    t = std::clamp(t, 0.f, 1.f);
    return Gdiplus::Color((BYTE)(a.GetA() + (b.GetA() - a.GetA()) * t),
                          (BYTE)(a.GetR() + (b.GetR() - a.GetR()) * t),
                          (BYTE)(a.GetG() + (b.GetG() - a.GetG()) * t),
                          (BYTE)(a.GetB() + (b.GetB() - a.GetB()) * t));
}

Gdiplus::Color Alpha(const Gdiplus::Color& a, BYTE alpha) {
    return Gdiplus::Color(alpha, a.GetR(), a.GetG(), a.GetB());
}

void SetScaleFromWindow(HWND hwnd) {
    UINT dpi = 96;
    using GetDpiForWindowFn = UINT(WINAPI*)(HWND);
    auto fn = (GetDpiForWindowFn)GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow");
    if (hwnd && fn) {
        UINT got = fn(hwnd);
        if (got) dpi = got;
    } else {
        HDC screen = GetDC(nullptr);
        if (screen) {
            int logical = GetDeviceCaps(screen, LOGPIXELSX);
            if (logical > 0) dpi = (UINT)logical;
            ReleaseDC(nullptr, screen);
        }
    }
    g_scale = dpi / 96.0f;
    // KOPAC_SCALE=1.5 draws the 96-DPI layout at another density, so the layout can be
    // checked at DPIs this screen does not have (see tools/resize-check.ps1)
    wchar_t forced[16] = {0};
    if (GetEnvironmentVariableW(L"KOPAC_SCALE", forced, 16) > 0) {
        wchar_t* end = nullptr;
        float value = wcstof(forced, &end);
        if (end != forced && value >= 0.5f && value <= 3.f) g_scale = value;
    }
}

// ---------------------------------------------------------------- tooltips
// One tooltip per top-level window, holding one tool per control: a path a row or a field
// had to ellipsize is still readable in full by resting the pointer on it.
namespace {

std::unordered_map<HWND, HWND>* s_tooltipOf = nullptr;   // control window -> its tooltip

HWND TooltipFor(HWND control) {
    if (!s_tooltipOf) s_tooltipOf = new std::unordered_map<HWND, HWND>();
    auto it = s_tooltipOf->find(control);
    if (it != s_tooltipOf->end() && IsWindow(it->second)) return it->second;
    HWND owner = GetAncestor(control, GA_ROOT);
    if (!owner) return nullptr;
    HWND tip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr,
                               WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP, 0, 0, 0, 0, owner, nullptr,
                               GetModuleHandleW(nullptr), nullptr);
    if (!tip) return nullptr;
    SendMessageW(tip, TTM_SETMAXTIPWIDTH, 0, (LPARAM)S(520));   // long paths wrap without running off
    TOOLINFOW tool{};
    tool.cbSize = sizeof(tool);
    tool.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    tool.hwnd = owner;
    tool.uId = (UINT_PTR)control;
    tool.lpszText = const_cast<wchar_t*>(L"");
    SendMessageW(tip, TTM_ADDTOOLW, 0, (LPARAM)&tool);
    SendMessageW(tip, TTM_ACTIVATE, TRUE, 0);
    (*s_tooltipOf)[control] = tip;
    return tip;
}

}  // namespace

void SetTooltip(HWND control, const std::wstring& text) {
    if (!control) return;
    HWND tip = TooltipFor(control);
    if (!tip) return;
    TOOLINFOW tool{};
    tool.cbSize = sizeof(tool);
    tool.hwnd = GetAncestor(control, GA_ROOT);
    tool.uId = (UINT_PTR)control;
    tool.lpszText = const_cast<wchar_t*>(text.c_str());
    SendMessageW(tip, TTM_UPDATETIPTEXTW, 0, (LPARAM)&tool);
}

// ---------------------------------------------------------------- drawing tools
void RR(Gdiplus::Graphics& g, const Gdiplus::RectF& r, float radius, const Gdiplus::Color& fill) {
    if (radius <= 0.5f) {
        Gdiplus::SolidBrush b(fill);
        g.FillRectangle(&b, r);
        return;
    }
    float d = radius * 2;
    if (d > r.Width) d = r.Width;
    if (d > r.Height) d = r.Height;
    Gdiplus::GraphicsPath p;
    p.AddArc(r.X, r.Y, d, d, 180, 90);
    p.AddArc(r.X + r.Width - d, r.Y, d, d, 270, 90);
    p.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0, 90);
    p.AddArc(r.X, r.Y + r.Height - d, d, d, 90, 90);
    p.CloseFigure();
    Gdiplus::SolidBrush b(fill);
    g.FillPath(&b, &p);
}

void RR(Gdiplus::Graphics& g, const Gdiplus::RectF& r, float radius, const Gdiplus::Color& fill,
        const Gdiplus::Color& stroke, float strokeWidth) {
    RR(g, r, radius, fill);
    if (stroke.GetA() == 0) return;
    float d = radius * 2;
    if (d > r.Width) d = r.Width;
    if (d > r.Height) d = r.Height;
    Gdiplus::GraphicsPath p;
    if (radius > 0.5f) {
        p.AddArc(r.X, r.Y, d, d, 180, 90);
        p.AddArc(r.X + r.Width - d, r.Y, d, d, 270, 90);
        p.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0, 90);
        p.AddArc(r.X, r.Y + r.Height - d, d, d, 90, 90);
        p.CloseFigure();
    } else {
        p.AddRectangle(r);
    }
    Gdiplus::Pen pen(stroke, strokeWidth);
    g.DrawPath(&pen, &p);
}

void Ln(Gdiplus::Graphics& g, float x1, float y1, float x2, float y2, const Gdiplus::Color& col, float width) {
    Gdiplus::Pen pen(col, width);
    g.DrawLine(&pen, x1, y1, x2, y2);
}

void El(Gdiplus::Graphics& g, float x, float y, float w, float h, const Gdiplus::Color& fill) {
    Gdiplus::SolidBrush b(fill);
    g.FillEllipse(&b, x, y, w, h);
}

void ElO(Gdiplus::Graphics& g, float x, float y, float w, float h, const Gdiplus::Color& stroke, float width) {
    Gdiplus::Pen pen(stroke, width);
    g.DrawEllipse(&pen, x, y, w, h);
}

void Fp(Gdiplus::Graphics& g, Gdiplus::GraphicsPath& p, const Gdiplus::Color& col) {
    Gdiplus::SolidBrush b(col);
    g.FillPath(&b, &p);
}

void Op(Gdiplus::Graphics& g, Gdiplus::GraphicsPath& p, const Gdiplus::Color& col, float width) {
    Gdiplus::Pen pen(col, width);
    g.DrawPath(&pen, &p);
}

void Pp(Gdiplus::Graphics& g, Gdiplus::GraphicsPath& p, const Gdiplus::Color& col, float width) {
    Gdiplus::Pen pen(col, width);
    pen.SetLineJoin(Gdiplus::LineJoinRound);
    pen.SetStartCap(Gdiplus::LineCapRound);
    pen.SetEndCap(Gdiplus::LineCapRound);
    g.DrawPath(&pen, &p);
}

Gdiplus::SizeF Ms(Gdiplus::Graphics& g, const std::wstring& text, int size, bool bold) {
    Gdiplus::SizeF sz(0, 0);
    if (text.empty()) return sz;
    Gdiplus::StringFormat fmt;
    SetupText(fmt, false);
    Gdiplus::RectF box;
    g.MeasureString(text.c_str(), (INT)text.size(), FontAt(size, bold), Gdiplus::PointF(0, 0), &fmt, &box);
    return Gdiplus::SizeF(box.Width, box.Height);
}

void DT(Gdiplus::Graphics& g, const std::wstring& text, int size, const Gdiplus::PointF& at,
        const Gdiplus::Color& col, bool bold) {
    if (text.empty()) return;
    Gdiplus::StringFormat fmt;
    SetupText(fmt, false);
    Gdiplus::SolidBrush b(col);
    g.DrawString(text.c_str(), (INT)text.size(), FontAt(size, bold), at, &fmt, &b);
}

void DTC(Gdiplus::Graphics& g, const std::wstring& text, int size, const Gdiplus::RectF& box,
         const Gdiplus::Color& col, bool bold, bool center) {
    if (text.empty()) return;
    Gdiplus::StringFormat fmt;
    SetupText(fmt, center);
    Gdiplus::SolidBrush b(col);
    g.DrawString(text.c_str(), (INT)text.size(), FontAt(size, bold), box, &fmt, &b);
}

std::wstring Fit(Gdiplus::Graphics& g, const std::wstring& text, int size, float width, bool bold) {
    if (text.empty()) return text;
    if (Ms(g, text, size, bold).Width <= width) return text;
    std::wstring out = text;
    while (!out.empty() && Ms(g, out + L"...", size, bold).Width > width) out.pop_back();
    return out + L"...";
}

namespace {

// The width a string takes in a control, measured outside a paint call: what decides
// whether a field's text needs a tooltip to be read in full.
float TextWidth(HWND hwnd, const std::wstring& text, int size) {
    HDC dc = hwnd ? GetDC(hwnd) : nullptr;
    if (!dc) return 0.f;
    float width = 0.f;
    {
        Gdiplus::Graphics g(dc);
        width = Ms(g, text, size).Width;
    }
    ReleaseDC(hwnd, dc);
    return width;
}

}  // namespace

void DrawFocusRing(Gdiplus::Graphics& g, const Gdiplus::RectF& r) { DrawFocusRing(g, r, Alpha(c.Accent, 200)); }

void DrawFocusRing(Gdiplus::Graphics& g, const Gdiplus::RectF& r, const Gdiplus::Color& col) {
    Gdiplus::GraphicsPath p;
    p.AddRectangle(Gdiplus::RectF(r.X + 1, r.Y + 1, r.Width - 2, r.Height - 2));
    Gdiplus::Pen pen(col, 1.f);
    pen.SetDashStyle(Gdiplus::DashStyleDot);
    g.DrawPath(&pen, &p);
}

void PaintWindowBackground(HWND, Gdiplus::Graphics& g, int w, int h, const Gdiplus::Color& col) {
    Gdiplus::SolidBrush b(col);
    g.FillRectangle(&b, 0, 0, w, h);
}

HICON MakeAppIcon(int size) {
    if (size < 8) size = 8;
    Gdiplus::Bitmap bmp(size, size, PixelFormat32bppARGB);
    {
        Gdiplus::Graphics g(&bmp);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
        float pad = size * 0.04f;
        RR(g, Gdiplus::RectF(pad, pad, size - pad * 2, size - pad * 2), size * 0.24f, c.Accent);
        // an open ring: the colibri "c"
        float inset = size * 0.28f;
        Gdiplus::GraphicsPath ring;
        ring.AddArc(Gdiplus::RectF(inset, inset, size - inset * 2, size - inset * 2), 45.f, 270.f);
        Gdiplus::Pen pen(Gdiplus::Color(255, 255, 255, 255), std::max(1.f, size * 0.115f));
        pen.SetStartCap(Gdiplus::LineCapRound);
        pen.SetEndCap(Gdiplus::LineCapRound);
        g.DrawPath(&pen, &ring);
    }
    HBITMAP color = nullptr;
    if (bmp.GetHBITMAP(Gdiplus::Color(0, 0, 0, 0), &color) != Gdiplus::Ok || !color) return nullptr;
    HBITMAP mask = CreateBitmap(size, size, 1, 1, nullptr);   // the alpha channel does the shaping
    ICONINFO info{};
    info.fIcon = TRUE;
    info.hbmColor = color;
    info.hbmMask = mask;
    HICON icon = CreateIconIndirect(&info);
    DeleteObject(color);
    if (mask) DeleteObject(mask);
    return icon;
}

// ---------------------------------------------------------------- paint context
PaintCtx::PaintCtx(HWND h) : hWnd(h) {
    dc = BeginPaint(h, &ps);
    if (!dc) return;
    GetClientRect(h, &rc);
    int w = rc.right - rc.left, hgt = rc.bottom - rc.top;
    mem = CreateCompatibleDC(dc);
    bmp = CreateCompatibleBitmap(dc, w > 0 ? w : 1, hgt > 0 ? hgt : 1);
    if (!mem || !bmp) {
        if (mem) DeleteDC(mem);
        if (bmp) DeleteObject(bmp);
        mem = nullptr;
        bmp = nullptr;
        EndPaint(h, &ps);
        dc = nullptr;
        return;
    }
    oldBmp = SelectObject(mem, bmp);
    gfx = new Gdiplus::Graphics(mem);
    gfx->SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    gfx->SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
    gfx->SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);
    gfx->SetCompositingQuality(Gdiplus::CompositingQualityHighSpeed);
    Gdiplus::SolidBrush b(c.Canvas);
    gfx->FillRectangle(&b, 0, 0, w, hgt);
    ok = true;
}

PaintCtx::~PaintCtx() {
    if (!hWnd) return;
    if (gfx && mem) {
        // the caller may have replaced the palette fill; nothing else to do
    }
    delete gfx;
    gfx = nullptr;
    if (mem && dc) BitBlt(dc, 0, 0, rc.right - rc.left, rc.bottom - rc.top, mem, 0, 0, SRCCOPY);
    if (mem) {
        if (oldBmp) SelectObject(mem, oldBmp);
        DeleteDC(mem);
        mem = nullptr;
    }
    if (bmp) {
        DeleteObject(bmp);
        bmp = nullptr;
    }
    if (dc) {
        EndPaint(hWnd, &ps);
        dc = nullptr;
    }
}

// ---------------------------------------------------------------- control base
void EnsureClass(const wchar_t* name, WNDPROC proc) {
    static std::vector<std::wstring> registered;
    for (const auto& n : registered)
        if (n == name) return;
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wc.lpfnWndProc = proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = name;
    RegisterClassExW(&wc);
    registered.push_back(name);
}

LRESULT CALLBACK CustomControl::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* cs = (CREATESTRUCTW*)lp;
        auto* self = (CustomControl*)cs->lpCreateParams;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)self);
        if (self) self->hWnd = hwnd;
        return TRUE;
    }
    auto* self = (CustomControl*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
        case WM_GETOBJECT: {
            // UI Automation asks each window what it is; the provider answers.
            const LRESULT answer = HandleA11yGetObject(hwnd, wp, lp);
            if (answer) return answer;
            break;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT:
            return self->OnPaint();
        case WM_SIZE:
            self->OnResize(LOWORD(lp), HIWORD(lp));
            self->Invalidate();
            return 0;
        case WM_MOUSEMOVE: {
            if (!self->hovered) {
                self->hovered = true;
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
                TrackMouseEvent(&tme);
                self->Invalidate();
            }
            self->OnMouseMove(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            return 0;
        }
        case WM_MOUSELEAVE:
            self->hovered = false;
            self->pressed = false;
            self->OnMouseLeave();
            self->Invalidate();
            return 0;
        case WM_MOUSEWHEEL:
            PostMessageW(GetParent(hwnd), WM_KOPAC_INPUT, 0, 0);
            self->OnMouseWheel(GET_WHEEL_DELTA_WPARAM(wp));
            return 0;
        case WM_LBUTTONDOWN:
            PostMessageW(GetParent(hwnd), WM_KOPAC_INPUT, 0, 0);
            self->focusFromPointer = true;
            SetFocus(hwnd);
            self->pressed = true;
            self->OnLButtonDown(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            self->Invalidate();
            return 0;
        case WM_LBUTTONUP:
            self->pressed = false;
            self->OnLButtonUp(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            self->Invalidate();
            return 0;
        case WM_LBUTTONDBLCLK:
            self->pressed = true;
            self->OnLButtonDown(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            return 0;
        case WM_KEYDOWN:
            PostMessageW(GetParent(hwnd), WM_KOPAC_INPUT, 0, 0);
            self->focusFromPointer = false;
            if (wp == VK_TAB) {
                PostMessageW(GetParent(hwnd), WM_KOPAC_TAB, (GetKeyState(VK_SHIFT) < 0) ? 1 : 0, 0);
                return 0;
            }
            if (wp == VK_ESCAPE) {
                PostMessageW(GetParent(hwnd), WM_KOPAC_ESCAPE, 0, 0);
                return 0;
            }
            if (wp == VK_F5) {
                PostMessageW(GetParent(hwnd), WM_KOPAC_REFRESHKEY, 0, 0);
                return 0;
            }
            return self->OnKeyDown((int)wp);
        case WM_CHAR:
            PostMessageW(GetParent(hwnd), WM_KOPAC_INPUT, 0, 0);
            self->OnChar((wchar_t)wp);
            return 0;
        case WM_TIMER:
            return self->OnTimer(wp);
        case WM_KOPAC_KEYFOCUS:
            self->focusFromPointer = false;
            self->Invalidate();
            return 0;
        case WM_SETFOCUS:
            self->OnFocus(true);
            self->Invalidate();
            NotifyA11yFocus(hwnd, nullptr);   // a reader follows the tab order
            return 0;
        case WM_KILLFOCUS:
            self->OnFocus(false);
            self->Invalidate();
            return 0;
        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT && self->OnSetCursor()) return TRUE;
            break;
        case WM_GETDLGCODE:
            return DLGC_WANTARROWS | DLGC_WANTCHARS;
        case WM_NCDESTROY:
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            self->hWnd = nullptr;
            break;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ---------------------------------------------------------------- Button
Button* Button::Create(HWND parent, const std::wstring& text, Kind kind, std::function<void()> action) {
    REGISTER_CLASS(L"W32_Btn");
    auto* s = new Button();
    s->text = text;
    s->kind = kind;
    s->Action = std::move(action);
    s->tabStop = true;
    CreateWindowExW(0, L"W32_Btn", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP, 0, 0, 10, 10, parent, nullptr,
                    GetModuleHandleW(nullptr), s);
    return s;
}

void Button::Fire() {
    if (!enabled) return;
    if (Action) Action();
    Invalidate();
}

void Button::OnLButtonDown(int, int) {
    Fire();
}

void Button::OnLButtonUp(int, int) {}

bool Button::OnSetCursor() {
    SetCursor(LoadCursorW(nullptr, IDC_HAND));
    return true;
}

LRESULT Button::OnKeyDown(int vk) {
    if (vk == VK_SPACE || vk == VK_RETURN) Fire();
    return 0;
}

LRESULT Button::OnPaint() {
    PAINT_BEGIN
    Gdiplus::RectF r(0, 0, (float)W, (float)H);
    // A child window cannot be transparent over its parent, so a button that sits on
    // a card paints the card colour itself instead of leaving a black band.
    if (hasBg) {
        Gdiplus::SolidBrush back(bg);
        g.FillRectangle(&back, r);
    }
    Gdiplus::Color fill, stroke(0, 0, 0, 0), fg = c.TextPrimary;
    switch (kind) {
        case Accent:
            fill = !enabled ? Alpha(c.Accent, 90) : pressed ? c.AccentPressed : hovered ? c.AccentHover : c.Accent;
            fg = c.OnAccent;
            break;
        case Danger:
            fill = !enabled ? Alpha(c.Danger, 70) : pressed ? Mix(c.Danger, Gdiplus::Color(0, 0, 0), .2f)
                                             : hovered ? Mix(c.Danger, Gdiplus::Color(255, 255, 255), .1f)
                                                       : Alpha(c.Danger, 210);
            fg = c.OnAccent;
            break;
        case Ghost:
            fill = hovered ? c.SurfaceHover : Gdiplus::Color(0, 0, 0, 0);
            stroke = hovered ? c.Stroke : Gdiplus::Color(0, 0, 0, 0);
            break;
        case Link:
            fill = Gdiplus::Color(0, 0, 0, 0);
            fg = hovered ? c.AccentHover : c.Accent;
            break;
        case Standard:
        default:
            fill = pressed ? c.SurfacePressed : hovered ? c.SurfaceHover : c.Surface;
            stroke = c.Stroke;
            break;
    }
    if (kind != Link) RR(g, r, SF(5), fill, stroke, 1.f);
    if (!enabled) fg = Alpha(fg, 110);
    float textShift = 0.f;
    if (googleMark) {
        // Google's sign-in guidelines: the four-colour G, kept on a white tile so
        // it reads on a dark button face as well as on a light one.
        const float d = std::min((float)S(20), r.Height - SF(10));
        const float gx = SF(14), gy = (r.Height - d) / 2;
        El(g, gx, gy, d, d, Gdiplus::Color(255, 255, 255));
        DTC(g, L"G", (int)(d * 0.72f), Gdiplus::RectF(gx, gy - SF(1), d, d),
            Gdiplus::Color(255, 66, 133, 244), true, true);
        textShift = SF(12);
    }
    if (windowsMark) {
        // Microsoft's mark: four equal squares in the label's colour, so it reads on the
        // button face without a second palette.
        const float d = std::min((float)S(16), r.Height - SF(12));
        const float gx = SF(14), gy = (r.Height - d) / 2;
        const float half = (d - SF(2)) / 2;
        const Gdiplus::Color tile = fg;
        RR(g, Gdiplus::RectF(gx, gy, half, half), SF(1), tile);
        RR(g, Gdiplus::RectF(gx + half + SF(2), gy, half, half), SF(1), tile);
        RR(g, Gdiplus::RectF(gx, gy + half + SF(2), half, half), SF(1), tile);
        RR(g, Gdiplus::RectF(gx + half + SF(2), gy + half + SF(2), half, half), SF(1), tile);
        textShift = SF(12);
    }
    if (kind == Link) {
        DTC(g, text, S(13), r, fg, false, true);
        if (hovered) {
            Gdiplus::SizeF sz = Ms(g, text, S(13));
            float y = r.Height / 2 + SF(8);
            Ln(g, (W - sz.Width) / 2, y, (W + sz.Width) / 2, y, fg, 1.f);
        }
    } else {
        // a button narrower than its label ellipsizes instead of drawing past its bounds
        Gdiplus::RectF label = r;
        label.X += textShift;
        label.Width -= textShift;
        DTC(g, Fit(g, text, S(13), label.Width - SF(10)), S(13), label, fg, false, true);
    }
    if (focused && !focusFromPointer)
        DrawFocusRing(g, r, (kind == Accent || kind == Danger) ? Gdiplus::Color(210, 255, 255, 255) : Alpha(c.Accent, 220));
    PAINT_END
}

// ---------------------------------------------------------------- NavItem
NavItem* NavItem::Create(HWND parent, const std::wstring& title, int index, std::function<void(int)> action) {
    REGISTER_CLASS(L"W32_Nav");
    auto* s = new NavItem();
    s->title = title;
    s->index = index;
    s->Action = std::move(action);
    s->tabStop = true;
    // the sidebar is part of the tab order: the pages are reachable without the mouse
    CreateWindowExW(0, L"W32_Nav", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP, 0, 0, 10, 10, parent, nullptr,
                    GetModuleHandleW(nullptr), s);
    return s;
}

void NavItem::OnLButtonDown(int, int) {
    if (Action) Action(index);
}

LRESULT NavItem::OnKeyDown(int vk) {
    if (vk == VK_RETURN || vk == VK_SPACE) {
        if (Action) Action(index);
        return 0;
    }
    return 0;
}

bool NavItem::OnSetCursor() {
    SetCursor(LoadCursorW(nullptr, IDC_HAND));
    return true;
}

LRESULT NavItem::OnPaint() {
    PAINT_BEGIN
    Gdiplus::RectF r(0, 0, (float)W, (float)H);
    Gdiplus::SolidBrush back(c.Sidebar);
    g.FillRectangle(&back, r);
    if (selected || hovered) {
        RR(g, Gdiplus::RectF(0, 0, (float)W, (float)H), SF(6), selected ? c.Surface : Alpha(c.SurfaceHover, 120));
    }
    if (selected) RR(g, Gdiplus::RectF(0, SF(9), SF(3), H - SF(18)), SF(2), c.Accent);
    DT(g, title, S(13), Gdiplus::PointF(SF(18), (H - S(13)) / 2.f), selected ? c.TextPrimary : c.TextSecondary,
       selected);
    if (focused && !focusFromPointer)
        DrawFocusRing(g, Gdiplus::RectF(r.X, r.Y, r.Width, r.Height), Alpha(c.Accent, 220));
    PAINT_END
}

// ---------------------------------------------------------------- Toggle
Toggle* Toggle::Create(HWND parent, const std::wstring& label, bool on, std::function<void(bool)> changed) {
    REGISTER_CLASS(L"W32_Tgl");
    auto* s = new Toggle();
    s->label = label;
    s->on = on;
    s->Changed = std::move(changed);
    CreateWindowExW(0, L"W32_Tgl", L"", WS_CHILD | WS_VISIBLE, 0, 0, 10, 10, parent, nullptr,
                    GetModuleHandleW(nullptr), s);
    return s;
}

void Toggle::Flip() {
    on = !on;
    if (Changed) Changed(on);
    Invalidate();
}

void Toggle::OnLButtonDown(int, int) { Flip(); }

LRESULT Toggle::OnKeyDown(int vk) {
    if (vk == VK_SPACE) Flip();
    return 0;
}

LRESULT Toggle::OnPaint() {
    PAINT_BEGIN
    if (hasBg) {
        Gdiplus::SolidBrush back(bg);
        g.FillRectangle(&back, Gdiplus::RectF(0.f, 0.f, (float)W, (float)H));
    }
    float th = SF(20), tw = th * 1.9f, ty = (H - th) / 2;
    RR(g, Gdiplus::RectF(0, ty, tw, th), th / 2, on ? c.Accent : (hovered ? c.SurfaceHover : c.Surface),
        c.Stroke, 1.f);
    float tx = on ? tw - th + SF(2) : SF(2);
    // The knob is the near-white that reads on the accent track in either table: the dark
    // palette's primary text, the light palette's on-accent colour (its text is dark).
    const Gdiplus::Color knob = on ? (g_dark ? c.TextPrimary : c.OnAccent) : c.TextPrimary;
    El(g, tx, ty + SF(2), th - SF(4), th - SF(4), knob);
    DT(g, label, S(13), Gdiplus::PointF(tw + SF(10), (H - S(13)) / 2.f), c.TextSecondary);
    PAINT_END
}

// ---------------------------------------------------------------- ProgressBar
ProgressBar* ProgressBar::Create(HWND parent) {
    REGISTER_CLASS(L"W32_Prog");
    auto* s = new ProgressBar();
    CreateWindowExW(0, L"W32_Prog", L"", WS_CHILD | WS_VISIBLE, 0, 0, 10, 10, parent, nullptr,
                    GetModuleHandleW(nullptr), s);
    return s;
}

void ProgressBar::Set(float v, const std::wstring& text, bool unknown) {
    value = std::clamp(v, 0.f, 1.f);
    label = text;
    indeterminate = unknown;
    if (indeterminate) SetTimer(hWnd, 9, 40, nullptr);
    else KillTimer(hWnd, 9);
    Invalidate();
}

LRESULT ProgressBar::OnTimer(UINT_PTR id) {
    if (id == 9) {
        phase += 0.04f;
        if (phase > 1.f) phase -= 1.f;
        Invalidate();
    }
    return 0;
}

LRESULT ProgressBar::OnPaint() {
    PAINT_BEGIN
    float barH = SF(6), y = (H - barH) / 2;
    if (!label.empty()) y = H - barH - SF(3);
    RR(g, Gdiplus::RectF(0, y, (float)W, barH), barH / 2, c.Surface);
    if (indeterminate) {
        float span = W * .3f;
        float x = (W + span) * phase - span;
        float x0 = std::max(0.f, x), x1 = std::min((float)W, x + span);
        if (x1 > x0) RR(g, Gdiplus::RectF(x0, y, x1 - x0, barH), barH / 2, c.Accent);
    } else if (value > 0) {
        RR(g, Gdiplus::RectF(0, y, W * value, barH), barH / 2, c.Accent);
    }
    // The label sits in a box above the bar, not on a point: DT centres a line on
    // its point, which pushed the top half of the text outside this short control
    // and clipped it — the last thing a job said was cut in half.
    if (!label.empty())
        DTC(g, label, S(12), Gdiplus::RectF(0, 0, (float)W, y - SF(2)), c.TextSecondary, false, false);
    PAINT_END
}

// ---------------------------------------------------------------- TextField
TextField* TextField::Create(HWND parent, const std::wstring& text, const std::wstring& placeholder) {
    REGISTER_CLASS(L"W32_Edit");
    auto* s = new TextField();
    s->text = text;
    s->placeholder = placeholder;
    s->caret = text.size();
    s->tabStop = true;
    CreateWindowExW(0, L"W32_Edit", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP, 0, 0, 10, 10, parent, nullptr,
                    GetModuleHandleW(nullptr), s);
    return s;
}

void TextField::Insert(wchar_t ch) {
    if (readOnly) return;
    if (HasSelection()) EraseSelection();
    if (text.size() >= maxLength) return;
    text.insert(caret, 1, ch);
    caret++;
    anchor = caret;
    if (Changed) Changed(text);
    Invalidate();
}

// The one rule behind Backspace, Delete, typing and paste: a selection is replaced rather
// than edited around.
void TextField::EraseSelection() {
    if (!HasSelection()) return;
    const size_t from = std::min(anchor, caret), to = std::max(anchor, caret);
    text.erase(from, to - from);
    caret = from;
    anchor = from;
    if (Changed) Changed(text);
}

void TextField::CopySelection() {
    if (password) return;   // a masked field does not put its secret on the clipboard
    const size_t from = std::min(anchor, caret), to = std::max(anchor, caret);
    const std::wstring picked = from == to ? text : text.substr(from, to - from);
    if (!picked.empty()) SetClipboardText(hWnd, picked);
}

void TextField::OnLButtonDown(int, int) {
    SetFocus(hWnd);
    caret = text.size();
    anchor = caret;
    caretOn = true;
    Invalidate();
}

void TextField::OnMouseMove(int, int) {
    // The tooltip carries the value only when the field cannot show it: a clipped path is
    // otherwise unreadable, and one that fits needs no second copy of itself.
    if (password || text.empty()) {
        SetTooltip(hWnd, L"");
        return;
    }
    const float room = (float)W - 2 * SF(10);
    SetTooltip(hWnd, TextWidth(hWnd, text, S(13)) > room ? text : L"");
}

void TextField::OnChar(wchar_t ch) {
    if (readOnly) return;
    if (ch < 32 || ch == 127) return;
    if (numeric && !iswdigit(ch)) return;
    Insert(ch);
}

LRESULT TextField::OnKeyDown(int vk) {
    const bool ctrl = GetKeyState(VK_CONTROL) < 0;
    // Ctrl+A and Ctrl+C also work on a read-only field: it is still text somebody may want
    // to take somewhere else.
    if (ctrl && vk == 'A') {
        anchor = 0;
        caret = text.size();
        caretOn = true;
        Invalidate();
        return 0;
    }
    if (ctrl && vk == 'C') {
        CopySelection();
        return 0;
    }
    if (readOnly) return 0;
    if (vk == VK_RETURN) {
        // Enter belongs to the window: the sign-in card submits, the console does nothing.
        PostMessageW(GetParent(hWnd), WM_KOPAC_ENTER, 0, 0);
        return 0;
    }
    switch (vk) {
        case VK_BACK:
            if (HasSelection()) {
                EraseSelection();
            } else if (caret > 0) {
                text.erase(caret - 1, 1);
                caret--;
                if (Changed) Changed(text);
            }
            anchor = caret;
            break;
        case VK_DELETE:
            if (HasSelection()) {
                EraseSelection();
            } else if (caret < text.size()) {
                text.erase(caret, 1);
                if (Changed) Changed(text);
            }
            anchor = caret;
            break;
        case VK_LEFT:
            // A selection collapses to the end it was dragged from, as it does everywhere.
            if (HasSelection()) caret = std::min(anchor, caret);
            else if (caret > 0) caret--;
            anchor = caret;
            break;
        case VK_RIGHT:
            if (HasSelection()) caret = std::max(anchor, caret);
            else if (caret < text.size()) caret++;
            anchor = caret;
            break;
        case VK_HOME:
            caret = 0;
            anchor = caret;
            break;
        case VK_END:
            caret = text.size();
            anchor = caret;
            break;
        case 'V':
            if (ctrl && OpenClipboard(hWnd)) {
                HANDLE h = GetClipboardData(CF_UNICODETEXT);
                if (h) {
                    auto* p = (const wchar_t*)GlobalLock(h);
                    if (p) {
                        std::wstring add(p);
                        for (wchar_t ch : add)
                            if (ch >= 32 && (!numeric || iswdigit(ch))) Insert(ch);
                        GlobalUnlock(h);
                    }
                }
                CloseClipboard();
            }
            break;
        default:
            break;
    }
    caretOn = true;
    Invalidate();
    return 0;
}

LRESULT TextField::OnTimer(UINT_PTR id) {
    if (id == 2) {
        caretOn = !caretOn;
        Invalidate();
    }
    return 0;
}

void TextField::OnFocus(bool on) {
    focused = on;
    if (on) {
        caretOn = true;
        SetTimer(hWnd, 2, 530, nullptr);
        caret = text.size();
        anchor = caret;
    } else {
        KillTimer(hWnd, 2);
    }
}

LRESULT TextField::OnPaint() {
    PAINT_BEGIN
    Gdiplus::RectF r(0, 0, (float)W, (float)H);
    RR(g, r, SF(5), c.Surface, invalid ? c.Danger : focused ? c.Accent : c.Stroke, 1.f);
    float pad = SF(10);
    Gdiplus::RectF textBox(pad, 0, W - pad * 2, (float)H);
    // A password field shows one bullet per character, so its length is still
    // visible while the characters are not.
    const std::wstring visible = password ? std::wstring(text.size(), L'\u2022') : text;
    // A selection is a translucent band behind the glyphs; the caret steps aside while one
    // is shown, the way every text field behaves.
    const size_t selFrom = std::min(anchor, caret), selTo = std::max(anchor, caret);
    if (focused && selFrom < selTo) {
        float x0 = pad + Ms(g, visible.substr(0, selFrom), S(13)).Width;
        float x1 = pad + Ms(g, visible.substr(0, selTo), S(13)).Width;
        x1 = std::min(x1, (float)W - SF(6));
        x0 = std::min(x0, x1);
        if (x1 > x0) {
            Gdiplus::SolidBrush band(c.Selection);
            g.FillRectangle(&band, Gdiplus::RectF(x0, SF(5), x1 - x0, H - SF(10)));
        }
    }
    if (text.empty() && !placeholder.empty()) {
        DTC(g, placeholder, S(13), textBox, c.TextMuted, false, false);
    } else {
        std::wstring shown = Fit(g, visible, S(13), textBox.Width);
        DTC(g, shown, S(13), textBox, readOnly ? c.TextSecondary : c.TextPrimary, false, false);
    }
    if (focused && caretOn && !readOnly && selFrom == selTo) {
        std::wstring prefix = visible.substr(0, caret);
        float cx = pad + Ms(g, prefix, S(13)).Width;
        cx = std::min(cx, (float)W - SF(6));
        Ln(g, cx, SF(6), cx, H - SF(6), c.TextPrimary, 1.f);
    }
    PAINT_END
}

// ---------------------------------------------------------------- ComboBox
ComboBox* ComboBox::Create(HWND parent) {
    REGISTER_CLASS(L"W32_Combo");
    auto* s = new ComboBox();
    CreateWindowExW(0, L"W32_Combo", L"", WS_CHILD | WS_VISIBLE, 0, 0, 10, 10, parent, nullptr,
                    GetModuleHandleW(nullptr), s);
    return s;
}

void ComboBox::SetItems(const std::vector<std::wstring>& values, int select) {
    items = values;
    selected = select;
    if (selected < 0 && !items.empty()) selected = 0;
    if (selected >= (int)items.size()) selected = (int)items.size() - 1;
    Invalidate();
}

std::wstring ComboBox::SelectedText() const {
    if (selected >= 0 && selected < (int)items.size()) return items[selected];
    return L"";
}

void ComboBox::Open() {
    if (items.empty()) return;
    HMENU menu = CreatePopupMenu();
    for (size_t i = 0; i < items.size(); ++i) {
        UINT flags = MF_STRING;
        if ((int)i == selected) flags |= MF_CHECKED;
        AppendMenuW(menu, flags, 1000 + (UINT)i, items[i].c_str());
    }
    RECT r{};
    GetWindowRect(hWnd, &r);
    HWND owner = GetParent(hWnd);
    SetForegroundWindow(owner);
    int cmd = (int)TrackPopupMenu(menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, r.left, r.bottom, 0, owner,
                                  nullptr);
    DestroyMenu(menu);
    if (cmd >= 1000) {
        int next = cmd - 1000;
        if (next != selected) {
            selected = next;
            if (Changed) Changed(selected);
        }
        Invalidate();
    }
}

void ComboBox::OnLButtonDown(int, int) { Open(); }

bool ComboBox::OnSetCursor() {
    SetCursor(LoadCursorW(nullptr, IDC_HAND));
    return true;
}

LRESULT ComboBox::OnKeyDown(int vk) {
    if (items.empty()) return 0;
    if (vk == VK_DOWN && selected + 1 < (int)items.size()) {
        selected++;
        if (Changed) Changed(selected);
        Invalidate();
    } else if (vk == VK_UP && selected > 0) {
        selected--;
        if (Changed) Changed(selected);
        Invalidate();
    } else if (vk == VK_SPACE || vk == VK_RETURN) {
        Open();
    }
    return 0;
}

LRESULT ComboBox::OnPaint() {
    PAINT_BEGIN
    Gdiplus::RectF r(0, 0, (float)W, (float)H);
    RR(g, r, SF(5), hovered ? c.SurfaceHover : c.Surface, c.Stroke, 1.f);
    std::wstring shown = SelectedText();
    if (shown.empty()) shown = L"(none)";
    DTC(g, Fit(g, shown, S(13), W - SF(48)), S(13), Gdiplus::RectF(SF(11), 0, W - SF(44), (float)H),
        c.TextPrimary, false, false);
    float cx = W - SF(18), cy = H / 2.f;
    Gdiplus::GraphicsPath p;
    p.AddLine(cx - SF(4), cy - SF(2), cx, cy + SF(3));
    p.AddLine(cx, cy + SF(3), cx + SF(4), cy - SF(2));
    Pp(g, p, hovered ? c.TextPrimary : c.TextSecondary, 1.4f);
    PAINT_END
}

// ---------------------------------------------------------------- ListView
ListView* ListView::Create(HWND parent) {
    REGISTER_CLASS(L"W32_List");
    auto* s = new ListView();
    s->tabStop = true;
    CreateWindowExW(0, L"W32_List", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP, 0, 0, 10, 10, parent, nullptr,
                    GetModuleHandleW(nullptr), s);
    return s;
}

void ListView::SetRows(std::vector<ListRow> values) {
    rows = std::move(values);
    if (selected >= (int)rows.size()) selected = (int)rows.size() - 1;
    scroll = std::clamp(scroll, 0, MaxScroll());
    Invalidate();
}

void ListView::SetSelected(int i) {
    selected = (i >= 0 && i < (int)rows.size()) ? i : -1;
    EnsureVisible(selected);
    Invalidate();
}

int ListView::MaxScroll() const {
    int content = ContentHeight();
    return std::max(0, content - H);
}

void ListView::EnsureVisible(int index) {
    if (index < 0) return;
    int top = index * RowHeight(), bottom = top + RowHeight();
    if (top < scroll) scroll = top;
    if (bottom > scroll + H) scroll = bottom - H;
    scroll = std::clamp(scroll, 0, MaxScroll());
}

void ListView::OnResize(int w, int h) {
    CustomControl::OnResize(w, h);
    scroll = std::clamp(scroll, 0, MaxScroll());   // a taller window may show everything
}

void ListView::OnMouseWheel(int delta) {
    scroll = std::clamp(scroll - delta / 120 * RowHeight() / 2, 0, MaxScroll());
    Invalidate();
}

void ListView::OnMouseMove(int, int y) {
    // The row's full title and subtitle, so a path the row had to shorten is readable
    // without opening anything.
    const int idx = rows.empty() ? -1 : (y + scroll) / RowHeight();
    if (idx < 0 || idx >= (int)rows.size()) {
        SetTooltip(hWnd, L"");
        return;
    }
    const ListRow& row = rows[idx];
    std::wstring tip = row.title;
    if (!row.subtitle.empty()) tip += L"\n" + row.subtitle;
    if (!row.meta.empty()) tip += L"\n" + row.meta;
    SetTooltip(hWnd, tip);
}

void ListView::OnLButtonDown(int x, int y) {
    if (rows.empty()) return;
    int idx = (y + scroll) / RowHeight();
    if (idx < 0 || idx >= (int)rows.size()) return;
    selected = idx;
    if (OnSelect) OnSelect(idx);
    if (OnActivate) {
        static ULONGLONG lastTick = 0;
        static int lastIndex = -1;
        ULONGLONG now = GetTickCount64();
        if (idx == lastIndex && now - lastTick < 420) {
            lastTick = 0;
            OnActivate(idx);
        } else {
            lastTick = now;
            lastIndex = idx;
        }
    }
    Invalidate();
}

LRESULT ListView::OnKeyDown(int vk) {
    if (rows.empty()) return 0;
    if (vk == VK_DOWN) SetSelected(std::min((int)rows.size() - 1, selected + 1));
    if (vk == VK_UP) SetSelected(std::max(0, selected - 1));
    if (vk == VK_RETURN && OnActivate && selected >= 0) OnActivate(selected);
    return 0;
}

LRESULT ListView::OnPaint() {
    PAINT_BEGIN
    Gdiplus::RectF all(0, 0, (float)W, (float)H);
    RR(g, all, SF(6), hasBg ? bg : c.Card, c.Stroke, 1.f);
    g.SetClip(Gdiplus::RectF(1, 1, (float)W - 2, (float)H - 2));
    if (rows.empty()) {
        DTC(g, empty.empty() ? L"Nothing here yet." : empty, S(13), all, c.TextMuted, false, true);
    }
    int rh = RowHeight();
    for (int i = 0; i < (int)rows.size(); ++i) {
        int top = i * rh - scroll;
        if (top + rh < 0 || top > H) continue;
        const ListRow& row = rows[i];
        Gdiplus::RectF r(0, (float)top, (float)W, (float)rh);
        if (i == selected) {
            Gdiplus::SolidBrush sel(c.Selection);
            g.FillRectangle(&sel, r);
            RR(g, Gdiplus::RectF(0, r.Y + SF(8), SF(3), rh - SF(16)), SF(2), c.Accent);
        }
        if (i > 0) Ln(g, SF(12), r.Y, W - SF(12), r.Y, c.Divider, 1.f);
        Gdiplus::Color titleCol = row.dim ? c.TextMuted : c.TextPrimary;

        // measure the figure and the pill, walk in from the right edge the same way they
        // are drawn, and give the text what is left: a narrow row ellipsizes instead of
        // running under them
        Gdiplus::SizeF metaSize(0, 0), pillSize(0, 0);
        float textRight = (float)W - SF(16);
        if (!row.meta.empty()) {
            metaSize = Ms(g, row.meta, S(12));
            textRight -= metaSize.Width + SF(14);
        }
        if (!row.pill.empty()) {
            pillSize = Ms(g, row.pill, S(11), true);
            textRight -= pillSize.Width + SF(28);   // pill padding plus the gap
        }
        float textW = std::max(SF(60), textRight - SF(28));

        std::wstring title = Fit(g, row.title, S(14), textW, true);
        DT(g, title, S(14), Gdiplus::PointF(SF(16), r.Y + SF(12)), titleCol, true);
        if (!row.subtitle.empty()) {
            std::wstring sub = Fit(g, row.subtitle, S(12), textW);
            DT(g, sub, S(12), Gdiplus::PointF(SF(16), r.Y + SF(33)), row.dim ? c.TextMuted : c.TextSecondary);
        }
        float rightX = W - SF(16);
        if (!row.meta.empty()) {
            DT(g, row.meta, S(12), Gdiplus::PointF(rightX - metaSize.Width, r.Y + SF(12)), c.TextSecondary);
            rightX -= metaSize.Width + SF(14);
        }
        if (!row.pill.empty()) {
            float pw = pillSize.Width + SF(14), ph = SF(20);
            Gdiplus::RectF pr(rightX - pw, r.Y + (rh - ph) / 2, pw, ph);
            RR(g, pr, ph / 2, Alpha(row.pillColor, 38), Alpha(row.pillColor, 150), 1.f);
            DTC(g, row.pill, S(11), pr, row.pillColor, true, true);
        }
    }
    g.ResetClip();
    if (MaxScroll() > 0) {
        float track = H - SF(8), thumb = std::max(SF(24), track * (float)H / ContentHeight());
        float pos = (float)scroll / MaxScroll() * (track - thumb);
        RR(g, Gdiplus::RectF(W - SF(6), SF(4) + pos, SF(3), thumb), SF(1.5f), Alpha(c.TextMuted, 130));
    }
    PAINT_END
}

// ---------------------------------------------------------------- LogView
LogView* LogView::Create(HWND parent) {
    REGISTER_CLASS(L"W32_Log");
    auto* s = new LogView();
    CreateWindowExW(0, L"W32_Log", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP, 0, 0, 10, 10, parent, nullptr,
                    GetModuleHandleW(nullptr), s);
    return s;
}

std::vector<std::wstring> LogView::lines() const {
    std::vector<std::wstring> out;
    std::wstring cur;
    for (wchar_t ch : text) {
        if (ch == L'\r') continue;
        if (ch == L'\n') {
            out.push_back(cur);
            cur.clear();
        } else {
            cur.push_back(ch);
        }
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

int LogView::MaxScroll() const {
    int lh = lineHeight > 0 ? lineHeight : S(16);
    int total = (int)lines().size() * lh;
    return std::max(0, total - (H - S(12)));
}

void LogView::SetText(const std::wstring& t) {
    text = t;
    scroll = 9999999;
    scroll = std::clamp(scroll, 0, MaxScroll());
    Invalidate();
}

void LogView::Append(const std::wstring& t) {
    text += t;
    scroll = MaxScroll();
    Invalidate();
}

void LogView::OnResize(int w, int h) {
    CustomControl::OnResize(w, h);
    scroll = std::clamp(scroll, 0, MaxScroll());
}

void LogView::OnMouseWheel(int delta) {
    scroll = std::clamp(scroll - delta / 120 * S(48), 0, MaxScroll());
    Invalidate();
}

// Arrow keys, Page Up/Down, Home and End scroll what the wheel scrolls, so a keyboard user can
// read a transcript longer than its box.
LRESULT LogView::OnKeyDown(int vk) {
    const int step = lineHeight > 0 ? lineHeight : S(16);
    const int page = std::max(step, H - S(12));
    if (vk == VK_DOWN)
        scroll += step;
    else if (vk == VK_UP)
        scroll -= step;
    else if (vk == VK_NEXT)
        scroll += page;
    else if (vk == VK_PRIOR)
        scroll -= page;
    else if (vk == VK_HOME)
        scroll = 0;
    else if (vk == VK_END)
        scroll = MaxScroll();
    else
        return 0;
    scroll = std::clamp(scroll, 0, MaxScroll());
    Invalidate();
    return 0;
}

LRESULT LogView::OnPaint() {
    PAINT_BEGIN
    Gdiplus::RectF all(0, 0, (float)W, (float)H);
    RR(g, all, SF(6), c.Sidebar, c.Stroke, 1.f);
    g.SetClip(Gdiplus::RectF(1, 1, (float)W - 2, (float)H - 2));
    auto ls = lines();
    std::wstring fontProbe = L"Ag";
    lineHeight = (int)Ms(g, fontProbe, -S(12)).Height + S(3);
    scroll = std::clamp(scroll, 0, MaxScroll());   // the box may have grown since SetText
    int y = S(6) - scroll;
    for (const auto& line : ls) {
        if (y + lineHeight > 0 && y < H) {
            DTC(g, line, -S(12), Gdiplus::RectF(SF(10), (float)y, (float)W - SF(20), (float)lineHeight),
                c.TextSecondary, false, false);
        }
        y += lineHeight;
    }
    g.ResetClip();
    if (MaxScroll() > 0) {
        float track = H - SF(8), thumb = std::max(SF(24), track * (float)(H - S(12)) / (MaxScroll() + H - S(12)));
        float pos = (float)scroll / MaxScroll() * (track - thumb);
        RR(g, Gdiplus::RectF(W - SF(6), SF(4) + pos, SF(3), thumb), SF(1.5f), Alpha(c.TextMuted, 130));
    }
    PAINT_END
}

// ---------------------------------------------------------------- what a reader sees
// One place for every control's answer to "what am I?", so the roles a screen
// reader announces stay next to each other and are easy to audit.
A11yInfo Button::Describe() {
    A11yInfo info;
    info.name = text;
    info.role = Role::Button;
    info.invoke = true;
    info.focusable = tabStop;
    return info;
}

A11yInfo NavItem::Describe() {
    A11yInfo info;
    info.name = title;
    info.role = Role::TabItem;
    info.invoke = true;
    info.selectable = true;
    info.selected = selected;
    info.focusable = tabStop;
    return info;
}

A11yInfo Toggle::Describe() {
    A11yInfo info;
    info.name = label;
    info.role = Role::CheckBox;
    info.toggle = true;
    info.toggleOn = on;
    info.focusable = tabStop;
    return info;
}

A11yInfo ProgressBar::Describe() {
    A11yInfo info;
    info.name = label.empty() ? L"Progress" : label;
    info.role = Role::ProgressBar;
    info.value = true;
    info.valueText = label;
    info.readOnly = true;
    info.focusable = false;
    return info;
}

A11yInfo TextField::Describe() {
    A11yInfo info;
    info.name = !a11yName.empty() ? a11yName : (!placeholder.empty() ? placeholder : L"Text field");
    info.role = Role::Edit;
    info.value = true;
    info.valueText = text;
    info.readOnly = readOnly;
    info.password = password;
    info.focusable = tabStop;
    return info;
}

A11yInfo ComboBox::Describe() {
    A11yInfo info;
    info.name = a11yName.empty() ? L"Choice" : a11yName;
    info.role = Role::ComboBox;
    info.value = true;
    info.valueText = SelectedText();
    info.readOnly = true;
    info.focusable = tabStop;
    return info;
}

A11yInfo ListView::Describe() {
    A11yInfo info;
    info.name = a11yName.empty() ? L"List" : a11yName;
    info.role = Role::List;
    info.value = true;
    std::wstring summary = rows.empty() ? L"empty" : std::to_wstring(rows.size()) + L" items";
    if (selected >= 0 && selected < (int)rows.size()) summary += L", " + rows[selected].title + L" selected";
    info.valueText = summary;
    info.readOnly = true;
    info.focusable = tabStop;
    return info;
}

A11yInfo LogView::Describe() {
    A11yInfo info;
    info.name = !a11yName.empty() ? a11yName : (title.empty() ? L"Log" : title);
    info.role = Role::Document;
    info.value = true;
    info.valueText = text.size() > 4000 ? text.substr(text.size() - 4000) : text;
    info.readOnly = true;
    info.focusable = tabStop;
    return info;
}

}  // namespace kopac
