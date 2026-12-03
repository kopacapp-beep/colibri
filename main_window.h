// main_window.h - the KOPAC colibri console window: navigation, pages, jobs.
#pragma once

#include <windows.h>

#include <atomic>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "auth.h"
#include "subagent.h"
#include "colibri.h"
#include "placement.h"
#include "core.h"
#include "library.h"
#include "ui.h"

namespace kopac {

enum Page { PageDashboard = 0, PageModels, PageCatalog, PageServer, PageAgents, PageSettings, PageCount };

class MainWindow {
public:
    explicit MainWindow(HINSTANCE instance);
    ~MainWindow();

    bool Create(int show);
    HWND Handle() const { return m_hwnd; }

    /// The signed-in account, shown in the sidebar. Set before Create().
    void SetAccount(const Account& account) { m_account = account; }

    /// True when the window closed because the person signed out, so the caller
    /// should show the sign-in window again instead of exiting.
    bool SignedOut() const { return m_signedOut; }

    LRESULT OnMessage(UINT msg, WPARAM wp, LPARAM lp);
    static LRESULT CALLBACK Proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

private:
    HINSTANCE m_instance = nullptr;
    HWND m_hwnd = nullptr;
    Page m_page = PageDashboard;
    Account m_account;
    bool m_signedOut = false;
    bool m_resetting = false;   // a reset must not write the settings back on the way out
    std::vector<std::unique_ptr<Button>> m_accountButtons;

    std::vector<std::unique_ptr<NavItem>> m_nav;

    // header
    std::unique_ptr<Button> m_refresh;

    // footer: the version stamp and the update link
    std::unique_ptr<Button> m_updates;
    // a deleted model waits in <root>\.kopac-trash until this button brings it back
    std::unique_ptr<Button> m_undoDelete;
    std::wstring m_trashPath;    // where the folder is now
    std::wstring m_trashFrom;    // where it was
    // a check found a model that does not match its download manifest: this button
    // asks coli to fetch the missing bytes again, and only appears while that is true
    std::unique_ptr<Button> m_repair;
    std::wstring m_repairPath;
    std::wstring m_repairId;   // the catalog entry to ask for; empty when nothing matches

    // dashboard
    std::vector<std::unique_ptr<Button>> m_dashButtons;

    // models
    std::unique_ptr<ListView> m_modelList;
    std::vector<std::unique_ptr<Button>> m_modelButtons;

    // catalog
    std::unique_ptr<ListView> m_catalogList;
    std::unique_ptr<TextField> m_catalogFilter;
    std::unique_ptr<TextField> m_downloadDir;   // where new weights are downloaded
    std::vector<std::unique_ptr<Button>> m_catalogButtons;
    std::wstring m_catalogFilterText;
    std::vector<int> m_catalogShown;   // list row -> index in m_catalog (the filter hides rows)

    // server
    std::unique_ptr<ComboBox> m_serverModel;
    std::unique_ptr<TextField> m_port;
    std::unique_ptr<Toggle> m_gpu;
    std::vector<std::unique_ptr<Button>> m_serverButtons;
    std::unique_ptr<LogView> m_serverLog;
    std::unique_ptr<TextField> m_logFilter;   // narrows the log to the lines that match
    std::unique_ptr<Button> m_logCopy;
    std::wstring m_logText;                   // the log itself, before the filter

    // agents
    std::unique_ptr<ListView> m_agentList;
    std::unique_ptr<TextField> m_agentFolder;
    std::unique_ptr<TextField> m_agentKey;
    // sub-agents: one sentence becomes a named worker on a model the engine serves
    std::unique_ptr<ListView> m_subList;
    std::unique_ptr<LogView> m_subLog;                   // the selected agent's turns
    std::unique_ptr<TextField> m_subPrompt;              // the task, or the message
    std::vector<std::unique_ptr<Button>> m_subButtons;       // New agent, Delete
    std::vector<std::unique_ptr<Button>> m_subTurnButtons;   // Assign task, Message, Stop
    std::vector<std::unique_ptr<Button>> m_agentButtons;

    // settings
    std::unique_ptr<TextField> m_python;
    std::unique_ptr<TextField> m_colibriRoot;
    std::unique_ptr<TextField> m_defaultPort;
    std::unique_ptr<Toggle> m_idleLock;   // Settings: lock the console when idle
    std::unique_ptr<ListView> m_rootsList;
    std::vector<std::unique_ptr<Button>> m_settingsButtons;
    std::unique_ptr<LogView> m_doctorLog;

