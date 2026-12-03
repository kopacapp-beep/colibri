// core.h - process, HTTP, files, settings and background jobs. Standard Win32 only.
#pragma once

#include <windows.h>

#include <atomic>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace kopac {

// ---------------------------------------------------------------- strings and paths
std::wstring Widen(const std::string& s);
std::string Narrow(const std::wstring& s);
std::wstring Trim(const std::wstring& s);
std::wstring Lower(std::wstring s);
bool EndsWithNoCase(const std::wstring& s, const std::wstring& suffix);
std::wstring Join(const std::wstring& a, const std::wstring& b);
std::wstring Parent(const std::wstring& path);
std::wstring Name(const std::wstring& path);
std::wstring HumanBytes(unsigned long long bytes);
std::wstring HumanAgo(long long seconds);

bool DirExists(const std::wstring& path);
bool FileExists(const std::wstring& path);
bool EnsureDir(const std::wstring& path);
std::wstring ExeDir();
std::wstring AppDataDir();
std::wstring ReadTextFile(const std::wstring& path);
bool WriteTextFile(const std::wstring& path, const std::wstring& text);

unsigned long long DirSize(const std::wstring& path, std::atomic<bool>* cancel = nullptr);
unsigned long long DiskFree(const std::wstring& path);
unsigned long long DiskTotal(const std::wstring& path);

// "python.exe (pid 4242)" when something is listening on that TCP port, empty when it
// is free. A start that fails because the port is held deserves that sentence, not a
// traceback.
std::wstring ListeningProcess(int port);

// The engine log's filter: every line that contains `needle` (case-insensitive), the
// whole text when the needle is empty, and one sentence when nothing matches.
std::wstring FilterLog(const std::wstring& text, const std::wstring& needle);

// The whole text to the clipboard, the way a Copy button would.
bool SetClipboardText(HWND owner, const std::wstring& text);

// file tree operations that report progress in 0..1
bool DeleteTree(const std::wstring& path, const std::function<void(float, const std::wstring&)>& progress,
                std::atomic<bool>* cancel, std::wstring* error);
bool MoveTree(const std::wstring& from, const std::wstring& to, const std::function<void(float, const std::wstring&)>& progress,
              std::atomic<bool>* cancel, std::wstring* error);
bool CopyTree(const std::wstring& from, const std::wstring& to, const std::function<void(float, const std::wstring&)>& progress,
              std::atomic<bool>* cancel, std::wstring* error);

bool PickFolder(HWND owner, std::wstring& out, const wchar_t* title);

/// One file, saved or opened. `filter` is the Win32 pair list, e.g.
/// L"Settings|*.ini|All files|*.*".
bool PickFile(HWND owner, std::wstring& out, const wchar_t* title, bool save,
              const wchar_t* filter);

/// True when `text` has at least one key Settings::Save writes, so a text file picked by
/// mistake does not silently become the settings.
bool LooksLikeSettings(const std::wstring& text);

/// Forgets what this PC keeps about the console - settings, the remembered sign-in and the
/// account store - and leaves the library folders, and the models in them, alone. Returns
/// how many files went; `failed` names the ones that would not go.
int ResetAppData(const std::wstring& folder, std::wstring* failed = nullptr);
void RevealInExplorer(const std::wstring& path);
// A question is asked with the console's own card, so it keeps the palette and names the
// action on its button: see ConfirmAction in dialog.h. ShowError stays for a one-way
// report, which no app can draw better than Windows' own sheet.
void ShowError(HWND owner, const std::wstring& title, const std::wstring& text);

