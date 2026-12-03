#include "subagent.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cwchar>
#include <cwctype>

#include "core.h"
#include "json.h"

namespace kopac {
namespace {

bool Has(const std::wstring& haystack, const wchar_t* needle) {
    return haystack.find(needle) != std::wstring::npos;
}

// The harness matches capability words against a whole sentence; the same words decide what
// a request is asking for here, so the two pages describe the same request the same way.
bool AnyWord(const std::wstring& text, std::initializer_list<const wchar_t*> words) {
    for (const wchar_t* word : words)
        if (Has(text, word)) return true;
    return false;
}

// A model's own name is the only capability fact the library has: there is no catalogue
// schema behind a folder on disk. Matching words is a guess, and the plan says so by
// listing the capabilities it looked for, not by claiming the model has them.
bool ModelLooksLike(const std::wstring& lower, const std::wstring& capability) {
    if (capability == L"coding") return Has(lower, L"cod") || Has(lower, L"dev") || Has(lower, L"starcoder");
    if (capability == L"image")
        return Has(lower, L"image") || Has(lower, L"flux") || Has(lower, L"sdxl") || Has(lower, L"sd3");
    if (capability == L"vision")
        return Has(lower, L"vl") || Has(lower, L"vision") || Has(lower, L"llava") || Has(lower, L"minicpm-v");
    if (capability == L"reasoning")
        return Has(lower, L"r1") || Has(lower, L"reason") || Has(lower, L"think") || Has(lower, L"glm") ||
               Has(lower, L"deepseek");
    if (capability == L"long-context") return Has(lower, L"128k") || Has(lower, L"long") || Has(lower, L"256k");
    if (capability == L"tools") return true;   // every instruct model can be handed a tool schema
    return true;                               // chat
}

int ScoreModel(const ModelInfo& model, const std::vector<std::wstring>& wanted) {
    const std::wstring lower = Lower(model.name + L" " + model.family);
    int score = 0;
    for (const auto& capability : wanted)
        if (ModelLooksLike(lower, capability)) score += 10;
    return score;
}

bool SamePath(const std::wstring& a, const std::wstring& b) {
    return !a.empty() && Lower(Trim(a)) == Lower(Trim(b));
}

std::wstring Device(const bool useGpu) { return useGpu ? L"gpu" : L"cpu"; }

std::wstring EndpointFor(const int port) {
    return L"http://127.0.0.1:" + std::to_wstring(port);
}

// A registry line holds user text, so the two characters that would break the format are
// replaced on the way out and never come back.
std::wstring OneLine(const std::wstring& text) {
    std::wstring out;
    out.reserve(text.size());
    for (const wchar_t ch : text) out.push_back(ch == L'|' || ch == L'\n' || ch == L'\r' ? L' ' : ch);
    return out;
}

// UTF-8 bytes of a wide string, and the JSON escaping a body needs. Kept here rather than in
// core because a request body is the only place this app writes JSON out.
std::string Utf8Of(const std::wstring& text) {
    if (text.empty()) return std::string();
    const int need = WideCharToMultiByte(CP_UTF8, 0, text.data(), (int)text.size(), nullptr, 0, nullptr, nullptr);
    if (need <= 0) return std::string();
    std::string out((size_t)need, 0);
    WideCharToMultiByte(CP_UTF8, 0, text.data(), (int)text.size(), out.data(), need, nullptr, nullptr);
    return out;
}

std::string JsonString(const std::wstring& text) {
    const std::string utf8 = Utf8Of(text);
    std::string out;
    out.reserve(utf8.size() + 2);
    out.push_back('"');
    for (const unsigned char ch : utf8) {
        switch (ch) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (ch < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", (unsigned)ch);
                    out += buf;
                } else {
                    out.push_back((char)ch);
                }
        }
    }
    out.push_back('"');
    return out;
}

std::wstring WideOf(const std::string& text) {
    if (text.empty()) return std::wstring();
    const int need = MultiByteToWideChar(CP_UTF8, 0, text.data(), (int)text.size(), nullptr, 0);
    if (need <= 0) return std::wstring();
    std::wstring out((size_t)need, 0);
    MultiByteToWideChar(CP_UTF8, 0, text.data(), (int)text.size(), out.data(), need);
    return out;
}

// The harness gives a child agent a standing instruction from the plan it made; this is that
// sentence, with the facts the page shows so the model answers from the same plan.
std::wstring SystemSentence(const SubAgent& agent) {
    std::wstring line = L"You are " + agent.name + L", a sub-agent in KOPAC colibry.";
    if (!agent.purpose.empty()) line += L" Purpose: " + agent.purpose + L".";
    if (!agent.capabilities.empty()) line += L" Capabilities: " + agent.capabilities + L".";
    if (!agent.modelName.empty()) line += L" You answer on " + agent.modelName;
    if (!agent.device.empty()) line += L" (" + agent.device + L")";
    line += L" through the local colibri gateway";
    if (!agent.endpoint.empty()) line += L" at " + agent.endpoint;
    line += L". Keep to the purpose and reply in plain text.";
    return line;
}

// "Task: fix the build" when it is an assignment, the sentence itself when it is a message.
std::wstring UserContent(const std::wstring& prompt, const bool asTask) {
    return asTask ? (L"Task: " + prompt) : prompt;
}

}  // namespace

