// colibri.cpp - driving the colibri launcher and its gateway.
#include "colibri.h"

#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cwctype>
#include <thread>

#include "json.h"


namespace kopac {

namespace {

std::wstring LogPath() { return Join(AppDataDir(), L"logs\\serve.log"); }
std::wstring UiLogPath() { return Join(AppDataDir(), L"logs\\ui.log"); }

std::wstring Tail(const std::wstring& text, size_t lines) {
    std::vector<size_t> starts{0};
    for (size_t i = 0; i < text.size(); ++i)
        if (text[i] == L'\n' && i + 1 < text.size()) starts.push_back(i + 1);
    size_t from = starts.size() > lines ? starts[starts.size() - lines] : 0;
    return text.substr(from);
}

std::wstring StripAnsi(const std::wstring& text) {
    std::wstring out;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == 0x1b) {
            size_t j = i + 1;
            if (j < text.size() && text[j] == L'[') {
                j++;
                while (j < text.size() && !iswalpha((wint_t)text[j])) j++;
            }
            i = j;
            continue;
        }
        out.push_back(text[i]);
    }
    return out;
}

bool PortAnswers(int port, std::string* body = nullptr) {
    HttpResult r = HttpGet(L"127.0.0.1", port, L"/health", 2500);
    if (body) *body = r.body;
    return r.status == 200;
}

}  // namespace

bool LoadCatalog(std::vector<CatalogEntry>& out, std::wstring* error) {
    out.clear();
    ProcResult r = RunColi({L"setup", L"--list", L"--json"}, 120000);
    if (!r.started) {
        if (error) *error = r.error;
        return false;
    }
    json::Value root;
    if (!json::Parse(r.out, root) || root.type != json::Value::Array) {
        if (error) *error = L"the catalog did not come back as JSON" + (r.out.empty() ? L"" : L": " + Tail(Widen(r.out), 2));
        return false;
    }
    for (const auto& item : root.array) {
        if (item.type != json::Value::Object) continue;
        CatalogEntry e;
        e.id = Widen(item.Str("id"));
        e.name = Widen(item.Str("name"));
        e.family = Widen(item.Str("family"));
        e.summary = Widen(item.Str("summary"));
        e.status = Widen(item.Str("status"));
        e.reason = Widen(item.Str("reason"));
        e.runs = Widen(item.Str("runs"));
        e.downloadGb = item.Num("download_gb");
        e.ramMinGb = item.Num("ram_min_gb");
        e.ramGoodGb = item.Num("ram_good_gb");
        e.fits = item.Bool("fits");
        e.recommended = item.Bool("recommended");
        if (const json::Value* est = item.Get("estimate")) {
            e.tokS = est->Num("tok_s");
            e.where = Widen(est->Str("where"));
        }
        out.push_back(std::move(e));
    }
    return true;
}

ServerState ProbeServer(int port) {
    ServerState s;
    s.port = port;
    std::string body;
    s.answering = PortAnswers(port, &body);
    json::Value root;
    if (s.answering && json::Parse(body, root)) {
        s.arch = Widen(root.Str("arch"));
    }
    // the pidfile `coli serve` writes: "<pid> <model folder>"
    wchar_t tmp[MAX_PATH] = {0};
    if (GetTempPathW(MAX_PATH, tmp)) {
        std::wstring pidPath = Join(tmp, L"coli-serve-" + std::to_wstring(port) + L".pid");
        std::wstring text = ReadTextFile(pidPath);
        if (!text.empty()) {
            size_t sp = text.find(L' ');
            if (sp != std::wstring::npos) {
                s.pid = (DWORD)_wtoi(text.substr(0, sp).c_str());
                std::wstring rest = Trim(text.substr(sp + 1));
                size_t nl = rest.find_first_of(L"\r\n");
                if (nl != std::wstring::npos) rest = rest.substr(0, nl);
                s.modelPath = rest;
            }
        }
    }
    return s;
}

