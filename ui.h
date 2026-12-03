// ui.h - the KOPAC custom-control framework.
//
// KOPAC GALLERY 1.0.0 conventions, as documented in the Win32 reference:
//   * every visual is a CustomControl window, painted by GDI+, never a stock control;
//   * PAINT_BEGIN / PAINT_END own the device context, the double buffer and the
//     theme palette (c.*), so OnPaint() only draws;
//   * sizes go through S(x), which scales a 96-DPI design by the window's DPI;
//   * tools: RR (rounded rect), Ln (line), El/ElO (circle), Fp/Op/Pp (paths),
//     DT/DTC (text), Ms (measure), DrawFocusRing.
#pragma once

#include <windows.h>
#include <windowsx.h>
#include <objidl.h>   // IStream: GDI+ needs it, WIN32_LEAN_AND_MEAN leaves it out
#include <gdiplus.h>

#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "a11y.h"   // what a control tells a screen reader about itself

namespace kopac {

// Keys a control hands to its parent instead of swallowing: the window owns the
// tab order, cancelling and the refresh shortcut.
constexpr UINT WM_KOPAC_TAB = WM_APP + 41;          // wParam 1 = shift+tab
constexpr UINT WM_KOPAC_ESCAPE = WM_APP + 42;
constexpr UINT WM_KOPAC_REFRESHKEY = WM_APP + 43;   // F5
constexpr UINT WM_KOPAC_KEYFOCUS = WM_APP + 44;     // tabbed to: draw the focus ring
constexpr UINT WM_KOPAC_ENTER = WM_APP + 45;        // Enter in a text field: submit
constexpr UINT WM_KOPAC_INPUT = WM_APP + 46;        // a click, key or wheel inside a control

// ---------------------------------------------------------------- theme
struct Theme {
    Gdiplus::Color Canvas;        // page background
    Gdiplus::Color Sidebar;       // navigation background
    Gdiplus::Color Card;          // card / panel background
    Gdiplus::Color Surface;       // control background
    Gdiplus::Color SurfaceHover;
    Gdiplus::Color SurfacePressed;
    Gdiplus::Color Stroke;        // control border
    Gdiplus::Color Divider;
    Gdiplus::Color TextPrimary;
    Gdiplus::Color TextSecondary;
    Gdiplus::Color TextMuted;
    Gdiplus::Color Accent;
    Gdiplus::Color AccentHover;
    Gdiplus::Color AccentPressed;
    Gdiplus::Color OnAccent;
    Gdiplus::Color Success;
    Gdiplus::Color Warning;
    Gdiplus::Color Danger;
    Gdiplus::Color Selection;
    explicit Theme(bool dark = true);
};

extern Theme c;              // the palette (matches the reference's `c.Accent`)
extern bool g_dark;          // true while the dark table is in `c`
extern float g_scale;        // DPI scale: 1.0 at 96 DPI

// The two tables behind `c`: Windows' light or dark setting picks which one is in force.
// Applying is cheap (one struct assignment), so a window can follow the setting live.
void ApplyTheme(bool dark);
// The caption is drawn by the frame, not by us: tell DWM which mode it is in, then ask
// for the frame to be redrawn.
void ApplyWindowTheme(HWND hwnd);
// Re-reads the Windows setting; true when the palette changed, so the caller can repaint.
bool FollowSystemTheme(HWND hwnd);

inline int S(int v) { return (int)(v * g_scale + 0.5f); }
inline float SF(float v) { return v * g_scale; }
void SetScaleFromWindow(HWND hwnd);

// ---------------------------------------------------------------- drawing tools
void RR(Gdiplus::Graphics& g, const Gdiplus::RectF& r, float radius, const Gdiplus::Color& fill);
void RR(Gdiplus::Graphics& g, const Gdiplus::RectF& r, float radius, const Gdiplus::Color& fill,
        const Gdiplus::Color& stroke, float strokeWidth);
void Ln(Gdiplus::Graphics& g, float x1, float y1, float x2, float y2, const Gdiplus::Color& col, float width = 1);
void El(Gdiplus::Graphics& g, float x, float y, float w, float h, const Gdiplus::Color& fill);
void ElO(Gdiplus::Graphics& g, float x, float y, float w, float h, const Gdiplus::Color& stroke, float width);
void Fp(Gdiplus::Graphics& g, Gdiplus::GraphicsPath& p, const Gdiplus::Color& col);
void Op(Gdiplus::Graphics& g, Gdiplus::GraphicsPath& p, const Gdiplus::Color& col, float width);
void Pp(Gdiplus::Graphics& g, Gdiplus::GraphicsPath& p, const Gdiplus::Color& col, float width);
Gdiplus::SizeF Ms(Gdiplus::Graphics& g, const std::wstring& text, int size, bool bold = false);
void DT(Gdiplus::Graphics& g, const std::wstring& text, int size, const Gdiplus::PointF& at,
        const Gdiplus::Color& col, bool bold = false);
void DTC(Gdiplus::Graphics& g, const std::wstring& text, int size, const Gdiplus::RectF& box,
         const Gdiplus::Color& col, bool bold = false, bool center = false);
std::wstring Fit(Gdiplus::Graphics& g, const std::wstring& text, int size, float width, bool bold = false);
void DrawFocusRing(Gdiplus::Graphics& g, const Gdiplus::RectF& r);
void DrawFocusRing(Gdiplus::Graphics& g, const Gdiplus::RectF& r, const Gdiplus::Color& col);

// ---------------------------------------------------------------- paint context
struct PaintCtx {
    HWND hWnd = nullptr;
    PAINTSTRUCT ps{};
    HDC dc = nullptr;
    HDC mem = nullptr;
    HBITMAP bmp = nullptr;
    HGDIOBJ oldBmp = nullptr;
    RECT rc{};
    Gdiplus::Graphics* gfx = nullptr;
    bool ok = false;

