// regression.cpp - headless regression tests for the colibri shell.
//
// The GUI needs a screen; everything it does does not. This program links the same
// core/json/library/colibri sources the window uses and exercises them without ever
// creating a window: strings and paths, the JSON reader against a real catalog
// payload, the library scan and its file operations inside %TEMP%, process launching
// with timeouts, environment and cancel, HTTP, and the colibri CLI round trip.
//
// Exit code 0 means every check passed. Build and run it with tools/regression.ps1.

#include <aclapi.h>
#include <windows.h>

#include <atomic>
#include <cstdio>
#include <cwchar>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <io.h>
#include <sstream>
#include <string>
#include <vector>

#include "auth.h"
#include "colibri.h"
#include "core.h"
#include "json.h"
#include "layout.h"
#include "library.h"
#include "placement.h"
#include "subagent.h"

using namespace kopac;

namespace {

int g_pass = 0;
int g_fail = 0;
int g_skip = 0;

void Group(const wchar_t* name) {
    std::wprintf(L"\n== %ls ==\n", name);
}

bool Check(bool ok, const wchar_t* what, const std::wstring& detail = L"") {
    if (ok) {
        ++g_pass;
        std::wprintf(L"  ok    %ls\n", what);
        return true;
    }
    ++g_fail;
    std::wprintf(L"  FAIL  %ls", what);
    if (!detail.empty()) std::wprintf(L"   [%ls]", detail.c_str());
    std::wprintf(L"\n");
    return false;
}

void Skip(const wchar_t* what, const std::wstring& why) {
    ++g_skip;
    std::wprintf(L"  skip  %ls   [%ls]\n", what, why.c_str());
}

bool Same(const std::wstring& got, const std::wstring& want, const wchar_t* what) {
    return Check(got == want, what, L"got \"" + got + L"\", wanted \"" + want + L"\"");
}

bool Same8(const std::string& got, const std::string& want, const wchar_t* what) {
    return Check(got == want, what, L"got \"" + Widen(got) + L"\", wanted \"" + Widen(want) + L"\"");
}

bool HasText(const std::wstring& hay, const wchar_t* needle, const wchar_t* what) {
    return Check(hay.find(needle) != std::wstring::npos, what, L"\"" + hay + L"\" lacks \"" + needle + L"\"");
}

std::wstring Tail(const std::wstring& text, int lines) {
    size_t end = text.size();
    int seen = 0;
    while (end > 0 && seen < lines) {
        --end;
        if (text[end] == L'\n') ++seen;
    }
    return Trim(text.substr(end));
}

std::wstring TempRoot() {
    wchar_t tmp[MAX_PATH] = {0};
    GetTempPathW(MAX_PATH, tmp);
    return Join(tmp, L"kopac-regression-" + std::to_wstring(GetCurrentProcessId()));
}

// a fake model folder: one marker file plus a payload of `bytes` bytes
std::wstring MakeModel(const std::wstring& parent, const std::wstring& name, const wchar_t* marker,
                       const std::wstring& json, size_t bytes) {
    std::wstring dir = Join(parent, name);
    EnsureDir(dir);
    if (marker) WriteTextFile(Join(dir, marker), json);
    if (bytes) {
        std::string blob(bytes, 'x');
        std::ofstream f(std::filesystem::path(Join(dir, L"shard-0001.bin")), std::ios::binary);
        f.write(blob.data(), (std::streamsize)blob.size());
    }
    return dir;
}

// ---------------------------------------------------------------- groups
void TestStrings() {
    Group(L"strings, paths and sizes");
    Same(Trim(L"  hello \t\r\n"), L"hello", L"Trim strips whitespace");
    Same(Trim(L"   "), L"", L"Trim of blanks is empty");
    Same(Lower(L"Qwen3-Coder-30B"), L"qwen3-coder-30b", L"Lower folds ASCII case");
    Same(Join(L"C:\\models", L"qwen"), L"C:\\models\\qwen", L"Join adds one backslash");
    Same(Parent(L"C:\\models\\qwen"), L"C:\\models", L"Parent of a model folder");
    Same(Name(L"C:\\models\\qwen"), L"qwen", L"Name is the last component");
    Check(EndsWithNoCase(L"C:\\x\\config.JSON", L".json"), L"EndsWithNoCase ignores case");
    Check(!EndsWithNoCase(L"C:\\x\\config.json", L".bin"), L"EndsWithNoCase rejects other suffixes");

    Same(HumanBytes(0), L"0 B", L"HumanBytes(0)");
    Same(HumanBytes(999), L"999 B", L"HumanBytes(999)");
    Same(HumanBytes(1000), L"1.0 KB", L"HumanBytes(1000)");
    Same(HumanBytes(1024), L"1.0 KB", L"HumanBytes is decimal, not binary");
    Same(HumanBytes(10700000000ULL), L"10.7 GB", L"HumanBytes(10.7 GB)");
    Same(HumanAgo(30), L"just now", L"HumanAgo under a minute");
    Same(HumanAgo(120), L"2 min ago", L"HumanAgo minutes");
    Same(HumanAgo(7200), L"2 h ago", L"HumanAgo hours");
    Same(HumanAgo(172800), L"2 d ago", L"HumanAgo days");

    // the launcher prints UTF-8, the window draws UTF-16
    const std::string cyrillic = u8"\u041f\u0440\u0438\u0432\u0435\u0442, \u043c\u0438\u0440";
    const std::wstring wideCyrillic = L"\u041f\u0440\u0438\u0432\u0435\u0442, \u043c\u0438\u0440";
    Same(Widen(cyrillic), wideCyrillic, L"Widen decodes UTF-8");
    Same8(Narrow(wideCyrillic), cyrillic, L"Narrow encodes UTF-8");
    const std::wstring modelPath = L"c:\\\u043c\u043e\u0434\u0435\u043b\u044c";   // c:\модель
    Same(Widen(Narrow(modelPath)), modelPath, L"a Cyrillic path survives the round trip");
}

void TestJson() {
    Group(L"JSON reader");
    json::Value v;
    Check(json::Parse(R"({"id":"qwen3-coder-30b","download_gb":19.4,"fits":true,"note":null})", v),
          L"a flat object parses");
    Check(v.type == json::Value::Object, L"the root is an object");
    Same(Widen(v.Str("id")), L"qwen3-coder-30b", L"Str reads a string");
    Check(v.Num("download_gb") == 19.4, L"Num reads a decimal", std::to_wstring(v.Num("download_gb")));
    Check(v.Bool("fits"), L"Bool reads true");
    Check(v.Has("note") && v.Get("note")->type == json::Value::Null, L"null is kept as a null value");
    Check(v.Bool("missing", true), L"Bool falls back when the key is absent");
    Check(v.Num("missing", 7) == 7, L"Num falls back when the key is absent");
    Same(Widen(v.Str("missing", "fallback")), L"fallback", L"Str falls back when the key is absent");

    json::Value nested;
    Check(json::Parse(R"({"estimate":{"tok_s":44,"where":"gpu"},"arch":["a","b"],"empty":[],"obj":{}})", nested),
          L"nested objects and arrays parse");
    const json::Value* est = nested.Get("estimate");
    Check(est && est->Num("tok_s") == 44, L"a nested number");
    Same(Widen(est ? est->Str("where") : std::string()), L"gpu", L"a nested string");
    Check(nested.Get("arch") && nested.Get("arch")->array.size() == 2, L"array length");
    Same(Widen(nested.Get("arch")->array[1].text), L"b", L"array element");
    Check(nested.Get("empty")->type == json::Value::Array, L"an empty array is an array");
    Check(nested.Get("obj")->type == json::Value::Object, L"an empty object is an object");
    Check(nested.Get("nope") == nullptr, L"a missing key is null");

    json::Value escapes;
    Check(json::Parse(R"({"s":"a\"b\\c\nd\u00e9\u0416"})", escapes), L"escapes parse");
    Same(Widen(escapes.Str("s")), L"a\"b\\c\nd\u00e9\u0416", L"escape sequences decode, including \\u");

    json::Value numbers;
    Check(json::Parse(R"({"e":1.5e3,"neg":-2,"zero":0})", numbers), L"exponents parse");
    Check(numbers.Num("e") == 1500, L"1.5e3 is 1500", std::to_wstring(numbers.Num("e")));
    Check(numbers.Num("neg") == -2, L"a negative number");
    Check(numbers.Num("zero") == 0, L"zero is a number, not a missing key");

    json::Value junk;
    Check(!json::Parse("", junk), L"empty input is rejected");
    Check(!json::Parse("   ", junk), L"blank input is rejected");
    Check(!json::Parse("{", junk), L"an unclosed object is rejected");
    Check(!json::Parse("[1,", junk), L"an unclosed array is rejected");
    Check(!json::Parse("{\"a\":}", junk), L"a missing value is rejected");
    Check(!json::Parse("{\"a\" 1}", junk), L"a missing colon is rejected");
    Check(!json::Parse("tru", junk), L"a partial literal is rejected");
    Check(!json::Parse("{\"a\":1} trailing", junk), L"trailing garbage is rejected");
    Check(!json::Parse("{\"a\":1.2.3}", junk), L"a malformed number is rejected");
    Check(json::Parse(" {\"a\":1}\r\n", junk), L"surrounding whitespace is allowed");

    // the shape `coli setup --list --json` actually returns
    const char* payload = R"([
      {"id":"qwen3-coder-30b","name":"Qwen3-Coder-30B-A3B","family":"qwen3_moe",
       "summary":"coding model with tool calls","status":"ready","runs":"~44 tok/s",
       "download_gb":19.4,"ram_min_gb":8,"ram_good_gb":18,"fits":true,"recommended":false,
       "estimate":{"tok_s":44,"where":"GPU"}},
      {"id":"big","name":"Too Big","fits":false,"reason":"needs 64 GB of RAM"}
    ])";
    json::Value report;
    Check(json::Parse(payload, report), L"a catalog payload parses");
    Check(report.type == json::Value::Array && report.array.size() == 2, L"the payload is an array of two");
    const json::Value& first = report.array[0];
    Same(Widen(first.Str("family")), L"qwen3_moe", L"catalog family");
    Check(first.Bool("fits"), L"catalog fits");
    Same(Widen(first.Get("estimate")->Str("where")), L"GPU", L"the estimate block");
    Check(!report.array[1].Bool("fits", true), L"a model that does not fit");
    Same(Widen(report.array[1].Str("reason")), L"needs 64 GB of RAM", L"the reason for not fitting");
}

void TestTheme() {
    Group(L"following Windows' app theme");
    Check(DarkThemeFrom(false, 1), L"no AppsUseLightTheme value means dark");
    Check(!DarkThemeFrom(true, 1), L"apps in light mode picks the light palette");
    Check(DarkThemeFrom(true, 0), L"apps in dark mode picks the dark palette");

    // The live read has to agree with the value it comes from. Asking the registry again
    // here is the check: a wrong key or a misread DWORD would disagree.
    DWORD light = 0, size = sizeof(light);
    bool have = false;
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
                      L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", 0,
                      KEY_QUERY_VALUE, &key) == ERROR_SUCCESS) {
        if (RegQueryValueExW(key, L"AppsUseLightTheme", nullptr, nullptr, (BYTE*)&light, &size) ==
            ERROR_SUCCESS)
            have = true;
        RegCloseKey(key);
    }
    Check(SystemPrefersDarkTheme() == DarkThemeFrom(have, light),
          L"the live setting agrees with the registry", SystemPrefersDarkTheme() ? L"dark" : L"light");
}

void TestLogFilter() {
    Group(L"the log filter");
    const std::wstring log = L"loading model\nREADY on 127.0.0.1:8000\nGET /health 200\n";
    Same(FilterLog(log, L""), log, L"an empty filter shows the whole log");
    Same(FilterLog(log, L"ready"), L"READY on 127.0.0.1:8000\n", L"the filter folds case and keeps only matches");
    HasText(FilterLog(log, L"/health"), L"GET /health", L"a filter matches anywhere in a line");
    HasText(FilterLog(log, L"nothing-like-this"), L"no line matches", L"a filter that matches nothing says so");
    Same(FilterLog(L"", L"x"), L"no line matches \"x\"", L"an empty log with a filter says so too");
    Same(FilterLog(log, L"   "), log, L"a blank filter is no filter");
}

void TestFilesAndTree(const std::wstring& root) {
    Group(L"file helpers and tree operations");
    std::wstring work = Join(root, L"tree");
    const std::wstring config = L"{\"model_type\":\"x\"}";
    std::wstring src = MakeModel(work, L"src", L"config.json", config, 4096);
    Check(DirExists(src), L"EnsureDir created the folder");
    const unsigned long long srcBytes = 4096 + config.size();   // payload plus the marker file
    Check(DirSize(src) == srcBytes, L"DirSize counts every file", std::to_wstring(DirSize(src)));
    Check(DiskFree(work) > 0, L"DiskFree reports space");
    Check(DiskTotal(work) >= DiskFree(work), L"DiskTotal is at least the free space");

    Check(WriteTextFile(Join(src, L"nested\\deep.txt"), L"hello"), L"WriteTextFile creates parents");
    Same(ReadTextFile(Join(src, L"nested\\deep.txt")), L"hello", L"ReadTextFile round trip");
    Same(ReadTextFile(Join(src, L"missing.txt")), L"", L"ReadTextFile of a missing file is empty");

    std::wstring copy = Join(work, L"copy");
    std::vector<float> progress;
    Check(CopyTree(src, copy, [&](float p, const std::wstring&) { progress.push_back(p); }, nullptr, nullptr),
          L"CopyTree copies a folder");
    Check(DirSize(copy) == DirSize(src), L"the copy has the same size");
    Check(!progress.empty() && progress.back() == 1.f, L"CopyTree reports 1.0 at the end");

    std::wstring moved = Join(work, L"moved");
    Check(MoveTree(copy, moved, nullptr, nullptr, nullptr), L"MoveTree renames within a volume");
    Check(!DirExists(copy) && DirExists(moved), L"the source is gone after the move");

    std::wstring err;
    Check(!MoveTree(moved, src, nullptr, nullptr, &err), L"MoveTree refuses to merge into an existing folder");
    Same(err, L"a folder with that name already exists", L"the collision message");
    Check(DirExists(moved) && DirExists(src), L"both folders survive the refusal");

    std::atomic<bool> cancelled{true};
    std::wstring cancelErr;
    Check(!DeleteTree(moved, nullptr, &cancelled, &cancelErr), L"DeleteTree honours cancel");
    Same(cancelErr, L"cancelled", L"the cancel is reported");
    cancelled = false;
    Check(DeleteTree(moved, nullptr, &cancelled, &cancelErr), L"DeleteTree removes the folder", cancelErr);
    Check(!DirExists(moved), L"the folder is really gone");
    Check(!DeleteTree(moved, nullptr, nullptr, &cancelErr), L"deleting twice fails cleanly");
}