PortStatus ProbePort(int port) {
    PortStatus out;
    std::string body;
    if (PortAnswers(port, &body)) {
        out.state = PortState::Gateway;
        std::wstring model;
        json::Value health;
        if (json::Parse(body, health)) model = Widen(health.Str("model"));
        out.detail = L"port " + std::to_wstring(port) + L" is already serving as a colibri gateway" +
                     (model.empty() ? std::wstring() : L" (" + model + L")") +
                     L": it was started outside this console, or an earlier serve did not stop. "
                     L"Use `coli stop --port " + std::to_wstring(port) + L"`, or start this model on another port.";
        return out;
    }
    const std::wstring owner = ListeningProcess(port);
    if (!owner.empty()) {
        out.state = PortState::Other;
        out.detail = L"port " + std::to_wstring(port) + L" is held by " + owner +
                     L", which is not a colibri gateway. Stop that program, or use another port on the "
                     L"Server page.";
    }
    return out;
}

std::vector<ServedModel> ProbeServed(const int basePort, const int span) {
    std::vector<ServedModel> out;
    for (int port = basePort; port < basePort + span && port <= 65535; ++port) {
        const ServerState state = ProbeServer(port);
        if (state.answering) out.push_back({port, state.modelPath});
    }
    return out;
}

int NextFreePort(const int first, const int span) {
    for (int port = first; port < first + span && port <= 65535; ++port) {
        if (port < 1) continue;
        if (ProbePort(port).state == PortState::Free) return port;
    }
    return 0;
}

std::wstring ServeLogStartLine(const std::wstring& modelPath, int port, bool gpu, const SYSTEMTIME& at) {
    std::wstring model = Name(modelPath);
    if (model.empty()) model = L"(no model)";
    // zero-padded like the trash stamps, so the lines of a day sort and grep like dates
    wchar_t stamp[32];
    swprintf_s(stamp, L"%04u-%02u-%02u %02u:%02u:%02u", at.wYear, at.wMonth, at.wDay, at.wHour, at.wMinute,
               at.wSecond);
    return L"===== " + std::wstring(stamp) + L" | model " + model + L" | port " + std::to_wstring(port) +
           L" | gpu " + (gpu ? L"on" : L"off") + L" =====";
}