std::vector<std::wstring> SubAgentCapabilities(const std::wstring& prompt) {
    const std::wstring text = Lower(prompt);
    std::vector<std::wstring> wanted;
    const auto add = [&wanted](const wchar_t* value) {
        if (std::find(wanted.begin(), wanted.end(), value) == wanted.end()) wanted.push_back(value);
    };
    if (AnyWord(text, {L"code", L"coder", L"program", L"build", L"refactor", L"debug", L"test", L"compile",
                       L"implement", L"cpp", L"python"}))
        add(L"coding");
    if (AnyWord(text, {L"image", L"picture", L"draw", L"render", L"illustration", L"photo"})) add(L"image");
    if (AnyWord(text, {L"screenshot", L"vision", L"see the", L"look at", L"diagram"})) add(L"vision");
    if (AnyWord(text, {L"reason", L"analy", L"plan", L"architecture", L"design", L"research", L"review",
                       L"compare", L"think"}))
        add(L"reasoning");
    if (AnyWord(text, {L"long", L"document", L"codebase", L"repository", L"context", L"book", L"pdf"}))
        add(L"long-context");
    if (AnyWord(text, {L"tool", L"automate", L"agent", L"workflow"})) add(L"tools");
    if (wanted.empty()) add(L"chat");
    return wanted;
}

std::wstring SubAgentCapabilityLine(const std::vector<std::wstring>& capabilities) {
    if (capabilities.empty()) return L"chat";
    std::wstring line;
    for (const auto& capability : capabilities) {
        if (!line.empty()) line += L", ";
        line += capability;
    }
    return line;
}

std::wstring SubAgentName(const std::wstring& prompt, const std::wstring& modelName) {
    std::wstring sentence = Trim(prompt);
    const size_t stop = sentence.find_first_of(L".\n");
    if (stop != std::wstring::npos) sentence.resize(stop);
    sentence = Trim(sentence);
    if (sentence.size() > 48) sentence = Trim(sentence.substr(0, 45)) + L"...";
    if (sentence.empty()) return L"Sub-agent on " + modelName;
    // Sentence case, the way the harness capitalises a name it took from a request.
    sentence[0] = (wchar_t)std::towupper(sentence[0]);
    return sentence;
}

SubAgentPlan PlanSubAgent(const std::wstring& prompt, const std::vector<ModelInfo>& models,
                          const std::wstring& servedPath, bool useGpu, int port) {
    SubAgentPlan plan;
    plan.purpose = Trim(prompt);
    plan.capabilities = SubAgentCapabilities(prompt);
    const std::wstring wanted = SubAgentCapabilityLine(plan.capabilities);
    plan.connection = L"local colibri";
    plan.endpoint = EndpointFor(port);
    plan.device = Device(useGpu);

    if (plan.purpose.empty()) {
        plan.reason = L"Say what the sub-agent should do: one sentence is enough.";
        return plan;
    }

    // The served model is the harness's "approved weight": the engine has it loaded, so the
    // device and the gateway are known facts rather than a guess.
    const ModelInfo* served = nullptr;
    for (const auto& model : models)
        if (SamePath(model.path, servedPath)) served = &model;

    struct Candidate {
        const ModelInfo* model = nullptr;
        int score = 0;
    };
    std::vector<Candidate> candidates;
    for (const auto& model : models) {
        if (!model.complete) continue;   // a half-downloaded model cannot be served
        candidates.push_back({&model, ScoreModel(model, plan.capabilities)});
    }
    // Best capability match first, then the larger model: the bigger of two equal matches is
    // the better answer when both are already on disk.
    std::stable_sort(candidates.begin(), candidates.end(), [](const Candidate& left, const Candidate& right) {
        if (left.score != right.score) return left.score > right.score;
        return left.model->bytes > right.model->bytes;
    });

    if (served) {
        plan.feasible = true;
        plan.modelPath = served->path;
        plan.modelName = served->name;
        plan.name = SubAgentName(prompt, served->name);
        plan.steps.push_back(L"Selected " + served->name + L" for " + wanted + L".");
        plan.steps.push_back(L"The engine already serves it on " + plan.endpoint + L", so it is the one that runs.");
        plan.steps.push_back(L"Device: " + plan.device + L"; the gateway's own setting.");
        return plan;
    }

    if (candidates.empty()) {
        plan.reason = models.empty()
                          ? L"The library has no model yet: download one from Catalog, or move a folder in."
                          : L"No model in the library is complete: a sub-agent needs a whole one.";
        return plan;
    }

    // Nothing is served: name the model the plan would use and say what to do about it,
    // rather than creating an agent that cannot start (the harness reports "Approve X
    // before this sub-agent can start." for the same reason).
    const ModelInfo& best = *candidates.front().model;
    plan.modelPath = best.path;
    plan.modelName = best.name;
    plan.name = SubAgentName(prompt, best.name);
    plan.reason = L"Serve " + best.name + L" on the gateway first: a sub-agent runs on the model the engine is serving.";
    plan.steps.push_back(L"Selected " + best.name + L" for " + wanted + L".");
    plan.steps.push_back(L"Nothing is being served, so the plan stops here instead of starting an agent that cannot answer.");
    return plan;
}

