// main_window.cpp - the console: six pages over the model library, the engine and
// the agents, drawn with the custom-control framework.
#include "main_window.h"

#include "account_dialog.h"
#include "dialog.h"

#include "version.h"

#include "layout.h"

#include <dwmapi.h>
#include <shellapi.h>

#include <algorithm>
#include <cstdlib>
#include <cstdio>
#include <chrono>
#include <thread>


namespace kopac {

namespace {

constexpr UINT WM_KOPAC_CATALOG = WM_APP + 32;   // the catalog came back
constexpr UINT WM_KOPAC_REFRESHED = WM_APP + 33;   // a background probe / scan finished
constexpr UINT WM_KOPAC_SUBTURN = WM_APP + 34;     // a sub-agent's turn came back

const int kSidebar = 210;
const int kHeader = 74;
const int kMargin = 22;
const int kGap = 14;
const int kBottom = 50;
const int kStat = 94;          // dashboard stat card height
const int kDesignW = 1180;     // the 96-DPI window the layout is designed for
const int kDesignH = 790;

// idle lock card
const int kLockCardW = 420;
const int kLockCardH = 312;
const int kIdleLockSeconds = 300;   // five minutes, once the option is on

/// Seconds of no input before the console locks itself, or 0 when the option is off.
/// $KOPAC_IDLE_LOCK overrides both (seconds, 0 disables) so the UI check does not
/// have to turn the option on and wait five minutes.
int IdleLockSeconds() {
    wchar_t buffer[16] = {0};
    if (GetEnvironmentVariableW(L"KOPAC_IDLE_LOCK", buffer, 16) > 0) {
        const int value = _wtoi(buffer);
        if (value >= 0 && value <= 3600) return value;
    }
    return g_set.idleLock ? kIdleLockSeconds : 0;
}

/// "5 minutes" / "1 minute" / "45 seconds" for the line under the unlock button.
std::wstring IdlePhrase() {
    const int seconds = IdleLockSeconds();
    if (seconds >= 60 && seconds % 60 == 0) {
        const int minutes = seconds / 60;
        return std::to_wstring(minutes) + (minutes == 1 ? L" minute" : L" minutes");
    }
    return std::to_wstring(seconds) + L" seconds";
}

// The lock card's rect, field row and button row: Layout() puts the controls there
// and PaintLock() draws the card around them.
struct LockRows {
    int x, y, w, h, field, button;
};

LockRows LockCard(int W, int H) {
    LockRows l{};
    l.w = S(kLockCardW);
    l.h = S(kLockCardH);
    l.x = (W - l.w) / 2;
    l.y = (H - l.h) / 2;
    l.field = l.y + S(144);
    l.button = l.y + S(236);
    return l;
}

BOOL CALLBACK CollectChildWindow(HWND child, LPARAM param) {
    ((std::vector<HWND>*)param)->push_back(child);
    return TRUE;
}

RECT R(int x, int y, int w, int h) { return RECT{x, y, x + w, y + h}; }

Gdiplus::RectF RF(const RECT& r) {
    return Gdiplus::RectF((float)r.left, (float)r.top, (float)(r.right - r.left), (float)(r.bottom - r.top));
}

void CardFrame(Gdiplus::Graphics& g, const RECT& r, const std::wstring& title) {
    RR(g, RF(r), SF(8), c.Card, c.Stroke, 1.f);
    if (!title.empty()) DT(g, title, S(11), Gdiplus::PointF((float)r.left + SF(16), (float)r.top + SF(12)),
                           c.TextMuted, true);
}

void Label(Gdiplus::Graphics& g, int x, int y, const std::wstring& text) {
    DT(g, text, S(11), Gdiplus::PointF((float)x, (float)y), c.TextMuted, true);
}

void Dot(Gdiplus::Graphics& g, float x, float y, const Gdiplus::Color& col) {
    El(g, x, y, SF(8), SF(8), col);
}

void StatusPill(Gdiplus::Graphics& g, const RECT& r, bool live, const std::wstring& text) {
    RR(g, RF(r), RF(r).Height / 2, c.Surface, c.Stroke, 1.f);
    Dot(g, (float)r.left + SF(12), (float)r.top + (r.bottom - r.top) / 2.f - SF(4), live ? c.Success : c.TextMuted);
    DTC(g, text, S(12), Gdiplus::RectF((float)r.left + SF(26), (float)r.top,
                                       (float)(r.right - r.left) - SF(32), (float)(r.bottom - r.top)),
        c.TextSecondary, false, false);
}

std::wstring Clock() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t buf[16];
    swprintf(buf, 16, L"%02d:%02d", st.wHour, st.wMinute);
    return buf;
}

std::wstring ModelSubtitle(const ModelInfo& m) {
    std::wstring sub = m.family.empty() ? L"colibri model" : m.family;
    sub += L"  ·  " + m.path;
    return sub;
}

std::wstring DriveOf(const std::wstring& path) {
    if (path.size() >= 2 && path[1] == L':') return path.substr(0, 2);
    return path;
}

// the frame follows the window's real DPI, which the layout scale may not (KOPAC_SCALE)
UINT WindowDpi(HWND hwnd) {
    using GetDpiFn = UINT(WINAPI*)(HWND);
    auto fn = (GetDpiFn)GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow");
    if (hwnd && fn) {
        UINT dpi = fn(hwnd);
        if (dpi) return dpi;
    }
    return (UINT)(96.f * g_scale + 0.5f);
}

// The work area (screen minus taskbar) of the monitor the window is on, or - before there
// is a window - of the monitor a point belongs to, so a saved placement is judged against
// the screen it will land on.
RECT WorkAreaAt(HWND hwnd, int x, int y) {
    HMONITOR monitor = hwnd ? MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST)
                            : MonitorFromPoint(POINT{x, y}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (monitor && GetMonitorInfoW(monitor, &info)) return info.rcWork;
    RECT area{};
    if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0)) return area;
    area = RECT{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    return area;
}

// The frame a window needs to show a client of clientW x clientH at its DPI. Before the
// window exists its style cannot be read, so the one it is created with is assumed.
void FrameForClient(HWND hwnd, int clientW, int clientH, int& w, int& h) {
    RECT r{0, 0, clientW, clientH};
    DWORD style = hwnd ? (DWORD)GetWindowLongPtrW(hwnd, GWL_STYLE) : (DWORD)WS_OVERLAPPEDWINDOW;
    DWORD ex = hwnd ? (DWORD)GetWindowLongPtrW(hwnd, GWL_EXSTYLE) : 0;
    using AdjustFn = BOOL(WINAPI*)(LPRECT, DWORD, BOOL, DWORD, UINT);
    auto fn = (AdjustFn)GetProcAddress(GetModuleHandleW(L"user32.dll"), "AdjustWindowRectExForDpi");
    if (fn) fn(&r, style, FALSE, ex, WindowDpi(hwnd));
    else AdjustWindowRectEx(&r, style, FALSE, ex);
    w = r.right - r.left;
    h = r.bottom - r.top;
}

// the window is sized for a 96-DPI 1180x790 design: at another DPI it grows with S(), but
// never past the work area, where its footer would sit under the taskbar
void FitWindowToScale(HWND hwnd, int designW, int designH) {
    int wantW = 0, wantH = 0;
    FrameForClient(hwnd, S(designW), S(designH), wantW, wantH);
    RECT cur{};
    GetWindowRect(hwnd, &cur);
    int x = cur.left, y = cur.top;
    int w = std::max((int)(cur.right - cur.left), wantW);
    int h = std::max((int)(cur.bottom - cur.top), wantH);
    const bool moved = FitToWorkArea(WorkAreaAt(hwnd, x, y), x, y, w, h);
    if (moved || w != cur.right - cur.left || h != cur.bottom - cur.top)
        SetWindowPos(hwnd, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
}

// The layout needs 980x640 of client area; this is that plus the frame at the current DPI.
// A screen too small for it still gets a window that fits its work area: the footer is
// painted at the bottom of the client, so a minimum taller than the screen would put the
// version link and the update check where nobody can reach them.
void MinWindowSize(HWND hwnd, int& w, int& h) {
    FrameForClient(hwnd, S(980), S(640), w, h);
    const RECT area = WorkAreaAt(hwnd, 0, 0);
    const int areaW = area.right - area.left, areaH = area.bottom - area.top;
    if (areaW > 0) w = std::min(w, areaW);
    if (areaH > 0) h = std::min(h, areaH);
}

}  // namespace

MainWindow::MainWindow(HINSTANCE instance) : m_instance(instance) {
    m_server.port = g_set.port;
}

MainWindow::~MainWindow() {
    m_work->closing = true;
    m_work->hwnd = nullptr;
    // a worker mid-probe may still be reading the settings: give it up to a second to
    // notice the closing flag and stop, so nothing runs while globals are torn down
    for (int i = 0; i < 100 && (m_work->refreshBusy || m_work->catalogBusy); ++i) Sleep(10);
    if (m_iconBig) DestroyIcon(m_iconBig);
    if (m_iconSmall) DestroyIcon(m_iconSmall);
}

LRESULT CALLBACK MainWindow::Proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* cs = (CREATESTRUCTW*)lp;
        auto* self = (MainWindow*)cs->lpCreateParams;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)self);
        self->m_hwnd = hwnd;
        return TRUE;
    }
    auto* self = (MainWindow*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);
    return self->OnMessage(msg, wp, lp);
}

bool MainWindow::Create(int show) {
    SetScaleFromWindow(nullptr);
    EnsureClass(L"KOPACColibriMain", MainWindow::Proc);
    const bool placed =
        g_set.winW >= 400 && g_set.winH >= 300 && RectOnScreen(g_set.winX, g_set.winY, g_set.winW, g_set.winH);
    int w = placed ? g_set.winW : 0;
    int h = placed ? g_set.winH : 0;
    int x = placed ? g_set.winX : 0;
    int y = placed ? g_set.winY : 0;
    if (!placed) {
        // First run, or a placement on a monitor that is gone: the design size at this
        // DPI, centred on the monitor it opens on.
        FrameForClient(nullptr, S(kDesignW), S(kDesignH), w, h);
        const RECT area = WorkAreaAt(nullptr, 0, 0);
        x = area.left + ((area.right - area.left) - w) / 2;
        y = area.top + ((area.bottom - area.top) - h) / 2;
    }
    // At 150% the design asks for 1185 points of height, more than a 1080p work area has,
    // and on a 1366x768 screen neither the width nor the height fits: the window opens at
    // the size the screen can show, with its footer still above the taskbar.
    FitToWorkArea(WorkAreaAt(nullptr, x, y), x, y, w, h);
    m_hwnd = CreateWindowExW(0, L"KOPACColibriMain", L"KOPAC colibry  ·  model console", WS_OVERLAPPEDWINDOW, x,
                             y, w, h, nullptr, nullptr, m_instance, this);
    if (!m_hwnd) return false;
    // the accessible name of the window itself (it paints its own caption)
    SetWindowTextW(m_hwnd, L"KOPAC colibry  ·  model console");
    m_work->hwnd = m_hwnd;   // where a worker posts its result, once it has one
    m_downloads->SetNotify(m_hwnd, WM_KOPAC_DOWNLOAD);   // ...and where a download does

    ApplyWindowTheme(m_hwnd);
    SetScaleFromWindow(m_hwnd);
    LoadIcons();

    BuildControls();
    // a placement saved at a smaller DPI can be below the minimum this one needs
    int minW = 0, minH = 0;
    MinWindowSize(m_hwnd, minW, minH);
    RECT cur{};
    GetWindowRect(m_hwnd, &cur);
    int fitX = cur.left, fitY = cur.top;
    int fitW = std::max((int)(cur.right - cur.left), minW);
    int fitH = std::max((int)(cur.bottom - cur.top), minH);
    FitToWorkArea(WorkAreaAt(m_hwnd, fitX, fitY), fitX, fitY, fitW, fitH);
    if (fitX != cur.left || fitY != cur.top || fitW != cur.right - cur.left ||
        fitH != cur.bottom - cur.top)
        SetWindowPos(m_hwnd, nullptr, fitX, fitY, fitW, fitH, SWP_NOZORDER | SWP_NOACTIVATE);
    if (!placed) FitWindowToScale(m_hwnd, kDesignW, kDesignH);
    SetPage((Page)std::clamp(g_set.page, 0, (int)PageCount - 1));
    m_lastInput = GetTickCount64();   // the sign-in that opened this window is input
    RefreshAllAsync(true, true);
    Layout();
    ShowPageControls();

    ShowWindow(m_hwnd, g_set.maximized ? SW_SHOWMAXIMIZED : show);
    // Once more now that the frame exists: DWM takes the caption colour from this
    // attribute, and on some builds it is only honoured after the window is shown.
    ApplyWindowTheme(m_hwnd);
    UpdateWindow(m_hwnd);
    SetTimer(m_hwnd, 1, 1000, nullptr);
    AddActivity(L"console ready");
    return true;
}

void MainWindow::LoadIcons() {
    // The KOPAC brand mark, embedded from res/kopac-colibry.ico (resource.h). Cut at the
    // current scale, and again after a DPI change, so the icon is never stretched.
    if (m_iconBig) DestroyIcon(m_iconBig);
    if (m_iconSmall) DestroyIcon(m_iconSmall);
    m_iconBig = (HICON)LoadImageW(m_instance, MAKEINTRESOURCEW(101), IMAGE_ICON, S(32), S(32), 0);
    m_iconSmall = (HICON)LoadImageW(m_instance, MAKEINTRESOURCEW(101), IMAGE_ICON, S(16), S(16), 0);
    if (!m_iconBig) m_iconBig = MakeAppIcon(S(32));
    if (!m_iconSmall) m_iconSmall = MakeAppIcon(S(16));
    if (m_iconBig) SendMessageW(m_hwnd, WM_SETICON, ICON_BIG, (LPARAM)m_iconBig);
    if (m_iconSmall) SendMessageW(m_hwnd, WM_SETICON, ICON_SMALL, (LPARAM)m_iconSmall);
}