bool StartServer(const std::wstring& modelPath, int port, bool gpu, Job& job, std::wstring* error) {
    std::wstring coli = g_set.ColiPath();
    if (coli.empty() || !FileExists(coli)) {
        if (error) *error = L"colibri not found: set the colibri folder in Settings";
        return false;
    }
    if (modelPath.empty() || !DirExists(modelPath)) {
        if (error) *error = L"choose a model folder first";
        return false;
    }
    if (const PortStatus clash = ProbePort(port); clash.state != PortState::Free) {
        if (error) *error = clash.detail;
        return false;
    }
    job.Report(L"starting the engine", 0.f, true);
    // `coli serve` takes --model/--host/--port; --no-browser belongs to `coli web`/`ui`
    // and makes argparse reject the whole command line, so the engine never starts
    std::vector<std::wstring> args = {coli,      L"serve",     L"--model", modelPath,
                                      L"--host", L"127.0.0.1", L"--port",  std::to_wstring(port)};
    if (!gpu) {
        args.push_back(L"--gpu");
        args.push_back(L"none");
    }
    DWORD pid = 0;
    std::wstring python = g_set.python.empty() ? L"python" : g_set.python;
    // The log is appended to across runs, so this run names itself before the engine writes a
    // byte: an earlier run's last words (a stub engine's complaint, say) can then never be
    // read as this run's failure.
    SYSTEMTIME started{};
    GetLocalTime(&started);
    const std::wstring banner = ServeLogStartLine(modelPath, port, gpu, started);
    if (!StartProcess(python, args, Join(g_set.colibriRoot, L"c"), LogPath(), &pid, banner)) {
        if (error) *error = L"cannot start python (" + python + L")";
        return false;
    }
    g_set.servePid = (int)pid;
    g_set.lastModel = modelPath;
    g_set.Save();

    unsigned long long startTick = GetTickCount64();
    for (;;) {
        if (job.Cancelled()) {
            KillProcessTree(pid);
            if (error) *error = L"cancelled";
            return false;
        }
        if (PortAnswers(port)) {
            job.Done(L"engine ready");
            return true;
        }
        if (!ProcessAlive(pid)) {
            std::wstring log = StripAnsi(ReadTextFile(LogPath()));
            // a port Windows has reserved (Hyper-V, Docker, a WSL relay) kills the engine
            // with a Python traceback; say what it means instead of showing the stack
            std::wstring lower = Lower(log);
            std::wstring hint;
            if (lower.find(L"winerror 10013") != std::wstring::npos ||
                lower.find(L"permissionerror") != std::wstring::npos)
                hint = L"port " + std::to_wstring(port) +
                       L" cannot be opened: Windows has reserved it (Hyper-V, Docker, WSL or another service). "
                       L"Pick a different port on the Server page.";
            else if (lower.find(L"winerror 10048") != std::wstring::npos ||
                     lower.find(L"address already in use") != std::wstring::npos ||
                     lower.find(L"only one usage of each socket address") != std::wstring::npos) {
                const std::wstring owner = ListeningProcess(port);
                hint = L"port " + std::to_wstring(port) + L" was taken while the engine started" +
                       (owner.empty() ? std::wstring() : L" by " + owner) +
                       L". Stop that program, or start this model on another port.";
            }
            if (error)
                *error = hint.empty() ? L"the engine exited:\n" + Tail(log, 12) : hint + L"\n\n" + Tail(log, 6);
            return false;
        }
        unsigned long long elapsed = (GetTickCount64() - startTick) / 1000;
        if (elapsed > 1800) {
            KillProcessTree(pid);
            if (error) *error = L"the engine did not answer within 30 minutes";
            return false;
        }
        job.Report(L"loading the model (" + std::to_wstring(elapsed) + L" s)", 0.f, true);
        Sleep(1200);
    }
}

bool StopServer(int port, Job& job, std::wstring* error) {
    job.Report(L"stopping the engine", 0.f, true);
    RunColi({L"stop", L"--port", std::to_wstring(port)}, 90000);
    for (int i = 0; i < 40; ++i) {
        if (!PortAnswers(port)) break;
        Sleep(500);
    }
    if (g_set.servePid && ProcessAlive((DWORD)g_set.servePid)) KillProcessTree((DWORD)g_set.servePid);
    g_set.servePid = 0;
    g_set.Save();
    if (PortAnswers(port)) {
        if (error) *error = L"the server still answers on port " + std::to_wstring(port);
        return false;
    }
    job.Done(L"engine stopped");
    return true;
}

std::wstring ReadServerLog(int lines) {
    // the engine this console started writes to our own file, so that file is the truth;
    // `coli logs` only knows about a server started outside the console (and prints its own
    // "no serve log yet" placeholder when it has none, which used to hide the real log)
    std::wstring text = StripAnsi(ReadTextFile(LogPath()));
    if (Trim(text).empty()) {
        ProcResult r = RunColi({L"logs", L"-n", std::to_wstring(lines)}, 30000);
        text = StripAnsi(Widen(r.out));
    }
    return Tail(text, (size_t)lines);
}

std::wstring ReadColiStatusJson() {
    ProcResult r = RunColi({L"status", L"--json"}, 30000);
    return Widen(r.out);
}

std::wstring RunDoctor(const std::wstring& modelPath) {
    ProcResult r = RunColi({L"doctor", L"--model", modelPath}, 180000);
    std::wstring text = StripAnsi(Widen(r.out));
    if (text.empty() && !r.error.empty()) text = r.error + L"\n";
    return text;
}