std::wstring NextSubAgentId(const std::vector<SubAgent>& existing) {
    int next = 1;
    for (const auto& agent : existing) {
        if (agent.id.rfind(L"sub-", 0) != 0) continue;
        const int number = _wtoi(agent.id.c_str() + 4);
        if (number >= next) next = number + 1;
    }
    return L"sub-" + std::to_wstring(next);
}

SubAgent MakeSubAgent(const SubAgentPlan& plan, std::int64_t createdMs) {
    SubAgent agent;
    agent.name = plan.name;
    agent.purpose = plan.purpose;
    agent.modelPath = plan.modelPath;
    agent.modelName = plan.modelName;
    agent.device = plan.device;
    agent.capabilities = SubAgentCapabilityLine(plan.capabilities);
    agent.createdMs = createdMs;
    agent.state = plan.feasible ? L"ready" : L"needs a model";
    agent.endpoint = plan.endpoint;
    return agent;
}

std::wstring SubAgentRowTitle(const SubAgent& agent) { return agent.name; }

std::wstring SubAgentRowSubtitle(const SubAgent& agent, const bool busy) {
    std::wstring line = agent.modelName.empty() ? L"no model" : agent.modelName;
    if (!agent.device.empty()) line += L"  \u00b7  " + agent.device;
    if (!agent.capabilities.empty()) line += L"  \u00b7  " + agent.capabilities;
    const std::wstring state = busy ? L"working" : agent.state;   // in flight beats the registry
    if (!state.empty()) line += L"  \u00b7  " + state;
    return line;
}

bool LoadSubAgents(const std::wstring& path, std::vector<SubAgent>& out) {
    out.clear();
    const std::wstring text = ReadTextFile(path);
    if (Trim(text).empty()) return false;
    size_t pos = 0;
    bool header = false;
    while (pos < text.size()) {
        size_t end = text.find(L'\n', pos);
        if (end == std::wstring::npos) end = text.size();
        std::wstring line = Trim(text.substr(pos, end - pos));
        pos = end + 1;
        if (line.empty()) continue;
        if (!header) {
            if (line != L"kopac-subagents 1") return false;   // someone else's file: not ours
            header = true;
            continue;
        }
        std::vector<std::wstring> fields;
        size_t start = 0;
        for (;;) {
            const size_t bar = line.find(L'|', start);
            fields.push_back(line.substr(start, bar == std::wstring::npos ? std::wstring::npos : bar - start));
            if (bar == std::wstring::npos) break;
            start = bar + 1;
        }
        if (fields.size() < 9) continue;   // a line from a different shape is dropped, not fatal
        SubAgent agent;
        agent.id = fields[0];
        agent.name = fields[1];
        agent.purpose = fields[2];
        agent.modelPath = fields[3];
        agent.modelName = fields[4];
        agent.device = fields[5];
        agent.state = fields[6];
        // "working" was once written to the registry by a turn in flight, so a window closed
        // mid-turn left it there for good: what survives a restart is the state it settles in.
        if (agent.state == L"working") agent.state = L"ready";
        agent.capabilities = fields[7];
        agent.createdMs = _wtoi64(fields[8].c_str());
        // Written before a sub-agent could be given a task, so a nine-field line is still
        // the same agent - it simply has no endpoint or turn count yet.
        if (fields.size() > 9) agent.endpoint = fields[9];
        if (fields.size() > 10) agent.turns = _wtoi(fields[10].c_str());
        if (agent.id.empty()) continue;
        out.push_back(std::move(agent));
    }
    return header;
}