    explicit PaintCtx(HWND h);
    ~PaintCtx();
    PaintCtx(const PaintCtx&) = delete;
    PaintCtx& operator=(const PaintCtx&) = delete;
};

// ---------------------------------------------------------------- control base
void EnsureClass(const wchar_t* name, WNDPROC proc);

class CustomControl {
public:
    HWND hWnd = nullptr;
    int W = 0, H = 0;
    bool hovered = false;
    bool pressed = false;
    bool focused = false;
    bool focusFromPointer = false;   // clicked, not tabbed: no focus ring
    bool enabled = true;
    bool tabStop = false;
    Gdiplus::Color bg;   // Local_ background; transparent = theme canvas
    bool hasBg = false;

    virtual ~CustomControl() = default;

    virtual LRESULT OnPaint() = 0;
    virtual void OnLButtonDown(int x, int y) { (void)x; (void)y; }
    virtual void OnLButtonUp(int x, int y) { (void)x; (void)y; }
    virtual void OnMouseMove(int x, int y) { (void)x; (void)y; }
    virtual void OnMouseLeave() {}
    virtual bool OnSetCursor() { return false; }
    virtual LRESULT OnKeyDown(int vk) { (void)vk; return 0; }
    virtual void OnChar(wchar_t ch) { (void)ch; }
    virtual LRESULT OnTimer(UINT_PTR id) { (void)id; return 0; }
    virtual void OnMouseWheel(int delta) { (void)delta; }
    virtual void OnFocus(bool on) { focused = on; }
    virtual void OnResize(int w, int h) { W = w; H = h; }

    // A screen reader asks the same question a sighted user answers by looking:
    // what is this, what does it say, is it on, what is its value. The base answer
    // is the window text; each control overrides it with its own facts.
    virtual A11yInfo Describe() {
        A11yInfo info;
        wchar_t text[256] = {0};
        if (hWnd && GetWindowTextW(hWnd, text, 256) > 0) info.name = text;
        info.focusable = tabStop;
        return info;
    }

