// main.cpp - WinMain: DPI awareness, GDI+ and the message loop.
#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>

#include "core.h"
#include "login.h"
#include "main_window.h"

int APIENTRY wWinMain(HINSTANCE instance, HINSTANCE, LPWSTR, int show) {
    using SetDpiCtx = BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT);
    if (HMODULE user32 = GetModuleHandleW(L"user32.dll")) {
        auto setCtx = (SetDpiCtx)GetProcAddress(user32, "SetProcessDpiAwarenessContext");
        if (setCtx) setCtx(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        else SetProcessDPIAware();
    }

    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token = 0;
    if (Gdiplus::GdiplusStartup(&token, &input, nullptr) != Gdiplus::Ok) return 1;

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    kopac::g_set.Load();

    // Windows' light or dark setting picks the palette before the first window is
    // painted; a change while running arrives as WM_SETTINGCHANGE and is followed live
    // (see the three window procedures).
    bool dark = kopac::SystemPrefersDarkTheme();
    // Screenshot hook, the same idea as KOPAC_SCALE: `KOPAC_THEME=light` shows the other
    // table without changing the setting of the machine running the check.
    wchar_t forcedTheme[16] = {0};
    if (GetEnvironmentVariableW(L"KOPAC_THEME", forcedTheme, 16) > 0) {
        if (_wcsicmp(forcedTheme, L"light") == 0) dark = false;
        else if (_wcsicmp(forcedTheme, L"dark") == 0) dark = true;
    }
    kopac::ApplyTheme(dark);

    // Screenshot and test hooks: open on a given page without touching the saved one.
    wchar_t page[8] = {0};
    if (GetEnvironmentVariableW(L"KOPAC_START_PAGE", page, 8) > 0) {
        const int wanted = _wtoi(page);
        if (wanted >= 0 && wanted < (int)kopac::PageCount) kopac::g_set.page = wanted;
    }

    // The console opens only behind a signed-in account, local to this PC.
    // Signing out in Settings comes back here instead of ending the program.
    int code = 0;
    for (;;) {
        const kopac::LoginOutcome login = kopac::RunLogin(instance);
        if (!login.signedIn)
            break;

        kopac::MainWindow window(instance);
        window.SetAccount(login.account);
        if (!window.Create(show ? show : SW_SHOWNORMAL)) {
            MessageBoxW(nullptr, L"Cannot create the KOPAC colibry window.", L"KOPAC colibry",
                        MB_ICONERROR | MB_OK);
            code = 1;
            break;
        }
        MSG msg{};
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        code = (int)msg.wParam;
        if (!window.SignedOut())
            break;
    }

    CoUninitialize();
    Gdiplus::GdiplusShutdown(token);
    return code;
}