namespace {

/// Where `coli setup` writes a model: the folder named after the entry - its display name
/// with spaces turned into hyphens, or its id - or, for a repair, the folder that is
/// already there. The first candidate that exists wins; until one does, the first is
/// watched, so the bar starts moving as soon as the engine creates the folder.
std::wstring DownloadFolderOf(const std::wstring& dir, const std::wstring& id, const std::wstring& name,
                              const std::wstring& known) {
    std::wstring hyphenated = name;
    for (auto& ch : hyphenated) {
        if (ch == L' ') ch = L'-';
        ch = (wchar_t)towlower(ch);
    }
    std::vector<std::wstring> candidates;
    if (!known.empty()) candidates.push_back(known);
    if (!name.empty()) candidates.push_back(Join(dir, name));
    if (!hyphenated.empty()) candidates.push_back(Join(dir, hyphenated));
    if (!id.empty()) candidates.push_back(Join(dir, id));
    for (const auto& candidate : candidates)
        if (DirExists(candidate)) return candidate;
    return candidates.empty() ? dir : candidates.front();
}

}  // namespace

bool DownloadCatalogModel(const std::wstring& id, const std::wstring& name, const std::wstring& dir, Job& job,
                          std::wstring* error, const std::wstring& folder, unsigned long long bytes) {
    std::wstring coli = g_set.ColiPath();
    if (coli.empty() || !FileExists(coli)) {
        if (error) *error = L"colibri not found";
        return false;
    }
    EnsureDir(dir);
    job.Report(L"asking Hugging Face for the file list", 0.f, true);

    // The bar is drawn from the bytes of the folder this download fills, not from the
    // engine's install-state.json: that file is one per machine, so two downloads running
    // side by side would each show the other's numbers. The folder is this one's own.
    const std::wstring watch = DownloadFolderOf(dir, id, name, folder);
    std::atomic<bool> stopPoll{false};
    std::thread poller([&job, &stopPoll, watch, bytes] {
        unsigned long long done = 0, rate = 0;
        ULONGLONG lastAt = GetTickCount64();
        while (!stopPoll.load()) {
            const unsigned long long now = DirExists(watch) ? DirSize(watch) : 0;
            const ULONGLONG at = GetTickCount64();
            if (now > done && at > lastAt) rate = (now - done) * 1000ull / (at - lastAt);
            if (now < done) rate = 0;   // a .part went: the engine restarts a file
            done = now;
            lastAt = at;
            std::wstring msg = L"downloading";
            if (done > 0) {
                msg += L"  " + HumanBytes(done);
                if (bytes > 0) msg += L" / " + HumanBytes(bytes);
                if (rate > 0) msg += L"  " + HumanBytes(rate) + L"/s";
            }
            const bool unknown = bytes == 0 || done == 0;
            job.Report(msg, unknown ? 0.f : (float)std::min(1.0, (double)done / (double)bytes), unknown);
            for (int i = 0; i < 5 && !stopPoll.load(); ++i) Sleep(200);
        }
    });

    std::wstring python = g_set.python.empty() ? L"python" : g_set.python;
    ProcResult r = RunProcess(
        python,
        {coli, L"setup", L"--model", id, L"--yes", L"--no-start", L"--no-browser", L"--dir", dir, L"--json"},
        Join(g_set.colibriRoot, L"c"), 0, &job.cancel,
        {{L"PYTHONUTF8", L"1"}, {L"PYTHONIOENCODING", L"utf-8"}});
    stopPoll = true;
    if (poller.joinable()) poller.join();

    if (job.Cancelled()) {
        if (error) *error = L"cancelled";
        return false;
    }
    if (!r.started) {
        if (error) *error = r.error;
        return false;
    }
    if (r.code != 0) {
        std::wstring said = Tail(StripAnsi(Widen(r.out)), 14);
        if (error) *error = said.empty() ? L"setup exited with code " + std::to_wstring(r.code) : said;
        return false;
    }
    job.Done(L"downloaded");
    return true;
}

bool ImportGguf(const std::wstring& file, const std::wstring& outDir, Job& job, std::wstring* error) {
    job.Report(L"importing " + Name(file), 0.f, true);
    ProcResult r = RunColi({L"import", file, L"--out", outDir}, 0, &job.cancel);
    if (!r.started) {
        if (error) *error = r.error;
        return false;
    }
    if (r.code != 0) {
        if (error) *error = Tail(StripAnsi(Widen(r.out)), 14);
        return false;
    }
    job.Done(L"imported into " + outDir);
    return true;
}