    // job strip: the engine job on the first row, a download on each row after it, so
    // several downloads are several bars with a Cancel each instead of one that lies
    static constexpr int kJobRows = 3;
    std::unique_ptr<ProgressBar> m_progress;
    std::unique_ptr<Button> m_cancel;
    std::vector<std::unique_ptr<ProgressBar>> m_dlProgress;
    std::vector<std::unique_ptr<Button>> m_dlCancel;
    std::vector<std::wstring> m_dlRowId;      // the download each visible row shows
    std::vector<std::wstring> m_dlRowTitle;   // its name, for the activity line

    // idle lock: the console asks for the password again in place, over the page it
    // was showing, so no page, scroll position or job is lost.
    std::unique_ptr<TextField> m_lockPassword;
    std::unique_ptr<Button> m_lockUnlock;
    std::vector<HWND> m_lockHidden;   // controls this window hid, to put back on unlock
    bool m_locked = false;
    bool m_modal = false;   // an account dialog owns the message loop right now
    ULONGLONG m_lastAgentLaunch = 0;   // the reference refuses a second window within 2 s
    std::wstring m_lockError;
    ULONGLONG m_lastInput = 0;

    // data
    std::vector<ModelInfo> m_models;
    std::vector<CatalogEntry> m_catalog;
    std::vector<AgentInfo> m_agents;
    std::vector<SubAgent> m_subAgents;
    // false until the reference has answered once: the page says "looking" instead of
    // "none found" while the scan is still running
    bool m_agentsScanned = false;
    ServerState m_server;          // the gateway on the configured port: agents and sub-agents use it
    std::vector<ServedModel> m_served;   // every gateway on the ports beside it, one model each
    Hardware m_hw;                 // this machine, read with the last scan
    std::wstring m_doctorText;
    std::deque<std::wstring> m_activity;
    std::wstring m_error;
    int m_ticks = 0;
    bool m_jobStrip = false;
    JobQueue m_queue;   // engine requests that arrived while a job ran, started in order
    // Downloads do not go through m_queue: they run beside each other, up to
    // DownloadSet::kParallel at once, each with its own Job and Cancel.
    std::shared_ptr<DownloadSet> m_downloads = std::make_shared<DownloadSet>();
    std::wstring m_selectedModelPath;   // keeps the selection across a background rescan
    HICON m_iconBig = nullptr;
    HICON m_iconSmall = nullptr;

    // a probe and a library scan run off the UI thread; this carries the result back
    struct RefreshData {
        ServerState server;
        std::vector<ModelInfo> models;
        std::vector<AgentInfo> agents;
        bool modelsScanned = false;
        bool agentsScanned = false;
        Hardware hardware;
        bool hardwareDetected = false;
        std::vector<ServedModel> served;
    };
    // Workers report through this mailbox, never through the window itself: the window
    // can be destroyed while a probe or a catalog read is still in flight, so a worker
    // holds a shared_ptr to it and must not touch MainWindow at all.
    struct Work {
        std::mutex mu;
        RefreshData refresh;
        std::vector<CatalogEntry> catalog;
        std::wstring catalogError;
        std::wstring doctorText;
        std::wstring trashPath;         // a delete finished: where the folder went
        std::wstring trashOriginal;     // ...and where it came from
        std::wstring restoredOriginal;  // an undo finished: this one is back
        bool checkFinished = false;     // a check ran: `checkFailed` says what it found
        bool checkFailed = false;
        std::wstring checkPath;         // the folder that was checked
        Hardware hardware;              // the last reading of this machine...
        unsigned long long hardwareAt = 0;   // ...and when it was taken
        std::atomic<bool> refreshBusy{false};
        std::atomic<bool> catalogBusy{false};
        std::atomic<bool> closing{false};
        std::atomic<HWND> hwnd{nullptr};
    };
    std::shared_ptr<Work> m_work = std::make_shared<Work>();

    // One turn in flight. The worker holds this shared_ptr and never the window, so a turn
    // that comes back after the page (or the window) is gone finds nobody to tell.
    struct SubTurn {
        std::mutex mu;
        std::atomic<bool> closing{false};
        std::atomic<bool> done{false};      // set before the message is posted, read without `mu`
        bool ok = false;
        std::wstring agentId;
        std::wstring text;
        std::wstring error;
        std::vector<SubAgentTurn> added;   // what to append, not the conversation it came from
        int turns = 0;
        HWND hwnd = nullptr;
    };
    std::shared_ptr<SubTurn> m_subTurn;