    void Invalidate() { if (hWnd) InvalidateRect(hWnd, nullptr, FALSE); }
    void SetBounds(int x, int y, int w, int h) {
        if (hWnd) MoveWindow(hWnd, x, y, w, h, TRUE);
    }
    void Show(bool on) { if (hWnd) ShowWindow(hWnd, on ? SW_SHOW : SW_HIDE); }
    /// A control the page cannot use right now: dimmed, refusing clicks and keyboard, and
    /// skipped by Tab, so the page never answers a press with a sentence in the band below.
    void SetEnabled(bool on) {
        if (enabled == on) return;   // the two-second refresh asks again; only a change repaints
        enabled = on;
        if (hWnd) EnableWindow(hWnd, on ? TRUE : FALSE);
        Invalidate();
    }

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
};

#define REGISTER_CLASS(name) ::kopac::EnsureClass((name), ::kopac::CustomControl::WndProc)

// The reference's painting brackets: a double-buffered Graphics `g`, cleanup after.
#define PAINT_BEGIN                                                                 \
    ::kopac::PaintCtx pc(hWnd);                                                     \
    if (!pc.ok) return 0;                                                           \
    Gdiplus::Graphics& g = *pc.gfx;
#define PAINT_END return 0;

// ---------------------------------------------------------------- Button
class Button : public CustomControl {
public:
    enum Kind { Standard, Accent, Danger, Ghost, Link };
    Kind kind = Standard;
    std::wstring text;
    bool googleMark = false;    // draw Google's G before the label (branding rules)
    bool windowsMark = false;   // draw Microsoft's four squares before the label
    std::function<void()> Action;

    static Button* Create(HWND parent, const std::wstring& text, Kind kind, std::function<void()> action);
    void SetText(const std::wstring& t) { text = t; Invalidate(); }
    void SetKind(Kind k) { kind = k; Invalidate(); }
    A11yInfo Describe() override;

protected:
    void Fire();
    void OnLButtonDown(int x, int y) override;
    void OnLButtonUp(int x, int y) override;
    bool OnSetCursor() override;
    LRESULT OnKeyDown(int vk) override;
    LRESULT OnPaint() override;
};

// ---------------------------------------------------------------- NavItem
class NavItem : public CustomControl {
public:
    std::wstring title;
    int index = 0;
    bool selected = false;
    std::function<void(int)> Action;

    static NavItem* Create(HWND parent, const std::wstring& title, int index, std::function<void(int)> action);
    void SetSelected(bool on) { selected = on; Invalidate(); }
    A11yInfo Describe() override;

protected:
    void OnLButtonDown(int x, int y) override;
    bool OnSetCursor() override;
    LRESULT OnKeyDown(int vk) override;
    LRESULT OnPaint() override;
};

// ---------------------------------------------------------------- Toggle (switch)
class Toggle : public CustomControl {
public:
    bool on = false;
    std::wstring label;
    std::function<void(bool)> Changed;

    static Toggle* Create(HWND parent, const std::wstring& label, bool on, std::function<void(bool)> changed);
    void SetOn(bool v) { on = v; Invalidate(); }
    A11yInfo Describe() override;

protected:
    void Flip();
    void OnLButtonDown(int x, int y) override;
    LRESULT OnKeyDown(int vk) override;
    LRESULT OnPaint() override;
};

// ---------------------------------------------------------------- ProgressBar
class ProgressBar : public CustomControl {
public:
    float value = 0.f;      // 0..1
    bool indeterminate = false;
    std::wstring label;

    static ProgressBar* Create(HWND parent);
    void Set(float v, const std::wstring& text, bool unknown);
    A11yInfo Describe() override;

protected:
    float phase = 0.f;
    LRESULT OnPaint() override;
    LRESULT OnTimer(UINT_PTR id) override;
};

// ---------------------------------------------------------------- TextField
class TextField : public CustomControl {
public:
    std::wstring text;
    std::wstring placeholder;
    bool readOnly = false;
    bool numeric = false;
    bool password = false;   // draw bullets instead of the characters
    bool invalid = false;    // red border: the message under the field says why
    size_t maxLength = 512;
    std::function<void(const std::wstring&)> Changed;

    static TextField* Create(HWND parent, const std::wstring& text, const std::wstring& placeholder);
    void SetText(const std::wstring& t) { text = t; caret = t.size(); Invalidate(); }
    const std::wstring& GetText() const { return text; }
    // what a reader calls this field when it has no visible label of its own
    std::wstring a11yName;
    A11yInfo Describe() override;

protected:
    size_t caret = 0;
    size_t anchor = 0;   // where the selection starts; equal to caret when there is none
    bool caretOn = true;