// ---------------------------------------------------------------- settings
struct Settings {
    std::wstring python = L"python";     // python launcher
    std::wstring colibriRoot;            // the colibri-main checkout
    std::vector<std::wstring> roots;     // folders that hold models
    int port = 8000;
    int servePid = 0;
    std::wstring lastModel;
    std::wstring agentFolder;
    // the key an agent presents to colibri, kept here so it does not have to be typed
    // again; empty means the reference's own default ("colibri")
    std::wstring agentKey;
    // where a new model's weights are downloaded. Empty means the first library folder, so a
    // console nobody told anything keeps doing what it did before.
    std::wstring downloadDir;
    bool useGpu = true;
    // The idle lock is off unless it is turned on: a person who walks away comes back
    // to the page they left, and a long job is never hidden behind a password card.
    bool idleLock = false;
    // window placement, so the console reopens where it was left
    int winX = -1, winY = -1, winW = 0, winH = 0;
    bool maximized = false;
    int page = 0;
    // where "Check for updates" goes: an owner distributing the console sets this to
    // their download page. Empty means the link explains itself instead of opening a
    // dead address, which is the right default for a build nobody published.
    std::wstring updateUrl;
    // The flags a model folder was last started with, keyed by its lower-case name:
    // "gpu=1;port=8000". Picking the model on the Server page puts them back.
    std::map<std::wstring, std::wstring> serve;
    std::wstring ServeFlags(const std::wstring& modelName) const;   // empty when never served
    void RememberServe(const std::wstring& modelName, bool gpu, int port);

    // an empty path means %LOCALAPPDATA%\KOPAC colibry\settings.ini; tests pass their own
    void Load(const std::wstring& path = L"");
    void Save(const std::wstring& path = L"") const;
    std::wstring ColiPath() const;
    std::wstring PrimaryRoot() const;
    std::wstring DownloadDir() const;   // the chosen folder, or PrimaryRoot() when never chosen
};
extern Settings g_set;

std::wstring FindColibriRoot();
// The title strip - the top-left of the frame, where the caption is - lands on a monitor
// that exists right now. A saved window left behind by a monitor that has since been
// unplugged is not a placement: nothing can be grabbed.
bool RectOnScreen(int x, int y, int w, int h);

/// Keeps a proposed window rect on the work area (the screen minus the taskbar): a window
/// taller than the work area is shortened, and one that would hang past an edge slides
/// back in. The console paints its footer at the bottom of the client, so a rect that
/// leaves the work area puts the version link and the update check under the taskbar.
/// Returns true when anything had to move.
bool FitToWorkArea(const RECT& work, int& x, int& y, int& w, int& h);

// Windows' app theme (Settings > Personalization > Colors). DarkThemeFrom is the
// decision on its own, so a headless test can check it: AppsUseLightTheme is 1 for
// light and 0 for dark, and a missing value means dark, the default Explorer uses.
bool DarkThemeFrom(bool haveValue, DWORD appsUseLightTheme);
bool SystemPrefersDarkTheme();

// ---------------------------------------------------------------- processes
struct ProcResult {
    bool started = false;
    int code = -1;
    std::string out;             // stdout + stderr, UTF-8 bytes
    std::wstring error;
    DWORD pid = 0;
};

ProcResult RunProcess(const std::wstring& exe, const std::vector<std::wstring>& args, const std::wstring& cwd,
                      DWORD timeoutMs = 30000, std::atomic<bool>* cancel = nullptr,
                      const std::vector<std::pair<std::wstring, std::wstring>>& env = {});
ProcResult RunColi(const std::vector<std::wstring>& args, DWORD timeoutMs = 30000,
                   std::atomic<bool>* cancel = nullptr,
                   const std::vector<std::pair<std::wstring, std::wstring>>& env = {});
// `header`, when given, is written into logPath before the child runs: the run a log line
// belongs to is the last header above it.
bool StartProcess(const std::wstring& exe, const std::vector<std::wstring>& args, const std::wstring& cwd,
                  const std::wstring& logPath, DWORD* pid, const std::wstring& header = L"");
bool ProcessAlive(DWORD pid);
void KillProcessTree(DWORD pid);

// ---------------------------------------------------------------- HTTP
struct HttpResult {
    int status = 0;
    std::string body;
    std::wstring error;
};
HttpResult HttpGet(const std::wstring& host, int port, const std::wstring& path, int timeoutMs = 3000);
// POST with a JSON body, for the one route that takes one: a sub-agent's turn. The engine
// answers an engine can take minutes, so the default timeout is the long one.
HttpResult HttpPost(const std::wstring& host, int port, const std::wstring& path, const std::string& body,
                    int timeoutMs = 180000);