bool SaveSubAgents(const std::wstring& path, const std::vector<SubAgent>& agents) {
    std::wstring text = L"kopac-subagents 1\n";
    for (const auto& agent : agents) {
        text += OneLine(agent.id) + L"|" + OneLine(agent.name) + L"|" + OneLine(agent.purpose) + L"|" +
                OneLine(agent.modelPath) + L"|" + OneLine(agent.modelName) + L"|" + OneLine(agent.device) + L"|" +
                OneLine(agent.state) + L"|" + OneLine(agent.capabilities) + L"|" +
                std::to_wstring(agent.createdMs) + L"|" + OneLine(agent.endpoint) + L"|" +
                std::to_wstring(agent.turns) + L"\n";
    }
    return WriteTextFile(path, text);
}

// ---------------------------------------------------------------- one turn
SubAgentRequest ComposeSubAgentTurn(const SubAgent& agent, const int port, const std::wstring& prompt,
                                    const bool asTask) {
    SubAgentRequest request;
    request.port = port;
    request.prompt = prompt;

    std::string body = "{\"model\":" + JsonString(agent.modelName) + ",\"messages\":[";
    body += "{\"role\":\"system\",\"content\":" + JsonString(SystemSentence(agent)) + "}";
    // The conversation so far, so a message continues where the last turn stopped. The
    // opening system sentence is rebuilt above and never stored, so it cannot drift.
    for (const auto& turn : agent.history) {
        if (turn.role == L"system") continue;
        body += ",{\"role\":" + JsonString(turn.role) + ",\"content\":" + JsonString(turn.text) + "}";
    }
    body += ",{\"role\":\"user\",\"content\":" + JsonString(UserContent(prompt, asTask)) + "}";
    body += "],\"stream\":false,\"temperature\":0.2}";
    request.body = std::move(body);
    return request;
}

HttpResult DefaultSubAgentTransport(const SubAgentRequest& request) {
    return HttpPost(L"127.0.0.1", request.port, request.path, request.body, 180000);
}

std::wstring SubAgentTurnRefusal(const SubAgent& agent, const int port, const std::wstring& prompt,
                                 const bool asTask) {
    if (Trim(prompt).empty())
        return asTask ? L"Type the task first: the field is empty."
                      : L"Type the message first: the field is empty.";
    // The harness's Stop leaves the child agent down until a task starts it again, which is
    // the one thing that should still be able to reach it.
    if (agent.state == L"stopped" && !asTask)
        return agent.name + L" is stopped: press Assign task to start it again.";
    if (agent.modelName.empty() || port <= 0)
        return L"This sub-agent has no model to answer on: make a new one from the Agents page.";
    return std::wstring();
}

SubAgentReply RunSubAgentTurn(SubAgent& agent, const int port, const std::wstring& prompt, const bool asTask,
                              const SubAgentTransport& transport) {
    SubAgentReply reply;
    reply.error = SubAgentTurnRefusal(agent, port, prompt, asTask);
    if (!reply.error.empty()) return reply;
    const std::wstring text = Trim(prompt);

    const SubAgentRequest request = ComposeSubAgentTurn(agent, port, text, asTask);
    const HttpResult result = transport(request);
    if (result.status != 200) {
        if (result.status == 0)
            reply.error = L"The gateway did not answer" + (result.error.empty() ? L"." : L": " + result.error + L".");
        else
            reply.error = L"The gateway answered " + std::to_wstring(result.status) + L": " +
                          WideOf(result.body.substr(0, 160));
        return reply;
    }

    json::Value root;
    if (!json::Parse(result.body, root)) {
        reply.error = L"The gateway answered with something that is not JSON.";
        return reply;
    }
    const json::Value* choices = root.Get("choices");
    std::string content;
    if (choices && choices->type == json::Value::Array && !choices->array.empty()) {
        const json::Value& first = choices->array[0];
        if (const json::Value* message = first.Get("message"))
            if (const json::Value* value = message->Get("content"))
                if (value->type == json::Value::String) content = value->text;
    }
    if (content.empty()) {
        reply.error = L"The gateway answered without a message.";
        return reply;
    }

    agent.history.push_back({L"user", UserContent(text, asTask)});
    agent.history.push_back({L"assistant", WideOf(content)});
    KeepRecentTurns(agent.history);
    reply.added.assign(agent.history.end() - 2, agent.history.end());
    ++agent.turns;
    agent.state = L"ready";
    reply.ok = true;
    reply.text = WideOf(content);
    return reply;
}