// ---------------------------------------------------------------- construction
void MainWindow::BuildControls() {
    static const wchar_t* navTitles[PageCount] = {L"Dashboard", L"Models", L"Catalog", L"Server", L"Agents",
                                                  L"Settings"};
    for (int i = 0; i < PageCount; ++i) {
        m_nav.push_back(std::unique_ptr<NavItem>(
            NavItem::Create(m_hwnd, navTitles[i], i, [this](int index) { SetPage((Page)index); })));
    }
    m_refresh.reset(Button::Create(m_hwnd, L"Refresh", Button::Ghost, [this] { RefreshEverything(); }));
    // The footer link doubles as the version stamp: what this build says it is, and
    // where a newer one comes from.
    m_updates.reset(Button::Create(m_hwnd,
        std::wstring(L"Check for updates  ·  v") + KOPAC_VERSION_W, Button::Link,
        [this] { CheckForUpdates(); }));
    // Deleting a model is a move into that root's .kopac-trash, and this is the button
    // that brings it back: it sits beside the update link until the next delete.
    m_undoDelete.reset(Button::Create(m_hwnd, L"Undo delete", Button::Ghost, [this] { UndoDelete(); }));
    m_undoDelete->Show(false);
    // A model that no longer matches what was downloaded gets this button: it re-runs
    // `coli setup`, which fetches only the files that are missing or the wrong size.
    m_repair.reset(Button::Create(m_hwnd, L"Repair", Button::Ghost, [this] { RepairSelected(); }));
    m_repair->Show(false);

    // dashboard
    m_dashButtons.push_back(std::unique_ptr<Button>(Button::Create(m_hwnd, L"Start engine", Button::Accent, [this] {
        if (m_server.answering) {
            StopEngine();
        } else {
            std::wstring path = !m_server.modelPath.empty() ? m_server.modelPath : g_set.lastModel;
            if (path.empty() && !m_models.empty()) path = m_models.front().path;
            StartEngine(path);
        }
    })));
    m_dashButtons.push_back(std::unique_ptr<Button>(Button::Create(m_hwnd, L"Open chat UI", Button::Standard, [this] {
        OpenChat();
    })));
    m_dashButtons.push_back(std::unique_ptr<Button>(Button::Create(m_hwnd, L"Models folder", Button::Standard, [this] {
        ShellExecuteW(nullptr, L"open", g_set.PrimaryRoot().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    })));
    m_dashButtons.push_back(std::unique_ptr<Button>(Button::Create(m_hwnd, L"Download a model", Button::Standard, [this] {
        SetPage(PageCatalog);
    })));

    // models
    static const std::pair<const wchar_t*, int> modelActions[] = {
        {L"Library folder", 0}, {L"Move in", 1}, {L"Link", 2}, {L"Move", 3},
        {L"Use", 4},            {L"Delete", 5},  {L"Reveal", 6}, {L"Check", 7},
    };
    for (const auto& [label, index] : modelActions) {
        m_modelButtons.push_back(std::unique_ptr<Button>(Button::Create(m_hwnd, label, Button::Standard, [this, index] {
            switch (index) {
                case 0: AddLibraryFolder(); break;
                case 1: MoveInFolder(); break;
                case 2: LinkFolder(); break;
                case 3: MoveSelected(); break;
                case 4: {
                    ModelInfo* m = SelectedModel();
                    if (m) StartEngine(m->path);
                    break;
                }
                case 5: DeleteSelected(); break;
                case 7: CheckSelected(); break;
                case 6: {
                    ModelInfo* m = SelectedModel();
                    if (m) RevealInExplorer(m->path);
                    break;
                }
                default: break;
            }
        })));
    }
    m_modelList.reset(ListView::Create(m_hwnd));
    m_modelList->a11yName = L"Models";
    m_modelList->empty = L"No models yet: add a folder, move one in, or download one from the Catalog.";
    m_modelList->OnActivate = [this](int) {
        ModelInfo* m = SelectedModel();
        if (m) StartEngine(m->path);
    };
    m_modelList->OnSelect = [this](int i) {
        if (i >= 0 && i < (int)m_models.size()) m_selectedModelPath = m_models[i].path;
        UpdateActions();
    };

    // catalog
    m_catalogButtons.push_back(std::unique_ptr<Button>(Button::Create(m_hwnd, L"Download", Button::Accent, [this] {
        DownloadSelected();
    })));
    m_catalogButtons.push_back(std::unique_ptr<Button>(Button::Create(m_hwnd, L"Reload", Button::Standard, [this] {
        LoadCatalogAsync();
    })));
    m_catalogList.reset(ListView::Create(m_hwnd));
    m_catalogList->a11yName = L"Catalog models";
    m_catalogList->empty = L"Pick Reload to read colibri's catalog against this machine.";
    m_catalogList->OnSelect = [this](int) { UpdateActions(); };
    m_catalogFilter.reset(TextField::Create(m_hwnd, L"", L"filter by name, id or family"));
    m_catalogFilter->a11yName = L"Filter the catalog";
    m_catalogFilter->Changed = [this](const std::wstring& text) {
        m_catalogFilterText = text;
        ApplyCatalogRows();
    };
    // Where the next model's weights land. Chosen, not assumed: a machine with a second volume
    // keeps its library on the first and its downloads on the other if it wants to.
    m_downloadDir.reset(TextField::Create(m_hwnd, g_set.DownloadDir(), L"the folder new weights are downloaded into"));
    m_downloadDir->a11yName = L"Download folder";
    m_catalogButtons.push_back(std::unique_ptr<Button>(Button::Create(m_hwnd, L"Where…", Button::Standard, [this] {
        ChooseDownloadFolder();
    })));

    // server
    m_serverModel.reset(ComboBox::Create(m_hwnd));
    m_serverModel->a11yName = L"Model to serve";
    m_port.reset(TextField::Create(m_hwnd, std::to_wstring(g_set.port), L"8000"));
    m_port->a11yName = L"Port";
    m_port->numeric = true;
    m_port->maxLength = 5;
    m_gpu.reset(Toggle::Create(m_hwnd, L"Use the GPU", g_set.useGpu, [this](bool on) {
        g_set.useGpu = on;
        g_set.Save();
    }));
    m_serverButtons.push_back(std::unique_ptr<Button>(Button::Create(m_hwnd, L"Start", Button::Accent, [this] {
        int index = m_serverModel->selected;
        std::wstring path = (index >= 0 && index < (int)m_models.size()) ? m_models[index].path : L"";
        if (path.empty() && !m_server.modelPath.empty()) path = m_server.modelPath;
        StartEngine(path);
    })));
    m_serverButtons.push_back(std::unique_ptr<Button>(Button::Create(m_hwnd, L"Stop", Button::Standard, [this] {
        StopEngine();
    })));
    m_serverButtons.push_back(std::unique_ptr<Button>(Button::Create(m_hwnd, L"Chat UI", Button::Standard, [this] {
        OpenChat();
    })));
    m_serverLog.reset(LogView::Create(m_hwnd));
    m_serverLog->a11yName = L"Engine log";
    // The engine's own file is the log, so a restart does not lose it; this narrows it
    // to the lines somebody is looking for, and Copy takes what the screen shows.
    m_logFilter.reset(TextField::Create(m_hwnd, L"", L"filter the log"));
    m_logFilter->a11yName = L"Filter the engine log";
    m_logFilter->Changed = [this](const std::wstring&) { RefreshLog(); };
    m_logCopy.reset(Button::Create(m_hwnd, L"Copy", Button::Ghost, [this] {
        const std::wstring text = m_serverLog ? m_serverLog->text : std::wstring();
        if (SetClipboardText(m_hwnd, text)) {
            AddActivity(m_logFilter->GetText().empty() ? L"copied the engine log"
                                                       : L"copied the engine log, filtered");
        } else {
            m_error = L"the clipboard is busy: try Copy again";
        }
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }));
    m_serverModel->Changed = [this](int) { ApplyServeFlags(); };

    // agents
    m_agentList.reset(ListView::Create(m_hwnd));
    m_agentList->a11yName = L"Coding agents found on PATH";
    m_agentList->empty = AgentListEmptyText(false);   // until the reference has answered once
    m_agentList->OnSelect = [this](int) { UpdateActions(); };
    m_agentFolder.reset(TextField::Create(m_hwnd, g_set.agentFolder, L"folder the agent starts in"));
    m_agentFolder->a11yName = L"Folder the agent starts in";
    // The reference's launch() takes a key from the page (optional; it then hands the agent
    // "colibri"). This is that field, so a key does not have to be typed into the agent's
    // own configuration by hand.
    m_agentKey.reset(TextField::Create(m_hwnd, g_set.agentKey, L"optional key the agent presents"));
    m_agentKey->a11yName = L"API key the agent presents to colibri";
    m_agentKey->maxLength = 200;
    m_agentButtons.push_back(std::unique_ptr<Button>(Button::Create(m_hwnd, L"Browse", Button::Standard, [this] {
        std::wstring folder;
        if (PickFolder(m_hwnd, folder, L"Folder the agent opens in")) m_agentFolder->SetText(folder);
    })));
    m_agentButtons.push_back(std::unique_ptr<Button>(Button::Create(m_hwnd, L"Launch", Button::Accent, [this] {
        LaunchSelectedAgent();
    })));

    // sub-agents: a sentence becomes a named worker on a model the engine serves. The list is
    // the registry on disk, so the page opens with the ones made before (see subagent.cpp).
    m_subList.reset(ListView::Create(m_hwnd));
    m_subList->a11yName = L"Sub-agents";
    m_subList->empty = L"No sub-agent yet: describe one below and press New agent.";
    m_subPrompt.reset(TextField::Create(m_hwnd, L"", L"describe what the sub-agent should do"));
    m_subPrompt->a11yName = L"What the sub-agent should do";
    m_subButtons.push_back(std::unique_ptr<Button>(Button::Create(m_hwnd, L"New agent", Button::Accent, [this] {
        CreateSubAgent();
    })));   // and Delete, once a selected agent can be given a task (below)
    m_subLog.reset(LogView::Create(m_hwnd));
    m_subLog->a11yName = L"Sub-agent transcript";
    m_subTurnButtons.push_back(std::unique_ptr<Button>(Button::Create(m_hwnd, L"Assign task", Button::Accent, [this] {
        AssignSubAgentTask(true);
    })));
    m_subTurnButtons.push_back(std::unique_ptr<Button>(Button::Create(m_hwnd, L"Message", Button::Standard, [this] {
        AssignSubAgentTask(false);
    })));
    m_subTurnButtons.push_back(std::unique_ptr<Button>(Button::Create(m_hwnd, L"Stop", Button::Standard, [this] {
        StopSubAgent();
    })));
    m_subButtons.push_back(std::unique_ptr<Button>(Button::Create(m_hwnd, L"Delete", Button::Standard, [this] {
        DeleteSubAgent();
    })));
    m_subList->OnSelect = [this](int) {
        RefreshSubLog();
        UpdateActions();
        InvalidateRect(m_hwnd, nullptr, FALSE);
    };
    LoadSubAgents(SubAgentsPath(), m_subAgents);
    // Each agent's turns live in a file of their own beside the registry, so the pane shows the
    // last conversation after a restart instead of an empty transcript.
    for (auto& agent : m_subAgents) LoadTranscript(TranscriptPath(TranscriptDir(), agent.id), agent.history);
    ApplySubAgents();

    // settings
    m_python.reset(TextField::Create(m_hwnd, g_set.python, L"python"));
    m_python->a11yName = L"Python launcher";
    m_colibriRoot.reset(TextField::Create(m_hwnd, g_set.colibriRoot, L"the colibri-main folder"));
    m_colibriRoot->a11yName = L"Colibri folder";
    m_defaultPort.reset(TextField::Create(m_hwnd, std::to_wstring(g_set.port), L"8000"));
    m_defaultPort->a11yName = L"Default port";
    m_defaultPort->numeric = true;
    m_defaultPort->maxLength = 5;
    // These three fields are the settings that have no toggle of their own: typing in one
    // makes Save say so, and the page keeps them when it is left (see SetPage).
    m_python->Changed = [this](const std::wstring&) { UpdateSaveButton(); };
    m_colibriRoot->Changed = [this](const std::wstring&) { UpdateSaveButton(); };
    m_defaultPort->Changed = [this](const std::wstring&) { UpdateSaveButton(); };
    m_idleLock.reset(Toggle::Create(m_hwnd, L"Lock the console when idle", g_set.idleLock, [this](bool on) {
        g_set.idleLock = on;
        g_set.Save();
        m_lastInput = GetTickCount64();
    }));
    m_rootsList.reset(ListView::Create(m_hwnd));
    m_rootsList->a11yName = L"Library folders";
    m_rootsList->empty = L"No folders yet.";
    m_rootsList->OnSelect = [this](int) { UpdateActions(); };
    m_settingsButtons.push_back(std::unique_ptr<Button>(Button::Create(m_hwnd, L"Save", Button::Accent, [this] {
        SaveSettings();
    })));
    m_settingsButtons.push_back(std::unique_ptr<Button>(Button::Create(m_hwnd, L"Add folder", Button::Standard, [this] {
        AddLibraryFolder();
    })));
    m_settingsButtons.push_back(std::unique_ptr<Button>(Button::Create(m_hwnd, L"Remove", Button::Standard, [this] {
        int index = m_rootsList->Selected();
        if (index < 0 || index >= (int)g_set.roots.size()) {
            m_error = L"select a library folder first";
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
        if (ConfirmAction(m_hwnd, L"Remove folder",
                          L"Remove " + g_set.roots[index] +
                              L" from the library?\nThe models on disk stay where they are.",
                          L"Remove folder")) {
            g_set.roots.erase(g_set.roots.begin() + index);
            g_set.Save();
            RefreshModels();
        }
    })));
    m_settingsButtons.push_back(std::unique_ptr<Button>(Button::Create(m_hwnd, L"Doctor", Button::Standard, [this] {
        RunDoctorSelected();
    })));
    // Settings that travel: one file with the launcher, the library folders and the
    // per-model serve flags in it, so a second PC starts where this one is.
    m_settingsButtons.push_back(std::unique_ptr<Button>(Button::Create(m_hwnd, L"Export", Button::Ghost, [this] {
        ExportSettings();
    })));
    m_settingsButtons.push_back(std::unique_ptr<Button>(Button::Create(m_hwnd, L"Import", Button::Ghost, [this] {
        ImportSettings();
    })));
    m_doctorLog.reset(LogView::Create(m_hwnd));
    m_doctorLog->a11yName = L"Doctor output";
    m_doctorLog->SetText(L"Doctor checks a model's files, family and engine without loading it.");

    // Account actions live on Settings, next to the other things that belong to this PC.
    m_accountButtons.push_back(std::unique_ptr<Button>(Button::Create(
        m_hwnd, L"Change password", Button::Standard, [this] {
            // The idle timer keeps running while the dialog owns the loop; a lock
            // behind an open dialog would leave two password prompts on screen.
            m_modal = true;
            const bool changed = RunChangePassword(m_hwnd, m_account);
            m_modal = false;
            if (changed) AddActivity(L"password changed for " + m_account.name);
        })));
    m_accountButtons.push_back(std::unique_ptr<Button>(
        Button::Create(m_hwnd, L"Sign out", Button::Standard, [this] { SignOut(); })));
    m_accountButtons.push_back(std::unique_ptr<Button>(Button::Create(
        m_hwnd, L"Remove from this PC", Button::Standard, [this] {
            m_modal = true;
            const bool removed = RunRemoveAccount(m_hwnd, m_account);
            m_modal = false;
            if (removed)
                SignOut();   // the store no longer has this account: back to sign-in
        })));
    // The inverse of first run, next to the account it also forgets. Models are not part
    // of it: they live in the library folders, which the reset leaves alone.
    m_accountButtons.push_back(std::unique_ptr<Button>(
        Button::Create(m_hwnd, L"Reset this app", Button::Standard, [this] { ResetApp(); })));

    m_progress.reset(ProgressBar::Create(m_hwnd));
    m_cancel.reset(Button::Create(m_hwnd, L"Cancel", Button::Ghost, [this] { CancelJobs(); }));
    m_cancel->Show(false);
    // A row of its own for each download: several run at once, and stopping one must leave
    // the others downloading.
    for (int i = 0; i < kJobRows; ++i) {
        m_dlProgress.push_back(std::unique_ptr<ProgressBar>(ProgressBar::Create(m_hwnd)));
        m_dlCancel.push_back(std::unique_ptr<Button>(
            Button::Create(m_hwnd, L"Cancel", Button::Ghost, [this, i] { CancelDownload(i); })));
        m_dlProgress.back()->Show(false);
        m_dlCancel.back()->Show(false);
        m_dlRowId.emplace_back();
        m_dlRowTitle.emplace_back();
    }

    // idle lock: built once and kept hidden, so locking is only a matter of showing
    // two controls and hiding the rest.
    m_lockPassword.reset(TextField::Create(m_hwnd, L"", L"your password"));
    m_lockPassword->password = true;
    m_lockPassword->tabStop = true;
    m_lockPassword->maxLength = kMaxPasswordLength;
    m_lockPassword->Changed = [this](const std::wstring&) {
        m_lockError.clear();
        m_lockPassword->invalid = false;
        InvalidateRect(m_hwnd, nullptr, FALSE);
    };
    m_lockUnlock.reset(Button::Create(m_hwnd, L"Unlock", Button::Accent, [this] { TryUnlock(); }));
    m_lockUnlock->tabStop = true;
    m_lockPassword->Show(false);
    m_lockUnlock->Show(false);
    UpdateActions();
    UpdateSaveButton();
}

// ---------------------------------------------------------------- layout
// The window's DPI scale as the percent `AgentsColumnLayout` takes (see layout.h): the
// column's numbers are the ones the headless tests check.
int ScalePercent() { return (int)(g_scale * 100.f + 0.5f); }

void MainWindow::Layout() {
    if (!m_hwnd || !m_refresh) return;   // WM_SIZE can arrive before the controls exist
    RECT cr{};
    GetClientRect(m_hwnd, &cr);
    int w = cr.right, h = cr.bottom;
    if (w <= 0 || h <= 0) return;

    // The job strip grows a row for every download in flight, so the lists stop above it
    // instead of being painted over; the footer link keeps its own band below.
    const std::vector<std::shared_ptr<Download>> downloads = m_downloads->Items();
    const bool engineRow = JobRunning();
    const int stripRows = std::min(kJobRows, (engineRow ? 1 : 0) + (int)downloads.size());
    const int rowH = S(34);
    const int band = stripRows > 0 ? stripRows * rowH + S(8) : 0;
    const int bottom = S(kBottom) + band;

    int sidebarW = S(kSidebar);
    int top = S(96);
    for (auto& item : m_nav) {
        item->SetBounds(S(10), top, sidebarW - S(20), S(36));
        top += S(40);
    }
    m_refresh->SetBounds(w - S(kMargin) - S(88), S(20), S(88), S(30));
    m_updates->SetBounds(w - S(kMargin) - S(216), h - S(kBottom) + S(10), S(216), S(26));
    m_undoDelete->SetBounds(w - S(kMargin) - S(216) - S(12) - S(112), h - S(kBottom) + S(10), S(112), S(26));
    m_repair->SetBounds(w - S(kMargin) - S(216) - S(12) - S(112) - S(12) - S(96), h - S(kBottom) + S(10), S(96),
                        S(26));

    int x = sidebarW + S(kMargin);
    int cw = w - x - S(kMargin);
    int y0 = S(kHeader);

    // dashboard
    int quickTop = y0 + S(kStat) + S(kGap);
    int bx = x + S(16);
    int by = quickTop + S(40);
    int widths[4] = {S(108), S(108), S(110), S(126)};
    for (int i = 0; i < (int)m_dashButtons.size(); ++i) {
        m_dashButtons[i]->SetBounds(bx, by, widths[i], S(30));
        bx += widths[i] + S(8);
    }

    // models: seven actions share the width, so they shrink instead of meeting at the
    // right edge, and never grow past 120 (the rest of the row stays empty)
    int toolTop = y0;
    int toolGap = S(7);
    int toolW = RowCellWidth(cw, (int)m_modelButtons.size(), toolGap, S(120));
    int bx2 = x;
    for (auto& b : m_modelButtons) {
        b->SetBounds(bx2, toolTop, toolW, S(30));
        bx2 += toolW + toolGap;
    }
    m_modelList->SetBounds(x, toolTop + S(42), cw, h - (toolTop + S(42)) - bottom - S(44));

    // catalog
    m_catalogButtons[0]->SetBounds(x, toolTop, S(104), S(30));
    m_catalogButtons[1]->SetBounds(x + S(112), toolTop, S(92), S(30));
    int filterX = x + S(112) + S(92) + S(8);
    m_catalogFilter->SetBounds(filterX, toolTop, std::max(S(160), cw - (filterX - x)), S(30));
    // the destination is a choice of its own, so it gets its own row under the tools
    const int destY = toolTop + S(42);
    m_downloadDir->SetBounds(x, destY + S(16), std::max(S(120), cw - S(100)), S(30));
    m_catalogButtons[2]->SetBounds(x + cw - S(92), destY + S(16), S(92), S(30));
    m_catalogList->SetBounds(x, destY + S(56), cw, h - (destY + S(56)) - bottom - S(44));

    // server: the controls keep their place on the right and the model combo takes what
    // is left of at least 110; a narrower row shrinks all five together (see layout.h)
    int rowY = y0;
    ServerRow row = ServerRowLayout(cw, S(8), S(110), S(86), S(150), S(78), S(78), S(100));
    int rx = x + cw;
    rx -= row.chat;
    m_serverButtons[2]->SetBounds(rx, rowY, row.chat, S(30));
    rx -= row.stop + row.gap;
    m_serverButtons[1]->SetBounds(rx, rowY, row.stop, S(30));
    rx -= row.start + row.gap;
    m_serverButtons[0]->SetBounds(rx, rowY, row.start, S(30));
    rx -= row.toggle + row.gap;
    m_gpu->SetBounds(rx, rowY, row.toggle, S(30));
    rx -= row.port + row.gap;
    m_port->SetBounds(rx, rowY, row.port, S(30));
    m_serverModel->SetBounds(x, rowY, row.model, S(30));
    m_logFilter->SetBounds(x, rowY + S(62), std::max(S(180), std::min(S(320), cw - S(160))), S(26));
    m_logCopy->SetBounds(x + std::max(S(180), std::min(S(320), cw - S(160))) + S(8), rowY + S(62), S(84), S(26));
    m_serverLog->SetBounds(x, rowY + S(96), cw, h - (rowY + S(96)) - bottom);

    // agents: the list, then the two things launch() reads from the page - where the agent
    // works (with Browse and Launch) and the optional key it presents. Each row owns a label
    // line above its field (22 design px) and the list stops where that label begins, so
    // nothing is painted over a field.
    const int folderY = h - bottom - S(40);
    const int agentKeyY = folderY - S(54);
    // Two columns: the agents the reference finds on this machine, and the sub-agents this
    // window created from a sentence. The right one carries the selected agent's plan and its
    // turns above the buttons that send; AgentsColumnLayout is the one set of numbers, and
    // TestAgentsColumn holds it to them at both sizes.
    const AgentsColumn col =
        AgentsColumnLayout(x, y0, cw, agentKeyY - S(24) - S(8) - S(30), ScalePercent());
    m_agentList->SetBounds(x, col.list.Top, (cw - S(kGap)) / 2, agentKeyY - S(24) - S(8) - col.list.Top);
    m_subList->SetBounds(col.list.Left, col.list.Top, col.list.Width, col.list.Height);
    m_subLog->SetBounds(col.log.Left, col.log.Top, col.log.Width, col.log.Height);
    for (int i = 0; i < 3; ++i)
        m_subTurnButtons[i]->SetBounds(col.turn[i].Left, col.turn[i].Top, col.turn[i].Width, col.turn[i].Height);
    for (int i = 0; i < 2; ++i)
        m_subButtons[i]->SetBounds(col.manage[i].Left, col.manage[i].Top, col.manage[i].Width,
                                   col.manage[i].Height);
    m_subPrompt->SetBounds(col.task.Left, col.task.Top, col.task.Width, col.task.Height);
    m_agentKey->SetBounds(x, agentKeyY, cw - S(190), S(30));
    m_agentButtons[1]->SetBounds(x + cw - S(92), folderY, S(92), S(30));
    m_agentButtons[0]->SetBounds(x + cw - S(92) - S(90), folderY, S(84), S(30));
    m_agentFolder->SetBounds(x, folderY, cw - S(190), S(30));

    // settings (the account strip sits above the launcher card)
    int half = (cw - S(kGap)) / 2;
    int pathsY = y0 + S(96);
    int accountY = y0 + S(26);
    int accountRight = x + cw - S(16);
    // One row, anchored right, so a wider window only widens the account name beside it:
    // Reset this app (150) · Change password (142) · Sign out (88) · Remove from this PC
    // (150). Reset sits furthest from the edge because it is also the one that forgets the
    // account the other three belong to.
    m_accountButtons[2]->SetBounds(accountRight - S(150), accountY, S(150), S(30));
    m_accountButtons[1]->SetBounds(accountRight - S(158) - S(88), accountY, S(88), S(30));
    m_accountButtons[0]->SetBounds(accountRight - S(166) - S(88) - S(142), accountY, S(142), S(30));
    m_accountButtons[3]->SetBounds(accountRight - S(174) - S(88) - S(142) - S(150), accountY,
                                   S(150), S(30));
    m_python->SetBounds(x + S(16), pathsY + S(50), half - S(32), S(28));
    m_colibriRoot->SetBounds(x + S(16), pathsY + S(102), half - S(32), S(28));
    m_defaultPort->SetBounds(x + S(16), pathsY + S(156), S(100), S(28));
    m_idleLock->SetBounds(x + S(16) + S(118), pathsY + S(156), half - S(32) - S(118), S(28));
    // Save is wide enough for "Save changes", the label it wears while something is pending.
    m_settingsButtons[0]->SetBounds(x + S(16), pathsY + S(196), S(112), S(30));
    m_settingsButtons[4]->SetBounds(x + S(16) + S(120), pathsY + S(196), S(92), S(30));
    m_settingsButtons[5]->SetBounds(x + S(16) + S(220), pathsY + S(196), S(92), S(30));
    int rootsX = x + half + S(kGap);
    m_rootsList->SetBounds(rootsX + S(16), pathsY + S(34), half - S(32), S(128));
    m_settingsButtons[1]->SetBounds(rootsX + S(16), pathsY + S(190), S(100), S(30));
    m_settingsButtons[2]->SetBounds(rootsX + S(124), pathsY + S(190), S(88), S(30));
    int doctorY = pathsY + S(254);
    int doctorH = std::max(S(90), h - doctorY - bottom);
    m_doctorLog->SetBounds(x + S(16), doctorY + S(44), cw - S(32), doctorH - S(56));
    m_settingsButtons[3]->SetBounds(x + cw - S(16) - S(84), doctorY + S(10), S(84), S(26));

    // idle lock card, centred over whatever page was showing
    if (m_lockPassword) {
        const LockRows l = LockCard(w, h);
        m_lockPassword->SetBounds(l.x + S(24), l.field, l.w - S(48), S(40));
        m_lockUnlock->SetBounds(l.x + S(24), l.button, l.w - S(48), S(42));
    }

    // job strip: the engine job on the first row, then one row per download
    const bool busy = engineRow || !downloads.empty();
    // The link lives in the band the job strip takes over, and the lock card owns the
    // whole window while it is up.
    m_updates->Show(!busy && !m_locked);
    m_undoDelete->Show(!m_trashPath.empty() && !busy && !m_locked);
    m_repair->Show(!m_repairPath.empty() && !busy && !m_locked);
    const int stripTop = h - S(kBottom) - band;
    int stripRow = 0;   // the engine job takes the first one when it runs
    if (engineRow) {
        // A running job keeps going while locked, but its strip stays behind the card.
        m_progress->SetBounds(x, stripTop + S(4), cw - S(96), S(30));
        m_cancel->SetBounds(x + cw - S(88), stripTop + S(4), S(88), S(30));
        m_progress->Show(!m_locked);
        m_cancel->Show(!m_locked);
        ++stripRow;
    } else {
        m_progress->Show(false);
        m_cancel->Show(false);
    }
    for (int i = 0; i < kJobRows; ++i) {
        // download i takes strip row `stripRow + i`; the rows that do not fit are
        // counted on the last one by UpdateJobStrip
        if (stripRow + i >= stripRows) {
            m_dlProgress[i]->Show(false);
            m_dlCancel[i]->Show(false);
            m_dlRowId[i].clear();
            m_dlRowTitle[i].clear();
            continue;
        }
        const int y = stripTop + S(4) + (stripRow + i) * rowH;
        m_dlProgress[i]->SetBounds(x, y, cw - S(96), S(30));
        m_dlCancel[i]->SetBounds(x + cw - S(88), y, S(88), S(30));
        m_dlProgress[i]->Show(!m_locked);
        m_dlCancel[i]->Show(!m_locked);
        m_dlRowId[i] = downloads[stripRow + i]->id;
        m_dlRowTitle[i] = downloads[stripRow + i]->title;
    }
    if (busy != m_jobStrip) {
        // The strip appears where list footnotes used to be: repaint the whole window
        // and its children, or the old line stays behind as a ghost under the label.
        RedrawWindow(m_hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
    }
    m_jobStrip = busy;
}

void MainWindow::ShowPageControls() {
    auto show = [](auto& v, bool on) {
        for (auto& c : v) c->Show(on);
    };
    for (auto& b : m_dashButtons) b->Show(m_page == PageDashboard);
    show(m_modelButtons, m_page == PageModels);
    m_modelList->Show(m_page == PageModels);
    show(m_catalogButtons, m_page == PageCatalog);
    m_catalogList->Show(m_page == PageCatalog);
    m_catalogFilter->Show(m_page == PageCatalog);
    m_serverModel->Show(m_page == PageServer);
    m_port->Show(m_page == PageServer);
    m_gpu->Show(m_page == PageServer);
    show(m_serverButtons, m_page == PageServer);
    m_serverLog->Show(m_page == PageServer);
    m_logFilter->Show(m_page == PageServer);
    m_logCopy->Show(m_page == PageServer);
    m_agentList->Show(m_page == PageAgents);
    m_agentFolder->Show(m_page == PageAgents);
    m_agentKey->Show(m_page == PageAgents);
    m_subList->Show(m_page == PageAgents);
    m_subLog->Show(m_page == PageAgents);
    m_subPrompt->Show(m_page == PageAgents);
    show(m_subButtons, m_page == PageAgents);
    show(m_subTurnButtons, m_page == PageAgents);
    show(m_agentButtons, m_page == PageAgents);
    m_python->Show(m_page == PageSettings);
    m_colibriRoot->Show(m_page == PageSettings);
    m_defaultPort->Show(m_page == PageSettings);
    m_idleLock->Show(m_page == PageSettings);
    m_rootsList->Show(m_page == PageSettings);
    show(m_settingsButtons, m_page == PageSettings);
    show(m_accountButtons, m_page == PageSettings);
    m_doctorLog->Show(m_page == PageSettings);
    UpdateActions();
    Layout();
}

void MainWindow::SetPage(Page page) {
    // Moving off Settings keeps what was typed there. The page used to drop a new launcher,
    // colibri folder or port in silence when it was left, because only Save read the fields.
    const bool leavingSettings = m_page == PageSettings && page != PageSettings && m_python != nullptr;
    m_page = page;
    g_set.page = (int)page;
    m_error.clear();
    if (leavingSettings) {
        const bool pending = SettingsPending();
        CaptureSettingsFields();   // also normalises a port that cannot be stored
        if (pending) {
            g_set.Save();
            AddActivity(L"settings saved");
        }
    }
    for (auto& item : m_nav) item->SetSelected(item->index == (int)page);
    ShowPageControls();
    if (page == PageAgents) {
        // The page has two columns: the library (the planner reads it) and the agents the
        // reference reports. Asking only for models left the left column saying it was still
        // looking, so this page asks for both.
        m_agentsScanned = false;
        if (m_agentList) m_agentList->empty = AgentListEmptyText(false);
        RefreshAllAsync(true, true);
    } else if (page == PageModels || page == PageSettings) {
        RefreshModels();
    }
    if (page == PageCatalog && m_catalog.empty() && !m_work->catalogBusy) LoadCatalogAsync();
    if (page == PageServer) {
        std::vector<std::wstring> names;
        for (const auto& m : m_models) names.push_back(m.name);
        int select = 0;
        for (int i = 0; i < (int)m_models.size(); ++i)
            if (!m_server.modelPath.empty() && Lower(m_models[i].path) == Lower(m_server.modelPath)) select = i;
        m_serverModel->SetItems(names, select);
        ApplyServeFlags();
        RefreshLog();
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

// ---------------------------------------------------------------- data
ModelInfo* MainWindow::SelectedModel() {
    if (!m_modelList) return nullptr;
    int i = m_modelList->Selected();
    if (i < 0 || i >= (int)m_models.size()) return nullptr;
    return &m_models[i];
}

CatalogEntry* MainWindow::SelectedCatalog() {
    if (!m_catalogList) return nullptr;
    int i = m_catalogList->Selected();
    if (i < 0 || i >= (int)m_catalogShown.size()) return nullptr;
    int index = m_catalogShown[i];
    if (index < 0 || index >= (int)m_catalog.size()) return nullptr;
    return &m_catalog[index];
}

void MainWindow::RefreshServerState() { RefreshAllAsync(false, false); }

void MainWindow::RefreshModels() { RefreshAllAsync(true, false); }

void MainWindow::RefreshEverything() {
    if (JobRunning()) {
        m_error = L"an operation is running: cancel it or wait for it to finish";
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    m_error.clear();
    const bool agentsToo = m_page == PageAgents || m_agents.empty();
    if (agentsToo) {
        m_agentsScanned = false;
        if (m_agentList) m_agentList->empty = AgentListEmptyText(false);
    }
    RefreshAllAsync(true, agentsToo);
    if (m_page == PageCatalog) LoadCatalogAsync();
    AddActivity(L"refreshed");
}

// The probe, the library scan and the PATH scan run off the UI thread: a large
// library or a port that stops answering must never freeze the window.
void MainWindow::RefreshAllAsync(bool modelsToo, bool agentsToo) {
    if (m_work->closing || m_work->refreshBusy.exchange(true)) return;   // one refresh at a time
    std::vector<std::wstring> roots = g_set.roots;   // a snapshot: the worker never reads g_set
    int port = g_set.port;
    auto work = m_work;   // the worker owns its mailbox, not the window
    std::thread([work, roots, port, modelsToo, agentsToo] {
        RefreshData data;
        if (!work->closing) data.server = ProbeServer(port);
        if (modelsToo && !work->closing) {
            ScanModels(data.models, &roots);
            data.modelsScanned = true;
        }
        if (agentsToo && !work->closing) {
            data.agents = DetectAgents();
            data.agentsScanned = true;
        }
        // The machine is read with a scan, or when the last reading is a minute old: a GPU
        // that was just plugged in, or memory another program took, changes where a model can
        // run, but DetectHardware spawns nvidia-smi and this also runs on the two-second probe.
        if (!work->closing) {
            const unsigned long long now = GetTickCount64();
            std::lock_guard<std::mutex> lock(work->mu);
            if (modelsToo || work->hardware.ramTotal == 0 || now - work->hardwareAt > 60000) {
                data.hardware = DetectHardware();
                data.hardwareDetected = true;
                work->hardware = data.hardware;
                work->hardwareAt = now;
            }
        }
        if (!work->closing) data.served = ProbeServed(port);
        if (!work->closing) {
            std::lock_guard<std::mutex> lock(work->mu);
            work->refresh = std::move(data);
        }
        work->refreshBusy = false;
        HWND hwnd = work->hwnd;
        if (hwnd && !work->closing) PostMessageW(hwnd, WM_KOPAC_REFRESHED, 0, 0);
    }).detach();
}

void MainWindow::ApplyRefresh() {
    if (m_work->closing) return;
    RefreshData data;
    {
        std::lock_guard<std::mutex> lock(m_work->mu);
        data = std::move(m_work->refresh);
        m_work->refresh = RefreshData{};
    }
    bool serverChanged = data.server.answering != m_server.answering || data.server.port != m_server.port ||
                         Lower(data.server.modelPath) != Lower(m_server.modelPath);
    m_server = std::move(data.server);
    if (data.hardwareDetected) m_hw = std::move(data.hardware);
    m_served = std::move(data.served);
    if (data.modelsScanned) m_models = std::move(data.models);
    if (data.agentsScanned) {
        m_agents = std::move(data.agents);
        ApplyAgents();
    }
    ApplyModels();
    // the engine started or stopped elsewhere: the "in use" pill moved, so rescan
    if (serverChanged && !data.modelsScanned) RefreshModels();
}

void MainWindow::ApplyModels() {
    std::wstring keep = m_selectedModelPath;
    if (ModelInfo* selected = SelectedModel()) keep = selected->path;
    for (auto& m : m_models) {
        m.inUse = m_server.answering && !m_server.modelPath.empty() &&
                  Lower(m.path) == Lower(m_server.modelPath);
    }
    std::vector<ListRow> rows;
    for (const auto& m : m_models) {
        ListRow row;
        row.title = m.name;
        row.subtitle = ModelSubtitle(m);
        row.meta = HumanBytes(m.bytes);
        if (m.inUse) {
            row.pill = L"in use";
            row.pillColor = c.Success;
        } else if (!m.complete) {
            row.pill = L"incomplete";
            row.pillColor = c.Warning;
        } else if (m.isLink) {
            row.pill = L"linked";
            row.pillColor = c.TextSecondary;
        } else if (m.bytes > 0 && (m_hw.ramTotal > 0 || !m_hw.gpus.empty())) {
            // Where this model would run on this machine right now: the reference reads the
            // same fact per model (dense part in RAM, experts from disk).
            const Placement place = PlanResidency(m.bytes, m_hw, DiskFree(m.path));
            row.pill = ResidencyLabel(place.where);
            row.pillColor = place.where == Residency::Vram   ? c.Success
                            : place.where == Residency::Ram  ? c.Accent
                            : place.where == Residency::Disk ? c.TextSecondary
                                                             : c.Danger;
        }
        rows.push_back(std::move(row));
    }
    if (m_modelList) {
        m_modelList->empty = L"No models yet: add a folder, move one in, or download one from the Catalog.";
        m_modelList->SetRows(std::move(rows));
        if (!keep.empty()) {
            for (int i = 0; i < (int)m_models.size(); ++i)
                if (Lower(m_models[i].path) == Lower(keep)) {
                    m_modelList->SetSelected(i);
                    break;
                }
        }
    }

    std::vector<ListRow> rootRows;
    for (const auto& root : g_set.roots) {
        int count = 0;
        unsigned long long bytes = 0;
        for (const auto& m : m_models)
            if (Lower(m.path).rfind(Lower(root), 0) == 0) {
                count++;
                bytes += m.bytes;
            }
        ListRow row;
        row.title = root;
        row.subtitle = std::to_wstring(count) + (count == 1 ? L" model  ·  " : L" models  ·  ") + HumanBytes(bytes);
        row.meta = HumanBytes(DiskFree(root)) + L" free";
        rootRows.push_back(std::move(row));
    }
    if (m_rootsList) m_rootsList->SetRows(std::move(rootRows));

    if (m_serverModel) {
        std::vector<std::wstring> names;
        for (const auto& m : m_models) names.push_back(m.name);
        int was = m_serverModel->selected;
        m_serverModel->SetItems(names, std::min(was < 0 ? 0 : was, (int)names.size() - 1));
    }
    if (m_dashButtons.size() > 0) m_dashButtons[0]->SetText(m_server.answering ? L"Stop engine" : L"Start engine");
    UpdateActions();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void MainWindow::ApplyAgents() {
    // Same three facts the reference's Agenti card shows: where the agent was found, and
    // whether it can be pointed at colibri from here.
    std::vector<ListRow> rows;
    for (const auto& a : m_agents) {
        ListRow row;
        row.title = a.name;
        row.subtitle = AgentWhere(a);
        row.pill = AgentState(a);
        row.pillColor = a.wired ? c.Success : c.Warning;
        row.dim = !a.wired;
        rows.push_back(std::move(row));
    }
    m_agentsScanned = true;
    if (m_agentList) {
        m_agentList->empty = AgentListEmptyText(true);
        m_agentList->SetRows(std::move(rows));
    }
    UpdateActions();
}

void MainWindow::ApplySubAgents() {
    std::vector<ListRow> rows;
    for (const auto& agent : m_subAgents) {
        const bool busy = SubTurnInFlight(agent);
        ListRow row;
        row.title = SubAgentRowTitle(agent);
        row.subtitle = SubAgentRowSubtitle(agent, busy);
        row.pill = busy ? L"working" : agent.state;
        row.pillColor = agent.state == L"stopped" ? c.Warning : (busy ? c.Accent : c.Success);
        rows.push_back(std::move(row));
    }
    if (m_subList) m_subList->SetRows(std::move(rows));
    RefreshSubLog();
    UpdateActions();
    InvalidateRect(m_hwnd, nullptr, FALSE);   // the pill, the details pane and the activity line all moved
}

// What the page can do right now. A button that acts on the row the list is pointing at is
// disabled while there is no such row, so pressing it never has to answer "select a model
// first" in the band at the bottom: the page shows the fact by not offering the action.
void MainWindow::UpdateActions() {
    const bool model = SelectedModel() != nullptr;
    // Move, Use, Delete, Reveal and Check all act on the selected model; Library folder,
    // Move in and Link make their own folder and never need one.
    if (m_modelButtons.size() == 8)
        for (int i = 3; i < 8; ++i) m_modelButtons[i]->SetEnabled(model);
    if (!m_catalogButtons.empty()) m_catalogButtons[0]->SetEnabled(SelectedCatalog() != nullptr);
    if (m_settingsButtons.size() == 6) {
        const int root = m_rootsList ? m_rootsList->Selected() : -1;
        m_settingsButtons[2]->SetEnabled(root >= 0 && root < (int)g_set.roots.size());
        m_settingsButtons[3]->SetEnabled(!m_models.empty());   // Doctor works on the library
    }
    const int agent = m_agentList ? m_agentList->Selected() : -1;
    if (m_agentButtons.size() == 2)
        m_agentButtons[1]->SetEnabled(agent >= 0 && agent < (int)m_agents.size());
    const bool sub = SelectedSubAgent() != nullptr;
    if (m_subButtons.size() == 2) m_subButtons[1]->SetEnabled(sub);
    for (auto& b : m_subTurnButtons) b->SetEnabled(sub);
}

// The registry file, and the folder of per-agent transcripts beside it.
std::wstring MainWindow::SubAgentsPath() { return Join(AppDataDir(), L"subagents.txt"); }
std::wstring MainWindow::TranscriptDir() { return Join(AppDataDir(), L"subagents"); }

unsigned long long MainWindow::ModelBytes(const std::wstring& path) const {
    for (const auto& model : m_models)
        if (Lower(model.path) == Lower(path)) return model.bytes;
    return 0;
}

bool MainWindow::SubTurnInFlight(const SubAgent& agent) const {
    // The agent is "working" exactly while its turn is out: one fact, read from the mailbox,
    // so a window closed mid-turn cannot leave "working" behind in the registry.
    return m_subTurn && !m_subTurn->done && m_subTurn->agentId == agent.id;
}

void MainWindow::Refuse(const std::wstring& why) {
    m_error = why;
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

SubAgent* MainWindow::SelectedSubAgent() {
    if (!m_subList) return nullptr;
    const int i = m_subList->Selected();
    if (i < 0 || i >= (int)m_subAgents.size()) return nullptr;
    return &m_subAgents[i];
}

void MainWindow::RefreshSubLog() {
    if (!m_subLog) return;
    const SubAgent* agent = SelectedSubAgent();
    if (!agent) {
        m_subLog->SetText(L"No sub-agent selected: pick one above to see its plan and its turns.");
        return;
    }
    if (agent->history.empty()) {
        // The registry keeps the count, not the words: an agent made in an earlier session
        // shows its turns without pretending to have the conversation.
        if (agent->state == L"stopped")
            m_subLog->SetText(agent->name + L" is stopped. Assign a task to start it again.");
        else if (agent->turns > 0)
            m_subLog->SetText(SubAgentTurnCount(agent->turns) +
                              L" on record for this sub-agent, but the file that held them is gone; the next "
                              L"turn starts a new one.");
        else
            m_subLog->SetText(L"No turn yet: type a task below and press Assign task, or send a message.");
        return;
    }
    std::wstring text;
    for (const auto& turn : agent->history) {
        if (!text.empty()) text += L"\n";
        text += SubAgentTurnLine(*agent, turn);
    }
    m_subLog->SetText(text);
}

void MainWindow::PaintSubAgentDetails(Gdiplus::Graphics& g, int x, int y, int w, int h) {
    RECT card = R(x, y, w, h);
    CardFrame(g, card, L"");
    const SubAgent* agent = SelectedSubAgent();
    DT(g, agent ? L"DETAILS  \u00b7  " + agent->name : L"DETAILS", S(10),
       Gdiplus::PointF((float)x + SF(14), (float)y + SF(8)), c.TextMuted, true);
    if (!agent) {
        DT(g, L"Select a sub-agent to see the model, device and connection it was planned on.", S(11),
           Gdiplus::PointF((float)x + SF(14), (float)y + SF(30)), c.TextMuted, true);
        return;
    }
    const int half = (w - S(28)) / 2;
    const auto row = [&](int rx, int ry, const wchar_t* label, const std::wstring& value) {
        DT(g, label, S(9), Gdiplus::PointF((float)rx, (float)ry), c.TextMuted, true);
        DT(g, Fit(g, value, S(11), (float)half - SF(10)), S(11), Gdiplus::PointF((float)rx, (float)ry + SF(11)),
           c.TextPrimary);
    };
    // Every value comes from the agent through SubAgentDetailsOf, which is what the tests
    // check: this function only places the strings.
    const SubAgentDetails details = SubAgentDetailsOf(*agent, SubTurnInFlight(*agent));
    row(x + S(14), y + S(24), L"MODEL", details.model);
    row(x + S(14) + half, y + S(24), L"DEVICE", details.device);
    row(x + S(14), y + S(54), L"CONNECTION", details.connection);
    row(x + S(14) + half, y + S(54), L"CAPABILITIES", details.capabilities);
    row(x + S(14), y + S(84), L"STATE", details.state);
    row(x + S(14) + half, y + S(84), L"PURPOSE", Fit(g, details.purpose, S(11), (float)half - SF(10)));
}

void MainWindow::AssignSubAgentTask(const bool asTask) {
    SubAgent* agent = SelectedSubAgent();
    if (!agent) {
        Refuse(L"Select a sub-agent first.");
        return;
    }
    if (m_subTurn && !m_subTurn->done) {
        Refuse(L"The last turn has not come back yet.");
        return;
    }
    // The sentence that would stop the turn is asked of the turn's own check, so the page can
    // never refuse for a reason the worker would not, or word it differently.
    const std::wstring prompt = Trim(m_subPrompt->GetText());
    const std::wstring refusal = SubAgentTurnRefusal(*agent, g_set.port, prompt, asTask);
    if (!refusal.empty()) {
        Refuse(refusal);
        return;
    }
    // The gateway has to be answering: the plan was made against a served model, and an
    // engine that has stopped since would only fail the request after a long wait.
    if (!m_server.answering) {
        Refuse(L"The gateway is not answering: start a model on the Server page first.");
        return;
    }

    auto turn = std::make_shared<SubTurn>();
    turn->agentId = agent->id;
    turn->hwnd = m_hwnd;
    m_subTurn = turn;
    SubAgent working = *agent;   // the conversation so far goes with it
    const int port = g_set.port;
    std::thread([turn, working, port, prompt, asTask]() mutable {
        const SubAgentReply reply =
            RunSubAgentTurn(working, port, prompt, asTask, DefaultSubAgentTransport);
        {
            std::lock_guard<std::mutex> lock(turn->mu);
            turn->ok = reply.ok;
            turn->text = reply.text;
            turn->error = reply.error;
            turn->added = reply.added;
            turn->turns = working.turns;
            turn->done = true;
        }
        if (!turn->closing && turn->hwnd) PostMessageW(turn->hwnd, WM_KOPAC_SUBTURN, 0, 0);
    }).detach();

    m_subPrompt->SetText(L"");
    m_error.clear();
    // Nothing about the registry changed: the row says "working" because a turn is out, and
    // that is read from the mailbox, not written down.
    ApplySubAgents();
}

void MainWindow::StopSubAgent() {
    SubAgent* agent = SelectedSubAgent();
    if (!agent) {
        Refuse(L"Select a sub-agent first.");
        return;
    }
    const std::wstring name = agent->name;
    agent->state = L"stopped";
    // A turn already on its way is not cancelled inside WinHTTP; it is simply dropped, and the
    // page says so instead of showing an answer the person asked to stop.
    const bool dropped = SubTurnInFlight(*agent);
    if (dropped) {
        m_subTurn->closing = true;
        m_subTurn.reset();
    }
    SaveSubAgents(SubAgentsPath(), m_subAgents);
    ApplySubAgents();
    m_error = dropped ? (name + L" stopped; the turn that was running is discarded.")
                      : (name + L" stopped: no message reaches it until a task starts it again.");
    AddActivity(name + L" stopped");
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void MainWindow::FinishSubTurn() {
    if (!m_subTurn) return;
    std::wstring agentId, text, error;
    std::vector<SubAgentTurn> added;
    bool ok = false;
    int turns = 0;
    {
        std::lock_guard<std::mutex> lock(m_subTurn->mu);
        if (!m_subTurn->done) return;
        agentId = m_subTurn->agentId;
        text = m_subTurn->text;
        error = m_subTurn->error;
        added = m_subTurn->added;
        ok = m_subTurn->ok;
        turns = m_subTurn->turns;
    }
    m_subTurn.reset();

    SubAgent* agent = nullptr;
    for (auto& one : m_subAgents)
        if (one.id == agentId) agent = &one;
    if (!agent) {   // deleted while the turn was out: nothing left to record it on
        ApplySubAgents();
        return;
    }
    if (ok) {
        // What the page shows and what the file holds are written from the same two turns.
        for (const auto& turn : added) AppendTranscript(TranscriptPath(TranscriptDir(), agent->id), turn);
        for (const auto& turn : added) agent->history.push_back(turn);
        KeepRecentTurns(agent->history);
        agent->turns = turns;
        agent->state = L"ready";
        m_error.clear();
        AddActivity(agent->name + L": " + SubAgentHeadline(text));
    } else {
        m_error = error;
        AddActivity(agent->name + L" failed: " + error);
    }
    SaveSubAgents(SubAgentsPath(), m_subAgents);
    ApplySubAgents();
}

void MainWindow::CreateSubAgent() {
    const std::wstring prompt = Trim(m_subPrompt->GetText());
    const SubAgentPlan plan = PlanSubAgent(
        prompt, m_models, m_server.answering ? m_server.modelPath : std::wstring(), g_set.useGpu, g_set.port);
    if (!plan.feasible) {
        // The plan knows what is missing - usually "serve one model first" - so the page says
        // that instead of creating a sub-agent that could never answer.
        m_error = plan.reason;
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
                         std::chrono::system_clock::now().time_since_epoch())
                         .count();
    SubAgent agent = MakeSubAgent(plan, (std::int64_t)now);
    agent.id = NextSubAgentId(m_subAgents);
    m_subAgents.push_back(agent);
    SaveSubAgents(SubAgentsPath(), m_subAgents);
    m_subPrompt->SetText(L"");
    m_error.clear();
    ApplySubAgents();
    if (m_subList) m_subList->SetSelected((int)m_subAgents.size() - 1);
    AddActivity(agent.name + L" created on " + plan.modelName + L" (" + plan.device + L")");
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void MainWindow::DeleteSubAgent() {
    const int i = m_subList ? m_subList->Selected() : -1;
    if (i < 0 || i >= (int)m_subAgents.size()) {
        m_error = L"select a sub-agent first";
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    const std::wstring name = m_subAgents[i].name;
    // Delete sits beside New agent and there is no undo, so the question names what is about
    // to be lost: the agent, and the conversation that goes with it. No is the default.
    if (!ConfirmAction(m_hwnd, L"Delete sub-agent",
                       L"Delete " + name + L"?\n\nIts transcript goes with it (" +
                           SubAgentTurnCount(m_subAgents[i].turns) + L"), and there is no undo.",
                       L"Delete sub-agent", true))
        return;
    // The agent's turns go with it: leaving them behind would let a new sub-1 inherit an old
    // conversation the page would then show as its own.
    DeleteFileW(TranscriptPath(TranscriptDir(), m_subAgents[i].id).c_str());
    m_subAgents.erase(m_subAgents.begin() + i);
    SaveSubAgents(SubAgentsPath(), m_subAgents);
    m_error.clear();
    ApplySubAgents();
    if (m_subList && !m_subAgents.empty())
        m_subList->SetSelected(std::min(i, (int)m_subAgents.size() - 1));
    AddActivity(name + L" deleted");
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void MainWindow::LoadCatalogAsync() {
    if (m_work->closing || m_work->catalogBusy.exchange(true)) return;
    m_error.clear();
    if (m_catalogList) {
        m_catalogList->empty = L"Reading the catalog: hardware, RAM, disk and the models that fit...";
        m_catalogList->SetRows({});
    }
    auto work = m_work;
    std::thread([work] {
        std::vector<CatalogEntry> entries;
        std::wstring error;
        bool ok = LoadCatalog(entries, &error);
        if (!work->closing) {
            std::lock_guard<std::mutex> lock(work->mu);
            work->catalog = std::move(entries);
            work->catalogError = ok ? L"" : error;
        }
        HWND hwnd = work->hwnd;
        if (hwnd && !work->closing) PostMessageW(hwnd, WM_KOPAC_CATALOG, ok ? 1 : 0, 0);
    }).detach();
}

void MainWindow::RefreshLog() {
    if (!m_serverLog) return;
    m_logText = ReadServerLog(600);
    const std::wstring needle = m_logFilter ? m_logFilter->GetText() : std::wstring();
    m_serverLog->SetText(FilterLog(m_logText, needle));
}

// The strip takes a row for the engine job and a row for each download, so the page above
// it stops where the strip begins. PaintSettings asks the same question to draw its card.
int MainWindow::StripBand() const {
    const int rows = std::min(kJobRows, (JobRunning() ? 1 : 0) + (int)m_downloads->Items().size());
    return rows > 0 ? rows * S(34) + S(8) : 0;
}

// Every row of the strip: the engine job first, then each download with the message, the
// progress and the state of its own Job. Several downloads report at the same time here
// and nowhere else, which is why each one owns a row instead of sharing one.
void MainWindow::UpdateJobStrip() {
    const std::vector<std::shared_ptr<Download>> downloads = m_downloads->Items();
    const bool engine = JobRunning();
    const int slots = engine ? kJobRows - 1 : kJobRows;
    const int shown = std::min(slots, (int)downloads.size());
    const int extra = (int)downloads.size() - shown;
    const std::wstring dot = std::wstring(1, L'\u00b7');

    if (engine) {
        std::wstring line;
        float progress = 0.f;
        bool unknown = true;
        {
            std::lock_guard<std::mutex> lock(g_job.mu);
            line = g_job.message;
            progress = g_job.progress;
            unknown = g_job.indeterminate;
        }
        if (!m_queue.Empty()) {
            std::wstring waiting = m_queue.Summary();
            if (waiting.size() > 44) waiting = waiting.substr(0, 42) + L"...";
            line += L"  " + dot + L" " + std::to_wstring(m_queue.Size()) + L" queued: " + waiting;
        }
        m_progress->Set(progress, line, unknown);
        m_cancel->Show(!m_locked);
    }

    for (int i = 0; i < kJobRows; ++i) {
        if (i >= shown) {
            m_dlProgress[i]->Show(false);
            m_dlCancel[i]->Show(false);
            m_dlRowId[i].clear();
            m_dlRowTitle[i].clear();
            continue;
        }
        const auto& d = downloads[i];
        std::wstring line = d->title;
        float progress = 0.f;
        bool unknown = true;
        bool done = false;
        if (!d->started) {
            line += L"  " + dot + L"  waiting for a slot";
        } else {
            std::lock_guard<std::mutex> lock(d->job.mu);
            progress = d->job.progress;
            unknown = d->job.indeterminate;
            done = !d->job.running;
            line += L"  " + dot + L"  ";
            if (d->job.running) line += d->job.message;
            else if (d->job.ok) line += L"done";
            else line += d->job.message;
        }
        // the ones with no row of their own are counted on the last row that has one
        if (extra > 0 && i == shown - 1)
            line += L"  " + dot + L"  and " + std::to_wstring(extra) + L" more";
        m_dlProgress[i]->Set(progress, line, unknown);
        m_dlCancel[i]->Show(!m_locked && !done);
        m_dlRowId[i] = d->id;
        m_dlRowTitle[i] = d->title;
    }
}

bool MainWindow::StartOrQueue(const std::wstring& title, std::function<void(Job&)> run) {
    // The engine takes one job at a time; the queue is what makes the second request
    // wait its turn instead of being turned away.
    if (StartJob(m_hwnd, WM_KOPAC_JOB, title, run)) {
        Layout();
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return true;
    }
    m_queue.Push(title, std::move(run));
    AddActivity(L"queued " + title + L" (" + std::to_wstring(m_queue.Size()) + L" waiting)");
    Layout();
    InvalidateRect(m_hwnd, nullptr, FALSE);
    return false;
}

void MainWindow::StartNextQueued() {
    if (m_queue.Empty() || JobRunning()) return;
    JobRequest next;
    if (!m_queue.Pop(next)) return;
    if (!StartJob(m_hwnd, WM_KOPAC_JOB, next.title, next.run)) {
        m_queue.Push(next.title, next.run);   // something took the engine again: keep it
        return;
    }
    AddActivity(L"started queued " + next.title);
    Layout();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void MainWindow::UndoDelete() {
    if (m_trashPath.empty()) return;
    const std::wstring trashed = m_trashPath;
    const std::wstring original = m_trashFrom;
    auto work = m_work;
    // The button goes away while the restore runs; a failure puts it back with the
    // reason on the error line, so a second Undo is still possible.
    m_trashPath.clear();
    m_trashFrom.clear();
    Layout();
    InvalidateRect(m_hwnd, nullptr, FALSE);
    StartOrQueue(L"restore", [work, trashed, original](Job& job) {
        std::wstring error;
        if (!RestoreModel(trashed, original, job, &error)) {
            {
                std::lock_guard<std::mutex> lock(work->mu);
                work->trashPath = trashed;
                work->trashOriginal = original;
            }
            job.Fail(error);
            return;
        }
        {
            std::lock_guard<std::mutex> lock(work->mu);
            work->restoredOriginal = original;
        }
        job.Done(L"restored " + Name(original));
    });
}

void MainWindow::CancelJobs() {
    // Cancel means stop this work: the job in flight and whatever is waiting behind it.
    const size_t pending = m_queue.Size();
    m_queue.Clear();
    if (JobRunning()) {
        RequestCancelJob();
        AddActivity(pending ? L"cancelling, and dropping " + std::to_wstring(pending) + L" queued request(s)"
                            : L"cancelling...");
        return;
    }
    if (pending) {
        AddActivity(L"dropped " + std::to_wstring(pending) + L" queued request(s)");
        Layout();
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

// The row's own Cancel: it stops that download and leaves the other rows downloading.
void MainWindow::CancelDownload(int slot) {
    if (slot < 0 || slot >= (int)m_dlRowId.size()) return;
    const std::wstring id = m_dlRowId[slot];
    if (id.empty() || !m_downloads->Cancel(id)) return;
    const std::wstring title = m_dlRowTitle[slot].empty() ? id : m_dlRowTitle[slot];
    m_dlRowId[slot].clear();
    AddActivity(L"cancelling " + title);
    Layout();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void MainWindow::CheckForUpdates() {
    // The address is a setting, not a constant: a build nobody published has no page
    // to send anyone to, and a distributed copy gets its owner's own page.
    if (g_set.updateUrl.empty()) {
        m_error = L"no update address yet: add update_url=<your download page> to " +
                  Join(AppDataDir(), L"settings.ini") + L" and restart the console";
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    ShellExecuteW(m_hwnd, L"open", g_set.updateUrl.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    AddActivity(L"opened the update page: " + g_set.updateUrl);
}

void MainWindow::AddActivity(const std::wstring& text) {
    m_activity.push_front(Clock() + L"  " + text);
    while (m_activity.size() > 8) m_activity.pop_back();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void MainWindow::ApplyCatalogRows() {
    if (!m_catalogList) return;
    std::vector<ListRow> rows;
    std::vector<int> shown;
    std::wstring needle = Lower(m_catalogFilterText);
    for (int i = 0; i < (int)m_catalog.size(); ++i) {
        const CatalogEntry& e = m_catalog[i];
        if (!needle.empty()) {
            std::wstring hay = Lower(e.name + L" " + e.id + L" " + e.family + L" " + e.summary);
            if (hay.find(needle) == std::wstring::npos) continue;
        }
        ListRow row;
        row.title = e.name + L"   " + e.id;
        row.subtitle = e.summary + L"  ·  RAM " + std::to_wstring((int)e.ramMinGb) + L"–" +
                       std::to_wstring((int)e.ramGoodGb) + L" GB";
        row.meta = std::to_wstring((int)e.downloadGb) + L" GB";
        if (e.tokS > 0) row.meta += L"  ·  ~" + std::to_wstring((int)e.tokS) + L" tok/s";
        if (e.recommended) {
            row.pill = L"recommended";
            row.pillColor = c.Accent;
        } else if (!e.fits) {
            row.pill = L"too big";
            row.pillColor = c.TextMuted;
            row.dim = true;
        } else {
            row.pill = L"fits";
            row.pillColor = c.Success;
        }
        rows.push_back(std::move(row));
        shown.push_back(i);
    }
    m_catalogShown = std::move(shown);
    m_catalogList->empty = m_catalog.empty()
                               ? L"Pick Reload to read colibri's catalog against this machine."
                               : L"Nothing in the catalog matches that filter.";
    m_catalogList->SetRows(std::move(rows));
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

// ---------------------------------------------------------------- keyboard
std::vector<HWND> MainWindow::TabTargets() {
    std::vector<HWND> order;
    EnumChildWindows(
        m_hwnd,
        [](HWND child, LPARAM param) -> BOOL {
            if (!IsWindowVisible(child)) return TRUE;
            if (!(GetWindowLongW(child, GWL_STYLE) & WS_TABSTOP)) return TRUE;
            // a disabled control is not a stop: Tab walks only what can be used
            auto* control = (CustomControl*)GetWindowLongPtrW(child, GWLP_USERDATA);
            if (control && !control->enabled) return TRUE;
            ((std::vector<HWND>*)param)->push_back(child);
            return TRUE;
        },
        (LPARAM)&order);
    return order;
}

void MainWindow::FocusNext(int direction) {
    std::vector<HWND> order = TabTargets();
    if (order.empty()) return;
    HWND focus = GetFocus();
    int at = -1;
    for (int i = 0; i < (int)order.size(); ++i)
        if (order[i] == focus) {
            at = i;
            break;
        }
    int next = at < 0 ? (direction >= 0 ? 0 : (int)order.size() - 1)
                      : (at + direction + (int)order.size()) % (int)order.size();
    SetFocus(order[next]);
    PostMessageW(order[next], WM_KOPAC_KEYFOCUS, 0, 0);
}

// One way out of the console on purpose. WM_CLOSE does the saving, cancels a running
// job without asking (nobody is abandoning work, they are signing out) and destroys
// the window; m_signedOut is what tells main.cpp to show the sign-in window instead
// of exiting.
void MainWindow::SignOut() {
    // Signing out is the one thing that forgets the session: the next launch shows the card,
    // which is what "until I sign out" means. The address stays, so it comes back filled in.
    AuthEndSession();
    m_signedOut = true;
    PostMessageW(m_hwnd, WM_CLOSE, 0, 0);
}

void MainWindow::SavePlacement() {
    WINDOWPLACEMENT place{sizeof(WINDOWPLACEMENT)};
    if (!GetWindowPlacement(m_hwnd, &place)) return;
    g_set.maximized = place.showCmd == SW_SHOWMAXIMIZED;
    RECT r = place.rcNormalPosition;
    g_set.winX = r.left;
    g_set.winY = r.top;
    g_set.winW = r.right - r.left;
    g_set.winH = r.bottom - r.top;
}

// ---------------------------------------------------------------- actions
void MainWindow::StartEngine(const std::wstring& modelPath) {
    if (modelPath.empty()) {
        m_error = L"no model selected: add one in Models, or download one from Catalog";
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    // A folder the download never finished cannot serve - the engine stops on the first
    // shard it cannot read and `coli` reports only its exit status. Say it here instead,
    // and say which button fixes it.
    if (const std::wstring why = IncompleteDownload(modelPath); !why.empty()) {
        m_error = Name(modelPath) + L" cannot serve yet - " + why;
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    int port = _wtoi(m_port->GetText().c_str());
    if (port <= 0 || port > 65535) {
        m_error = L"the port on this page must be a number between 1 and 65535";
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    // A model that is not the one already answering is served beside it on a port of its own:
    // two models at once, each on the component it fits, instead of one replacing the other.
    bool beside = false;
    if (m_server.answering) {
        const bool same = !m_server.modelPath.empty() && Lower(m_server.modelPath) == Lower(modelPath);
        if (same) {
            m_error = L"the engine already serves " + Name(modelPath) + L" on port " +
                      std::to_wstring(m_server.port);
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
        const int next = NextFreePort(port, 4);
        if (next == 0) {
            m_error = L"ports " + std::to_wstring(port) + L" to " + std::to_wstring(port + 3) +
                      L" are all taken: stop a gateway, or pick another port";
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
        port = next;
        beside = true;
    }
    // The first model follows the toggle on the page; one served beside it goes where it fits,
    // so two engines can use two different components of this machine.
    const bool gpu = beside
                         ? PlanResidency(ModelBytes(modelPath), m_hw, DiskFree(modelPath)).where == Residency::Vram
                         : m_gpu->on;
    // Say who has the port before a job is queued and the engine dies on a bind error.
    if (!m_server.answering) {
        if (const std::wstring owner = ListeningProcess(port); !owner.empty()) {
            m_error = L"port " + std::to_wstring(port) + L" is held by " + owner +
                      L", which is not this console's gateway: stop that program, or use another port";
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
    }
    if (!beside) {   // the configured port stays the gateway agents and sub-agents use
        g_set.port = port;
        g_set.useGpu = gpu;
    }
    g_set.lastModel = modelPath;
    g_set.RememberServe(Name(modelPath), gpu, port);
    g_set.Save();
    if (!beside && m_defaultPort) m_defaultPort->SetText(std::to_wstring(port));
    m_error.clear();
    AddActivity(Name(modelPath) + L" on :" + std::to_wstring(port) + (beside ? L" beside " + Name(m_server.modelPath) : L"") +
                (gpu ? L" (VRAM)" : L" (CPU)"));
    StartOrQueue(L"engine", [modelPath, port, gpu](Job& job) {
        std::wstring error;
        if (ProbeServer(port).answering) StopServer(port, job, &error);
        if (!StartServer(modelPath, port, gpu, job, &error)) {
            job.Fail(error);
        } else {
            job.Done(L"engine ready on port " + std::to_wstring(port));
        }
    });
    Layout();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

namespace {
// "gpu=1;port=8000" -> the two fields, in whatever order they were written
std::vector<std::wstring> SplitFlags(const std::wstring& text) {
    std::vector<std::wstring> parts;
    size_t at = 0;
    while (at <= text.size()) {
        const size_t semi = text.find(L';', at);
        parts.push_back(text.substr(at, semi == std::wstring::npos ? std::wstring::npos : semi - at));
        if (semi == std::wstring::npos) break;
        at = semi + 1;
    }
    return parts;
}
}  // namespace

void MainWindow::ApplyServeFlags() {
    const int index = m_serverModel ? m_serverModel->selected : -1;
    if (index < 0 || index >= (int)m_models.size()) return;
    const std::wstring flags = g_set.ServeFlags(m_models[index].name);
    if (flags.empty()) return;   // never started here: the page keeps what it shows
    bool gpu = g_set.useGpu;
    int port = g_set.port;
    for (const auto& part : SplitFlags(flags)) {
        const size_t eq = part.find(L'=');
        if (eq == std::wstring::npos) continue;
        const std::wstring key = Lower(Trim(part.substr(0, eq)));
        const std::wstring value = Trim(part.substr(eq + 1));
        if (key == L"gpu") gpu = value != L"0";
        else if (key == L"port") {
            const int parsed = _wtoi(value.c_str());
            if (parsed > 0 && parsed < 65536) port = parsed;
        }
    }
    m_gpu->SetOn(gpu);
    m_port->SetText(std::to_wstring(port));
}

void MainWindow::StopEngine() {
    // The port on the page, so a second gateway can be stopped without touching the first.
    int port = _wtoi(m_port->GetText().c_str());
    if (port <= 0 || port > 65535) port = g_set.port;
    StartOrQueue(L"stop", [port](Job& job) {
        std::wstring error;
        if (!StopServer(port, job, &error)) job.Fail(error);
    });
    Layout();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void MainWindow::OpenChat() {
    StartOrQueue(L"chat UI", [](Job& job) {
        std::wstring error;
        if (!OpenChatUi(g_set.port, job, &error)) job.Fail(error);
    });
    Layout();
}

void MainWindow::AddLibraryFolder() {
    std::wstring folder;
    if (!PickFolder(m_hwnd, folder, L"Folder with colibri models (or that holds them)")) return;
    if (ContainsModel(folder)) {
        if (ConfirmAction(m_hwnd, L"Register as a library folder",
                          L"This folder is a model. Add its parent folder (" + Parent(folder) +
                              L") to the library instead?",
                          L"Add parent folder")) {
            std::wstring error;
            if (!AddLibraryRoot(Parent(folder), &error)) m_error = error;
            else AddActivity(L"library folder added: " + Parent(folder));
        }
    } else {
        std::wstring error;
        if (!AddLibraryRoot(folder, &error)) m_error = error;
        else AddActivity(L"library folder added: " + folder);
    }
    RefreshModels();
    if (m_page == PageSettings) RefreshModels();
}

void MainWindow::MoveInFolder() {
    std::wstring folder;
    if (!PickFolder(m_hwnd, folder, L"Model folder to move into the library")) return;
    if (!ContainsModel(folder)) {
        m_error = L"that folder has no config.json or gguf.json: it is not a colibri model";
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    m_error.clear();
    StartOrQueue(L"move in", [folder](Job& job) {
        std::wstring error;
        if (!MoveModelIn(folder, job, &error)) job.Fail(error);
        else job.Done(L"moved into the library");
    });
    Layout();
}

void MainWindow::LinkFolder() {
    std::wstring folder;
    if (!PickFolder(m_hwnd, folder, L"Model folder to link into the library")) return;
    if (!ContainsModel(folder)) {
        m_error = L"that folder has no config.json or gguf.json: it is not a colibri model";
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    m_error.clear();
    StartOrQueue(L"link", [folder](Job& job) {
        std::wstring error;
        if (!LinkModelIn(folder, job, &error)) job.Fail(error);
    });
    Layout();
}

void MainWindow::MoveSelected() {
    ModelInfo* m = SelectedModel();
    if (!m) {
        m_error = L"select a model first";
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    if (m->inUse) {
        m_error = L"that model is in use: stop the engine before moving it";
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    std::wstring dest;
    if (!PickFolder(m_hwnd, dest, L"Move the model into this folder")) return;
    std::wstring path = m->path;
    m_error.clear();
    StartOrQueue(L"move", [path, dest](Job& job) {
        std::wstring error;
        if (!MoveModel(path, dest, job, &error)) job.Fail(error);
        else job.Done(L"moved to " + dest);
    });
    Layout();
}

void MainWindow::DeleteSelected() {
    ModelInfo* m = SelectedModel();
    if (!m) {
        m_error = L"select a model first";
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    if (m->inUse) {
        m_error = L"that model is in use: stop the engine before deleting it";
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    std::wstring path = m->path;
    if (!ConfirmAction(m_hwnd, L"Delete model",
                       L"Move " + m->name + L" (" + HumanBytes(m->bytes) + L") to the trash?\n" + path +
                           L"\n\nUndo in the bar below brings it back. A model deleted before this one is "
                           L"removed for good.",
                       L"Delete model", true))
        return;
    m_error.clear();
    std::wstring name = m->name;
    auto work = m_work;
    const std::wstring older = m_trashPath;   // one undo at a time: the older one goes
    StartOrQueue(L"delete", [work, path, name, older](Job& job) {
        if (!older.empty()) {
            std::wstring ignored;
            DeleteTree(older, nullptr, nullptr, &ignored);
        }
        std::wstring error, trashed;
        if (!DeleteModel(path, trashed, job, &error)) {
            job.Fail(error);
            return;
        }
        {
            std::lock_guard<std::mutex> lock(work->mu);
            work->trashPath = trashed;
            work->trashOriginal = path;
        }
        job.Done(L"moved " + name + L" to the trash - Undo brings it back");
    });
    Layout();
}

void MainWindow::CheckSelected() {
    ModelInfo* m = SelectedModel();
    if (!m) {
        m_error = L"select a model first";
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    std::wstring path = m->path;
    std::wstring name = m->name;
    m_error.clear();
    auto work = m_work;
    StartOrQueue(L"check", [work, path, name](Job& job) {
        CheckResult r;
        std::wstring error;
        if (!CheckModel(path, r, job, &error)) {
            job.Fail(error);
            return;
        }
        {
            std::lock_guard<std::mutex> lock(work->mu);
            work->checkFinished = true;
            work->checkFailed = !r.ok;
            work->checkPath = path;
        }
        if (r.ok) job.Done(name + L": " + r.detail);
        else job.Fail(name + L": " + r.problem);
    });
    Layout();
}

void MainWindow::RepairSelected() {
    if (m_repairPath.empty()) {
        m_error = L"nothing to repair: check a model first";
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    if (m_repairId.empty()) {
        m_error = L"the catalog does not know " + Name(m_repairPath) +
                  L": download it again from the Catalog to fetch a fresh copy";
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    const std::wstring path = m_repairPath;
    const std::wstring id = m_repairId;
    const std::wstring dir = Parent(path);
    const std::wstring name = Name(path);
    double gb = 0;
    for (const auto& e : m_catalog)
        if (Lower(e.id) == Lower(id)) gb = e.downloadGb;
    std::wstring room;
    if (gb > 0 && !CheckRoomFor(dir, (unsigned long long)(gb * 1.02e9), &room)) {
        m_error = room;
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    if (!ConfirmAction(m_hwnd, L"Repair model",
                       L"Ask colibri for " + name + L" again, into\n" + dir +
                           L"\n\nOnly the files that are missing or the wrong size are fetched; the rest stays "
                           L"as it is.",
                       L"Repair"))
        return;
    m_error.clear();
    auto work = m_work;
    // A repair is a download too, so it takes a strip row of its own and a Cancel of its
    // own instead of waiting behind whatever else is running.
    if (!m_downloads->Add(id, name, [work, id, dir, path, name, gb](Job& job) {
            std::wstring error;
            if (!DownloadCatalogModel(id, name, dir, job, &error, path,
                                      (unsigned long long)(gb * 1.02e9))) {
                job.Fail(error);
                return;
            }
        job.Report(L"checking what arrived", 0.f, true);
        // coli writes the model under its id; a folder made by hand keeps its own name
        const std::wstring landed = DirExists(path) ? path : Join(dir, id);
        CheckResult r;
        if (!CheckModel(landed, r, job, &error)) {
            job.Fail(error);
            return;
        }
        {
            std::lock_guard<std::mutex> lock(work->mu);
            work->checkFinished = true;
            work->checkFailed = !r.ok;
            work->checkPath = landed;
        }
        if (r.ok) job.Done(name + L" repaired: " + r.detail);
        else job.Fail(name + L" still does not match: " + r.problem);
    })) {
        m_error = name + L" is already downloading or waiting for a slot";
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    AddActivity(L"repairing " + name);
    Layout();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void MainWindow::ChooseDownloadFolder() {
    std::wstring folder = Trim(m_downloadDir->GetText());
    if (folder.empty()) folder = g_set.DownloadDir();
    if (!PickFolder(m_hwnd, folder, L"Where new model weights are downloaded")) return;
    m_downloadDir->SetText(folder);
    g_set.downloadDir = folder;
    std::wstring error;
    // A folder the library does not scan would take the weights and never show them in Models.
    if (NeedsLibraryRoot(folder, g_set.roots) && !AddLibraryRoot(folder, &error)) m_error = error;
    g_set.Save();
    AddActivity(L"downloads go to " + folder);
    RefreshModels();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void MainWindow::DownloadSelected() {
    CatalogEntry* e = SelectedCatalog();
    if (!e) {
        m_error = L"select a model in the catalog first";
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    CatalogEntry entry = *e;
    // The folder on the page is where it goes: chosen with Where…, typed there, or the first
    // library folder when this console was never told anything else.
    const std::wstring dir = Trim(m_downloadDir->GetText());
    // A second click on a model that is already on its way is not a second download.
    if (m_downloads->Has(entry.id)) {
        m_error = entry.name + L" is already downloading or waiting for a slot";
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    std::wstring problem;
    if (!DownloadRoomFor(dir, (unsigned long long)(entry.downloadGb * 1.02e9), &problem)) {
        m_error = problem;
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    if (!ConfirmAction(m_hwnd, L"Download model",
                       L"Download " + entry.name + L" (" + std::to_wstring((int)entry.downloadGb) +
                           L" GB) into " + dir + L"?\n\nThe download resumes if it stops.",
                       L"Download"))
        return;
    m_error.clear();
    g_set.downloadDir = dir;
    EnsureDir(dir);
    if (NeedsLibraryRoot(dir, g_set.roots)) {
        std::wstring added;
        if (AddLibraryRoot(dir, &added)) AddActivity(L"library folder added: " + dir);
    }
    g_set.Save();
    const std::wstring id = entry.id;
    const std::wstring name = entry.name;
    const unsigned long long bytes = (unsigned long long)(entry.downloadGb * 1.02e9);
    // Started beside whatever is already downloading, or queued behind the ones that are:
    // the set starts it as soon as it has a slot, so a second click never waits for a
    // whole model to arrive.
    if (!m_downloads->Add(id, name, [id, name, dir, bytes](Job& job) {
            std::wstring error;
            if (!DownloadCatalogModel(id, name, dir, job, &error, L"", bytes)) job.Fail(error);
        })) {
        m_error = name + L" is already downloading or waiting for a slot";
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    AddActivity(L"downloading " + name + L" into " + dir);
    RefreshModels();
    Layout();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void MainWindow::LaunchSelectedAgent() {
    int i = m_agentList->Selected();
    if (i < 0 || i >= (int)m_agents.size()) {
        m_error = L"select an agent first";
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    // The reference refuses what it cannot wire up, in its own words; the page says the
    // same thing here instead of failing later inside the launcher.
    const std::wstring refusal = AgentRefusal(m_agents[i]);
    if (!refusal.empty()) {
        m_error = refusal;
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    // ...and refuses a second window within two seconds, because two clicks on two rows
    // used to open two agents at once.
    if (GetTickCount64() - m_lastAgentLaunch < 2000) {
        m_error = L"one moment: an agent is already opening";
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    if (!m_server.answering) {
        m_error = L"start the engine first: the agent needs a gateway to talk to";
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    std::wstring folder = m_agentFolder->GetText();
    if (!DirExists(folder)) {
        m_error = L"the agent's folder does not exist";
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    // launch() checks the key itself and refuses a bad one; saying it here means the page
    // answers instead of a job failing a moment later, the same way the reference's page does.
    const std::wstring key = Trim(m_agentKey->GetText());
    if (!AgentKeyOk(key)) {
        m_error = L"invalid API key (letters, digits, dot, hyphen and underscore only)";
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    g_set.agentFolder = folder;
    g_set.agentKey = key;
    g_set.Save();
    AgentInfo agent = m_agents[i];
    int port = g_set.port;
    m_error.clear();
    m_lastAgentLaunch = GetTickCount64();
    StartOrQueue(L"agent", [agent, folder, key, port](Job& job) {
        std::wstring model = GatewayModelId(port);
        std::wstring message;
        if (!LaunchAgent(agent.id, model, folder, key, port, &message)) job.Fail(message);
        else job.Done(agent.name + (agent.where == L"wsl" ? L" opened in a new window (WSL)"
                                                          : L" opened in a new window"));
    });
    Layout();
}

void MainWindow::RunDoctorSelected() {
    ModelInfo* m = SelectedModel();
    if (!m && !m_models.empty()) m = &m_models.front();
    if (!m) {
        m_error = L"select a model in Models first";
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    std::wstring path = m->path;
    m_doctorText = L"checking " + path + L"...";
    m_doctorLog->SetText(m_doctorText);
    auto work = m_work;
    StartOrQueue(L"doctor", [work, path](Job& job) {
        job.Report(L"running coli doctor", 0.f, true);
        std::wstring text = RunDoctor(path);
        {
            std::lock_guard<std::mutex> lock(work->mu);
            work->doctorText = text.empty() ? L"doctor printed nothing" : text;
        }
        job.Done(L"doctor finished");
    });
    Layout();
}

void MainWindow::ExportSettings() {
    std::wstring path;
    if (!PickFile(m_hwnd, path, L"Export the settings to a file", true, L"Settings|*.ini|All files|*.*"))
        return;
    if (Lower(path).size() < 4 || Lower(path).substr(Lower(path).size() - 4) != L".ini")
        path += L".ini";
    // Export what the page shows, not what was last saved: pressing Save first must not
    // be a requirement for taking your settings somewhere.
    CaptureSettingsFields();
    g_set.Save(path);
    if (!FileExists(path)) {
        ShowError(m_hwnd, L"Export settings", L"The settings could not be written to\n" + path);
        return;
    }
    m_error.clear();
    AddActivity(L"exported the settings to " + path);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void MainWindow::ImportSettings() {
    std::wstring path;
    if (!PickFile(m_hwnd, path, L"Choose a settings file", false, L"Settings|*.ini|All files|*.*"))
        return;
    const std::wstring text = ReadTextFile(path);
    if (!LooksLikeSettings(text)) {
        ShowError(m_hwnd, L"Import settings",
                  Name(path) + L" has no settings in it.\n\nExport them on the other PC first: "
                                L"Settings -> Export.");
        return;
    }
    if (!ConfirmAction(m_hwnd, L"Import settings",
                       L"Use the settings and library folders in " + Name(path) +
                           L" on this PC?\n\nThe models on disk stay where they are, and so do the "
                           L"account and the remembered sign-in: they are not in the file.",
                       L"Import settings"))
        return;
    EnsureDir(AppDataDir());
    if (!WriteTextFile(Join(AppDataDir(), L"settings.ini"), text)) {
        ShowError(m_hwnd, L"Import settings",
                  L"The settings could not be written to\n" + AppDataDir());
        return;
    }
    g_set.Load();
    ApplySettingsPage();
    AddActivity(L"imported the settings from " + Name(path));
}

void MainWindow::ResetApp() {
    if (JobRunning()) {
        m_error = L"a job is running: wait for it, or cancel it, before resetting this app";
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    if (m_server.answering) {
        m_error = L"the engine is serving: stop it before resetting this app";
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    if (!ConfirmAction(m_hwnd, L"Reset this app",
                       L"This removes the settings, the remembered sign-in and the account on this "
                       L"PC, then starts again at the sign-in card.\n\nModels in your library "
                       L"folders are not touched, and the engine log is kept.",
                       L"Reset this app", true))
        return;
    std::wstring failed;
    ResetAppData(AppDataDir(), &failed);
    if (!failed.empty()) {
        ShowError(m_hwnd, L"Reset this app", L"These files could not be removed:\n" + failed);
        return;
    }
    // Closing the window would save the settings it is holding - the one thing a reset must
    // not leave behind - so the close below skips that and the next launch is first run.
    m_resetting = true;
    g_set = Settings();
    g_set.Load();
    SignOut();
}

void MainWindow::ApplySettingsPage() {
    m_python->SetText(g_set.python);
    m_colibriRoot->SetText(g_set.colibriRoot);
    m_defaultPort->SetText(std::to_wstring(g_set.port));
    m_port->SetText(std::to_wstring(g_set.port));
    m_gpu->SetOn(g_set.useGpu);
    m_idleLock->SetOn(g_set.idleLock);
    if (m_agentFolder) m_agentFolder->SetText(g_set.agentFolder);
    if (m_agentKey) m_agentKey->SetText(g_set.agentKey);
    UpdateSaveButton();
    RefreshModels();   // the library rows and the model picker come from the roots
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

// The fields carry the settings a toggle does not: the launcher, the colibri folder and the
// port. Typing in one leaves them pending until they are kept here.
bool MainWindow::SettingsPending() const {
    if (!m_python) return false;
    const std::wstring python = Trim(m_python->GetText());
    if ((python.empty() ? std::wstring(L"python") : python) != g_set.python) return true;
    if (Trim(m_colibriRoot->GetText()) != g_set.colibriRoot) return true;
    // A port that cannot be stored is still something the person typed, so it counts as
    // pending: Save is where the sentence explaining why appears.
    return _wtoi(m_defaultPort->GetText().c_str()) != g_set.port;
}

void MainWindow::UpdateSaveButton() {
    if (m_settingsButtons.empty()) return;
    const bool pending = SettingsPending();
    m_settingsButtons[0]->SetKind(pending ? Button::Accent : Button::Standard);
    m_settingsButtons[0]->SetText(pending ? L"Save changes" : L"Save");
}

// Reads the three fields into g_set and normalises the fields to what was kept, so the page
// and the file can never disagree - an unusable port leaves the stored one in the field
// instead of sitting there looking saved.
void MainWindow::CaptureSettingsFields() {
    g_set.python = Trim(m_python->GetText());
    if (g_set.python.empty()) g_set.python = L"python";
    g_set.colibriRoot = Trim(m_colibriRoot->GetText());
    const int port = _wtoi(m_defaultPort->GetText().c_str());
    if (port > 0 && port < 65536) {
        g_set.port = port;
    } else {
        m_error = L"the port must be between 1 and 65535: kept " + std::to_wstring(g_set.port);
    }
    m_python->SetText(g_set.python);
    m_colibriRoot->SetText(g_set.colibriRoot);
    m_defaultPort->SetText(std::to_wstring(g_set.port));
    UpdateSaveButton();
}

void MainWindow::SaveSettings() {
    CaptureSettingsFields();
    g_set.Save();
    m_port->SetText(std::to_wstring(g_set.port));
    AddActivity(L"settings saved");
    RefreshModels();
}

// ---------------------------------------------------------------- messages
LRESULT MainWindow::OnMessage(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        // Every click and key postpones the idle lock. The child controls cannot be
        // seen from here, so they report theirs through WM_KOPAC_INPUT (ui.cpp).
        case WM_MOUSEMOVE:
        case WM_MOUSEWHEEL:
            TouchInput();
            break;
        case WM_LBUTTONDOWN:
            TouchInput();
            // Clicking the locked card (not its two controls) still puts the caret in
            // the password field, so the person can simply start typing.
            if (m_locked) {
                SetFocus(m_lockPassword->hWnd);
                return 0;
            }
            break;
        case WM_KEYDOWN:
            TouchInput();
            if (m_locked) {
                // Focus can sit on the window itself, e.g. after restoring a minimised
                // window: hand this key to the field and keep it there.
                SetFocus(m_lockPassword->hWnd);
                PostMessageW(m_lockPassword->hWnd, WM_KEYDOWN, wp, lp);
                return 0;
            }
            // Focus starts on the window, not on a control (and comes back here after
            // a page switch), so the window itself has to start the tab order: without
            // this, Tab did nothing until a control had been clicked, which left the
            // console unusable without a mouse.
            if (wp == VK_TAB) {
                FocusNext((GetKeyState(VK_SHIFT) < 0) ? -1 : 1);
                return 0;
            }
            if (wp == VK_F5) {
                RefreshEverything();
                return 0;
            }
            break;
        case WM_KOPAC_INPUT:
            TouchInput();
            return 0;
        case WM_KOPAC_ENTER:
            if (m_locked) {
                TryUnlock();
                return 0;
            }
            break;
        case WM_SETTINGCHANGE:
            // Settings > Personalization > Colors moved between light and dark; the
            // palette is one struct, so the console follows it without a restart.
            if (lp && wcscmp((const wchar_t*)lp, L"ImmersiveColorSet") == 0 && FollowSystemTheme(m_hwnd)) {
                RedrawWindow(m_hwnd, nullptr, nullptr,
                             RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
            }
            return 0;
        case WM_PAINT:
            Paint();
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_SIZE:
            Layout();
            // A lock that happened while minimised must meet the person with the
            // caret already in the password field.
            if (m_locked && wp != SIZE_MINIMIZED && m_lockPassword)
                SetFocus(m_lockPassword->hWnd);
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        case WM_GETMINMAXINFO: {
            auto* mmi = (MINMAXINFO*)lp;
            int w = 0, h = 0;
            MinWindowSize(m_hwnd, w, h);
            mmi->ptMinTrackSize.x = w;
            mmi->ptMinTrackSize.y = h;
            return 0;
        }
        case WM_DPICHANGED: {
            // Per-monitor v2: the window can be dragged to a monitor with another scale.
            // The suggested rectangle is the one the OS sized for that monitor; the
            // console then takes the smallest size the design needs at the new scale.
            SetScaleFromWindow(m_hwnd);
            LoadIcons();
            auto* rect = (RECT*)lp;
            SetWindowPos(m_hwnd, nullptr, rect->left, rect->top, rect->right - rect->left,
                         rect->bottom - rect->top, SWP_NOZORDER | SWP_NOACTIVATE);
            FitWindowToScale(m_hwnd, kDesignW, kDesignH);
            Layout();
            RedrawWindow(m_hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
            return 0;
        }
        case WM_TIMER:
            if (wp == 1) {
                MaybeLockForIdle();
                ++m_ticks;
                if (!JobRunning()) {
                    if (m_ticks % 2 == 0) RefreshServerState();   // /health, off the UI thread
                    if (m_ticks % 30 == 0) RefreshModels();       // models added outside the console
                }
                if (m_page == PageServer && m_server.answering && m_ticks % 5 == 0) RefreshLog();
                UpdateJobStrip();
                // A strip that appeared or went away moves the lists above it; while the
                // same rows are in flight only their text and bars change.
                if ((JobRunning() || m_downloads->Any()) != m_jobStrip) {
                    Layout();
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                }
            }
            return 0;
        case WM_KOPAC_JOB:
            RefreshModels();
            {
                std::wstring text;
                bool ok = true;
                {
                    std::lock_guard<std::mutex> lock(g_job.mu);
                    text = g_job.message;
                    ok = g_job.ok;
                }
                if (!text.empty()) AddActivity((ok ? L"" : L"failed: ") + text);
                if (!ok) m_error = text;
            }
            {
                std::wstring doc;
                {
                    std::lock_guard<std::mutex> lock(m_work->mu);
                    doc.swap(m_work->doctorText);
                }
                if (!doc.empty()) m_doctorLog->SetText(doc);
            }
            {
                std::wstring trashed, original, restored;
                {
                    std::lock_guard<std::mutex> lock(m_work->mu);
                    trashed.swap(m_work->trashPath);
                    original.swap(m_work->trashOriginal);
                    restored.swap(m_work->restoredOriginal);
                }
                if (!trashed.empty() && !original.empty()) {
                    m_trashPath = trashed;
                    m_trashFrom = original;
                }
                if (!restored.empty() && restored == m_trashFrom) {
                    m_trashPath.clear();
                    m_trashFrom.clear();
                }
            }
            {
                // a check ran: a model that disagrees with its manifest gets the Repair
                // button, and one that agrees takes it away again
                bool finished = false, failed = false;
                std::wstring checked;
                {
                    std::lock_guard<std::mutex> lock(m_work->mu);
                    if (m_work->checkFinished) {
                        finished = true;
                        failed = m_work->checkFailed;
                        checked.swap(m_work->checkPath);
                        m_work->checkFinished = false;
                        m_work->checkPath.clear();
                    }
                }
                if (finished) {
                    m_repairPath = failed ? checked : L"";
                    m_repairId = failed ? CatalogIdForFolder(Name(checked), m_catalog) : L"";
                    if (failed && m_repairId.empty())
                        m_error += L"  -  no catalog entry matches, so Repair cannot fetch it again";
                }
            }
            if (m_page == PageServer) RefreshLog();
            if (m_page == PageCatalog) LoadCatalogAsync();
            StartNextQueued();
            Layout();
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        case WM_KOPAC_DOWNLOAD: {
            // One download reached its end, or a slot freed and the next one started: say
            // what finished, once, and let those rows go while the others keep their place.
            for (const auto& d : m_downloads->TakeFinished()) {
                std::wstring line;
                bool ok = true;
                {
                    std::lock_guard<std::mutex> lock(d->job.mu);
                    line = d->job.message;
                    ok = d->job.ok;
                }
                if (ok) {
                    AddActivity(d->title + L"  " + std::wstring(1, L'\u00b7') + L"  " + line);
                } else {
                    m_error = d->title + L": " + line;
                    AddActivity(L"failed: " + d->title + L"  " + line);
                }
            }
            RefreshModels();
            Layout();
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }
        case WM_KOPAC_SUBTURN:
            FinishSubTurn();
            return 0;
        case WM_KOPAC_CATALOG: {
            std::wstring error;
            {
                std::lock_guard<std::mutex> lock(m_work->mu);
                m_catalog = std::move(m_work->catalog);
                m_work->catalog = {};
                error = m_work->catalogError;
                m_work->catalogError.clear();
            }
            m_work->catalogBusy = false;
            if (!error.empty()) m_error = error;
            ApplyCatalogRows();
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }
        case WM_KOPAC_REFRESHED:
            ApplyRefresh();
            // A refresh asked for while another was in flight is dropped (one worker at a
            // time); on the Agents page that would leave the agent list saying it is still
            // looking, so ask once more. `m_agentsScanned` stops it once an answer arrives.
            if (m_page == PageAgents && !m_agentsScanned) RefreshAllAsync(true, true);
            return 0;
        case WM_KOPAC_TAB:
            FocusNext(wp ? -1 : 1);
            return 0;
        case WM_KOPAC_ESCAPE:
            if (m_locked) {
                m_lockError.clear();
                InvalidateRect(m_hwnd, nullptr, FALSE);
                return 0;
            }
            if (JobRunning() || !m_queue.Empty()) {
                CancelJobs();
            } else if (!m_error.empty()) {
                m_error.clear();
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_KOPAC_REFRESHKEY:
            if (m_locked) return 0;
            RefreshEverything();
            return 0;
        case WM_CLOSE:
            if (JobRunning()) {
                // Signing out is not quitting: nobody is asked whether to abandon a
                // refresh, it is simply cancelled.
                if (!m_signedOut &&
                    !ConfirmAction(m_hwnd, L"Quit",
                                   L"An operation is still running.\nCancel it and quit?", L"Quit",
                                   true))
                    return 0;
                m_queue.Clear();
                RequestCancelJob();
                for (int i = 0; i < 60 && JobRunning(); ++i) Sleep(50);   // give it up to 3 s
            }
            if (!m_resetting) {
                // Closing on Settings keeps what was typed there, the same way leaving the
                // page does. A reset skips it: that close must not write settings back.
                if (m_page == PageSettings && m_python) CaptureSettingsFields();
                SavePlacement();
                g_set.Save();
            }
            // workers stop reporting and nothing is posted at a window that is going away
            m_work->closing = true;
            m_work->hwnd = nullptr;
            if (m_subTurn) m_subTurn->closing = true;   // a turn in flight has no one to tell
            DestroyWindow(m_hwnd);
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        default:
            break;
    }
    return DefWindowProcW(m_hwnd, msg, wp, lp);
}

// ---------------------------------------------------------------- painting
void MainWindow::Paint() {
    RECT cr{};
    GetClientRect(m_hwnd, &cr);
    int w = cr.right, h = cr.bottom;

    PAINTSTRUCT realPs{};
    HDC hdc = BeginPaint(m_hwnd, &realPs);
    HDC mem = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
    HGDIOBJ old = SelectObject(mem, bmp);
    {
        Gdiplus::Graphics g(mem);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);
        Gdiplus::SolidBrush bg(c.Canvas);
        g.FillRectangle(&bg, 0, 0, w, h);

        if (m_locked) {
            PaintLock(g, w, h);
        } else {
        PaintSidebar(g, h);
        PaintHeader(g, w);
        switch (m_page) {
            case PageDashboard: PaintDashboard(g, w, h); break;
            case PageModels: PaintModels(g, w, h); break;
            case PageCatalog: PaintCatalog(g, w, h); break;
            case PageServer: PaintServer(g, w); break;
            case PageAgents: PaintAgents(g, w, h); break;
            case PageSettings: PaintSettings(g, w, h); break;
            default: break;
        }
        // job strip / error line
        int x = S(kSidebar) + S(kMargin);
        int cw = w - x - S(kMargin);
        int stripY = h - S(kBottom) + S(6);
        // The progress strip draws its own message in this band, so the activity line
        // must stay out of it until the job is over: two lines on one baseline read as
        // a clipped sentence (the last thing a job says used to be half hidden).
        const bool strip = JobRunning() || m_jobStrip;
        // The update link owns the right end of this band, so text stops before it.
        int reserve = 0;
        if (!m_locked) {
            reserve = S(216) + S(16);
            if (!m_trashPath.empty()) reserve += S(112) + S(12);
        }
        const int noteW = cw - reserve;
        if (!m_error.empty() && !strip) {
            DTC(g, Fit(g, m_error, S(12), (float)noteW), S(12),
                Gdiplus::RectF((float)x, (float)stripY, (float)noteW, (float)S(28)), c.Danger, false, false);
        } else if (!m_activity.empty() && !strip) {
            DTC(g, Fit(g, m_activity.front(), S(12), (float)noteW), S(12),
                Gdiplus::RectF((float)x, (float)stripY, (float)noteW, (float)S(28)), c.TextMuted, false, false);
        }
        }   // !m_locked
    }
    BitBlt(hdc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
    EndPaint(m_hwnd, &realPs);
}

// ---------------------------------------------------------------- idle lock
void MainWindow::TouchInput() {
    // One write a second is plenty: the timer above only needs whole seconds.
    const ULONGLONG now = GetTickCount64();
    if (now - m_lastInput >= 1000) m_lastInput = now;
}

void MainWindow::MaybeLockForIdle() {
    // A provider account has no password here to ask for, so it is not locked out.
    if (m_locked || m_modal || m_account.name.empty() || m_account.kind != AccountKind::Local) return;
    const int limit = IdleLockSeconds();
    if (limit <= 0) return;
    const ULONGLONG idle = (GetTickCount64() - m_lastInput) / 1000;
    // Minimised counts as away, but a window that opens minimised must not lock the
    // sign-in that just happened.
    if (IsIconic(m_hwnd) && idle >= 2) {
        LockConsole();
    } else if (idle >= (ULONGLONG)limit) {
        LockConsole();
    }
}

void MainWindow::LockConsole() {
    if (m_locked || !m_lockPassword) return;
    m_locked = true;
    m_lockError.clear();
    m_lockPassword->SetText(L"");
    m_lockPassword->invalid = false;

    m_lockHidden.clear();
    std::vector<HWND> children;
    EnumChildWindows(m_hwnd, CollectChildWindow, (LPARAM)&children);
    for (HWND child : children) {
        if (child == m_lockPassword->hWnd || child == m_lockUnlock->hWnd) continue;
        if (IsWindowVisible(child)) {
            ShowWindow(child, SW_HIDE);
            m_lockHidden.push_back(child);
        }
    }
    m_lockPassword->Show(true);
    m_lockUnlock->Show(true);
    Layout();
    InvalidateRect(m_hwnd, nullptr, FALSE);
    SetFocus(m_lockPassword->hWnd);
    SetWindowTextW(m_hwnd, L"KOPAC colibry  ·  locked");
}

void MainWindow::UnlockConsole() {
    if (!m_locked) return;
    m_locked = false;
    m_lockError.clear();
    m_lockPassword->SetText(L"");
    m_lockPassword->invalid = false;
    m_lockPassword->Show(false);
    m_lockUnlock->Show(false);
    for (HWND child : m_lockHidden)
        if (IsWindow(child)) ShowWindow(child, SW_SHOW);
    m_lockHidden.clear();
    ShowPageControls();   // page-specific visibility wins over the blanket restore
    m_lastInput = GetTickCount64();
    InvalidateRect(m_hwnd, nullptr, FALSE);
    SetWindowTextW(m_hwnd, L"KOPAC colibry  ·  model console");
}

void MainWindow::TryUnlock() {
    if (!m_locked || !m_lockPassword) return;
    Account account;
    int retry = 0;
    const AuthStatus status =
        AuthSignInLocal(m_account.name, m_lockPassword->GetText(), account, &retry);
    if (status == AuthStatus::Ok) {
        UnlockConsole();
        return;
    }
    if (status == AuthStatus::TooManyAttempts && retry > 0) {
        m_lockError = L"Too many attempts. Try again in " + std::to_wstring(retry) + L" s.";
    } else if (status == AuthStatus::BadCredentials) {
        m_lockError = L"That password is not right.";
    } else {
        m_lockError = AuthStatusMessage(status);
    }
    m_lockPassword->invalid = true;
    InvalidateRect(m_hwnd, nullptr, FALSE);
    SetFocus(m_lockPassword->hWnd);
}

void MainWindow::PaintLock(Gdiplus::Graphics& g, int w, int h) {
    Gdiplus::SolidBrush bg(c.Canvas);
    g.FillRectangle(&bg, 0, 0, w, h);

    const LockRows l = LockCard(w, h);
    const RECT card = R(l.x, l.y, l.w, l.h);
    RR(g, RF(card), SF(14), c.Card, c.Stroke, 1.f);

    const RECT badge = R(l.x + S(24), l.y + S(24), S(30), S(30));
    RR(g, RF(badge), SF(8), c.Accent);
    DTC(g, L"K", S(17), RF(badge), c.OnAccent, true, true);
    DT(g, L"Console locked", S(16), Gdiplus::PointF((float)(l.x + S(64)), (float)(l.y + S(22))),
       c.TextPrimary, true);
    DT(g, Fit(g, m_account.name, S(10), (float)(l.w - S(88))), S(10),
       Gdiplus::PointF((float)(l.x + S(65)), (float)(l.y + S(46))), c.TextMuted);
    Ln(g, (float)(l.x + S(24)), (float)(l.y + S(78)), (float)(l.x + l.w - S(24)),
       (float)(l.y + S(78)), c.Divider, 1.f);
    DT(g, L"Enter your password to pick up where you left off.", S(11),
       Gdiplus::PointF((float)(l.x + S(24)), (float)(l.y + S(90))), c.TextSecondary);
    DT(g, L"PASSWORD", S(10), Gdiplus::PointF((float)(l.x + S(24)), (float)(l.y + S(126))),
       c.TextMuted, true);

    if (!m_lockError.empty()) {
        DTC(g, Fit(g, m_lockError, S(11), (float)(l.w - S(48))), S(11),
            Gdiplus::RectF((float)(l.x + S(24)), (float)(l.y + S(190)), (float)(l.w - S(48)), SF(18)),
            c.Danger, false, false);
    } else if (JobRunning()) {
        DT(g, L"A running job keeps going while the console is locked.", S(10),
           Gdiplus::PointF((float)(l.x + S(24)), (float)(l.y + S(192))), c.TextMuted);
    }
    DT(g, L"Locks after " + IdlePhrase() + L" idle, and when minimised.", S(9),
       Gdiplus::PointF((float)(l.x + S(24)), (float)(l.y + l.h - S(24))), c.TextMuted);
}

void MainWindow::PaintSidebar(Gdiplus::Graphics& g, int h) {
    Gdiplus::SolidBrush side(c.Sidebar);
    g.FillRectangle(&side, 0, 0, S(kSidebar), h);
    Ln(g, (float)S(kSidebar), 0, (float)S(kSidebar), (float)h, c.Stroke, 1.f);

    // Brand lockup: the K mark in the Sky accent, then the product name.
    Gdiplus::RectF badge(SF(16), SF(14), SF(32), SF(32));
    RR(g, badge, SF(8), c.Accent);
    DTC(g, L"K", S(20), badge, c.OnAccent, true, true);
    DT(g, L"colibry", S(20), Gdiplus::PointF(SF(56), SF(16)), c.TextPrimary, true);
    DT(g, L"KOPAC console", S(10), Gdiplus::PointF(SF(58), SF(40)), c.TextMuted);
    Ln(g, SF(16), SF(78), (float)(S(kSidebar) - S(16)), SF(78), c.Divider, 1.f);

    float y = (float)(h - S(78));
    if (!m_account.name.empty()) {
        DT(g, Fit(g, m_account.name, S(10), (float)(S(kSidebar) - S(36))), S(10),
           Gdiplus::PointF(SF(18), y - SF(30)),
           m_account.kind == AccountKind::Local ? c.TextSecondary : c.Accent);
        DT(g, m_account.kind == AccountKind::Google        ? L"Google account"
               : m_account.kind == AccountKind::Microsoft ? L"Microsoft account"
                                                          : L"local account on this PC",
           S(9), Gdiplus::PointF(SF(18), y - SF(17)), c.TextMuted);
    }
    std::wstring engine = m_server.answering ? L"engine on :" + std::to_wstring(g_set.port) : L"engine stopped";
    Dot(g, SF(18), y + SF(20), m_server.answering ? c.Success : c.TextMuted);
    DT(g, engine, S(10), Gdiplus::PointF(SF(30), y + SF(17)), c.TextMuted);
}

void MainWindow::PaintHeader(Gdiplus::Graphics& g, int w) {
    static const wchar_t* titles[PageCount] = {L"Dashboard", L"Models", L"Catalog", L"Server", L"Agents",
                                               L"Settings"};
    static const wchar_t* subs[PageCount] = {
        L"the engine, the library and this machine at a glance",
        L"download, add, move, delete and choose the model colibri serves",
        L"what colibri can install here, with the RAM and the speed for this machine",
        L"start, stop and switch the gateway, and read its log",
        L"a coding agent in its own window, pointed at colibri",
        L"folders, the launcher and colibri's own checks",
    };
    int pillW = S(228);
    RECT pill = R(w - S(kMargin) - S(88) - S(10) - pillW, S(22), pillW, S(26));

    // the title block ends where the status pill begins, whatever the window width
    float textX = (float)S(kSidebar) + SF(kMargin);
    float textW = (float)pill.left - textX - SF(16);
    DT(g, Fit(g, titles[m_page], S(19), textW, true), S(19), Gdiplus::PointF(textX, SF(18)), c.TextPrimary,
       true);
    std::wstring sub = subs[m_page];
    if (m_page == PageAgents) {
        int ready = 0;
        for (const auto& a : m_agents)
            if (a.wired) ++ready;
        sub += AgentNote(m_agentsScanned, ready, (int)m_agents.size(), m_server.answering, g_set.port);
    }
    DT(g, Fit(g, sub, S(11), textW), S(11), Gdiplus::PointF(textX, SF(46)), c.TextMuted);
    std::wstring text = m_server.answering ? L"running on 127.0.0.1:" + std::to_wstring(g_set.port) : L"engine stopped";
    StatusPill(g, pill, m_server.answering, text);
}

void MainWindow::PaintDashboard(Gdiplus::Graphics& g, int w, int h) {
    int x = S(kSidebar) + S(kMargin);
    int cw = w - x - S(kMargin);
    int cardW = (cw - S(kGap) * 3) / 4;
    int statH = S(kStat);
    int y0 = S(kHeader);
    int quickTop = y0 + statH + S(kGap);

    std::wstring modelName = m_server.modelPath.empty() ? L"—" : Name(m_server.modelPath);
    unsigned long long libBytes = 0;
    for (const auto& m : m_models) libBytes += m.bytes;

    struct Stat {
        const wchar_t* label;
        std::wstring value;
        std::wstring sub;
        Gdiplus::Color color;
    } stats[4] = {
        {L"ENGINE", m_server.answering ? L"Running" : L"Stopped",
         m_server.answering ? L"127.0.0.1:" + std::to_wstring(g_set.port) : L"not serving",
         m_server.answering ? c.Success : c.TextSecondary},
        {L"ACTIVE MODEL", modelName, m_server.modelPath.empty() ? L"start one to chat" : ModelFamily(m_server.modelPath),
         c.TextPrimary},
        {L"LIBRARY", std::to_wstring(m_models.size()) + (m_models.size() == 1 ? L" model" : L" models"),
         HumanBytes(libBytes) + L" on disk", c.TextPrimary},
        {L"DISK", HumanBytes(DiskFree(g_set.PrimaryRoot())), L"free on " + DriveOf(g_set.PrimaryRoot()),
         c.TextPrimary},
    };
    for (int i = 0; i < 4; ++i) {
        RECT r = R(x + i * (cardW + S(kGap)), y0, cardW, statH);
        CardFrame(g, r, stats[i].label);
        DT(g, Fit(g, stats[i].value, S(19), (float)cardW - SF(32), true), S(19),
           Gdiplus::PointF((float)r.left + SF(16), (float)r.top + SF(36)), stats[i].color, true);
        DT(g, Fit(g, stats[i].sub, S(11), (float)cardW - SF(32)), S(11),
           Gdiplus::PointF((float)r.left + SF(16), (float)r.top + SF(64)), c.TextMuted);
    }

    RECT quick = R(x, quickTop, cw, S(112));
    CardFrame(g, quick, L"QUICK ACTIONS");
    DT(g, m_server.answering ? L"The engine is up: chat, switch the model, or stop it."
                             : L"Pick a model in Models (or download one), then start the engine.",
       S(11), Gdiplus::PointF((float)quick.left + SF(16), (float)quick.top + SF(84)), c.TextMuted);

    int actTop = quickTop + S(112) + S(kGap);
    RECT act = R(x, actTop, cw, std::max(S(80), h - actTop - S(kBottom)));
    CardFrame(g, act, L"ACTIVITY");
    float lineY = (float)act.top + SF(36);
    if (m_activity.empty())
        DT(g, L"Nothing yet.", S(12), Gdiplus::PointF((float)act.left + SF(16), lineY), c.TextMuted);
    for (size_t i = 0; i < m_activity.size(); ++i) {
        if (lineY + SF(18) > (float)act.bottom - SF(6)) break;
        DT(g, Fit(g, m_activity[i], S(12), (float)cw - SF(32)), S(12),
           Gdiplus::PointF((float)act.left + SF(16), lineY), i == 0 ? c.TextSecondary : c.TextMuted);
        lineY += SF(19);
    }
}

void MainWindow::PaintModels(Gdiplus::Graphics& g, int w, int h) {
    int x = S(kSidebar) + S(kMargin);
    int cw = w - x - S(kMargin);
    // A running job explains itself in this band; the list's footnotes are not it.
    if (m_jobStrip) return;
    std::wstring note = L"Library: ";
    for (size_t i = 0; i < g_set.roots.size(); ++i) note += (i ? L"  ·  " : L"") + g_set.roots[i];
    DT(g, Fit(g, note, S(11), (float)cw), S(11),
       Gdiplus::PointF((float)x, (float)(h - S(kBottom) - S(38))), c.TextMuted);

    ModelInfo* m = SelectedModel();
    if (m) {
        std::wstring detail = m->path + L"   ·   " + HumanBytes(m->bytes);
        if (m->bytes > 0 && (m_hw.ramTotal > 0 || !m_hw.gpus.empty())) {
            const Placement place = PlanResidency(m->bytes, m_hw, DiskFree(m->path));
            detail += L"   ·   " + ResidencyLabel(place.where) + L": " + place.reason;
        }
        if (!m->complete) detail += L"   ·   incomplete: colibri may refuse it";
        DTC(g, Fit(g, detail, S(11), (float)cw), S(11),
            Gdiplus::RectF((float)x, (float)(h - S(kBottom) - S(18)), (float)cw, (float)S(16)), c.TextSecondary,
            false, false);
    }
}

void MainWindow::PaintCatalog(Gdiplus::Graphics& g, int w, int h) {
    int x = S(kSidebar) + S(kMargin);
    int cw = w - x - S(kMargin);
    if (m_jobStrip) return;
    const int destY = S(kHeader) + S(42);
    DT(g, L"DOWNLOAD TO", S(10), Gdiplus::PointF((float)x, (float)destY), c.TextMuted, true);
    const std::wstring folder = m_downloadDir ? Trim(m_downloadDir->GetText()) : g_set.DownloadDir();
    std::wstring note = m_work->catalogBusy
                            ? L"Reading the catalog..."
                            : (folder.empty() ? std::wstring(L"No download folder chosen: press Where…")
                                              : HumanBytes(DiskFree(folder)) + L" free on " + DriveOf(folder));
    DT(g, Fit(g, note, S(11), (float)cw), S(11),
       Gdiplus::PointF((float)x, (float)(h - S(kBottom) - S(38))), c.TextMuted);
    CatalogEntry* e = SelectedCatalog();
    if (e) {
        std::wstring detail = e->runs + L"   ·   " + e->reason;
        if (!e->where.empty()) detail += L"   ·   " + e->where;
        DTC(g, Fit(g, detail, S(11), (float)cw), S(11),
            Gdiplus::RectF((float)x, (float)(h - S(kBottom) - S(18)), (float)cw, (float)S(16)), c.TextSecondary,
            false, false);
    }
}

void MainWindow::PaintServer(Gdiplus::Graphics& g, int w) {
    int x = S(kSidebar) + S(kMargin);
    int cw = w - x - S(kMargin);
    int y0 = S(kHeader);

    // Every gateway on the ports this page watches, with the component each model runs
    // from: one model per engine, and several engines side by side on different hardware.
    std::wstring status;
    if (m_served.empty()) {
        status = L"Stopped. Choose a model, then Start.";
    } else {
        std::vector<unsigned long long> sizes;
        for (const auto& served : m_served) sizes.push_back(ModelBytes(served.modelPath));
        const std::vector<Placement> places = PlanAll(sizes, m_hw, DiskFree(g_set.PrimaryRoot()));
        status = m_served.size() == 1 ? L"Serving " : L"Serving " + std::to_wstring(m_served.size()) + L" models: ";
        for (size_t i = 0; i < m_served.size() && i < places.size(); ++i) {
            if (i) status += L"   ·   ";
            status += Name(m_served[i].modelPath) + L" on :" + std::to_wstring(m_served[i].port) + L" (" +
                      ResidencyLabel(places[i].where) + L")";
        }
        status += L"   ·   OpenAI base URL http://127.0.0.1:" + std::to_wstring(m_server.port) + L"/v1";
    }
    DTC(g, Fit(g, status, S(12), (float)cw), S(12), Gdiplus::RectF((float)x, (float)y0 + SF(44), (float)cw, SF(20)),
        m_server.answering ? c.Success : c.TextSecondary, false, false);
    // the filter and Copy own this line, so the label sits above the log's right edge
    DT(g, L"ENGINE LOG", S(11), Gdiplus::PointF((float)(x + cw - S(84)), (float)y0 + SF(70)), c.TextMuted,
       true);
}

void MainWindow::PaintAgents(Gdiplus::Graphics& g, int w, int h) {
    int x = S(kSidebar) + S(kMargin);
    int cw = w - x - S(kMargin);
    int y0 = S(kHeader);
    int ready = 0;
    for (const auto& a : m_agents)
        if (a.wired) ++ready;
    // What the reference shows in its card header ("N agenti pronti") is the page subtitle
    // here, so the two fields at the bottom keep their own line and nothing is painted over
    // a field. `ready` stays for the header.
    DT(g, L"API KEY  ·  optional, the key the agent presents to colibri", S(11),
       Gdiplus::PointF((float)x, (float)(h - S(kBottom) - S(116))), c.TextMuted, true);
    // The two columns' captions. The sub-agent one carries the count, the way the reference's
    // page keeps its own header on the card.
    const int agentHalf = (cw - S(kGap)) / 2;
    const int subX = x + agentHalf + S(kGap);
    DT(g, L"CLI AGENTS  ·  what this machine already has", S(10), Gdiplus::PointF((float)x, (float)(y0 + S(2))),
       c.TextMuted, true);
    DT(g, L"SUB-AGENTS  ·  " + std::to_wstring(m_subAgents.size()) + L" created", S(10),
       Gdiplus::PointF((float)subX, (float)(y0 + S(2))), c.TextMuted, true);
    // The selected sub-agent's plan, then its turns, then the field and the buttons that send.
    const AgentsColumn col =
        AgentsColumnLayout(x, y0, cw, h - S(kBottom) - S(78) - S(24) - S(8) - S(30), ScalePercent());
    PaintSubAgentDetails(g, col.details.Left, col.details.Top, col.details.Width, col.details.Height);
    std::wstring caption = L"TRANSCRIPT";
    const SubAgent* agent = SelectedSubAgent();
    if (agent) {
        caption += L"  \u00b7  " + SubAgentTurnCount(agent->turns);
        if (!agent->state.empty()) caption += L"  \u00b7  " + agent->state;
    }
    DT(g, caption, S(10), Gdiplus::PointF((float)col.subX, (float)col.logCaptionY), c.TextMuted, true);
    (void)ready;
}

void MainWindow::PaintSettings(Gdiplus::Graphics& g, int w, int h) {
    int x = S(kSidebar) + S(kMargin);
    int cw = w - x - S(kMargin);
    const int accountTop = S(kHeader);
    RECT account = R(x, accountTop, cw, S(78));
    CardFrame(g, account, L"ACCOUNT");
    DT(g, Fit(g, m_account.name, S(13), (float)cw - SF(578)), S(13),
       Gdiplus::PointF((float)x + SF(16), (float)accountTop + SF(26)), c.TextPrimary);
    DT(g, Fit(g, m_account.kind == AccountKind::Google        ? L"Google account · kept on this PC"
                  : m_account.kind == AccountKind::Microsoft ? L"Microsoft account · kept on this PC"
                                                             : L"local account · password hash on this PC",
              S(10), (float)cw - SF(578)),
       S(10), Gdiplus::PointF((float)x + SF(16), (float)accountTop + SF(48)), c.TextMuted);

    int pathsY = accountTop + S(96);
    int half = (cw - S(kGap)) / 2;

    RECT paths = R(x, pathsY, half, S(240));
    CardFrame(g, paths, L"LAUNCHER");
    Label(g, x + S(16), pathsY + S(34), L"PYTHON");
    Label(g, x + S(16), pathsY + S(86), L"COLIBRI FOLDER");
    Label(g, x + S(16), pathsY + S(140), L"DEFAULT PORT");

    RECT library = R(x + half + S(kGap), pathsY, half, S(240));
    CardFrame(g, library, L"LIBRARY FOLDERS");
    DT(g, L"Models in these folders, and wherever a model is downloaded to.", S(11),
       Gdiplus::PointF((float)library.left + SF(16), (float)library.top + SF(168)), c.TextMuted);

    // the same band Layout reserves: the strip pushes this card up with the controls
    int doctorY = pathsY + S(254);
    int doctorH = std::max(S(90), h - doctorY - S(kBottom) - StripBand());
    RECT doctor = R(x, doctorY, cw, doctorH);
    CardFrame(g, doctor, L"DOCTOR");
}

}  // namespace kopac
