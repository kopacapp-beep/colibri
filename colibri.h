// colibri.h - the colibri launcher driven from the GUI: catalog, engine lifecycle,
// logs, downloads, imports and the coding agents the checkout can open.
#pragma once

#include <windows.h>

#include <string>
#include <vector>

#include "core.h"

namespace kopac {

struct CatalogEntry {
    std::wstring id;
    std::wstring name;
    std::wstring family;
    std::wstring summary;
    std::wstring status;
    std::wstring reason;
    std::wstring runs;
    std::wstring where;
    double downloadGb = 0;
    double ramMinGb = 0;
    double ramGoodGb = 0;
    double tokS = 0;
    bool fits = false;
    bool recommended = false;
};

struct ServerState {
    bool answering = false;
    int port = 8000;
    std::wstring detail;
    std::wstring arch;
    std::wstring modelPath;    // from the serve pidfile
    DWORD pid = 0;
};

// the catalog, against this machine (coli setup --list --json)
bool LoadCatalog(std::vector<CatalogEntry>& out, std::wstring* error);

// /health of a running gateway
ServerState ProbeServer(int port);

// What is on a port before the engine tries to use it: nothing, another colibri
// gateway, or a program that is not one - each with a sentence that says what to do.
enum class PortState { Free, Gateway, Other };
struct PortStatus {
    PortState state = PortState::Free;
    std::wstring detail;   // empty when the port is free
};
PortStatus ProbePort(int port);

// Every gateway answering on the ports from `basePort` upward. A console that serves more
// than one model puts each on its own port, and each engine writes a pidfile of its own, so
// this is also how the page finds them again after a restart.
struct ServedModel {
    int port = 0;
    std::wstring modelPath;
};
std::vector<ServedModel> ProbeServed(int basePort, int span = 4);

// The first port at or after `first` that nothing answers on and nothing else holds, or 0.
// Serving a second model beside the first needs a port of its own.
int NextFreePort(int first, int span = 4);

// `coli serve` in the background, then wait until /health answers
bool StartServer(const std::wstring& modelPath, int port, bool gpu, Job& job, std::wstring* error);

// The line a start writes into the engine log before the engine says anything: that file is
// appended to across runs, so its first duty is to say which run the lines below belong to.
std::wstring ServeLogStartLine(const std::wstring& modelPath, int port, bool gpu, const SYSTEMTIME& at);

// `coli stop`, then the process this window started, if it is still there
bool StopServer(int port, Job& job, std::wstring* error);

std::wstring ReadServerLog(int lines);
std::wstring ReadColiStatusJson();
std::wstring RunDoctor(const std::wstring& modelPath);

// `coli setup --model ID --yes --no-start`: download with resume, keep the engine from
// starting. `name` is the entry's display name and `bytes` its size estimate, `folder` a
// destination that is already known (a repair): all three only draw the bar. The progress
// itself is measured on the folder this download writes into, because the engine's
// install-state.json is one file per machine and two downloads sharing it would each show
// the other's numbers.
bool DownloadCatalogModel(const std::wstring& id, const std::wstring& name, const std::wstring& dir, Job& job,
                          std::wstring* error, const std::wstring& folder = L"",
                          unsigned long long bytes = 0);

// `coli import FILE --out DIR`: a GGUF the user already has
bool ImportGguf(const std::wstring& file, const std::wstring& outDir, Job& job, std::wstring* error);

// the chat UI (ui/server.py) beside this gateway, then the browser on it
bool OpenChatUi(int apiPort, Job& job, std::wstring* error);

// The catalog model a library folder came from: `coli setup` names the folder after
// the entry, and a folder renamed by hand still usually keeps its name or id. Empty
// when nothing matches, or when two entries do: guessing would repair the wrong model.
std::wstring CatalogIdForFolder(const std::wstring& folderName, const std::vector<CatalogEntry>& catalog);

std::wstring ModelFamily(const std::wstring& path);
std::wstring ModelTitle(const std::wstring& path);

// the id the gateway answers for (GET /v1/models), for the agents' provider entry
std::wstring GatewayModelId(int port);

// One coding agent as `colibri-main/ui/agents.py` reports it: whether it is installed,
// where this machine keeps it (a Windows PATH or a WSL distribution) and whether the
// reference's launch() knows how to point it at colibri. The window asks the reference
// for this instead of scanning PATH itself, so the page and the reference UI cannot
// disagree about what the machine has.
struct AgentInfo {
    std::wstring id;
    std::wstring name;
    std::wstring exe;      // the path the reference found, as it spelled it
    std::wstring where;    // "windows" or "wsl"; empty when it was never found
    bool installed = false;
    bool wired = false;    // launch() can point it at colibri
    bool both = false;     // installed in Windows and in a WSL distribution alike
};

// The installed ones only, in the reference's order. Falls back to scanning PATH (Windows
// agents, all connectable) when the colibri folder or its python cannot answer, so the
// page still works while the engine folder is being fixed.
std::vector<AgentInfo> DetectAgents();

// The reference's `detect()` answer: {"agents":[{id,name,installed,where,path,wired,both}]}.
// True when the text was that shape, even when no agent is installed.
bool ParseAgentList(const std::string& jsonText, std::vector<AgentInfo>& out);

// The one sentence to refuse a launch with, or empty when the agent can be used.
std::wstring AgentRefusal(const AgentInfo& agent);

// What the Agents page says under the name and in the chip: where the agent was found,
// and whether it can be pointed at colibri from here.
std::wstring AgentWhere(const AgentInfo& agent);    // "C:\bin\pi.cmd  ·  on PATH and in WSL"
std::wstring AgentState(const AgentInfo& agent);    // "ready" / "cannot connect yet"

// What the page says when it has no rows: before the reference has answered it is still
// looking, afterwards there is nothing to install. Two facts, two sentences.
std::wstring AgentListEmptyText(bool scanned);

// The tail of the page's subtitle ("  ·  2 of 3 ready, gateway stopped"), built here so it
// can be asserted without a window.
std::wstring AgentNote(bool scanned, int ready, int total, bool gatewayRunning, int port);

// The key an agent presents to colibri, checked the way the reference checks it before
// launching: letters, digits, dot, hyphen and underscore only, up to 200 of them, and
// empty is allowed (the reference then hands the agent "colibri" as the key).
bool AgentKeyOk(const std::wstring& key);

bool LaunchAgent(const std::wstring& id, const std::wstring& model, const std::wstring& folder,
                 const std::wstring& key, int port, std::wstring* message);

std::wstring WhichExecutable(const std::wstring& name);

}  // namespace kopac