void TestLibrary(const std::wstring& root) {
    Group(L"model library");
    std::wstring lib = Join(root, L"library");
    EnsureDir(lib);
    const std::wstring alphaJson = L"{\"model_type\":\"qwen3_moe\"}";
    std::wstring alpha = MakeModel(lib, L"alpha", L"config.json", alphaJson, 2048);
    std::wstring beta = MakeModel(lib, L"beta", L"gguf.json", L"{}", 512);
    std::wstring gamma = MakeModel(lib, L"gamma", L"model_index.json", L"{}", 256);
    MakeModel(lib, L"notes", nullptr, L"", 128);       // no marker file: not a model
    MakeModel(lib, L".hidden", L"config.json", L"{}", 16);
    std::wstring outside = MakeModel(root, L"outside", L"config.json", L"{\"model_type\":\"llama\"}", 64);

    std::vector<std::wstring> savedRoots = g_set.roots;
    g_set.roots = {lib};

    Check(ContainsModel(alpha), L"a config.json folder is a model");
    Check(ContainsModel(beta), L"a gguf.json folder is a model");
    Check(ContainsModel(gamma), L"a model_index.json folder is a model");
    Check(!ContainsModel(Join(lib, L"notes")), L"a folder without a marker is not a model");

    std::vector<ModelInfo> models;
    ScanModels(models);
    Check(models.size() == 3, L"ScanModels finds the three models", std::to_wstring(models.size()));
    std::vector<std::wstring> snapshot = {lib};
    std::vector<ModelInfo> fromSnapshot;
    ScanModels(fromSnapshot, &snapshot);
    Check(fromSnapshot.size() == models.size(), L"ScanModels scans an explicit root snapshot (worker thread)");
    bool sawAlpha = false, sawBeta = false, sawGamma = false;
    for (const auto& m : models) {
        if (m.name == L"alpha") {
            sawAlpha = true;
            Check(m.complete, L"a config.json model is complete");
            Check(m.bytes == 2048 + alphaJson.size(), L"the model size is its whole folder", std::to_wstring(m.bytes));
            Same(m.family, L"qwen3_moe", L"the family comes from model_type");
        }
        if (m.name == L"beta") sawBeta = true;
        if (m.name == L"gamma") {
            sawGamma = true;
            Check(!m.complete, L"a model_index-only folder is incomplete");
        }
    }
    Check(sawAlpha && sawBeta && sawGamma, L"all three appear by name");

    // adding a root that is already there, or that does not exist, must not write settings
    std::wstring addErr;
    Check(!AddLibraryRoot(lib, &addErr), L"a duplicate library root is refused");
    Same(addErr, L"that folder is already in the library", L"the duplicate message");
    addErr.clear();
    Check(!AddLibraryRoot(Join(root, L"nope"), &addErr), L"a missing library root is refused");
    Same(addErr, L"that folder does not exist", L"the missing-folder message");

    // link a model that lives elsewhere into the library
    Job linkJob;
    std::wstring linkErr;
    Check(LinkModelIn(outside, linkJob, &linkErr), L"LinkModelIn junctions a model in", linkErr);
    std::wstring linkPath = Join(lib, L"outside");
    Check(DirExists(linkPath), L"the junction exists");
    Check((GetFileAttributesW(linkPath.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT) != 0, L"the junction is a reparse point");
    models.clear();
    ScanModels(models);
    bool linkedSeen = false, linkedFlag = false;
    for (const auto& m : models)
        if (m.name == L"outside") {
            linkedSeen = true;
            linkedFlag = m.isLink;
        }
    Check(linkedSeen && linkedFlag, L"ScanModels marks the junction as a link");
    linkErr.clear();
    Check(!LinkModelIn(outside, linkJob, &linkErr), L"linking the same name twice is refused");
    HasText(linkErr, L"already in the library", L"the duplicate-link message");

    // move a model into the library, then move it back out
    Job moveJob;
    std::wstring moveErr;
    std::wstring mover = MakeModel(root, L"mover", L"config.json", L"{\"model_type\":\"gemma3\"}", 128);
    Check(MoveModelIn(mover, moveJob, &moveErr), L"MoveModelIn brings a model in", moveErr);
    Check(DirExists(Join(lib, L"mover")) && !DirExists(mover), L"the model moved and the source is gone");

    std::wstring dest = Join(root, L"elsewhere");
    EnsureDir(dest);
    Check(MoveModel(Join(lib, L"mover"), dest, moveJob, &moveErr), L"MoveModel sends it to another folder", moveErr);
    Check(DirExists(Join(dest, L"mover")), L"the model arrived");
    moveErr.clear();
    Check(!MoveModel(Join(dest, L"missing"), dest, moveJob, &moveErr), L"moving a missing model fails");
    moveErr.clear();
    Check(!MoveModel(Join(dest, L"mover"), Join(root, L"nope"), moveJob, &moveErr), L"moving to a missing folder fails");
    Same(moveErr, L"that destination does not exist", L"the missing-destination message");

    // delete only inside a library root
    Job delJob;
    std::wstring delErr;
    std::wstring trashed;
    Check(!DeleteModel(Join(dest, L"mover"), trashed, delJob, &delErr),
          L"DeleteModel refuses a path outside the library");
    HasText(delErr, L"outside the library", L"the refusal explains itself");
    Check(DirExists(Join(dest, L"mover")), L"the model outside the library survived");
    delErr.clear();
    Check(DeleteModel(alpha, trashed, delJob, &delErr), L"DeleteModel moves the model to the trash", delErr);
    Check(!DirExists(alpha), L"the model folder is gone from the library");
    Check(FileExists(Join(trashed, L"config.json")), L"its files are in the trash folder");
    HasText(trashed, L".kopac-trash", L"the trash path is inside the library root");
    std::vector<ModelInfo> afterDelete;
    ScanModels(afterDelete);
    bool resurrected = false;
    for (const auto& m : afterDelete)
        if (Lower(m.path) == Lower(alpha)) resurrected = true;
    Check(!resurrected, L"the scan does not list a trashed model");

    delErr.clear();
    Check(!RestoreModel(trashed, Join(Join(lib, L"missing"), L"nowhere"), delJob, &delErr),
          L"RestoreModel refuses a folder that no longer exists");
    delErr.clear();
    Check(RestoreModel(trashed, alpha, delJob, &delErr), L"Undo puts the model back", delErr);
    Check(DirExists(Join(alpha, L"config.json")) || FileExists(Join(alpha, L"config.json")),
          L"the restored folder has its files");
    std::vector<ModelInfo> afterUndo;
    ScanModels(afterUndo);
    bool back = false;
    for (const auto& m : afterUndo)
        if (Lower(m.path) == Lower(alpha)) back = true;
    Check(back, L"the scan lists the restored model again");
    delErr.clear();
    std::wstring trashedLink;
    Check(DeleteModel(linkPath, trashedLink, delJob, &delErr), L"DeleteModel moves the junction to the trash", delErr);
    Check(DirExists(outside), L"the linked model itself survived");

    g_set.roots = savedRoots;
}

void TestIntegrity(const std::wstring& root) {
    Group(L"model integrity and disk room");
    std::wstring work = Join(root, L"integrity");
    EnsureDir(work);
    std::error_code ec;

    // a model coli finished: the manifest lists every file it left behind
    std::wstring whole = Join(work, L"whole");
    EnsureDir(whole);
    const std::wstring cfg = L"{\"model_type\":\"x\"}";
    WriteTextFile(Join(whole, L"config.json"), cfg);
    auto put1000 = [&](size_t bytes) {
        std::string blob(bytes, 'g');
        std::ofstream f(std::filesystem::path(Join(whole, L"model.gguf")), std::ios::binary | std::ios::trunc);
        f.write(blob.data(), (std::streamsize)blob.size());
    };
    put1000(1000);
    auto writeManifest = [&](bool complete, int configSize, int ggufSize) {
        std::wstring text = L"{\"repo\":\"someone/model\",\"complete\":" +
                            std::wstring(complete ? L"true" : L"false") +
                            L",\"files\":[{\"path\":\"config.json\",\"size\":" + std::to_wstring(configSize) +
                            L"},{\"path\":\"model.gguf\",\"size\":" + std::to_wstring(ggufSize) + L"}]}";
        return WriteTextFile(Join(whole, L".colibri-download.json"), text);
    };
    Check(writeManifest(true, (int)cfg.size(), 1000), L"a download manifest can be written");

    Job job;
    CheckResult r;
    std::wstring err;
    Check(CheckModel(whole, r, job, &err), L"CheckModel runs on a whole model", err);
    Check(r.ok && r.hasManifest && r.files == 2 && r.missing == 0 && r.wrongSize == 0,
          L"a complete model matches its manifest", r.detail);
    HasText(r.detail, L"2 files match the download manifest", L"the verdict counts the files");

    // what a download that stopped early looks like
    put1000(400);
    Check(CheckModel(whole, r, job, &err), L"CheckModel reads a shortened file", err);
    Check(!r.ok && r.wrongSize == 1 && r.missing == 0, L"a short file is not a match", r.detail);
    HasText(r.problem, L"model.gguf is 400 B of 1.0 KB", L"the problem names the file and both sizes");

    std::filesystem::remove(std::filesystem::path(Join(whole, L"model.gguf")), ec);
    Check(CheckModel(whole, r, job, &err), L"CheckModel reads a model with a file missing", err);
    Check(!r.ok && r.missing == 1, L"the missing file is counted", r.detail);
    HasText(r.problem, L"is missing", L"the problem says the file is missing");

    // coli writes complete:false while it is still fetching
    writeManifest(false, (int)cfg.size(), 0);
    Check(CheckModel(whole, r, job, &err), L"CheckModel reads an unfinished manifest", err);
    Check(!r.ok, L"a manifest that says incomplete fails the check");

    // A folder whose download stopped cannot serve, and Start asks this before it runs
    // anything: the engine would die on a missing shard with only an exit status.
    std::wstring half = MakeModel(work, L"half", L"config.json", cfg, 1000);
    Check(IncompleteDownload(half).empty(), L"a finished folder has nothing to report");
    WriteTextFile(Join(half, L"model-00007.safetensors.part"), L"the bytes it got");
    HasText(IncompleteDownload(half), L"model-00007.safetensors.part is still a .part file",
            L"a .part file is named by the folder's own warning");
    HasText(IncompleteDownload(half), L"Repair fetches it", L"the warning says what fixes it");
    std::filesystem::remove(std::filesystem::path(Join(half, L"model-00007.safetensors.part")), ec);
    Check(IncompleteDownload(half).empty(), L"removing the .part file clears the warning");

    WriteTextFile(Join(half, L".colibri-download.json"),
                  L"{\"repo\":\"someone/model\",\"complete\":false,\"files\":[]}");
    HasText(IncompleteDownload(half), L"marked itself incomplete", L"an unfinished manifest is reported");
    WriteTextFile(Join(half, L".colibri-download.json"),
                  L"{\"repo\":\"someone/model\",\"complete\":true,\"files\":[]}");
    Check(IncompleteDownload(half).empty(), L"a finished manifest clears the warning");

    // a model somebody moved in by hand: no manifest, so only the folder is checked
    std::wstring hand = MakeModel(work, L"hand", L"config.json", L"{\"model_type\":\"llama\"}", 512);
    Check(CheckModel(hand, r, job, &err), L"CheckModel reads a hand-made model", err);
    Check(r.ok && !r.hasManifest && r.files == 0, L"a model without a manifest passes on structure", r.detail);
    HasText(r.detail, L"no download manifest", L"the verdict says what it could not compare");

    std::wstring broken = MakeModel(work, L"broken", L"config.json", L"not json at all", 64);
    Check(CheckModel(broken, r, job, &err), L"CheckModel reads a broken descriptor", err);
    Check(!r.ok, L"a descriptor that is not JSON fails");
    HasText(r.problem, L"not readable JSON", L"the problem names the descriptor");

    std::wstring empty = MakeModel(work, L"empty", L"config.json", L"{}", 0);
    WriteTextFile(Join(empty, L"model.gguf"), L"");
    Check(CheckModel(empty, r, job, &err), L"CheckModel reads an empty weights file", err);
    Check(!r.ok, L"an empty weights file fails the check");
    HasText(r.problem, L"is empty", L"the problem says which file is empty");

    err.clear();
    Check(!CheckModel(Join(work, L"nowhere"), r, job, &err), L"a folder that is gone fails cleanly");
    HasText(err, L"folder is gone", L"the failure explains itself");

    // moves: a rename needs no room, a copy does
    Check(!MoveNeedsCopy(work, Join(work, L"into")), L"two folders on one volume move without a copy");
    Check(MoveNeedsCopy(work, L"Z:\\models\\x"), L"another drive is a copy");
    std::wstring room;
    Check(CheckRoomFor(work, 1, &room), L"a byte fits anywhere");
    Check(!CheckRoomFor(work, DiskFree(work) + 1000000000000ULL, &room), L"more than the disk has does not fit");
    HasText(room, L"not enough space", L"the refusal says why");

    // which catalog entry a folder belongs to, so Repair knows what to ask coli for
    CatalogEntry qwen;
    qwen.id = L"qwen3-8b-gguf";
    qwen.name = L"Qwen3 8B";
    CatalogEntry instruct;
    instruct.id = L"qwen3-8b-instruct";
    instruct.name = L"Qwen3 8B Instruct";
    std::vector<CatalogEntry> one = {qwen};
    std::vector<CatalogEntry> two = {qwen, instruct};
    Same(CatalogIdForFolder(L"qwen3-8b", one), L"qwen3-8b-gguf", L"a folder named after the entry maps to its id");
    Same(CatalogIdForFolder(L"qwen3-8b-gguf", one), L"qwen3-8b-gguf", L"a folder named after the id maps to it");
    Same(CatalogIdForFolder(L"Qwen3 8B", one), L"qwen3-8b-gguf", L"spacing and case do not matter");
    Same(CatalogIdForFolder(L"mystery", one), L"", L"an unknown folder maps to nothing");
    Same(CatalogIdForFolder(L"qwen3", two), L"", L"a folder two entries could own is not guessed");
}

void TestSettings(const std::wstring& root) {
    Group(L"settings file");
    std::wstring dir = Join(root, L"settings");
    std::wstring file = Join(dir, L"settings.ini");

    Settings saved;
    saved.python = L"py -3";
    saved.colibriRoot = L"D:\\colibri-main";
    saved.port = 8123;
    saved.servePid = 4242;
    saved.lastModel = L"c:\\\u043c\u043e\u0434\u0435\u043b\u0438\\qwen";
    saved.agentFolder = L"c:\\work";
    saved.useGpu = false;
    saved.winX = 120;
    saved.winY = 90;
    saved.winW = 1440;
    saved.winH = 900;
    saved.maximized = true;
    saved.page = 3;
    saved.updateUrl = L"https://example.org/kopac";
    saved.idleLock = true;
    saved.roots = {L"C:\\models", L"D:\\more models"};
    saved.Save(file);
    Check(FileExists(file), L"settings are written to the given path");

    Settings back;
    back.Load(file);
    Same(back.python, L"py -3", L"python survives the round trip");
    Same(back.colibriRoot, L"D:\\colibri-main", L"the colibri folder survives");
    Check(back.port == 8123 && back.servePid == 4242, L"ports and pids survive");
    Same(back.lastModel, saved.lastModel, L"a Cyrillic model path survives");
    Same(back.agentFolder, L"c:\\work", L"the agent folder survives");
    Check(!back.useGpu, L"the GPU switch survives");
    Check(back.winX == 120 && back.winY == 90, L"the window position survives");
    Check(back.winW == 1440 && back.winH == 900, L"the window size survives");
    Check(back.maximized, L"the maximized state survives");
    Check(back.page == 3, L"the last page survives");
    Same(back.updateUrl, L"https://example.org/kopac", L"the update address survives");
    Check(back.idleLock, L"the idle lock option survives");
    Check(back.roots.size() == 2 && back.roots[1] == L"D:\\more models", L"every library root survives");

    Settings fresh;
    fresh.Load(Join(dir, L"missing.ini"));
    Check(fresh.port == 8000 && fresh.python == L"python", L"a missing file falls back to defaults");
    Check(fresh.roots.size() == 1, L"a missing file gets the default library root");
    Check(fresh.winW == 0 && fresh.winX == -1, L"no placement without a file");
    Check(!fresh.idleLock, L"the idle lock is off by default");

    std::wstring offFile = Join(dir, L"offscreen.ini");
    WriteTextFile(offFile, L"winx=30000\nwiny=30000\nwinw=1200\nwinh=800\npage=2\nroot=C:\\models\n");
    Settings off;
    off.Load(offFile);
    Check(off.winW == 0 && off.winX == -1, L"a placement on no monitor is forgotten");
    Check(off.page == 2, L"the page is still read next to it");

    std::wstring messyFile = Join(dir, L"messy.ini");
    WriteTextFile(messyFile, L"garbage with no equals sign\n=orphan value\nPORT=9001\nwinw=abc\n");
    Settings messy;
    messy.Load(messyFile);
    Check(messy.port == 9001, L"keys are case-insensitive", std::to_wstring(messy.port));
    Check(messy.python == L"python", L"junk lines are ignored");
    Check(messy.winW == 0, L"a non-numeric size is dropped");

    Check(RectOnScreen(100, 100, 1200, 800), L"a normal rectangle is on screen");
    Check(!RectOnScreen(30000, 30000, 1200, 800), L"a rectangle beyond every monitor is not");
    Check(!RectOnScreen(0, 0, 0, 0), L"an empty rectangle is not on screen");

    // What a placement looks like after the monitor it was on has been unplugged: the
    // body may still overlap the desktop, but the title bar is out of reach.
    const int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    const int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    Check(!RectOnScreen(vx - 2400, vy + 100, 4000, 700),
          L"a title strip off the desktop is dropped even when the body overlaps it");
    Check(RectOnScreen(vx + 40, vy + 40, 1200, 800), L"a title strip on the desktop is kept");
    Check(!RectOnScreen(vx + 40, vy - 4000, 1200, 800), L"a title strip above the desktop is dropped");

    // The footer - the version link and the update check - is painted at the bottom of the
    // client, so a window that leaves the work area hides it under the taskbar.
    {
        const RECT area{0, 0, 1920, 1040};
        int x = 60, y = 40, w = 1770, h = 1185;   // the design size at 150% on a 1080p screen
        Check(FitToWorkArea(area, x, y, w, h), L"a window taller than the work area is shortened");
        Check(x == 60 && y == 0 && w == 1770 && h == 1040, L"only what the screen cannot show is taken away",
              std::to_wstring(w) + L"x" + std::to_wstring(h) + L" at " + std::to_wstring(y));
    }
    {
        const RECT area{0, 0, 1366, 728};
        int x = 0, y = 0, w = 1770, h = 1185;   // 150% on a 1366x768 laptop
        FitToWorkArea(area, x, y, w, h);
        Check(w == 1366 && h == 728 && x == 0 && y == 0, L"a window bigger than a small screen fits it",
              std::to_wstring(w) + L"x" + std::to_wstring(h));
    }
    {
        const RECT area{1920, 0, 3840, 1040};   // a second monitor to the right
        int x = 3000, y = 300, w = 1180, h = 790;
        FitToWorkArea(area, x, y, w, h);
        Check(x == 2660 && y == 250 && w == 1180 && h == 790, L"a window hanging off an edge slides inside it",
              std::to_wstring(x) + L"," + std::to_wstring(y));
    }
    {
        const RECT area{0, 0, 1920, 1040};
        int x = 100, y = 100, w = 1180, h = 790;
        Check(!FitToWorkArea(area, x, y, w, h), L"a window that already fits is left alone");
    }

    std::wstring away = Join(dir, L"away-monitor.ini");
    WriteTextFile(away, L"winx=30000\nwiny=200\nwinw=1200\nwinh=800\nmaximized=1\npage=1\n");
    Settings gone;
    gone.Load(away);
    Check(gone.winW == 0 && gone.winX == -1, L"a placement on a monitor that no longer exists is dropped");
    Check(!gone.maximized, L"and it does not come back maximized");
    Check(gone.page == 1, L"the page is still restored beside it");
}

void TestPortabilityAndReset(const std::wstring& root) {
    Group(L"settings that travel, and a reset that leaves the models alone");
    std::wstring dir = Join(root, L"portability");
    EnsureDir(dir);

    // Export is the settings file, so importing is the loader that already exists: no
    // second format to keep in step with the first.
    Settings s;
    s.python = L"py -3";
    s.colibriRoot = L"D:\\colibri-main";
    s.port = 8123;
    s.useGpu = false;
    s.roots = {Join(root, L"models-a"), L"E:\\models-b"};
    s.RememberServe(L"Qwen3-8B", true, 8123);
    const std::wstring exported = Join(dir, L"exported.ini");
    s.Save(exported);
    Check(FileExists(exported), L"an export is written where it was asked for");

    Settings other;   // another PC
    other.Load(exported);
    Same(other.python, L"py -3", L"the launcher travels");
    Same(other.colibriRoot, L"D:\\colibri-main", L"the colibri folder travels");
    Check(other.port == 8123, L"the port travels");
    Check(!other.useGpu, L"the GPU switch travels");
    Check(other.roots.size() == 2 && other.roots[1] == L"E:\\models-b",
          L"both library folders travel, in order");
    Same(other.ServeFlags(L"qwen3-8b"), L"gpu=1;port=8123", L"the per-model serve flags travel");

    Check(LooksLikeSettings(ReadTextFile(exported)), L"an exported file is recognised as settings");
    Check(!LooksLikeSettings(L"" ), L"an empty file is not");
    Check(!LooksLikeSettings(L"notes\nto myself\nnothing to see\n"),
          L"a text file picked by mistake is not");
    Check(LooksLikeSettings(L"  PORT=9001 \n"), L"a hand-written line counts as settings");
    Check(LooksLikeSettings(L"root=C:\\models\n"), L"so does a lone library folder");

    // The reset: the three files of this PC go, the log and the models stay.
    std::wstring home = Join(dir, L"home");
    EnsureDir(Join(home, L"logs"));
    EnsureDir(Join(root, L"models-a"));
    WriteTextFile(Join(home, L"settings.ini"), L"port=8000\n");
    WriteTextFile(Join(home, L"remembered.txt"), L"ada@example.com\n");
    WriteTextFile(Join(home, L"accounts.txt"), L"sealed accounts");
    WriteTextFile(Join(home, L"logs\\serve.log"), L"engine ready on 8000\n");
    WriteTextFile(Join(root, L"models-a\\config.json"), L"{}\n");

    std::wstring failed;
    const int removed = ResetAppData(home, &failed);
    Check(removed == 3, L"the reset removes the settings, the remembered sign-in and the account",
          std::to_wstring(removed) + L" file(s)");
    Check(failed.empty(), L"and nothing was left stuck");
    Check(!FileExists(Join(home, L"settings.ini")), L"no settings are left behind");
    Check(!FileExists(Join(home, L"remembered.txt")), L"no remembered account is left behind");
    Check(!FileExists(Join(home, L"accounts.txt")), L"no account store is left behind");
    Check(FileExists(Join(home, L"logs\\serve.log")), L"the engine log stays");
    Check(FileExists(Join(root, L"models-a\\config.json")), L"the models stay where they are");

    failed.clear();
    Check(ResetAppData(home, &failed) == 0, L"a second reset has nothing left to do");
    Check(failed.empty(), L"and does not invent a failure");
    Check(ResetAppData(Join(dir, L"never-existed"), &failed) == 0,
          L"resetting a folder that was never there is not an error");
}

void TestAgents(const std::wstring& root) {
    Group(L"agents, as the reference reports them");
    // The shape `ui/agents.py`'s detect() answers with: a Windows agent, one found in WSL
    // that Windows has too, and one that is not installed at all.
    const std::string detected =
        "{\"agents\": ["
        "{\"id\": \"pi\", \"name\": \"Pi\", \"installed\": true, \"where\": \"windows\", "
        "\"path\": \"C:\\\\bin\\\\pi.cmd\", \"wired\": true, \"both\": false},"
        "{\"id\": \"claude\", \"name\": \"Claude Code\", \"installed\": true, \"where\": \"wsl\", "
        "\"path\": \"/usr/local/bin/claude\", \"wired\": true, \"both\": true},"
        "{\"id\": \"hermes\", \"name\": \"Hermes\", \"installed\": false, \"where\": null, "
        "\"path\": null, \"wired\": false, \"both\": false}"
        "], \"win\": {\"home\": \"C:\\\\Users\\\\someone\"}, \"wsl\": {\"distro\": \"Ubuntu\"}}";
    std::vector<AgentInfo> agents;
    Check(ParseAgentList(detected, agents), L"the reference's answer is read");
    Check(agents.size() == 3, L"every agent it lists comes through", std::to_wstring(agents.size()));
    Check(agents[0].id == L"pi" && agents[0].where == L"windows" && agents[0].wired,
          L"a Windows agent keeps its place and its state");
    Check(agents[1].where == L"wsl" && agents[1].both,
          L"an agent in WSL says so, and that Windows has it as well");
    Same(agents[1].exe, L"/usr/local/bin/claude", L"its path is kept as the reference spells it");
    Check(!agents[2].installed && !agents[2].wired,
          L"an agent that is not installed is still listed, marked as such");

    // A bad answer clears what the caller was holding rather than leaving a stale list.
    std::vector<AgentInfo> junk;
    AgentInfo stale;
    stale.id = L"stale";
    junk.push_back(stale);
    Check(!ParseAgentList("not json at all", junk), L"a junk answer is not an agent list");
    Check(junk.empty(), L"and it leaves no half-read list behind");
    Check(!ParseAgentList("{\"win\": {}}", junk), L"an answer without agents is refused");
    std::vector<AgentInfo> none;
    Check(ParseAgentList("{\"agents\": []}", none) && none.empty(),
          L"a machine with no agents still gives a readable answer");

    AgentInfo a;
    a.name = L"Claude Code";
    a.installed = true;
    a.wired = true;
    Check(AgentRefusal(a).empty(), L"an installed agent that can be wired up is launched");
    a.wired = false;
    Check(AgentRefusal(a).find(L"cannot be connected") != std::wstring::npos,
          L"one the reference cannot wire up is refused in words, not with a failed launch");
    a.installed = false;
    Check(AgentRefusal(a).find(L"not installed") != std::wstring::npos,
          L"one that is not on the machine is refused too");

    AgentInfo row = agents[1];   // the one found in WSL that Windows has as well
    Same(AgentWhere(row), L"/usr/local/bin/claude  ·  in WSL and on Windows",
         L"the row says where the agent was found");
    Same(AgentState(row), L"ready", L"and that it can be launched");
    AgentInfo path = agents[0];
    Same(AgentWhere(path), L"C:\\bin\\pi.cmd  ·  on PATH", L"a Windows agent says it is on PATH");
    AgentInfo unwired = agents[2];
    Same(AgentState(unwired), L"cannot connect yet", L"an unwired agent says so in the chip");

    // The window does not scan PATH itself: it asks ui/agents.py. Give it a stand-in module
    // and check that the answer reaches the list, and that what is not installed is dropped.
    const std::wstring python = g_set.python.empty() ? L"python" : g_set.python;
    if (RunProcess(python, {L"-c", L"print(1)"}, root, 30000).code != 0) {
        std::wprintf(L"  note  no python here: the detector's own answer is not exercised\n");
        return;
    }
    const std::wstring fake = Join(root, L"fake-colibri");
    EnsureDir(Join(fake, L"ui"));
    WriteTextFile(Join(fake, L"ui\\agents.py"),
                  L"def detect():\n"
                  L"    return {'agents': [\n"
                  L"        {'id': 'codex', 'name': 'Codex', 'installed': True, 'where': 'windows',\n"
                  L"         'path': '/fake/codex', 'wired': True, 'both': False},\n"
                  L"        {'id': 'hermes', 'name': 'Hermes', 'installed': False, 'where': None,\n"
                  L"         'path': None, 'wired': False, 'both': False}]}\n");
    const Settings saved = g_set;
    g_set.colibriRoot = fake;
    g_set.python = python;
    const std::vector<AgentInfo> live = DetectAgents();
    g_set = saved;
    Check(live.size() == 1 && live[0].id == L"codex", L"the reference's answer is what the page lists",
          std::to_wstring(live.size()) + L" agent(s)");
    if (!live.empty()) {
        Same(live[0].exe, L"/fake/codex", L"with the path it reported");
        Check(live[0].installed && live[0].wired && live[0].where == L"windows",
              L"and its state, not one this side guessed");
    }

    // No ui/ to ask: the page still works, on a PATH scan, and says so in the same shape.
    g_set.colibriRoot = Join(root, L"no-colibri-here");
    const std::vector<AgentInfo> scanned = DetectAgents();
    g_set = saved;
    bool shaped = true;
    for (const auto& a : scanned)
        if (a.id.empty() || !a.installed || !a.wired || a.where != L"windows") shaped = false;
    Check(shaped, L"without the reference it falls back to a PATH scan, all Windows and wired");

    // The key launch() takes from the page, held to the reference's KEY_RE.
    Check(AgentKeyOk(L""), L"an empty key is allowed (the reference hands the agent \"colibri\")");
    Check(AgentKeyOk(L"sk-ABC.123_xyz"), L"letters, digits, dot, hyphen and underscore are a key");
    Check(!AgentKeyOk(L"two words"), L"a space is not a key");
    Check(!AgentKeyOk(L"say \"when\""), L"nor is a quote");
    Check(AgentKeyOk(std::wstring(200, L'a')), L"200 characters still are");
    Check(!AgentKeyOk(std::wstring(201, L'a')), L"201 are not");

    // ...and it is kept, so it does not have to be typed again for the next window.
    const std::wstring settingsPath = Join(root, L"key-settings.ini");
    Settings keyed;
    keyed.agentKey = L"sk-live.1";
    keyed.Save(settingsPath);
    Settings readBack;
    readBack.Load(settingsPath);
    Same(readBack.agentKey, L"sk-live.1", L"the agent key survives a save and a reload");

    // Using one, headlessly: the window's launch path really starts python and hands the
    // reference the arguments its launch() takes. A stand-in ui/agents.py records them and
    // answers "opened", so no agent has to be installed and no window is involved.
    const std::wstring launchRoot = Join(root, L"launch-colibri");
    EnsureDir(Join(launchRoot, L"ui"));
    const std::wstring record = Join(launchRoot, L"launch.json");
    WriteTextFile(Join(launchRoot, L"ui/agents.py"),
                  L"import json\n"
                  L"def launch(agent, model, folder, key, backend, ui):\n"
                  L"    with open(r'" + record + L"', 'w', encoding='utf-8') as f:\n"
                  L"        json.dump({'agent': agent, 'model': model, 'folder': folder,\n"
                  L"                   'key': key, 'backend': backend, 'ui': ui}, f)\n"
                  L"    return True, 'opened in a new window'\n");
    const std::wstring modulePath = Join(launchRoot, L"ui/agents.py");
    Check(FileExists(modulePath), L"the stand-in module is on disk", modulePath);
    Check(ReadTextFile(modulePath).find(L"def launch") != std::wstring::npos,
          L"and it holds the launcher");
    const Settings beforeLaunch = g_set;
    g_set.colibriRoot = launchRoot;
    g_set.python = python;
    std::wstring said;
    const bool launched = LaunchAgent(L"claude", L"qwen3-coder-30b", root, L"sk-live.1", 8123, &said);
    g_set = beforeLaunch;
    Check(launched, L"launching runs the reference's own launch()", said);
    Same(said, L"opened in a new window", L"and repeats what it answered");
    const std::wstring rec = ReadTextFile(record);
    auto has = [&rec](const std::wstring& needle) { return rec.find(needle) != std::wstring::npos; };
    Check(has(L"\"agent\": \"claude\""), L"it was told which agent to open");
    Check(has(L"\"model\": \"qwen3-coder-30b\""), L"which model to point it at");
    Check(has(L"\"key\": \"sk-live.1\""), L"and the key the page holds");
    Check(has(L"\"backend\": \"http://127.0.0.1:8123\""), L"the gateway it must talk to is that port");
    Check(has(L"\"ui\": \"http://127.0.0.1:8790\""), L"and the chat UI the reference answers on");
    Check(has(Name(root)), L"the working folder reaches it as a plain path");

    // The page's own words, without a window: looking is not the same fact as none found.
    Check(AgentListEmptyText(false).find(L"Looking") == 0,
          L"before the reference answers, the list says it is looking");
    Check(AgentListEmptyText(true).find(L"No coding agent") == 0,
          L"after it answers with nothing, the list says there is none");
    Same(AgentNote(false, 0, 0, false, 0), std::wstring(L"  \u00b7  looking on the PATH and in WSL\u2026"),
         L"the subtitle says so too");
    Same(AgentNote(true, 2, 3, false, 0), std::wstring(L"  \u00b7  2 of 3 ready, gateway stopped"),
         L"and counts the ones the reference can wire up");
    Same(AgentNote(true, 1, 1, true, 8000), std::wstring(L"  \u00b7  1 of 1 ready, gateway 8000"),
         L"naming the gateway port while it runs");
}


void TestJobQueue() {
    Group(L"job queue");

    JobQueue q;
    Check(q.Empty() && q.Size() == 0, L"a new queue is empty");
    JobRequest out;
    Check(!q.Pop(out), L"popping an empty queue says so and hands back nothing");

    int ran = 0;
    q.Push(L"download", [&ran](Job&) { ++ran; });
    q.Push(L"doctor", [&ran](Job&) { ++ran; });
    q.Push(L"move", [&ran](Job&) { ++ran; });
    Check(q.Size() == 3, L"three requests wait behind the running job");
    Same(q.Summary(), L"download, doctor, move", L"the queue names what is waiting, in arrival order");
    Same(q.Summary(), L"download, doctor, move", L"asking for the summary does not consume anything");

    Check(q.Pop(out) && out.title == L"download", L"the oldest request comes out first");
    out.run(g_job);
    Check(ran == 1, L"its work runs when it is started");
    Check(q.Size() == 2, L"the queue shrinks as jobs start");
    Check(q.Pop(out) && out.title == L"doctor", L"then the next one, in order");
    Same(q.Summary(), L"move", L"only the last one is left waiting");

    q.Clear();
    Check(q.Empty(), L"clear drops everything that was waiting");
    Check(!q.Pop(out), L"nothing is left to start");
    q.Push(L"after clear", [](Job&) {});
    Check(q.Size() == 1, L"the queue still takes work after a clear");
}

void TestDownloadSet() {
    Group(L"downloads side by side");

    auto watch = [](const std::function<bool()>& done) {
        for (int i = 0; i < 600 && !done(); ++i) Sleep(5);
        return done();
    };

    auto set = std::make_shared<DownloadSet>();
    Check(!set->Any() && set->Running() == 0 && set->Waiting() == 0, L"a new set has nothing in it");
    Check(!set->Has(L"anything"), L"and does not know a model it never saw");

    std::atomic<bool> hold{true};
    std::atomic<int> started{0};
    std::atomic<int> stopped{0};
    auto work = [&](Job& job) {
        ++started;
        job.Report(L"downloading", 0.5f);
        while (hold.load() && !job.Cancelled()) Sleep(5);
        if (job.Cancelled()) ++stopped;
    };

    // Three at once, not one after the other: the whole point of the set.
    Check(set->Add(L"a", L"Model A", work), L"the first download is taken");
    Check(set->Add(L"b", L"Model B", work), L"a second one is taken while the first runs");
    Check(set->Add(L"c", L"Model C", work), L"and a third");
    Check(!set->Add(L"a", L"Model A", work), L"clicking the same model twice is refused");
    Check(set->Has(L"b"), L"the set knows what is on its way");
    Check(watch([&] { return started.load() == 3; }), L"all three are downloading at the same time",
          std::to_wstring(started.load()) + L" started");
    Check(set->Running() == 3 && set->Waiting() == 0, L"three run and none waits",
          std::to_wstring(set->Running()) + L" running, " + std::to_wstring(set->Waiting()) + L" waiting");
    Check(set->Any(), L"the strip has something to show");
    Same(set->Summary(), L"Model A, Model B, Model C", L"the set names them in arrival order");

    // A fourth waits for a slot instead of being refused or run beside the first three.
    Check(set->Add(L"d", L"Model D", work), L"a fourth request is queued, not refused");
    Check(set->Waiting() == 1 && set->Running() == 3, L"and waits while three are running");
    Sleep(80);
    Check(started.load() == 3, L"a full set does not start a fourth", std::to_wstring(started.load()));
    Same(set->Summary(), L"Model A, Model B, Model C, Model D", L"the waiting one is named too");

    // Stopping one leaves the others downloading, and frees its slot for the next.
    Check(set->Cancel(L"b"), L"one download can be cancelled on its own");
    Check(watch([&] { return stopped.load() == 1; }), L"it hears the cancel");
    Check(watch([&] { return started.load() == 4; }), L"and the waiting one starts in its place");
    Check(set->Running() == 3, L"three are running again", std::to_wstring(set->Running()));
    Check(!set->Cancel(L"nope"), L"cancelling an id that is not there says so");

    // Every finished row comes back exactly once, and its job says how it went.
    hold = false;
    std::vector<std::shared_ptr<Download>> done;
    for (int i = 0; i < 600; ++i) {
        for (const auto& d : set->TakeFinished()) done.push_back(d);
        if (done.size() >= 4 && !set->Any()) break;
        Sleep(5);
    }
    Check(done.size() == 4, L"every finished row comes back once", std::to_wstring(done.size()));
    Check(!set->Any() && set->Running() == 0, L"nothing is left in the set");
    Check(set->Summary().empty(), L"and nothing is left to name");

    Check(set->Add(L"bad", L"Broken", [](Job& job) { job.Fail(L"no network"); }),
          L"a download that fails still takes a row");
    Check(watch([&] { return !set->Any(); }), L"and it finishes");
    auto bad = set->TakeFinished();
    Check(bad.size() == 1 && bad[0]->title == L"Broken", L"the row that failed comes back");
    bool ok = true;
    {
        std::lock_guard<std::mutex> lock(bad[0]->job.mu);
        ok = bad[0]->job.ok;
    }
    Check(!ok, L"with ok false, so the window can say why");
}

void TestProcesses() {
    Group(L"processes");
    ProcResult echo = RunProcess(L"cmd.exe", {L"/c", L"echo hello"}, L"", 20000);
    Check(echo.started, L"cmd starts", echo.error);
    Check(echo.code == 0, L"cmd exits 0", std::to_wstring(echo.code));
    HasText(Widen(echo.out), L"hello", L"stdout is captured");
    Check(echo.pid != 0, L"the pid is reported");

    ProcResult env = RunProcess(L"cmd.exe", {L"/c", L"echo %KOPAC_TEST%"}, L"", 20000, nullptr,
                                {{L"KOPAC_TEST", L"42"}});
    HasText(Widen(env.out), L"42", L"the environment override reaches the child");

    ProcResult missing = RunProcess(L"definitely-not-a-real-program-xyz.exe", {}, L"", 5000);
    Check(!missing.started, L"a missing program is reported, not thrown");
    HasText(missing.error, L"cannot start", L"the missing-program error is readable");

    unsigned long long t0 = GetTickCount64();
    ProcResult slow = RunProcess(L"cmd.exe", {L"/c", L"ping -n 5 127.0.0.1 > nul"}, L"", 700);
    unsigned long long took = GetTickCount64() - t0;
    Check(slow.started, L"the long command starts");
    Check(took < 6000, L"the timeout cuts it short", std::to_wstring(took) + L" ms");
    Same(slow.error, L"timed out", L"the timeout is reported");
    Check(slow.code != 0, L"a killed command has a failure code", std::to_wstring(slow.code));

    // cancel from another thread after 400 ms
    std::atomic<bool> cancel{false};
    HANDLE thread = CreateThread(
        nullptr, 0,
        [](LPVOID param) -> DWORD {
            Sleep(400);
            ((std::atomic<bool>*)param)->store(true);
            return 0;
        },
        &cancel, 0, nullptr);
    ProcResult cancelled = RunProcess(L"cmd.exe", {L"/c", L"ping -n 5 127.0.0.1 > nul"}, L"", 20000, &cancel);
    if (thread) {
        WaitForSingleObject(thread, 5000);
        CloseHandle(thread);
    }
    Check(cancelled.started && cancelled.code != 0, L"cancel terminates the child", std::to_wstring(cancelled.code));

    DWORD pid = 0;
    std::wstring logPath = Join(AppDataDir(), L"regression-child.log");
    Check(StartProcess(L"cmd.exe", {L"/c", L"echo child"}, L"", logPath, &pid), L"StartProcess launches detached");
    Check(pid != 0, L"StartProcess reports a pid");
    for (int i = 0; i < 100 && ProcessAlive(pid); ++i) Sleep(50);
    Check(!ProcessAlive(pid), L"the detached child finished");
    HasText(ReadTextFile(logPath), L"child", L"the child wrote to the log file");

    // a second start adds to the log: that file is the only record of what the engine said
    WriteTextFile(logPath, L"first start\n");
    DWORD secondPid = 0;
    Check(StartProcess(L"cmd.exe", {L"/c", L"echo second"}, L"", logPath, &secondPid), L"StartProcess starts again");
    for (int i = 0; i < 100 && ProcessAlive(secondPid); ++i) Sleep(50);
    const std::wstring both = ReadTextFile(logPath);
    HasText(both, L"first start", L"the earlier start is still in the log");
    HasText(both, L"second", L"the new start was written after it");
    DeleteFileW(logPath.c_str());

    // The separator: a start writes its own line before the child says anything, so the runs
    // collected in one append-only log can be told apart by reading down from the top.
    const std::wstring sepLog = Join(AppDataDir(), L"regression-separator.log");
    WriteTextFile(sepLog, L"stub engine said: qwen36 engine is not built\n");
    const std::wstring firstLine = L"===== 2026-11-27 14:02:31 | model m | port 8888 | gpu off =====";
    DWORD sepPid = 0;
    StartProcess(L"cmd.exe", {L"/c", L"echo first-run"}, L"", sepLog, &sepPid, firstLine);
    for (int i = 0; i < 100 && ProcessAlive(sepPid); ++i) Sleep(50);
    const std::wstring one = ReadTextFile(sepLog);
    const size_t oldAt = one.find(L"stub engine said");
    const size_t sepAt = one.find(firstLine);
    const size_t runAt = one.find(L"first-run");
    Check(oldAt != std::wstring::npos && sepAt != std::wstring::npos && runAt != std::wstring::npos &&
              oldAt < sepAt && sepAt < runAt,
          L"order in the log: the older run, its separator, then this run's output", one);

    const std::wstring secondLine = L"===== 2026-11-27 14:03:09 | model m | port 8888 | gpu on =====";
    DWORD againPid = 0;
    StartProcess(L"cmd.exe", {L"/c", L"echo second-run"}, L"", sepLog, &againPid, secondLine);
    for (int i = 0; i < 100 && ProcessAlive(againPid); ++i) Sleep(50);
    const std::wstring two = ReadTextFile(sepLog);
    const size_t firstAt = two.find(firstLine);
    const size_t secondAt = two.find(secondLine);
    const size_t secondRunAt = two.find(L"second-run");
    Check(firstAt != std::wstring::npos && secondAt != std::wstring::npos && firstAt < secondAt &&
              secondAt < secondRunAt,
          L"a later start appends its own separator below the earlier one", two);

    // the 4 MB roll has to keep the old run in the rotated file and put the separator at the
    // top of the new one, or a start would look like it printed what the last run printed
    WriteTextFile(sepLog, std::wstring(4 * 1024 * 1024 + 16, L'x'));
    const std::wstring rollLine = L"===== 2026-11-27 14:04:00 | model m | port 8888 | gpu off =====";
    DWORD rollPid = 0;
    StartProcess(L"cmd.exe", {L"/c", L"echo after-roll"}, L"", sepLog, &rollPid, rollLine);
    for (int i = 0; i < 100 && ProcessAlive(rollPid); ++i) Sleep(50);
    const std::wstring rolled = ReadTextFile(sepLog);
    Check(rolled.size() >= rollLine.size() && rolled.compare(0, rollLine.size(), rollLine) == 0,
          L"after the roll the separator is the first line of the new log", Tail(rolled, 2));
    HasText(rolled, L"after-roll", L"and this run's output follows it");
    HasText(ReadTextFile(sepLog + L".1"), L"xxxx", L"while the rolled file kept the previous run");
    DeleteFileW(sepLog.c_str());
    DeleteFileW((sepLog + L".1").c_str());

    // a held port is named, so "port already in use" can say who holds it
    if (!ListeningProcess(18999).empty()) {
        Skip(L"a free port has no owner", L"port 18999 was already taken on this machine");
    } else {
        Check(ListeningProcess(18999).empty(), L"a free port has no owner");
    }
    const std::wstring python = g_set.python.empty() ? L"python" : g_set.python;
    const std::wstring listenerLog = Join(AppDataDir(), L"regression-listener.log");
    DWORD listenerPid = 0;
    const std::wstring listen =
        L"import socket,time; s=socket.socket(); s.bind(('127.0.0.1',18999)); s.listen(); time.sleep(8)";
    if (StartProcess(python, {L"-c", listen}, L"", listenerLog, &listenerPid)) {
        std::wstring owner;
        for (int i = 0; i < 80 && owner.empty(); ++i) {
            Sleep(100);
            owner = ListeningProcess(18999);
        }
        Check(!owner.empty(), L"a port somebody holds names the process", owner);
        HasText(owner, L"pid", L"the owner comes with its pid");
        KillProcessTree(listenerPid);
        DeleteFileW(listenerLog.c_str());
    } else {
        Skip(L"the port owner", L"python is not on PATH");
    }
}

void TestHttpAndAgents() {
    Group(L"HTTP, agents, gateway");
    unsigned long long t0 = GetTickCount64();
    HttpResult dead = HttpGet(L"127.0.0.1", 1, L"/health", 1500);
    unsigned long long took = GetTickCount64() - t0;
    Check(dead.status == 0, L"a closed port has no status");
    Check(took < 8000, L"a closed port fails fast", std::to_wstring(took) + L" ms");
    Check(!dead.error.empty(), L"the connection error is reported");

    ServerState probe = ProbeServer(1);
    Check(!probe.answering, L"ProbeServer reports nothing on a closed port");
    Same(GatewayModelId(1), L"colibri", L"GatewayModelId falls back to the client's default id");

    std::vector<AgentInfo> agents = DetectAgents();
    Check(agents.size() < 16, L"DetectAgents finishes", std::to_wstring(agents.size()) + L" found");
    bool agentsNamed = true;
    for (const auto& a : agents)
        if (a.id.empty() || a.name.empty()) agentsNamed = false;
    Check(agentsNamed, L"every detected agent has an id and a name");
    Check(WhichExecutable(L"definitely-not-here-xyz").empty(), L"WhichExecutable finds nothing for a fake name");
    Check(!WhichExecutable(L"cmd.exe").empty(), L"WhichExecutable finds cmd.exe on PATH");
}

void TestServeFlags(const std::wstring& root) {
    Group(L"the flags a model was last served with");
    const std::wstring path = Join(root, L"serve-flags.ini");
    Settings settings;
    settings.Load(path);
    Same(settings.ServeFlags(L"Qwen3-8B"), L"", L"a model that was never started has no flags");
    settings.RememberServe(L"Qwen3-8B", true, 8123);
    Same(settings.ServeFlags(L"qwen3-8b"), L"gpu=1;port=8123", L"the flags are kept by lower-case name");
    settings.RememberServe(L"Qwen3-8B", false, 9000);
    Same(settings.ServeFlags(L"Qwen3-8B"), L"gpu=0;port=9000", L"a later start replaces them");
    settings.Save(path);

    Settings reloaded;
    reloaded.Load(path);
    Same(reloaded.ServeFlags(L"qwen3-8b"), L"gpu=0;port=9000", L"the flags survive a restart");
    reloaded.RememberServe(L"  ", true, 1);
    Check(reloaded.serve.size() == 1, L"a nameless model is not remembered",
          std::to_wstring(reloaded.serve.size()));
}

void TestServeLogStart() {
    Group(L"the line every start writes into the engine log");
    SYSTEMTIME at{};
    at.wYear = 2026;
    at.wMonth = 1;
    at.wDay = 5;
    at.wHour = 4;
    at.wMinute = 2;
    at.wSecond = 7;
    const std::wstring line = ServeLogStartLine(L"C:\\models\\qwen3-coder-30b-2", 8888, false, at);
    // single-digit parts on purpose: one exact line pins the shape, the zero padding included
    Same(line, L"===== 2026-01-05 04:02:07 | model qwen3-coder-30b-2 | port 8888 | gpu off =====",
         L"the separator names the time, the model, the port and the GPU, by folder and not by path");
    HasText(ServeLogStartLine(L"C:\\models\\x", 8000, true, at), L"| gpu on =====",
            L"an on GPU is spelled out");
    HasText(ServeLogStartLine(L"", 8888, true, at), L"model (no model)",
            L"a start with no folder still says so instead of leaving a blank");
}

void TestLayout() {
    Group(L"row layout");

    // the models toolbar: seven actions with seven pixels between them, at every width
    bool modelsFit = true, modelsCapped = true;
    for (int cw = 120; cw <= 2400; cw += 3) {
        int w = RowCellWidth(cw, 7, 7, 120);
        if (7 * w + 7 * 6 > cw) modelsFit = false;
        if (w > 120) modelsCapped = false;
    }
    Check(modelsFit, L"seven model buttons always fit their row");
    Check(modelsCapped, L"model buttons stop growing at 120");
    Check(RowCellWidth(726, 7, 7, 120) == 97, L"at the minimum width a model button is 97",
          std::to_wstring(RowCellWidth(726, 7, 7, 120)));

    // the server row: the controls end exactly at the right edge, nothing negative, the
    // combo keeps its minimum until the row is too narrow to hold it at all
    bool serverFits = true, serverSane = true, comboKept = true;
    for (int cw = 150; cw <= 2400; cw += 3) {
        ServerRow r = ServerRowLayout(cw, 8, 110, 86, 150, 78, 78, 100);
        if (r.Span() > cw) serverFits = false;
        if (r.model < 0 || r.port < 0 || r.toggle < 0 || r.start < 0 || r.stop < 0 || r.chat < 0) serverSane = false;
        if (cw >= 110 + 40 + 5 && r.model + r.port + r.toggle + r.start + r.stop + r.chat == 0) serverSane = false;
        if (cw >= 726 && r.model < 110) comboKept = false;
    }
    Check(serverFits, L"the server row never runs past the content width");
    Check(serverSane, L"no server control gets a negative or vanished width");
    Check(comboKept, L"the model combo keeps 110 when the row has room for it");

    ServerRow min = ServerRowLayout(726, 8, 110, 86, 150, 78, 78, 100);
    Check(min.model == 194 && min.port == 86 && min.toggle == 150 && min.chat == 100,
          L"nothing shrinks at the minimum width", std::to_wstring(min.model));

    ServerRow tight = ServerRowLayout(510, 8, 110, 86, 150, 78, 78, 100);
    Check(tight.Span() == 510 && tight.model >= 110 && tight.chat < 100,
          L"a narrow row shrinks the controls and keeps the combo", std::to_wstring(tight.Span()));
}

void TestAgentsColumn() {
    Group(L"the Agents page's right column");

    // The page's own numbers, so the four cases below are the sizes the window really gets:
    // the client it opens at, and the 980x640 it will not shrink below (see MinWindowSize).
    struct ColumnCase {
        const wchar_t* what;
        int clientW, clientH, scale;
    };
    const ColumnCase cases[] = {
        {L"the size it opens at", 1180, 790, 100},
        {L"the size it opens at, 120 DPI", 1180, 790, 125},
        {L"the minimum size", 980, 640, 100},
        {L"the minimum size, 120 DPI", 980, 640, 125},
    };

    const auto overlaps = [](const AgentsColumnBox& a, const AgentsColumnBox& b) {
        if (a.Empty() || b.Empty()) return false;
        return a.Left < b.Right() && b.Left < a.Right() && a.Top < b.Bottom() && b.Top < a.Bottom();
    };

    for (const auto& c : cases) {
        const auto A = [&c](int v) { return (v * c.scale + 50) / 100; };
        const auto at = [&c](const wchar_t* text) { return std::wstring(text) + c.what; };
        const int x = A(210) + A(22);                        // kSidebar + kMargin
        const int cw = A(c.clientW) - x - A(22);
        const int y0 = A(74);                                // kHeader
        const int taskRowY = A(c.clientH) - A(50) - A(78) - A(24) - A(8) - A(30);
        const AgentsColumn col = AgentsColumnLayout(x, y0, cw, taskRowY, c.scale);

        AgentsColumnBox boxes[9];
        const int count = col.Boxes(boxes, 9);
        Check(count == 9, L"the column has nine boxes to place", std::to_wstring(count));

        int clashes = 0;
        for (int i = 0; i < count; ++i)
            for (int j = i + 1; j < count; ++j)
                if (overlaps(boxes[i], boxes[j])) ++clashes;
        Check(clashes == 0, at(L"nothing in the column overlaps at ").c_str(), std::to_wstring(clashes));

        bool inside = true, sane = true;
        for (int i = 0; i < count; ++i) {
            if (boxes[i].Left < col.subX || boxes[i].Right() > col.subX + col.subW) inside = false;
            if (boxes[i].Top < y0 || boxes[i].Height <= 0 || boxes[i].Width <= 0) sane = false;
        }
        Check(inside, at(L"every box stays inside the column at ").c_str());
        Check(sane, at(L"every box has a size and starts below the page title at ").c_str());

        Check(col.log.Bottom() <= col.manage[0].Top, at(L"the transcript stops above the buttons at ").c_str(),
              std::to_wstring(col.log.Bottom()) + L" vs " + std::to_wstring(col.manage[0].Top));
        Check(col.list.Height >= A(64), at(L"the list keeps room for a row at ").c_str(),
              std::to_wstring(col.list.Height));
        Check(col.details.Height >= A(116), at(L"the plan card keeps its three rows at ").c_str(),
              std::to_wstring(col.details.Height));
        Check(col.log.Height >= A(28), at(L"the transcript keeps a couple of lines at ").c_str(),
              std::to_wstring(col.log.Height));
        Check(col.turn[2].Right() <= col.subX + col.subW, at(L"the three turn buttons fit the column at ").c_str());
        Check(col.logCaptionY + A(14) <= col.log.Top, at(L"the caption sits above the transcript at ").c_str());
        Check(col.task.Bottom() <= A(c.clientH) - A(50) - A(78),
              at(L"the task field stops above the API key row at ").c_str());
    }

    // And everywhere in between: a window is resized one pixel at a time, so the column has to
    // hold for every size the window can take, not only the two that are photographed.
    int badSizes = 0;
    for (int w = 726; w <= 1600; w += 29) {
        for (int h = 640; h <= 1200; h += 23) {
            const int taskRowY = h - 50 - 78 - 24 - 8 - 30;
            const AgentsColumn col = AgentsColumnLayout(0, 74, w, taskRowY, 100);
            AgentsColumnBox boxes[9];
            const int count = col.Boxes(boxes, 9);
            for (int i = 0; i < count; ++i)
                for (int j = i + 1; j < count; ++j)
                    if (overlaps(boxes[i], boxes[j])) ++badSizes;
            if (col.log.Bottom() > col.manage[0].Top) ++badSizes;
            for (int i = 0; i < count; ++i)
                if (boxes[i].Right() > col.subX + col.subW) ++badSizes;
        }
    }
    Check(badSizes == 0, L"no size between the minimum and 1600x1200 puts the column on top of itself",
          std::to_wstring(badSizes));
}

void TestColibri() {
    Group(L"colibri itself");
    g_set.Load();
    Check(!g_set.python.empty(), L"settings default to a python launcher");
    Check(g_set.port > 0 && g_set.port < 65536, L"the port is in range", std::to_wstring(g_set.port));
    Check(!g_set.roots.empty(), L"settings always have a library root");
    Check(!g_set.PrimaryRoot().empty(), L"a primary root is always known");

    std::wstring coli = g_set.ColiPath();
    if (coli.empty() || !FileExists(coli)) {
        Skip(L"the colibri CLI round trip", L"no colibri checkout found; point Settings at colibri-main");
        Skip(L"the catalog load", L"no colibri checkout");
        Skip(L"doctor", L"no colibri checkout");
        return;
    }
    Same(Name(coli), L"coli", L"the launcher path ends at coli");

    ProcResult status = RunColi({L"status", L"--json"}, 90000);
    Check(status.started, L"python runs coli", status.error);
    Check(status.code == 0, L"coli status exits 0", std::to_wstring(status.code));
    json::Value st;
    Check(json::Parse(status.out, st), L"coli status --json parses", Tail(Widen(status.out), 2));
    Check(st.Has("configured"), L"status carries the configured flag");

    std::vector<CatalogEntry> catalog;
    std::wstring err;
    bool loaded = LoadCatalog(catalog, &err);
    Check(loaded, L"LoadCatalog reads the catalog", err);
    if (loaded) {
        Check(catalog.size() >= 5, L"the catalog has models", std::to_wstring(catalog.size()));
        bool anyFits = false, anyRuns = false, anyWhere = false, allNamed = true;
        for (const auto& e : catalog) {
            if (e.id.empty() || e.name.empty()) allNamed = false;
            if (e.fits) anyFits = true;
            if (!e.runs.empty()) anyRuns = true;
            if (!e.where.empty()) anyWhere = true;
        }
        Check(allNamed, L"every catalog entry has an id and a name");
        Check(anyFits, L"this machine fits at least one catalog model");
        Check(anyRuns, L"the catalog carries speed estimates");
        Check(anyWhere, L"the catalog carries the estimate source");
    }

    // doctor reads a model without loading it: use a real one if the library has any
    std::vector<ModelInfo> models;
    ScanModels(models);
    if (models.empty()) {
        Skip(L"doctor", L"no model in the library to check");
        return;
    }
    unsigned long long t0 = GetTickCount64();
    std::wstring doctor = RunDoctor(models.front().path);
    unsigned long long took = GetTickCount64() - t0;
    Check(!doctor.empty(), L"doctor prints a result", doctor.substr(0, 80));
    Check(took < 170000, L"doctor finishes inside its timeout", std::to_wstring(took) + L" ms");
    HasText(Lower(doctor), L"model", L"the doctor report talks about the model");
}

// ---- accounts and the sign-in rules

void TestAuth(const std::wstring& root) {
    Group(L"email and password rules");

    Same(NormalizeEmail(L"  Ada@Example.COM.  "), L"ada@example.com", L"address normalised");
    Check(ValidateEmail(L"ada@example.com") == AuthStatus::Ok, L"plain address accepted");
    Check(ValidateEmail(L"ada+models@example.co.uk") == AuthStatus::Ok,
          L"plus addressing and a two-part suffix accepted");
    Check(ValidateEmail(L"ada@xn--80ak6aa92e.com") == AuthStatus::Ok, L"punycode host accepted");
    Check(ValidateEmail(L"") == AuthStatus::EmptyEmail, L"empty address reported");
    Check(ValidateEmail(L"ada.example.com") == AuthStatus::EmailSyntax, L"missing @ reported");
    Check(ValidateEmail(L"ada@@example.com") == AuthStatus::EmailSyntax, L"two @ reported");
    Check(ValidateEmail(L"ada@example") == AuthStatus::EmailSyntax, L"dotless host reported");
    Check(ValidateEmail(L".ada@example.com") == AuthStatus::EmailSyntax, L"leading dot reported");
    Check(ValidateEmail(L"ada..b@example.com") == AuthStatus::EmailSyntax,
          L"double dot in the name reported");
    Check(ValidateEmail(L"ada@-example.com") == AuthStatus::EmailSyntax,
          L"label starting with a hyphen reported");
    Check(ValidateEmail(L"ada@example.c0m") == AuthStatus::EmailUnknownTld,
          L"digits in the suffix reported");
    Check(ValidateEmail(L"ada@mailinator.com") == AuthStatus::EmailDisposable,
          L"throwaway mailbox reported");
    Check(ValidateEmail(std::wstring(250, L'a') + L"@example.com") == AuthStatus::EmailTooLong,
          L"over-long address reported");
    Check(ValidateEmail(std::wstring(70, L'a') + L"@example.com") == AuthStatus::EmailLocalTooLong,
          L"over-long name part reported");

    Same(SuggestEmailFix(L"ada@gmial.com"), L"ada@gmail.com", L"gmail typo corrected");
    Same(SuggestEmailFix(L"ada@hotmail.co"), L"ada@hotmail.com", L"hotmail typo corrected");
    Same(SuggestEmailFix(L"ada@gmail.com"), L"", L"a good address gets no suggestion");

    Check(ValidatePassword(L"ada@example.com", L"short") == AuthStatus::PasswordTooShort,
          L"short password reported");
    Check(ValidatePassword(L"ada@example.com", L"password123") == AuthStatus::PasswordTooCommon,
          L"common password reported");
    Check(ValidatePassword(L"ada@example.com", L"ADA@example.com") == AuthStatus::PasswordIsEmail,
          L"password equal to the address reported");
    Check(ValidatePassword(L"ada@example.com", L"correct horse battery") == AuthStatus::Ok,
          L"passphrase accepted");

    Group(L"local account store");
    const std::wstring folder = root + L"\\auth";
    SetEnvironmentVariableW(L"KOPAC_AUTH_DIR", folder.c_str());
    // 210 000 rounds would make this group take minutes; the stored record still
    // carries the real work factor in production.
    SetEnvironmentVariableW(L"KOPAC_AUTH_ITER", L"1000");
    Check(AuthStorePath() == folder + L"\\accounts.txt", L"store follows KOPAC_AUTH_DIR",
          AuthStorePath());

    const std::wstring email = L"Ada@Example.com";
    const std::wstring pass = L"correct horse battery";
    Check(AuthCreateLocalAccount(email, L"short") == AuthStatus::PasswordTooShort,
          L"account refused with a short password");
    Check(AuthCreateLocalAccount(L"not-an-address", pass) == AuthStatus::EmailSyntax,
          L"account refused with a bad address");
    Check(AuthCreateLocalAccount(email, pass) == AuthStatus::Ok, L"account created");
    Check(AuthCreateLocalAccount(L"ada@example.com", pass) == AuthStatus::NameTaken,
          L"duplicate account refused");
    Check(AuthHasAccount(L" ADA@example.COM "), L"account found case-insensitively");

    Account account;
    Check(AuthSignInLocal(email, L"wrong password here", account) == AuthStatus::BadCredentials,
          L"wrong password refused");
    Check(AuthSignInLocal(L"nobody@example.com", pass, account) == AuthStatus::BadCredentials,
          L"unknown account gives the same answer as a wrong password");
    Check(wcsstr(AuthStatusMessage(AuthStatus::BadCredentials), L"account") == nullptr,
          L"that answer does not mention accounts existing");
    Check(AuthSignInLocal(email, pass, account) == AuthStatus::Ok, L"sign in succeeds");
    Same(account.name, L"ada@example.com", L"account name is the normalised address");

    std::string stored;
    {
        // Closed before anything writes again: an open read blocks the replace.
        std::ifstream file(AuthStorePath(), std::ios::binary);
        stored.assign((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    }
    // The file is now a DPAPI blob: the sign-in above proves the record survived, and
    // these prove nothing about it can be read or edited as text.
    Check(!stored.empty() && (unsigned char)stored[0] == 0x01, L"the store is a sealed blob, not a text file");
    Check(stored.find("ada@example.com") == std::string::npos, L"no address is readable in the file");
    Check(stored.find("local|") == std::string::npos, L"no record line is readable in the file");
    Check(stored.find("correct horse") == std::string::npos, L"no password is written to disk");

    // ...and it belongs to this Windows user alone, whatever the folder hands down
    {
        PACL dacl = nullptr;
        PSID owner = nullptr;
        PSECURITY_DESCRIPTOR sd = nullptr;
        const std::wstring storePath = AuthStorePath();
        const DWORD got = GetNamedSecurityInfoW((LPWSTR)storePath.c_str(), SE_FILE_OBJECT,
                                                DACL_SECURITY_INFORMATION | OWNER_SECURITY_INFORMATION,
                                                &owner, nullptr, &dacl, nullptr, &sd);
        Check(got == ERROR_SUCCESS, L"the store's DACL can be read", std::to_wstring(got));
        SECURITY_DESCRIPTOR_CONTROL control = 0;
        DWORD revision = 0;
        if (sd)
            GetSecurityDescriptorControl(sd, &control, &revision);
        Check((control & SE_DACL_PROTECTED) != 0, L"the store's DACL is protected from the folder's");
        ACL_SIZE_INFORMATION info = {};
        const bool counted = dacl && GetAclInformation(dacl, &info, sizeof(info), AclSizeInformation) != FALSE;
        Check(counted && info.AceCount == 1, L"the store's DACL names exactly one entry",
              std::to_wstring(counted ? info.AceCount : 0));
        bool ownerOnly = false;
        std::wstring detail;
        if (counted && info.AceCount == 1) {
            void* ace = nullptr;
            if (GetAce(dacl, 0, &ace) && ace) {
                auto* allowed = (ACCESS_ALLOWED_ACE*)ace;
                // The store is written by this process in this user's profile, so the
                // owner is this user: the single entry has to be that same SID.
                const bool same = owner && EqualSid((PSID)&allowed->SidStart, owner) != FALSE;
                detail = std::wstring(L"mask 0x") + [&] {
                    wchar_t hex[16] = {0};
                    swprintf(hex, 16, L"%x", (unsigned)allowed->Mask);
                    return std::wstring(hex);
                }();
                ownerOnly = allowed->Header.AceType == ACCESS_ALLOWED_ACE_TYPE && same &&
                            (allowed->Mask & FILE_ALL_ACCESS) == FILE_ALL_ACCESS;
            }
        }
        Check(ownerOnly, L"the only entry is the owner, with full access and nobody else", detail);
        if (sd)
            LocalFree(sd);
    }

    Group(L"remembered accounts");
    AuthForgetAccount(email);
    Check(AuthRememberedAccounts().empty(), L"nothing is remembered at first");
    Check(AuthRememberLocalAccount(email, pass) == AuthStatus::Ok, L"an account is remembered");
    {
        const std::vector<RememberedAccount> saved = AuthRememberedAccounts();
        Check(saved.size() == 1 && saved[0].name == L"ada@example.com" && saved[0].hasPassword,
              L"and comes back with a saved password");
        std::wstring savedPassword;
        Check(AuthSavedPassword(email, savedPassword) && savedPassword == pass,
              L"the saved password round-trips");
        SecureZeroMemory(savedPassword.data(), savedPassword.size() * sizeof(wchar_t));
    }
    const std::wstring second = L"grace@example.com";
    const std::wstring secondPass = L"another long phrase";
    AuthCreateLocalAccount(second, secondPass);
    Check(AuthRememberLocalAccount(second, secondPass) == AuthStatus::Ok,
          L"a second account is remembered");
    Check(AuthRememberLocalAccount(L"ADA@example.com", pass) == AuthStatus::Ok &&
              AuthRememberedAccounts().size() == 2 &&
              AuthRememberedAccounts().front().name == L"ada@example.com",
          L"remembering again moves it to the front without duplicating it");
    {
        // The list is capped, and the newest account is the one offered back.
        std::vector<std::wstring> many;
        for (int i = 0; i < 10; ++i) {
            const std::wstring address = L"many" + std::to_wstring(i) + L"@example.com";
            many.push_back(address);
            AuthRememberLocalAccount(address, L"a phrase for " + std::to_wstring(i));
        }
        Check(AuthRememberedAccounts().size() == 8, L"at most eight are kept",
              std::to_wstring(AuthRememberedAccounts().size()));
        Check(AuthRememberedAccounts().front().name == many.back(), L"and the newest is first");
        for (const std::wstring& address : many)
            AuthForgetAccount(address);   // no test credential outlives the run
    }
    std::wstring forgotten;
    AuthForgetAccount(second);
    Check(!AuthSavedPassword(second, forgotten), L"forgetting deletes the saved password");
    {
        bool listed = false;
        for (const RememberedAccount& account : AuthRememberedAccounts())
            listed = listed || account.name == second;
        Check(!listed, L"and drops the address from the list");
    }

    Group(L"a store from before sealing, and one that will not open");
    {
        const std::wstring legacyDir = root + L"\\auth-legacy";
        SetEnvironmentVariableW(L"KOPAC_AUTH_DIR", legacyDir.c_str());
        CreateDirectoryW(legacyDir.c_str(), nullptr);
        const std::string plain =
            "# KOPAC colibry accounts. Passwords are stored as PBKDF2-SHA256 hashes only.\n"
            "local|legacy@example.com|1000|00112233445566778899aabbccddeeff|"
            "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff|2026-01-01T00:00:00Z\n";
        {
            std::ofstream file(AuthStorePath(), std::ios::binary | std::ios::trunc);
            file.write(plain.data(), (std::streamsize)plain.size());
        }
        Check(AuthHasAccount(L"legacy@example.com"), L"a plain-text store from an older build still reads");
        std::string after;
        {
            std::ifstream file(AuthStorePath(), std::ios::binary);
            after.assign((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        }
        Check(!after.empty() && (unsigned char)after[0] == 0x01 &&
                  after.find("legacy@example.com") == std::string::npos,
              L"reading it seals it, so the text window closes by itself");
        Check(AuthHasAccount(L"legacy@example.com"), L"the sealed store still holds the record");

        // someone edited the file outside the app: say so instead of "no accounts here"
        const std::string garbage = std::string(1, (char)0x01) + "not a DPAPI blob at all";
        {
            std::ofstream file(AuthStorePath(), std::ios::binary | std::ios::trunc);
            file.write(garbage.data(), (std::streamsize)garbage.size());
        }
        Account ignored;
        Check(AuthSignInLocal(L"legacy@example.com", L"whatever phrase", ignored) == AuthStatus::StorageError,
              L"signing in reports the store, not a wrong password");
        Check(AuthCreateLocalAccount(L"new@example.com", L"a brand new phrase") == AuthStatus::StorageError,
              L"creating an account will not write over a store it cannot read");
        Check(AuthResetAccount(L"legacy@example.com") == AuthStatus::StorageError,
              L"the reset path will not delete from a store it cannot read");
        Check(wcsstr(AuthStatusMessage(AuthStatus::StorageError), L"accounts.txt") != nullptr,
              L"the message names the file to delete");
        Check(!AuthHasAccount(L"legacy@example.com"), L"a store that will not open offers no accounts");
        SetEnvironmentVariableW(L"KOPAC_AUTH_DIR", folder.c_str());
    }

    Group(L"failure throttle");
    Check(AuthRetryDelay(1) == 0 && AuthRetryDelay(4) == 0, L"the first four tries are free");
    Check(AuthRetryDelay(5) == 30, L"the fifth failure waits 30 s");
    Check(AuthRetryDelay(6) == 60, L"the wait doubles after that");
    Check(AuthRetryDelay(20) == 900, L"the wait is capped at 15 minutes");

    const std::wstring throttled = L"throttle@example.com";
    const std::wstring throttledPass = L"another good phrase";
    Check(AuthCreateLocalAccount(throttled, throttledPass) == AuthStatus::Ok,
          L"second account created");
    int wait = 0;
    for (int i = 0; i < 5; ++i)
        AuthSignInLocal(throttled, L"not the password", account, &wait);
    Check(wait >= 25, L"five failures earn a wait", std::to_wstring(wait));
    Check(AuthSignInLocal(throttled, throttledPass, account, &wait) == AuthStatus::TooManyAttempts,
          L"even the right password waits while throttled");
    Check(wait > 0, L"the wait is reported to the caller", std::to_wstring(wait));

    // Removing the throttle file is the documented way out of a lockout.
    DeleteFileW((folder + L"\\attempts.txt").c_str());
    Check(AuthSignInLocal(throttled, throttledPass, account) == AuthStatus::Ok,
          L"clearing attempts.txt lifts the wait");

    Group(L"the session that keeps you signed in");
    const std::wstring keeper = L"keeper@example.com";
    const std::wstring keeperPass = L"a long keeper phrase";
    AuthResetAccount(keeper);   // a scratch folder reused by an earlier run
    Check(AuthCreateLocalAccount(keeper, keeperPass) == AuthStatus::Ok, L"an account to keep");
    Account kept;
    Check(!AuthSessionAccount(kept), L"nothing is remembered before a sign-in");
    Check(AuthKeepSession(keeper), L"keeping the session writes it");
    Check(AuthSessionAccount(kept) && kept.name == keeper && kept.kind == AccountKind::Local,
          L"and the console opens on that account with no card", kept.name);
    AuthEndSession();
    Check(!AuthSessionAccount(kept), L"Sign out clears it");
    Check(!AuthKeepSession(L"nobody@example.com"), L"an address with no account is not kept");
    Check(AuthKeepSession(keeper), L"signing in again keeps a fresh session");
    Check(AuthChangePassword(keeper, keeperPass, L"a different keeper phrase") == AuthStatus::Ok,
          L"the password changes");
    Check(!AuthSessionAccount(kept), L"and the kept session goes stale with it");
    Check(AuthKeepSession(keeper), L"a fresh session after signing in again");
    Check(AuthRemoveAccount(keeper, L"a different keeper phrase") == AuthStatus::Ok, L"the account is removed");
    Check(!AuthSessionAccount(kept), L"and the session goes with the account");

    Group(L"a Microsoft account");
    const std::wstring personal = L"ada@outlook.com";
    Account microsoftAccount;
    Check(AuthRecordMicrosoftAccount(personal, microsoftAccount) == AuthStatus::Ok,
          L"a verified address is recorded");
    Check(microsoftAccount.kind == AccountKind::Microsoft && microsoftAccount.name == personal,
          L"as a personal Microsoft account");
    Check(AuthHasAccount(personal), L"and counts as an account on this PC");
    Check(AuthKeepSession(personal), L"a session can keep it");
    Check(AuthSessionAccount(kept) && kept.kind == AccountKind::Microsoft,
          L"and it comes back as Microsoft");
    AuthEndSession();
    Check(AuthRemoveAccount(personal, L"") == AuthStatus::Ok,
          L"a provider account is removed without a password");
    Check(!AuthHasAccount(personal), L"and is gone");

    Group(L"changing and removing an account");
    const std::wstring better = L"an even better phrase";
    Check(AuthChangePassword(email, L"not the password", better) == AuthStatus::BadCredentials,
          L"changing needs the current password");
    Check(AuthChangePassword(email, pass, L"short") == AuthStatus::PasswordTooShort,
          L"changing applies the password rules");
    Check(AuthChangePassword(email, pass, better) == AuthStatus::Ok, L"password changed");
    Check(AuthSignInLocal(email, pass, account) == AuthStatus::BadCredentials,
          L"the old password stops working");
    Check(AuthSignInLocal(email, better, account) == AuthStatus::Ok, L"the new password works");
    Check(ValidatePassword(email, std::wstring(129, L'x')) == AuthStatus::PasswordTooLong,
          L"over-long password reported");

    Check(AuthRemoveAccount(email, L"not the password") == AuthStatus::BadCredentials,
          L"removing needs the password");
    Check(AuthRemoveAccount(email, better) == AuthStatus::Ok, L"account removed");
    Check(!AuthHasAccount(email), L"the removed account is gone");
    Check(AuthSignInLocal(email, better, account) == AuthStatus::BadCredentials,
          L"the removed account cannot sign in");

    Group(L"reset without the password");
    Check(AuthResetAccount(throttled) == AuthStatus::Ok, L"reset removes a forgotten account");
    Check(!AuthHasAccount(throttled), L"the reset account is gone");
    Check(AuthResetAccount(throttled) == AuthStatus::BadCredentials,
          L"resetting a missing account is reported");

    SetEnvironmentVariableW(L"KOPAC_AUTH_DIR", nullptr);
    SetEnvironmentVariableW(L"KOPAC_AUTH_ITER", nullptr);
}

}  // namespace

// The harness turns one sentence into "which weight, which device, which connection" and
// reports what it decided. The same idea here, against the library and the gateway, so the
// planner is checked without a window and without a running engine.
void TestPlacement() {
    Group(L"where a model can run");

    const unsigned long long gb = 1024ull * 1024ull * 1024ull;
    const unsigned long long disk = 500 * gb;

    Hardware hw;
    hw.ramTotal = 32 * gb;
    hw.ramFree = 16 * gb;
    hw.cores = 8;
    hw.gpus.push_back({L"NVIDIA GeForce RTX 3060", 8 * gb});

    const Placement fits = PlanResidency(4 * gb, hw, disk);   // `small` and `near` are Windows macros
    Check(fits.where == Residency::Vram && fits.gpu == 0, L"a model that fits VRAM is planned for VRAM");
    Check(fits.reason.find(L"NVIDIA GeForce RTX 3060") != std::wstring::npos, L"and the sentence names the card",
          fits.reason);
    Check(fits.reason.find(HumanBytes(4 * gb)) != std::wstring::npos, L"with the size it holds", fits.reason);

    // 8 GB of VRAM with a tenth kept back for the context: 7.5 GB does not fit there.
    const Placement tight = PlanResidency(7500ull * 1000 * 1000, hw, disk);
    Check(tight.where == Residency::Ram, L"a model too big for the headroom goes to RAM", tight.reason);

    const Placement huge = PlanResidency(30 * gb, hw, disk);
    Check(huge.where == Residency::Disk, L"a model bigger than RAM streams from disk", huge.reason);
    Check(huge.reason.find(L"dense") != std::wstring::npos, L"and says which part stays in memory", huge.reason);

    Hardware tiny = hw;
    tiny.ramFree = gb / 2;
    tiny.gpus.clear();
    const Placement nothing = PlanResidency(41 * gb, tiny, 2 * gb);
    Check(nothing.where == Residency::TooBig, L"a model that fits nowhere says so", nothing.reason);

    Check(PlanResidency(0, hw, disk).where == Residency::Ram, L"a folder nobody measured is not guessed into VRAM");

    Same(ResidencyLabel(Residency::Vram), std::wstring(L"VRAM"), L"the pill for VRAM");
    Same(ResidencyLabel(Residency::Disk), std::wstring(L"disk"), L"and the one for disk");

    // Several models at once, each on a different component: the second sees what the first took.
    Hardware twoGpus = hw;
    twoGpus.gpus = {{L"GPU A", 8 * gb}, {L"GPU B", 8 * gb}};
    twoGpus.ramFree = 4 * gb;
    const std::vector<Placement> places = PlanAll({6 * gb, 6 * gb, 6 * gb}, twoGpus, disk);
    Check(places.size() == 3, L"one placement per model");
    Check(places[0].where == Residency::Vram && places[0].gpu == 0, L"the first model takes the first card");
    Check(places[1].where == Residency::Vram && places[1].gpu == 1,
          L"the second goes to the other card, not onto the first", places[1].reason);
    Check(places[2].where == Residency::Disk, L"the third fits neither card and streams instead", places[2].reason);

    Hardware cpuOnly = twoGpus;
    cpuOnly.gpus.clear();
    const std::vector<Placement> shared = PlanAll({2 * gb, 2 * gb, 2 * gb}, cpuOnly, disk);
    Check(shared[0].where == Residency::Ram, L"a model in RAM");
    Check(shared[1].where != Residency::Ram, L"and the next one does not claim memory the first is using",
          shared[1].reason);

    const Hardware detected = DetectHardware();
    Check(detected.ramTotal > 0 && detected.cores > 0, L"the machine reports its memory and its cores",
          std::to_wstring(detected.ramTotal / gb) + L" GB, " + std::to_wstring(detected.cores) + L" cores");
}

void TestDownloadFolder(const std::wstring& root) {
    Group(L"where a download goes");

    std::wstring problem;
    Check(!DownloadRoomFor(L"", 1ull << 20, &problem), L"an empty folder is refused");
    Check(problem.find(L"choose a folder") != std::wstring::npos, L"and says to choose one", problem);

    const std::wstring inside = Join(root, L"downloads");
    EnsureDir(inside);
    problem.clear();
    Check(DownloadRoomFor(inside, 1ull << 20, &problem), L"a folder with room takes the download", problem);

    problem.clear();
    Check(!DownloadRoomFor(inside, 1ull << 60, &problem), L"a download bigger than the volume is refused");
    Check(problem.find(L"not enough space") != std::wstring::npos && problem.find(inside) != std::wstring::npos,
          L"and the sentence names the folder and the room", problem);

    // The console makes the folder, so the room that counts is on the parent's volume.
    problem.clear();
    Check(DownloadRoomFor(Join(root, L"not-created-yet"), 1ull << 20, &problem),
          L"a folder that does not exist yet is measured on its parent", problem);

    Check(!NeedsLibraryRoot(root, {root}), L"the library's own folder needs no root of its own");
    Check(!NeedsLibraryRoot(inside, {root}), L"nor does anything under it");
    Check(NeedsLibraryRoot(L"C:\\somewhere\\else", {root}), L"a folder outside every root does");
    Check(NeedsLibraryRoot(root + L"-elsewhere", {root}), L"and so does a folder that only shares the name");

    // Chosen once, kept: the setting travels with the settings file the way the rest does.
    Settings chosen;
    chosen.downloadDir = inside;
    chosen.Save(Join(root, L"download-settings.ini"));
    Settings back;
    back.Load(Join(root, L"download-settings.ini"));
    Same(back.downloadDir, inside, L"the chosen folder survives a restart");
    Same(back.DownloadDir(), inside, L"and is the one the page shows");

    Settings plain;
    Same(plain.DownloadDir(), plain.PrimaryRoot(), L"with nothing chosen, downloads go to the first library folder");
}

void TestSubAgents(const std::wstring& root) {
    std::wprintf(L"\n== sub-agents: one sentence becomes a worker ==\n");

    auto has = [](const std::vector<std::wstring>& list, const wchar_t* word) {
        return std::find(list.begin(), list.end(), word) != list.end();
    };
    const auto coding = SubAgentCapabilities(L"write a python service and refactor the build");
    Check(has(coding, L"coding"), L"a coding request asks for coding");
    const auto analyse = SubAgentCapabilities(L"analyse this long document and plan the architecture");
    Check(has(analyse, L"reasoning") && has(analyse, L"long-context"),
          L"an analysis of a document asks for reasoning and long context");
    Check(has(SubAgentCapabilities(L"draw a picture of a bird"), L"image"), L"a drawing asks for an image");
    Check(has(SubAgentCapabilities(L"look at this screenshot"), L"vision"), L"a screenshot asks for vision");
    Check(has(SubAgentCapabilities(L"automate the release workflow"), L"tools"), L"an automation asks for tools");
    const auto plain = SubAgentCapabilities(L"say hello");
    Check(plain.size() == 1 && plain[0] == L"chat", L"a request that asks for nothing asks for chat");

    Same(SubAgentCapabilityLine({L"coding", L"reasoning"}), std::wstring(L"coding, reasoning"),
         L"the capability line is comma separated");
    Same(SubAgentCapabilityLine({}), std::wstring(L"chat"), L"and chat when there is nothing");

    Same(SubAgentName(L"write a tiny saas app. Then more.", L"x"), std::wstring(L"Write a tiny saas app"),
         L"the name is the first sentence, capitalised");
    const std::wstring longPrompt(80, L'a');
    const std::wstring shortened = SubAgentName(longPrompt, L"x");
    Check(shortened.size() == 48 && shortened.substr(45) == L"...", L"a long request is cut to 48 characters");
    Same(SubAgentName(L"   ", L"deepseek"), std::wstring(L"Sub-agent on deepseek"),
         L"and an empty one falls back to the model");

    // Two models on disk, the second one served: the plan has to take the served one.
    std::vector<ModelInfo> models(2);
    models[0].path = Join(root, L"models/qwen-coder");
    models[0].name = L"qwen-coder";
    models[0].complete = true;
    models[0].bytes = 20ull * 1024 * 1024 * 1024;
    models[1].path = Join(root, L"models/deepseek");
    models[1].name = L"deepseek-v4-flash";
    models[1].complete = true;
    models[1].bytes = 10ull * 1024 * 1024 * 1024;

    const SubAgentPlan served = PlanSubAgent(L"write a python service", models, models[1].path, true, 8000);
    Check(served.feasible, L"a request plans cleanly when the gateway serves a model", served.reason);
    Same(served.modelName, L"deepseek-v4-flash", L"and it is the model being served, not merely the best match");
    Same(served.device, L"gpu", L"on this machine's device");
    Same(served.endpoint, L"http://127.0.0.1:8000", L"talking to the gateway's own port");
    Check(served.steps.size() >= 2, L"and the plan says how it decided");
    Check(has(served.capabilities, L"coding"), L"with the capability it was asked for");
    Check(served.name == L"Write a python service", L"named from the request");

    const SubAgentPlan cpu = PlanSubAgent(L"say hello", models, models[0].path, false, 8123);
    Same(cpu.device, L"cpu", L"a CPU-only machine plans the same agent on the CPU");

    const SubAgentPlan idle = PlanSubAgent(L"write a python service", models, L"", true, 8000);
    Check(!idle.feasible, L"nothing served means no sub-agent yet");
    Check(idle.reason.find(L"Serve ") == 0 && idle.reason.find(L"qwen-coder") != std::wstring::npos,
          L"and the plan names the model to serve", idle.reason);

    const SubAgentPlan empty = PlanSubAgent(L"write a python service", {}, L"", true, 8000);
    Check(!empty.feasible && empty.reason.find(L"no model") != std::wstring::npos,
          L"an empty library says so instead of planning", empty.reason);

    std::vector<ModelInfo> partial(1);
    partial[0].path = Join(root, L"models/half");
    partial[0].name = L"half";
    partial[0].complete = false;
    const SubAgentPlan incomplete = PlanSubAgent(L"say hello", partial, L"", true, 8000);
    Check(!incomplete.feasible && incomplete.reason.find(L"complete") != std::wstring::npos,
          L"a half-downloaded model is not a candidate", incomplete.reason);

    const SubAgentPlan silent = PlanSubAgent(L"   ", models, models[0].path, true, 8000);
    Check(!silent.feasible && silent.reason.find(L"Say what") == 0,
          L"an empty request is refused before any planning", silent.reason);

    // The registry: what the page lists is what was on disk.
    SubAgent one = MakeSubAgent(served, 1700000000000LL);
    one.id = NextSubAgentId({});
    Same(one.id, L"sub-1", L"the first sub-agent is sub-1");
    Same(SubAgentRowTitle(one), served.name, L"its row is its name");
    Same(SubAgentRowSubtitle(one), std::wstring(L"deepseek-v4-flash  \u00b7  gpu  \u00b7  coding  \u00b7  ready"),
         L"and the row underneath says model, device, capability and state");
    Same(one.state, L"ready", L"a feasible plan makes a ready agent");

    SubAgent two = one;
    two.id = L"sub-3";
    two.name = L"Second | agent";   // the bar would split the line if it reached the file
    Same(NextSubAgentId({one, two}), L"sub-4", L"the next id follows the highest one");

    const std::wstring registry = Join(root, L"subagents.txt");
    Check(SaveSubAgents(registry, {one, two}), L"the registry is written");
    std::vector<SubAgent> readBack;
    Check(LoadSubAgents(registry, readBack), L"and reads back");
    Check(readBack.size() == 2, L"with both agents", std::to_wstring(readBack.size()));
    Same(readBack[0].name, one.name, L"names survive");
    Same(readBack[0].modelName, L"deepseek-v4-flash", L"so do models");
    Same(readBack[1].name, L"Second   agent", L"a bar inside a name is neutralised, not a second field");
    Check(!LoadSubAgents(Join(root, L"not-ours.txt"), readBack), L"a file with another header is not ours");
    WriteTextFile(Join(root, L"half-broken.txt"), L"kopac-subagents 1\nnot enough fields\nsub-9|ok|p||m|cpu|ready|chat|1\n");
    std::vector<SubAgent> mixed;
    Check(LoadSubAgents(Join(root, L"half-broken.txt"), mixed) && mixed.size() == 1 && mixed[0].id == L"sub-9",
          L"a malformed line is dropped instead of losing the registry");
    // ---- a turn: what would leave for the gateway, recorded instead of sent ----
    // The harness's child agents run their turns against the connection in their plan. This
    // is the same seam: a transport that answers instead of a socket, so the body, the
    // conversation it carries and every refusal are checked without a window or an engine.
    std::vector<SubAgentRequest> sent;
    const auto transport = [&sent](const SubAgentRequest& request) {
        sent.push_back(request);
        HttpResult result;
        if (sent.size() == 2) {
            result.status = 503;   // the one turn that reaches a gateway with nothing loaded
            result.body = "no model loaded";
        } else {
            result.status = 200;
            result.body = "{\"choices\":[{\"message\":{\"role\":\"assistant\",\"content\":\"done: 3 files\"}}]}";
        }
        return result;
    };
    const auto bodyHas = [](const SubAgentRequest& request, const char* needle) {
        return request.body.find(needle) != std::string::npos;
    };
    const auto countOf = [](const std::string& hay, const char* needle) {
        int n = 0;
        const std::string find(needle);
        for (size_t at = hay.find(find); at != std::string::npos; at = hay.find(find, at + find.size())) ++n;
        return n;
    };

    SubAgent worker = one;   // "Write a python service", deepseek-v4-flash, gpu, :8000
    const SubAgentRequest composed = ComposeSubAgentTurn(worker, 8000, L"fix the build", true);
    Same(composed.path, std::wstring(L"/v1/chat/completions"), L"a turn goes to the engine's own chat route");
    Check(composed.port == 8000, L"on the gateway's port");
    Same(composed.prompt, std::wstring(L"fix the build"), L"and carries the sentence that leaves");
    Check(bodyHas(composed, "\"model\":\"deepseek-v4-flash\""), L"the body names the model the plan chose");
    Check(bodyHas(composed, "You are"), L"the system sentence introduces the agent");
    Check(bodyHas(composed, "Purpose:"), L"with the purpose it was made for");
    Check(bodyHas(composed, "(gpu)"), L"and the device");
    Check(bodyHas(composed, "http://127.0.0.1:8000"), L"and the connection it talks to");
    Check(bodyHas(composed, "\"role\":\"user\",\"content\":\"Task: fix the build\""),
          L"an assignment arrives as a task");
    Check(bodyHas(composed, "\"stream\":false"), L"one answer, not a stream");
    Check(countOf(composed.body, "\"role\":\"user\"") == 1, L"the first turn carries one user message");
    {
        json::Value parsed;
        Check(json::Parse(composed.body, parsed), L"the body is valid JSON");
        const json::Value* messages = parsed.Get("messages");
        Check(messages && messages->type == json::Value::Array && messages->array.size() == 2,
              L"and holds the system sentence and the task");
    }

    // A purpose and a prompt full of quotes, backslashes and newlines still make a body the
    // engine can read: this is the one place the app writes JSON out, so it is where it lies.
    SubAgent tricky = worker;
    tricky.purpose = L"say \"hi\" and C:\\models\\x, then \u0161top";
    const SubAgentRequest escaped = ComposeSubAgentTurn(tricky, 8000, L"line one\nline two", false);
    {
        json::Value parsed;
        Check(json::Parse(escaped.body, parsed), L"quotes, backslashes and newlines are escaped, not pasted");
        const json::Value* messages = parsed.Get("messages");
        Check(messages && messages->array.size() == 2, L"with nothing added or dropped");
    }

    SubAgent agent = worker;
    const SubAgentReply first = RunSubAgentTurn(agent, 8000, L"fix the build", true, transport);
    Check(first.ok, L"a turn that gets an answer succeeds", first.error);
    Same(first.text, std::wstring(L"done: 3 files"), L"the answer is read out of the gateway's JSON");
    Check(agent.turns == 1 && agent.history.size() == 2, L"and the exchange is kept with the agent",
          std::to_wstring(agent.turns) + L" turns, " + std::to_wstring(agent.history.size()) + L" messages");
    Same(agent.state, std::wstring(L"ready"), L"a finished turn leaves it ready");
    Same(agent.history[0].text, std::wstring(L"Task: fix the build"), L"the assignment was stored with its prefix");
    Same(agent.history[1].text, std::wstring(L"done: 3 files"), L"and the answer sits under it");

    const SubAgentReply second = RunSubAgentTurn(agent, 8000, L"and the tests", false, transport);
    Check(!second.ok && second.error.find(L"503") != std::wstring::npos,
          L"a gateway error is reported with the code it answered", second.error);
    Check(agent.turns == 1 && agent.history.size() == 2, L"and a failed turn leaves the conversation untouched");
    Check(sent.size() == 2, L"two turns reached the transport", std::to_wstring(sent.size()));
    Check(countOf(sent[1].body, "\"role\":\"user\"") == 2,
          L"the second turn carries the first exchange with it");
    Check(countOf(sent[1].body, "\"role\":\"system\"") == 1, L"and rebuilds the system sentence once");
    Check(bodyHas(sent[1], "\"content\":\"and the tests\""), L"a message arrives as it was typed");

    const size_t before = sent.size();
    const SubAgentReply silentTurn = RunSubAgentTurn(agent, 8000, L"   ", true, transport);
    Check(!silentTurn.ok && silentTurn.error.find(L"empty") != std::wstring::npos,
          L"an empty task is refused", silentTurn.error);

    SubAgent stoppedAgent = agent;
    stoppedAgent.state = L"stopped";
    const SubAgentReply refused =
        RunSubAgentTurn(stoppedAgent, 8000, L"are you there?", false, transport);
    Check(!refused.ok && refused.error.find(L"stopped") != std::wstring::npos,
          L"a stopped sub-agent takes no message", refused.error);
    const SubAgentReply revived = RunSubAgentTurn(stoppedAgent, 8000, L"start again", true, transport);
    Check(revived.ok, L"but a task starts it again", revived.error);
    Check(sent.size() == before + 1, L"and only that task reached the transport",
          std::to_wstring(sent.size() - before));

    SubAgent modelless = agent;
    modelless.modelName.clear();
    const SubAgentReply none = RunSubAgentTurn(modelless, 8000, L"hello", false, transport);
    Check(!none.ok && none.error.find(L"no model") != std::wstring::npos, L"an agent with no model cannot send",
          none.error);

    const SubAgentReply offline = RunSubAgentTurn(agent, 8000, L"hello", false,
                                                  [](const SubAgentRequest&) {
                                                      HttpResult result;
                                                      result.error = L"cannot connect";
                                                      return result;
                                                  });
    Check(!offline.ok && offline.error.find(L"did not answer") != std::wstring::npos,
          L"a gateway that is not there says so instead of failing silently", offline.error);

    Same(SubAgentTurnLine(agent, agent.history[0]), std::wstring(L"you  \u00b7  Task: fix the build"),
         L"the transcript line names the speaker");

    // The page and the worker ask one question before a turn, so the reason a person reads is
    // the reason that stopped it, not a second copy that could drift.
    {
        SubAgent ready = agent;   // one good turn behind it
        Check(SubAgentTurnRefusal(ready, 8000, L"fix the tests", true).empty(),
              L"a turn that can run is refused nothing");
        Check(SubAgentTurnRefusal(ready, 8000, L"   ", true).find(L"task") != std::wstring::npos,
              L"an empty field names the task");
        Check(SubAgentTurnRefusal(ready, 8000, L"   ", false).find(L"message") != std::wstring::npos,
              L"and a message names the message");
        SubAgent down = ready;
        down.state = L"stopped";
        Check(!SubAgentTurnRefusal(down, 8000, L"hi", false).empty(), L"a stopped sub-agent takes no message");
        Check(SubAgentTurnRefusal(down, 8000, L"hi", true).empty(), L"but a task is let through");
        SubAgent bare = ready;
        bare.modelName.clear();
        Check(SubAgentTurnRefusal(bare, 8000, L"hi", false).find(L"no model") != std::wstring::npos,
              L"an agent with no model is refused");
        Check(SubAgentTurnRefusal(ready, 0, L"hi", false).find(L"no model") != std::wstring::npos,
              L"and so is a turn with no port to reach");
        const SubAgentReply again = RunSubAgentTurn(bare, 8000, L"hi", false,
                                                    [](const SubAgentRequest&) { return HttpResult(); });
        Same(again.error, SubAgentTurnRefusal(bare, 8000, L"hi", false),
             L"and the worker refuses with that same sentence, not one of its own");
    }

    // A reply hands back the two turns it recorded, so the page appends what the engine was
    // given instead of guessing which tail of the conversation is new.
    {
        SubAgent fresh = worker;
        const SubAgentReply counted = RunSubAgentTurn(fresh, 8000, L"count the files", true, transport);
        Check(counted.ok && counted.added.size() == 2, L"a reply carries the pair of turns it added",
              std::to_wstring(counted.added.size()));
        if (counted.added.size() == 2) {
            Same(counted.added[0].role, std::wstring(L"user"), L"the question first");
            Same(counted.added[0].text, std::wstring(L"Task: count the files"),
                 L"prefixed the way the engine saw it");
            Same(counted.added[1].role, std::wstring(L"assistant"), L"then the answer");
            Same(counted.added[1].text, counted.text, L"which is the text the page shows");
        }
        Check(fresh.history.size() == 2 && fresh.history[1].text == counted.text,
              L"and those two are the conversation itself, not a copy of it");
    }

    {
        std::vector<SubAgentTurn> longRun;
        for (int i = 0; i < 43; ++i)
            longRun.push_back({i % 2 ? L"assistant" : L"user", L"turn " + std::to_wstring(i)});
        KeepRecentTurns(longRun);
        Check((int)longRun.size() == kTranscriptMessages, L"the cap holds in memory too, not only on disk",
              std::to_wstring(longRun.size()));
        Same(longRun.front().text, std::wstring(L"turn 3"), L"and it drops the oldest");
        Same(longRun.back().text, std::wstring(L"turn 42"), L"keeping the newest last");
    }

    Same(SubAgentHeadline(L"done: 3 files\n\nand the build is green"), std::wstring(L"done: 3 files"),
         L"the activity line is the first line of the answer");
    Check(SubAgentHeadline(std::wstring(80, L'x')).size() == 60, L"cut to 60 characters",
          std::to_wstring(SubAgentHeadline(std::wstring(80, L'x')).size()));
    Check(SubAgentHeadline(std::wstring(80, L'x')).substr(57) == L"...", L"with an ellipsis where it stops");

    // While a turn is out the row and the pane say working, without the registry recording a
    // state a window could be closed in.
    Check(SubAgentRowSubtitle(agent, true).find(L"working") != std::wstring::npos,
          L"a row with a turn out reads working", SubAgentRowSubtitle(agent, true));
    Check(SubAgentDetailsOf(agent, true).state.find(L"working") != std::wstring::npos,
          L"and so does the details pane", SubAgentDetailsOf(agent, true).state);
    Check(SubAgentRowSubtitle(agent).find(L"working") == std::wstring::npos, L"while an idle one does not");

    WriteTextFile(Join(root, L"midturn-registry.txt"),
                  L"kopac-subagents 1\nsub-9|Kept|was mid-turn|p||cpu|working|chat|1700000009000|"
                  L"http://127.0.0.1:8000|1\n");
    std::vector<SubAgent> midTurn;
    LoadSubAgents(Join(root, L"midturn-registry.txt"), midTurn);
    Check(midTurn.size() == 1 && midTurn[0].state == L"ready",
          L"a registry left saying working by a window closed mid-turn loads as ready",
          midTurn.empty() ? std::wstring(L"nothing") : midTurn[0].state);

    // The registry grew two fields, so a line written before they existed is still the same
    // agent - and what the page shows (endpoint, turns) survives a save.
    WriteTextFile(Join(root, L"old-registry.txt"),
                  L"kopac-subagents 1\nsub-2|Old|do a thing|p||cpu|ready|chat|1700000002000\n");
    std::vector<SubAgent> older;
    Check(LoadSubAgents(Join(root, L"old-registry.txt"), older) && older.size() == 1 && older[0].endpoint.empty() &&
              older[0].turns == 0,
          L"a line written before endpoints and turns existed still loads");
    // A registry another tool wrote carries a UTF-8 byte order mark; the header is still the
    // header, and the mark never reaches the reader.
    const std::wstring bomFile = Join(root, L"bom-registry.txt");
    {
        std::ofstream out(std::filesystem::path(bomFile), std::ios::binary | std::ios::trunc);
        const char bytes[] =
            "\xEF\xBB\xBFkopac-subagents 1\nsub-7|Bom|p|p|m|cpu|ready|chat|1|http://127.0.0.1:8000|2\n";
        out.write(bytes, (std::streamsize)sizeof(bytes) - 1);
    }
    std::vector<SubAgent> bomAgents;
    Check(LoadSubAgents(bomFile, bomAgents) && bomAgents.size() == 1 && bomAgents[0].turns == 2,
          L"a registry saved with a UTF-8 byte order mark is still ours");
    Check(ReadTextFile(bomFile).rfind(L"\uFEFF", 0) != 0, L"and the mark never reaches the reader");

    const std::wstring turned = Join(root, L"turns.txt");
    Check(SaveSubAgents(turned, {agent}), L"a registry with a turn count is written");
    std::vector<SubAgent> reloaded;
    Check(LoadSubAgents(turned, reloaded) && reloaded.size() == 1 && reloaded[0].turns == 1 &&
              reloaded[0].endpoint == agent.endpoint,
          L"and the endpoint and the turn count come back with it");

    // ---- what the details pane paints, read off the agent ----
    // The pane adds no logic of its own: it draws these strings. A pane that disagreed with the
    // registry - a stale endpoint, a turn count that was never loaded - would fail here instead
    // of only looking odd in a photograph.
    const SubAgentDetails shown = SubAgentDetailsOf(one);   // one: endpoint :8000, no turns yet
    Same(shown.model, std::wstring(L"deepseek-v4-flash"), L"the pane shows the model the plan chose");
    Same(shown.device, std::wstring(L"gpu"), L"and the device");
    Same(shown.connection, std::wstring(L"http://127.0.0.1:8000"), L"and the connection it was planned on");
    Same(shown.capabilities, std::wstring(L"coding"), L"and the capabilities");
    Same(shown.purpose, std::wstring(L"write a python service"), L"and the purpose it was made for");
    Check(shown.state.find(L"0 turns") != std::wstring::npos, L"and a zero count rather than no count at all",
          shown.state);

    SubAgent moved = one;
    moved.endpoint = L"http://127.0.0.1:8799";
    Same(SubAgentDetailsOf(moved).connection, std::wstring(L"http://127.0.0.1:8799"),
         L"a different port on the agent is a different connection on the page");

    SubAgent after = one;
    after.turns = 1;
    Check(SubAgentDetailsOf(after).state.find(L"1 turn") != std::wstring::npos,
          L"one turn reads as one turn in the state row", SubAgentDetailsOf(after).state);
    Same(SubAgentTurnCount(0), std::wstring(L"0 turns"), L"no turns still has a count");
    Same(SubAgentTurnCount(1), std::wstring(L"1 turn"), L"one turn is singular");
    Same(SubAgentTurnCount(4), std::wstring(L"4 turns"), L"and the rest are plural");

    // The nine-field line written before endpoints and turns existed: the pane must say what
    // the file says - nothing planned, no turns - and not invent either.
    WriteTextFile(Join(root, L"old-line.txt"),
                  L"kopac-subagents 1\nsub-4|Legacy|do a thing|p|qwen-coder|cpu|ready|coding|1700000004000\n");
    std::vector<SubAgent> legacy;
    if (LoadSubAgents(Join(root, L"old-line.txt"), legacy) && legacy.size() == 1) {
        const SubAgentDetails old = SubAgentDetailsOf(legacy[0]);
        Same(old.connection, std::wstring(L"not planned yet"), L"an old line has no connection, and the pane says so");
        Check(old.state.find(L"0 turns") != std::wstring::npos, L"and no turns to count", old.state);
        Same(old.model, std::wstring(L"qwen-coder"), L"while the model it was saved with still shows");
        Same(old.device, std::wstring(L"cpu"), L"and the device");
        Check(legacy[0].endpoint.empty() && legacy[0].turns == 0,
              L"which is exactly what the registry holds for it");
    } else {
        Check(false, L"the old nine-field line still loads", std::to_wstring(legacy.size()));
    }

    // And the same for the line that does carry them: the pane and the file agree.
    Same(SubAgentDetailsOf(reloaded[0]).connection, agent.endpoint,
         L"a loaded agent's connection is the one the pane shows");
    Check(SubAgentDetailsOf(reloaded[0]).state.find(L"1 turn") != std::wstring::npos,
          L"and its turn count comes out of the file, not out of the pane", SubAgentDetailsOf(reloaded[0]).state);

    // ---- the transcript file: one per agent, read back after a restart ----
    const std::wstring tdir = Join(root, L"subagents");
    const std::wstring tpath = TranscriptPath(tdir, L"sub-1");
    Check(tpath.size() > 4 && tpath.substr(tpath.size() - 4) == L".log",
          L"a transcript is a .log file of its own, beside the registry", tpath);
    Check(TranscriptPath(L"", L"sub-1").empty() && TranscriptPath(tdir, L"").empty(),
          L"with no folder or no agent id there is no file to name");

    std::vector<SubAgentTurn> unwritten;
    Check(!LoadTranscript(tpath, unwritten) && unwritten.empty(),
          L"a transcript that was never written reads as empty, not as an error");

    Check(SaveTranscript(tpath, {{L"user", L"Task: fix the build"}, {L"assistant", L"done: 3 files"}}),
          L"a transcript is written");
    std::vector<SubAgentTurn> onDisk;
    Check(LoadTranscript(tpath, onDisk), L"and reads back");
    Check(onDisk.size() == 2 && onDisk[0].role == L"user" && onDisk[0].text == L"Task: fix the build" &&
              onDisk[1].role == L"assistant" && onDisk[1].text == L"done: 3 files",
          L"in order, with the roles it was given", std::to_wstring(onDisk.size()));

    Check(AppendTranscript(tpath, {L"user", L"and the tests"}), L"a later turn appends");
    std::vector<SubAgentTurn> grown;
    Check(LoadTranscript(tpath, grown) && grown.size() == 3 && grown[2].text == L"and the tests",
          L"without losing the ones already there", std::to_wstring(grown.size()));
    Check(grown[0].text == L"Task: fix the build", L"and the first turn is still the first turn");

    // One turn, one line: a bar or a newline inside the text cannot split it.
    const std::wstring flatPath = TranscriptPath(tdir, L"sub-9");
    Check(AppendTranscript(flatPath, {L"assistant", L"a|b\nc"}), L"a turn holding a bar and a newline is written");
    std::vector<SubAgentTurn> flattened;
    Check(LoadTranscript(flatPath, flattened) && flattened.size() == 1 && flattened[0].text == L"a b c",
          L"and comes back on one line", flattened.empty() ? std::wstring() : flattened[0].text);

    // A foreign file is not a transcript; a line without a role is dropped, the rest survives.
    WriteTextFile(Join(root, L"not-a-transcript.log"), L"something else\nuser|hi\n");
    std::vector<SubAgentTurn> foreign;
    Check(!LoadTranscript(Join(root, L"not-a-transcript.log"), foreign) && foreign.empty(),
          L"a file with another header is not a transcript");
    WriteTextFile(Join(root, L"half-transcript.log"), L"kopac-transcript 1\nno bar here\nuser|kept\n");
    std::vector<SubAgentTurn> halfFile;
    Check(LoadTranscript(Join(root, L"half-transcript.log"), halfFile) && halfFile.size() == 1 &&
              halfFile[0].text == L"kept",
          L"a line without a role is dropped and the rest of the transcript survives");

    // The file keeps a conversation, not an unbounded log.
    const std::wstring longPath = TranscriptPath(tdir, L"sub-long");
    for (int i = 0; i < kTranscriptMessages + 5; ++i)
        AppendTranscript(longPath, {i % 2 ? L"assistant" : L"user", L"turn " + std::to_wstring(i)});
    std::vector<SubAgentTurn> capped;
    Check(LoadTranscript(longPath, capped) && (int)capped.size() == kTranscriptMessages,
          L"only the last turns are kept", std::to_wstring(capped.size()));
    Check(!capped.empty() && capped.front().text == L"turn 5" && capped.back().text == L"turn 44",
          L"and they are the newest ones, in order", capped.empty() ? std::wstring() : capped.front().text);

    // What a restart does: the registry first, then each agent's own file.
    std::vector<SubAgent> restarted;
    Check(LoadSubAgents(registry, restarted) && restarted.size() == 2, L"the registry loads again",
          std::to_wstring(restarted.size()));
    for (auto& saved : restarted) LoadTranscript(TranscriptPath(tdir, saved.id), saved.history);
    Check(restarted.size() == 2 && restarted[0].history.size() == 3 && restarted[1].history.empty(),
          L"and the agent with a transcript opens on it, while the other opens empty",
          restarted.size() == 2 ? std::to_wstring(restarted[0].history.size()) : std::wstring());
    if (restarted.size() == 2 && restarted[0].history.size() == 3)
        Same(SubAgentTurnLine(restarted[0], restarted[0].history[0]), std::wstring(L"you  \u00b7  Task: fix the build"),
             L"so the pane's first line is the conversation that was on disk");
}

int wmain() {
    _setmode(_fileno(stdout), _O_U8TEXT);
    SetConsoleOutputCP(CP_UTF8);
    std::wprintf(L"KOPAC colibri shell - headless regression tests\n");

    std::wstring root = TempRoot();
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    EnsureDir(root);

    TestStrings();
    TestJson();
    TestFilesAndTree(root);
    TestLibrary(root);
    TestIntegrity(root);
    TestSettings(root);
    TestPortabilityAndReset(root);
    TestAgents(root);
    TestSubAgents(root);
    TestServeFlags(root);
    TestServeLogStart();
    TestLogFilter();
    TestTheme();
    TestDownloadFolder(root);
    TestPlacement();
    TestLayout();
    TestAgentsColumn();
    TestJobQueue();
    TestDownloadSet();
    TestProcesses();
    TestHttpAndAgents();
    TestColibri();
    TestAuth(root);

    std::filesystem::remove_all(root, ec);

    std::wprintf(L"\n%ls - %d passed, %d failed, %d skipped\n", g_fail == 0 ? L"PASS" : L"FAIL", g_pass, g_fail,
                 g_skip);
    return g_fail == 0 ? 0 : 1;
}