// ---------------------------------------------------------------- jobs
struct Job {
    std::mutex mu;
    std::wstring title;
    std::wstring message;
    float progress = 0.f;
    bool running = false;
    bool indeterminate = false;
    bool ok = true;
    std::atomic<bool> cancel{false};
    unsigned long long started = 0;

    void Report(const std::wstring& msg, float value, bool unknown = false);
    void Fail(const std::wstring& msg);
    void Done(const std::wstring& msg);
    bool Cancelled() const { return cancel.load(); }
};
extern Job g_job;

bool StartJob(HWND notify, UINT msg, const std::wstring& title, std::function<void(Job&)> fn);
void RequestCancelJob();
bool JobRunning();

// ---------------------------------------------------------------- job queue
struct JobRequest {
    std::wstring title;
    std::function<void(Job&)> run;
};

// The engine contract is one job at a time, but asking for a second thing should not
// be refused: a download, a model move and a health check arrive together all the
// time. Requests wait here and start in arrival order as each one finishes. The
// window owns one; keeping it here lets the headless tests drive it.
class JobQueue {
public:
    void Push(const std::wstring& title, std::function<void(Job&)> run);
    bool Pop(JobRequest& out);   // the oldest request, removed; false when empty
    bool Empty() const { return m_items.empty(); }
    size_t Size() const { return m_items.size(); }
    std::wstring Summary() const;   // "download, doctor": what the person queued
    void Clear() { m_items.clear(); }

private:
    std::deque<JobRequest> m_items;
};

// ---------------------------------------------------------------- downloads
/// One model being fetched. `coli setup --no-start` never starts the engine, so a second
/// model does not have to wait for the first: each download carries its own Job - its own
/// message, its own progress and its own Cancel.
struct Download {
    std::wstring id;      // the catalog entry
    std::wstring title;   // what the strip calls it
    Job job;
    std::atomic<bool> started{false};   // read by the strip without holding m_mu
    bool finished = false;              // only touched with the set's mutex held
    std::function<void(Job&)> run;
};

/// The downloads in flight, in arrival order.
///
/// `kParallel` of them run at once: more than that is one link and one disk fighting
/// itself. The rest wait for a slot and start in arrival order, so a fourth click is
/// queued, not refused. Cancelling one leaves the others alone, and finishing one hands
/// its row's slot to the next one waiting.
///
/// A worker keeps the set alive through a `shared_ptr` - the window can close while a
/// download is still running - so a set must be owned by one:
/// `auto set = std::make_shared<DownloadSet>();`.
class DownloadSet : public std::enable_shared_from_this<DownloadSet> {
public:
    static constexpr size_t kParallel = 3;

    /// Queues one and starts it when a slot is free. False when that id is already
    /// waiting or running: a second click is not a second download.
    bool Add(const std::wstring& id, const std::wstring& title, std::function<void(Job&)> run);
    /// Where "a download changed state" is posted. The window sets this after Create().
    void SetNotify(HWND hwnd, UINT msg);

    std::vector<std::shared_ptr<Download>> Items() const;   // a snapshot, arrival order
    bool Has(const std::wstring& id) const;                 // waiting or running
    size_t Running() const;
    size_t Waiting() const;
    bool Any() const;                       // something running or waiting
    std::wstring Summary() const;           // the titles, arrival order: "a, b"
    bool Cancel(const std::wstring& id);    // asks that one to stop, leaving the others
    void CancelAll();
    /// The rows that are done, removed from the set, so the window reports each once.
    std::vector<std::shared_ptr<Download>> TakeFinished();

private:
    void Start(std::shared_ptr<Download> d);   // starts one worker; called with m_mu held
    void Pump();                               // starts what fits; called with m_mu held

    mutable std::mutex m_mu;
    std::deque<std::shared_ptr<Download>> m_items;
    HWND m_notify = nullptr;
    UINT m_msg = 0;
    size_t m_running = 0;
};

constexpr UINT WM_KOPAC_JOB = WM_APP + 21;        // a job finished: repaint
constexpr UINT WM_KOPAC_DOWNLOAD = WM_APP + 22;   // a download changed state: repaint

}  // namespace kopac