bool OpenChatUi(int apiPort, Job& job, std::wstring* error) {
    std::wstring coli = g_set.ColiPath();
    if (coli.empty()) {
        if (error) *error = L"colibri not found";
        return false;
    }
    if (!PortAnswers(apiPort)) {
        if (error) *error = L"start the engine first";
        return false;
    }
    job.Report(L"starting the chat UI", 0.f, true);
    std::wstring python = g_set.python.empty() ? L"python" : g_set.python;
    DWORD pid = 0;
    if (!StartProcess(python,
                      {coli, L"ui", L"--backend", L"http://127.0.0.1:" + std::to_wstring(apiPort), L"--port", L"8790",
                       L"--no-browser"},
                      Join(g_set.colibriRoot, L"c"), UiLogPath(), &pid)) {
        if (error) *error = L"cannot start the chat UI";
        return false;
    }
    for (int i = 0; i < 40; ++i) {
        HttpResult r = HttpGet(L"127.0.0.1", 8790, L"/", 2000);
        if (r.status == 200) {
            ShellExecuteW(nullptr, L"open", L"http://127.0.0.1:8790/", nullptr, nullptr, SW_SHOWNORMAL);
            job.Done(L"chat UI open");
            return true;
        }
        Sleep(500);
    }
    if (error) *error = L"the chat UI did not answer on port 8790";
    return false;
}

std::wstring CatalogIdForFolder(const std::wstring& folderName, const std::vector<CatalogEntry>& catalog) {
    auto squash = [](const std::wstring& in) {
        std::wstring out;
        for (wchar_t ch : in)
            if (iswalnum(ch)) out.push_back((wchar_t)towlower(ch));
        return out;
    };
    const std::wstring want = squash(folderName);
    if (want.empty()) return L"";
    std::wstring loose, ambiguous;
    for (const auto& e : catalog) {
        for (const std::wstring& candidate : {e.id, e.name}) {
            const std::wstring got = squash(candidate);
            if (got.empty()) continue;
            if (got == want) return e.id;   // the folder is the entry's id or its name
            if (got.rfind(want, 0) == 0 || want.rfind(got, 0) == 0) {
                // "qwen3-8b" against "qwen3-8b-gguf": the same model, named shorter
                if (loose.empty())
                    loose = e.id;
                else if (Lower(loose) != Lower(e.id) && ambiguous.empty())
                    ambiguous = e.id;
            }
        }
    }
    return ambiguous.empty() ? loose : L"";
}

std::wstring ModelFamily(const std::wstring& path) {
    std::wstring cfg = ReadTextFile(Join(path, L"config.json"));
    json::Value v;
    if (!cfg.empty() && json::Parse(Narrow(cfg), v) && v.type == json::Value::Object) {
        if (const json::Value* gg = v.Get("colibri_gguf")) {
            std::string name = gg->Str("name");
            if (!name.empty()) return Widen(name);
        }
        std::string t = v.Str("model_type");
        if (!t.empty()) return Widen(t);
        if (const json::Value* arch = v.Get("architectures")) {
            if (arch->type == json::Value::Array && !arch->array.empty()) return Widen(arch->array[0].text);
        }
    }
    std::wstring gguf = ReadTextFile(Join(path, L"gguf.json"));
    if (!gguf.empty()) return L"GGUF";
    return L"";
}

std::wstring ModelTitle(const std::wstring& path) { return Name(path); }

std::wstring GatewayModelId(int port) {
    HttpResult r = HttpGet(L"127.0.0.1", port, L"/v1/models", 3000);
    json::Value v;
    if (r.status == 200 && json::Parse(r.body, v)) {
        if (const json::Value* data = v.Get("data")) {
            if (data->type == json::Value::Array && !data->array.empty()) {
                std::string id = data->array[0].Str("id");
                if (!id.empty()) return Widen(id);
            }
        }
    }
    return L"colibri";
}