    void BuildControls();
    void LoadIcons();   // at the current scale, again after a DPI change
    void Layout();
    void Paint();
    void SetPage(Page page);
    void ShowPageControls();

    void RefreshServerState();   // health only, asynchronous
    void RefreshModels();        // probe + library scan, asynchronous
    void RefreshAllAsync(bool modelsToo, bool agentsToo);
    void RefreshEverything();
    void ApplyRefresh();
    void ApplyModels();
    void ApplyAgents();
    void ApplySubAgents();
    void UpdateActions();   // enables the buttons the current page and selection can use
    void CreateSubAgent();
    void DeleteSubAgent();
    void AssignSubAgentTask(bool asTask);   // Assign task (true) or Message (false)
    void StopSubAgent();
    bool SubTurnInFlight(const SubAgent& agent) const;   // a turn is out and not yet handled
    void Refuse(const std::wstring& why);                // an error line and a repaint
    void FinishSubTurn();                   // a turn came back: record it, or say why not
    void RefreshSubLog();
    void PaintSubAgentDetails(Gdiplus::Graphics& g, int x, int y, int w, int h);
    SubAgent* SelectedSubAgent();
    std::wstring SubAgentsPath();   // <app data>\subagents.txt, the registry
    std::wstring TranscriptDir();   // <app data>\subagents, one <id>.log per agent
    void ApplyCatalogRows();
    void FocusNext(int direction);
    std::vector<HWND> TabTargets();
    void SavePlacement();
    void SignOut();   // closes the console so the caller can show the sign-in window
    void LoadCatalogAsync();
    void RefreshLog();
    void AddActivity(const std::wstring& text);
    void CheckForUpdates();
    void UndoDelete();
    // Starts the job now, or puts it in the queue behind whatever is running.
    bool StartOrQueue(const std::wstring& title, std::function<void(Job&)> run);
    void StartNextQueued();
    void CancelJobs();
    int StripBand() const;          // how tall the job strip is right now, in px
    void UpdateJobStrip();          // every row: the engine job, then each download
    void CancelDownload(int slot);  // stops the download that row is showing

    void TouchInput();          // records that the person is here
    void MaybeLockForIdle();    // the one-second timer calls this
    void LockConsole();
    void UnlockConsole();
    void TryUnlock();

    ModelInfo* SelectedModel();
    CatalogEntry* SelectedCatalog();

    void StartEngine(const std::wstring& modelPath);
    unsigned long long ModelBytes(const std::wstring& path) const;
    void ApplyServeFlags();   // the flags this model was last started with
    void StopEngine();
    void OpenChat();
    void DeleteSelected();
    void CheckSelected();
    void RepairSelected();
    void MoveSelected();
    void AddLibraryFolder();
    void MoveInFolder();
    void LinkFolder();
    void DownloadSelected();
    void ChooseDownloadFolder();
    void LaunchSelectedAgent();
    void RunDoctorSelected();
    void SaveSettings();
    void ExportSettings();   // writes the settings, library folders and serve flags to a file
    void ImportSettings();   // takes them from one, leaving the account and the models alone
    void ResetApp();         // back to first run: settings, remembered sign-in, account store
    void ApplySettingsPage();   // g_set -> the fields on Settings
    void CaptureSettingsFields();   // the fields on Settings -> g_set, without saving
    bool SettingsPending() const;   // a field holds something the stored settings do not
    void UpdateSaveButton();        // Save reads "Save changes" only while something is pending

    void PaintSidebar(Gdiplus::Graphics& g, int h);
    void PaintHeader(Gdiplus::Graphics& g, int w);
    void PaintDashboard(Gdiplus::Graphics& g, int w, int h);
    void PaintModels(Gdiplus::Graphics& g, int w, int h);
    void PaintCatalog(Gdiplus::Graphics& g, int w, int h);
    void PaintServer(Gdiplus::Graphics& g, int w);
    void PaintAgents(Gdiplus::Graphics& g, int w, int h);
    void PaintSettings(Gdiplus::Graphics& g, int w, int h);
    void PaintLock(Gdiplus::Graphics& g, int w, int h);
};

}  // namespace kopac
