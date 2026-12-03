// subagent.h - a sub-agent is a named worker made from one sentence: the plan picks the
// model and the device, the registry keeps it, and the gateway is what it talks to.
//
// Ported from the harness's ModelWeights/Agents.cpp (PlanAgent) and Agent/SubagentManager,
// where a request becomes a weight + device + connection and the child agent then runs turns
// against that connection. Here the library holds the models and the colibri engine holds the
// approval: the model the gateway is serving right now is the one a sub-agent can run on, so a
// request that names nothing served comes back with the sentence that says which model to
// serve instead of starting something that cannot work.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "core.h"
#include "library.h"

namespace kopac {

struct SubAgentPlan {
    bool feasible = false;
    std::wstring reason;                  // why it cannot run yet, in words the page shows
    std::wstring modelPath;
    std::wstring modelName;
    std::wstring device = L"cpu";         // "gpu" or "cpu"
    std::wstring connection = L"local colibri";
    std::wstring endpoint;                // http://127.0.0.1:PORT
    std::wstring name;
    std::wstring purpose;
    std::vector<std::wstring> capabilities;
    std::vector<std::wstring> steps;      // the decisions, in order, for the transcript
};

// One line of a conversation with a sub-agent.
struct SubAgentTurn {
    std::wstring role;   // "system", "user" or "assistant"
    std::wstring text;
};

// The capability words a request asks for: coding, image, vision, reasoning, long-context,
// tools, and chat when it asks for nothing in particular (the harness's own vocabulary).
std::vector<std::wstring> SubAgentCapabilities(const std::wstring& prompt);

// "coding, reasoning" - or "chat" when nothing was asked for.
std::wstring SubAgentCapabilityLine(const std::vector<std::wstring>& capabilities);

// A short name from the request's first sentence, the way the harness names a new agent.
std::wstring SubAgentName(const std::wstring& prompt, const std::wstring& modelName);

// Chooses what a request should run on. `servedPath` is the model the gateway is serving
// (empty when idle); `useGpu` is this machine's setting; `port` is the gateway's.
SubAgentPlan PlanSubAgent(const std::wstring& prompt, const std::vector<ModelInfo>& models,
                          const std::wstring& servedPath, bool useGpu, int port);

// ---------------------------------------------------------------- the registry
struct SubAgent {
    std::wstring id;            // sub-1, sub-2, ...
    std::wstring name;
    std::wstring purpose;
    std::wstring modelPath;
    std::wstring modelName;
    std::wstring device;        // gpu / cpu
    std::wstring state = L"ready";   // ready / stopped; a turn in flight is not a stored state
    std::wstring capabilities;  // "coding, reasoning"
    std::int64_t createdMs = 0;
    std::wstring endpoint;      // http://127.0.0.1:PORT, from the plan
    int turns = 0;              // exchanges completed, kept with the agent
    std::vector<SubAgentTurn> history;   // this session's conversation
};

std::wstring NextSubAgentId(const std::vector<SubAgent>& existing);
SubAgent MakeSubAgent(const SubAgentPlan& plan, std::int64_t createdMs);

std::wstring SubAgentRowTitle(const SubAgent& agent);      // the name
// "deepseek · gpu · ready", or "… · working" while a turn is out.
std::wstring SubAgentRowSubtitle(const SubAgent& agent, bool busy = false);

// One file, one line per agent:
// "id|name|purpose|path|model|device|state|capabilities|ms|endpoint|turns".
// A malformed line is dropped rather than failing the whole registry, and a line written
// before the last two fields existed still loads.
bool LoadSubAgents(const std::wstring& path, std::vector<SubAgent>& out);
bool SaveSubAgents(const std::wstring& path, const std::vector<SubAgent>& agents);

// ---------------------------------------------------------------- one turn
// What a sub-agent sends: the OpenAI-compatible body the engine answers for, on the same
// /v1 route the agents' provider entry uses.
struct SubAgentRequest {
    std::wstring path = L"/v1/chat/completions";
    int port = 0;
    std::string body;       // UTF-8 JSON, ready to post
    std::wstring prompt;    // the sentence that leaves, for the transcript
};

// The transport a turn goes through. A headless test passes one that records the request and
// answers with a canned reply, so the wording is checked without a gateway or a window.
using SubAgentTransport = std::function<HttpResult(const SubAgentRequest&)>;

// The body a turn would post: the system sentence (name, purpose, capabilities, model,
// device, endpoint), the conversation so far, and this prompt - "Task: " when it is an
// assignment rather than a message.
SubAgentRequest ComposeSubAgentTurn(const SubAgent& agent, int port, const std::wstring& prompt, bool asTask);

// POST to 127.0.0.1:port/v1/chat/completions through WinHTTP.
HttpResult DefaultSubAgentTransport(const SubAgentRequest& request);

struct SubAgentReply {
    bool ok = false;
    std::wstring text;    // the answer
    std::wstring error;   // why not, in words the page shows
    std::vector<SubAgentTurn> added;   // the turns it recorded: two, never the whole conversation
};

// Why a turn cannot start, in the words the page shows; empty when it can. The worker and
// the page ask this one question, so the sentence a person reads is the sentence that stopped
// the request.
std::wstring SubAgentTurnRefusal(const SubAgent& agent, int port, const std::wstring& prompt, bool asTask);

// One turn, through `transport`: composes, sends, and records the exchange on `agent` only
// when it succeeded - a failed turn leaves the conversation exactly as it was. `reply.added`
// holds the pair it recorded, which is what the page appends and what the file gains.
SubAgentReply RunSubAgentTurn(SubAgent& agent, int port, const std::wstring& prompt, bool asTask,
                              const SubAgentTransport& transport);

// "you · Task: fix the build" / "SaaS assistant · done" - one line for the transcript view.
std::wstring SubAgentTurnLine(const SubAgent& agent, const SubAgentTurn& turn);

// The first line of an answer, cut to 60 characters: the one line the activity list shows.
std::wstring SubAgentHeadline(const std::wstring& text);

// ---------------------------------------------------------------- the transcript on disk
// One small text file per agent, in a `subagents` folder beside the registry:
//   kopac-transcript 1
//   user|Task: fix the build
//   assistant|done: 3 files
// A bar or a newline inside a turn is neutralised the way the registry neutralises them, so one
// turn is always one line. The file keeps the last kTranscriptMessages turns, which is what the
// pane shows after a restart and what the next request carries as its conversation.
constexpr int kTranscriptMessages = 40;   // 20 exchanges

// Keeps the last kTranscriptMessages turns, in place: the one rule behind the cap, applied
// when a turn is recorded, when a file is read and when one is written.
void KeepRecentTurns(std::vector<SubAgentTurn>& turns);

std::wstring TranscriptPath(const std::wstring& dir, const std::wstring& agentId);
bool LoadTranscript(const std::wstring& path, std::vector<SubAgentTurn>& out);
bool SaveTranscript(const std::wstring& path, const std::vector<SubAgentTurn>& turns);
// Reads the file, adds the turn and writes it back, so an appended turn cannot lose the ones
// already there; returns false when the file cannot be written.
bool AppendTranscript(const std::wstring& path, const SubAgentTurn& turn);

// "0 turns", "1 turn", "3 turns" - the count the pane and the transcript caption both print.
std::wstring SubAgentTurnCount(int turns);

// The values the details pane paints, read off the agent: the model, the device, the
// connection, the capabilities, the state with its turn count, and the purpose. The pane
// draws these strings and decides nothing itself, so a pane that disagreed with the registry
// - a stale endpoint, a turn count that was never loaded - fails a headless test instead.
struct SubAgentDetails {
    std::wstring model;        // "deepseek-v4-flash", or "no model"
    std::wstring device;       // gpu / cpu
    std::wstring connection;   // the endpoint, or "not planned yet"
    std::wstring capabilities;
    std::wstring state;        // "ready  ·  3 turns"
    std::wstring purpose;
};
SubAgentDetails SubAgentDetailsOf(const SubAgent& agent, bool busy = false);

}  // namespace kopac