std::wstring WhichExecutable(const std::wstring& name) {
    const wchar_t* exts[] = {L"", L".exe", L".cmd", L".bat"};
    for (const wchar_t* ext : exts) {
        wchar_t buf[MAX_PATH * 2] = {0};
        DWORD n = SearchPathW(nullptr, (name + ext).c_str(), nullptr, MAX_PATH * 2, buf, nullptr);
        if (n > 0 && n < MAX_PATH * 2) {
            std::wstring found(buf, n);
            if (FileExists(found)) return found;
        }
    }
    return L"";
}

namespace {

// The six the reference knows, for the fallback scan and for the names in the messages.
struct KnownAgent {
    const wchar_t* id;
    const wchar_t* name;
    const wchar_t* exe;
};
const KnownAgent kKnownAgents[] = {
    {L"pi", L"Pi", L"pi"},         {L"codex", L"Codex", L"codex"},
    {L"claude", L"Claude Code", L"claude"}, {L"opencode", L"opencode", L"opencode"},
    {L"openclaw", L"OpenClaw", L"openclaw"}, {L"hermes", L"Hermes", L"hermes"},
};

std::vector<AgentInfo> AgentsFromPath() {
    std::vector<AgentInfo> out;
    for (const auto& k : kKnownAgents) {
        const std::wstring exe = WhichExecutable(k.exe);
        if (exe.empty()) continue;
        AgentInfo a;
        a.id = k.id;
        a.name = k.name;
        a.exe = exe;
        a.where = L"windows";
        a.installed = true;
        a.wired = true;
        out.push_back(std::move(a));
    }
    return out;
}

}  // namespace

bool ParseAgentList(const std::string& jsonText, std::vector<AgentInfo>& out) {
    out.clear();
    json::Value root;
    if (!json::Parse(jsonText, root)) return false;
    const json::Value* list = root.Get("agents");
    if (!list || list->type != json::Value::Array) return false;
    for (const auto& item : list->array) {
        if (item.type != json::Value::Object) continue;
        AgentInfo a;
        a.id = Widen(item.Str("id"));
        if (a.id.empty()) continue;
        a.name = Widen(item.Str("name"));
        if (a.name.empty()) a.name = a.id;
        a.exe = Widen(item.Str("path"));
        a.where = Widen(item.Str("where"));
        a.installed = item.Bool("installed", !a.exe.empty());
        a.wired = item.Bool("wired", false);
        a.both = item.Bool("both", false);
        out.push_back(std::move(a));
    }
    return true;   // the shape was right; no agents at all is still an answer
}

std::wstring AgentWhere(const AgentInfo& agent) {
    const bool wsl = agent.where == L"wsl";
    std::wstring where = wsl ? L"in WSL" : L"on PATH";
    if (agent.both) where += wsl ? L" and on Windows" : L" and in WSL";
    if (agent.exe.empty()) return where;
    return agent.exe + L"  ·  " + where;
}

std::wstring AgentState(const AgentInfo& agent) {
    return agent.wired ? L"ready" : L"cannot connect yet";
}

std::wstring AgentRefusal(const AgentInfo& agent) {
    if (!agent.installed) return agent.name + L" is not installed on this machine";
    if (!agent.wired)
        return agent.name + L" is installed, but it cannot be connected to colibri from here yet";
    return L"";
}

std::wstring AgentListEmptyText(bool scanned) {
    if (!scanned)
        return L"Looking for agents on the PATH and in WSL: pi, codex, claude, opencode, openclaw, "
               L"hermes…";
    return L"No coding agent found on PATH or in WSL (pi, codex, claude, opencode, openclaw, "
           L"hermes). Install one, then Refresh.";
}