    bool HasSelection() const { return anchor != caret; }
    void EraseSelection();
    void CopySelection();

    void Insert(wchar_t ch);
    void OnLButtonDown(int x, int y) override;
    void OnMouseMove(int x, int y) override;
    void OnChar(wchar_t ch) override;
    LRESULT OnKeyDown(int vk) override;
    LRESULT OnTimer(UINT_PTR id) override;
    void OnFocus(bool on) override;
    LRESULT OnPaint() override;
};

// ---------------------------------------------------------------- ComboBox (HMENU flyout)
class ComboBox : public CustomControl {
public:
    std::vector<std::wstring> items;
    int selected = -1;
    std::function<void(int)> Changed;

    static ComboBox* Create(HWND parent);
    void SetItems(const std::vector<std::wstring>& values, int select);
    std::wstring SelectedText() const;
    std::wstring a11yName;
    A11yInfo Describe() override;

protected:
    void Open();
    void OnLButtonDown(int x, int y) override;
    bool OnSetCursor() override;
    LRESULT OnKeyDown(int vk) override;
    LRESULT OnPaint() override;
};

// ---------------------------------------------------------------- ListView
struct ListRow {
    std::wstring title;
    std::wstring subtitle;
    std::wstring meta;       // right aligned figure, e.g. "23.1 GB"
    std::wstring pill;       // small status chip
    Gdiplus::Color pillColor{255, 120, 130, 145};
    bool dim = false;
};

class ListView : public CustomControl {
public:
    std::vector<ListRow> rows;
    std::wstring empty;
    int selected = -1;
    std::function<void(int)> OnSelect;
    std::function<void(int)> OnActivate;   // double click / Enter

    static ListView* Create(HWND parent);
    void SetRows(std::vector<ListRow> values);
    int Selected() const { return selected; }
    void SetSelected(int i);
    std::wstring a11yName;
    A11yInfo Describe() override;

protected:
    int scroll = 0;
    int RowHeight() const { return S(62); }
    int ContentHeight() const { return (int)rows.size() * RowHeight(); }
    int MaxScroll() const;
    void EnsureVisible(int index);
    void OnLButtonDown(int x, int y) override;
    void OnMouseMove(int x, int y) override;
    LRESULT OnKeyDown(int vk) override;
    void OnMouseWheel(int delta) override;
    void OnResize(int w, int h) override;
    LRESULT OnPaint() override;
};

// ---------------------------------------------------------------- LogView
class LogView : public CustomControl {
public:
    std::wstring text;
    std::wstring title;
    // A log is read with the keyboard too: a sub-agent's transcript is a stop in the Tab
    // order, the same as the lists beside it.
    bool tabStop = true;

    static LogView* Create(HWND parent);
    void SetText(const std::wstring& t);
    void Append(const std::wstring& t);
    std::wstring a11yName;
    A11yInfo Describe() override;

protected:
    int scroll = 0;
    int lineHeight = 0;
    std::vector<std::wstring> lines() const;
    int MaxScroll() const;
    LRESULT OnKeyDown(int vk) override;
    void OnMouseWheel(int delta) override;
    void OnResize(int w, int h) override;
    LRESULT OnPaint() override;
};

// ---------------------------------------------------------------- helpers
// the colibri mark as a window icon, drawn with GDI+ so there is no .ico to ship
HICON MakeAppIcon(int size);

/// A tooltip on a control, shown by its top-level window's single tooltip: the full text
/// of a path a row or field had to ellipsize. An empty text clears it. Password fields
/// never set one.
void SetTooltip(HWND control, const std::wstring& text);

Gdiplus::Color Mix(const Gdiplus::Color& a, const Gdiplus::Color& b, float t);
Gdiplus::Color Alpha(const Gdiplus::Color& a, BYTE alpha);
void PaintWindowBackground(HWND hwnd, Gdiplus::Graphics& g, int w, int h, const Gdiplus::Color& col);

}  // namespace kopac
