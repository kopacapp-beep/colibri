// a11y.h - what a screen reader is told about a control.
//
// Every visual in this console is a bare CustomControl window with no window class
// Windows recognises, so UI Automation would otherwise see a nameless box. Each
// control now describes itself (name, role, value, and which pattern it supports)
// and CustomControl's window procedure answers WM_GETOBJECT with a provider built
// from that description. Narrator, NVDA and Inspect see buttons, edits, switches
// and lists instead of anonymous panes.
#pragma once

#include <windows.h>

#include <string>

namespace kopac {

// UI Automation's own numbers, kept here so the control framework does not have to
// pull in the client headers just to say "this is a button".
enum class Role : long {
    Button = 50000,
    CheckBox = 50002,
    ComboBox = 50003,
    Edit = 50004,
    List = 50008,
    ListItem = 50007,
    ProgressBar = 50012,
    TabItem = 50019,
    Text = 50020,
    Custom = 50025,
    Group = 50026,
    Document = 50030,
    Window = 50032,
};

struct A11yInfo {
    std::wstring name;            // announced as "…, button"
    Role role = Role::Custom;
    bool invoke = false;          // a button: InvokePattern (Space/Enter can press it)
    bool toggle = false;          // a switch: TogglePattern, with its state
    bool toggleOn = false;
    bool value = false;           // text a reader can read out: ValuePattern
    std::wstring valueText;
    bool readOnly = true;         // ValuePattern.IsReadOnly
    bool password = false;        // IsPasswordProperty: never echo the text aloud
    bool selectable = false;      // one of a set: SelectionItemPattern
    bool selected = false;
    bool focusable = true;
};

// The answer to WM_GETOBJECT for a control window. Returns 0 when UI Automation is
// not asking, so callers can fall through to DefWindowProc.
LRESULT HandleA11yGetObject(HWND hwnd, WPARAM wParam, LPARAM lParam);

// Tells UI Automation the keyboard focus moved, so a screen reader follows the
// tab order instead of waiting for the next click. Called by the windows that move
// focus themselves (the custom tab order).
void NotifyA11yFocus(HWND gained, HWND lost);

}  // namespace kopac