std::wstring AgentNote(bool scanned, int ready, int total, bool gatewayRunning, int port) {
    const std::wstring dot = L"  ·  ";
    if (!scanned) return dot + L"looking on the PATH and in WSL…";
    if (total <= 0) return dot + L"none found: install one, then Refresh";
    return dot + std::to_wstring(ready) + L" of " + std::to_wstring(total) + L" ready, gateway " +
           (gatewayRunning ? std::to_wstring(port) : L"stopped");
}

bool AgentKeyOk(const std::wstring& key) {
    // The reference's KEY_RE: ^[A-Za-z0-9._-]{0,200}$ . It is what may be written into an
    // agent's own provider file or handed over on a command line, so a space or a quote in
    // a key would break the agent's configuration rather than the launch.
    if (key.size() > 200) return false;
    for (const wchar_t ch : key) {
        const bool ok = (ch >= L'a' && ch <= L'z') || (ch >= L'A' && ch <= L'Z') ||
                        (ch >= L'0' && ch <= L'9') || ch == L'.' || ch == L'_' || ch == L'-';
        if (!ok) return false;
    }
    return true;
}

std::vector<AgentInfo> DetectAgents() {
    // Ask the reference, do not second-guess it: agents.py knows about WSL distributions,
    // which agents it can wire up, and which it cannot, and the page should say the same.
    const std::wstring ui = Join(g_set.colibriRoot, L"ui");
    if (DirExists(ui)) {
        const std::wstring python = g_set.python.empty() ? L"python" : g_set.python;
        const std::wstring script = L"import json,sys; sys.path.insert(0, r'" + ui +
                                    L"'); import agents; print(json.dumps(agents.detect()))";
        ProcResult r = RunProcess(python, {L"-c", script}, g_set.colibriRoot, 120000, nullptr,
                                  {{L"PYTHONUTF8", L"1"}, {L"PYTHONIOENCODING", L"utf-8"}});
        std::vector<AgentInfo> all;
        // stdout and stderr arrive together: take the JSON object out of whatever else came.
        const size_t open = r.out.find('{');
        const size_t close = r.out.rfind('}');
        if (r.started && r.code == 0 && open != std::string::npos && close != std::string::npos &&
            close > open && ParseAgentList(r.out.substr(open, close - open + 1), all)) {
            std::vector<AgentInfo> found;
            for (const auto& a : all)
                if (a.installed) found.push_back(a);
            return found;   // an empty list is an answer: this machine has none
        }
    }
    return AgentsFromPath();
}

bool LaunchAgent(const std::wstring& id, const std::wstring& model, const std::wstring& folder,
                 const std::wstring& key, int port, std::wstring* message) {
    std::wstring ui = Join(g_set.colibriRoot, L"ui");
    if (!DirExists(ui)) {
        if (message) *message = L"ui/ not found in the colibri folder";
        return false;
    }
    std::wstring script = L"import os,sys; sys.path.insert(0, r'" + ui +
                          L"'); import agents; ok, msg = agents.launch(os.environ['KOPAC_AGENT'], "
                          L"os.environ['KOPAC_MODEL'], os.environ['KOPAC_FOLDER'], os.environ['KOPAC_KEY'], "
                          L"os.environ['KOPAC_BACKEND'], "
                          L"'http://127.0.0.1:8790'); print(msg); sys.exit(0 if ok else 1)";
    std::wstring python = g_set.python.empty() ? L"python" : g_set.python;
    ProcResult r = RunProcess(python, {L"-c", script}, g_set.colibriRoot, 60000, nullptr,
                              {{L"KOPAC_AGENT", id},
                               {L"KOPAC_MODEL", model},
                               {L"KOPAC_FOLDER", folder},
                               {L"KOPAC_KEY", key},
                               {L"KOPAC_BACKEND", L"http://127.0.0.1:" + std::to_wstring(port)},
                               {L"PYTHONUTF8", L"1"},
                               {L"PYTHONIOENCODING", L"utf-8"}});
    std::wstring said = Trim(Widen(r.out));
    if (message) *message = said.empty() ? (r.error.empty() ? L"no answer from the launcher" : r.error) : said;
    return r.started && r.code == 0;
}

}  // namespace kopac