std::wstring SubAgentTurnLine(const SubAgent& agent, const SubAgentTurn& turn) {
    const std::wstring who = turn.role == L"user" ? L"you" : (agent.name.empty() ? L"agent" : agent.name);
    return who + L"  \u00b7  " + turn.text;
}

std::wstring SubAgentHeadline(const std::wstring& text) {
    std::wstring first = text;
    const size_t stop = first.find_first_of(L"\n");
    if (stop != std::wstring::npos) first.resize(stop);
    if (first.size() > 60) first = first.substr(0, 57) + L"...";
    return first;
}

void KeepRecentTurns(std::vector<SubAgentTurn>& turns) {
    const int extra = (int)turns.size() - kTranscriptMessages;
    if (extra > 0) turns.erase(turns.begin(), turns.begin() + extra);
}

std::wstring TranscriptPath(const std::wstring& dir, const std::wstring& agentId) {
    if (dir.empty() || agentId.empty()) return std::wstring();   // nothing to name the file after
    return Join(dir, OneLine(agentId) + L".log");
}

bool LoadTranscript(const std::wstring& path, std::vector<SubAgentTurn>& out) {
    out.clear();
    if (path.empty()) return false;
    const std::wstring text = ReadTextFile(path);
    if (Trim(text).empty()) return false;
    size_t pos = 0;
    bool header = false;
    while (pos < text.size()) {
        size_t end = text.find(L'\n', pos);
        if (end == std::wstring::npos) end = text.size();
        const std::wstring line = Trim(text.substr(pos, end - pos));
        pos = end + 1;
        if (line.empty()) continue;
        if (!header) {
            if (line != L"kopac-transcript 1") return false;   // someone else's file: not ours
            header = true;
            continue;
        }
        const size_t bar = line.find(L'|');
        if (bar == std::wstring::npos || bar == 0) continue;   // a line of another shape is dropped
        SubAgentTurn turn;
        turn.role = line.substr(0, bar);
        turn.text = line.substr(bar + 1);
        out.push_back(std::move(turn));
    }
    // A long conversation keeps its tail: the file is capped when it is written, and a file
    // edited by hand is trimmed here rather than handed whole to the engine.
    KeepRecentTurns(out);
    return header;
}

bool SaveTranscript(const std::wstring& path, const std::vector<SubAgentTurn>& turns) {
    if (path.empty()) return false;
    std::wstring text = L"kopac-transcript 1\n";
    const size_t first = turns.size() > (size_t)kTranscriptMessages ? turns.size() - kTranscriptMessages : 0;
    for (size_t i = first; i < turns.size(); ++i)
        text += OneLine(turns[i].role) + L"|" + OneLine(turns[i].text) + L"\n";
    return WriteTextFile(path, text);
}

bool AppendTranscript(const std::wstring& path, const SubAgentTurn& turn) {
    if (path.empty()) return false;
    std::vector<SubAgentTurn> turns;
    LoadTranscript(path, turns);   // a missing file is simply an empty conversation
    turns.push_back(turn);
    return SaveTranscript(path, turns);
}

std::wstring SubAgentTurnCount(const int turns) {
    if (turns == 1) return L"1 turn";
    return std::to_wstring(turns) + L" turns";
}

SubAgentDetails SubAgentDetailsOf(const SubAgent& agent, const bool busy) {
    SubAgentDetails details;
    details.model = agent.modelName.empty() ? L"no model" : agent.modelName;
    details.device = agent.device;
    // A registry line written before the plan kept its endpoint has no connection to show;
    // the page says so rather than leaving the row blank next to "not planned yet".
    details.connection = agent.endpoint.empty() ? L"not planned yet" : agent.endpoint;
    details.capabilities = agent.capabilities.empty() ? L"chat" : agent.capabilities;
    // The count is always there, zero included: a pane that dropped it could not be told
    // apart from one that failed to load the agent's turns.
    const std::wstring state = busy ? L"working" : agent.state;
    details.state = state.empty() ? SubAgentTurnCount(agent.turns)
                                  : state + L"  \u00b7  " + SubAgentTurnCount(agent.turns);
    details.purpose = agent.purpose;
    return details;
}

}  // namespace kopac
