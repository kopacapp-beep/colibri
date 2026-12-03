// library.cpp - the model library: whatever folder holds config.json, gguf.json or
// model_index.json is a model colibri can serve.
#include "library.h"

#include <algorithm>
#include <filesystem>

#include "colibri.h"
#include "json.h"

namespace fs = std::filesystem;

namespace kopac {

namespace {

bool SameVolume(const std::wstring& a, const std::wstring& b) {
    wchar_t va[MAX_PATH] = L"", vb[MAX_PATH] = L"";
    const bool okA = GetVolumePathNameW(a.c_str(), va, MAX_PATH) != FALSE;
    const bool okB = GetVolumePathNameW(b.c_str(), vb, MAX_PATH) != FALSE;
    if (okA && okB) return Lower(va) == Lower(vb);
    // a path whose volume does not answer: the drive letter is all that is left
    return a.size() >= 2 && b.size() >= 2 && Lower(a.substr(0, 2)) == Lower(b.substr(0, 2));
}

bool WeightFile(const std::wstring& name) {
    return EndsWithNoCase(name, L".gguf") || EndsWithNoCase(name, L".safetensors") ||
           EndsWithNoCase(name, L".bin") || EndsWithNoCase(name, L".pt");
}

// The files of a model, one level of subfolders deep: the split families keep their
// shards in folders of their own.
void WalkFiles(const fs::path& folder, int depth, std::vector<fs::path>& out) {
    std::error_code ec;
    for (fs::directory_iterator it(folder, fs::directory_options::skip_permission_denied, ec), end; it != end;
         it.increment(ec)) {
        if (ec) break;
        std::error_code fec;
        if (it->is_directory(fec)) {
            if (depth > 0) WalkFiles(it->path(), depth - 1, out);
            continue;
        }
        if (it->is_regular_file(fec)) out.push_back(it->path());
    }
}

}  // namespace

bool ContainsModel(const std::wstring& folder) {
    return FileExists(Join(folder, L"config.json")) || FileExists(Join(folder, L"gguf.json")) ||
           FileExists(Join(folder, L"model_index.json"));
}

void ScanModels(std::vector<ModelInfo>& out, const std::vector<std::wstring>* folderList) {
    out.clear();
    const std::vector<std::wstring>& roots = folderList ? *folderList : g_set.roots;
    for (const auto& root : roots) {
        if (!DirExists(root)) continue;
        std::error_code ec;
        for (fs::directory_iterator it(fs::path(root), fs::directory_options::skip_permission_denied, ec), end;
             it != end; it.increment(ec)) {
            if (ec) break;
            std::error_code fec;
            if (!it->is_directory(fec)) continue;
            std::wstring path = it->path().wstring();
            std::wstring name = it->path().filename().wstring();
            if (name.empty() || name[0] == L'.') continue;
            if (!ContainsModel(path)) continue;
            ModelInfo info;
            info.path = path;
            info.name = name;
            info.family = ModelFamily(path);
            info.complete = FileExists(Join(path, L"config.json")) || FileExists(Join(path, L"gguf.json"));
            info.bytes = DirSize(path);
            info.isLink = (GetFileAttributesW(path.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
            out.push_back(std::move(info));
        }
    }
    std::sort(out.begin(), out.end(), [](const ModelInfo& a, const ModelInfo& b) {
        if (a.inUse != b.inUse) return a.inUse;
        return Lower(a.name) < Lower(b.name);
    });
}

bool AddLibraryRoot(const std::wstring& folder, std::wstring* error) {
    if (!DirExists(folder)) {
        if (error) *error = L"that folder does not exist";
        return false;
    }
    for (const auto& r : g_set.roots) {
        if (Lower(r) == Lower(folder)) {
            if (error) *error = L"that folder is already in the library";
            return false;
        }
    }
    g_set.roots.push_back(folder);
    g_set.Save();
    return true;
}

bool MoveModelIn(const std::wstring& source, Job& job, std::wstring* error) {
    if (!ContainsModel(source)) {
        if (error) *error = L"that folder is not a colibri model (no config.json or gguf.json)";
        return false;
    }
    std::wstring dest = Join(g_set.PrimaryRoot(), Name(source));
    if (Lower(source) == Lower(dest)) {
        if (error) *error = L"that model is already in the library";
        return false;
    }
    if (MoveNeedsCopy(source, dest)) {
        std::wstring room;
        if (!CheckRoomFor(g_set.PrimaryRoot(), (unsigned long long)(DirSize(source) * 1.02), &room)) {
            if (error) *error = room;
            return false;
        }
    }
    job.Report(L"moving " + Name(source), 0.f, false);
    return MoveTree(source, dest,
                    [&job](float p, const std::wstring& file) {
                        job.Report(L"moving " + file, p);
                    },
                    &job.cancel, error);
}

bool LinkModelIn(const std::wstring& source, Job& job, std::wstring* error) {
    if (!ContainsModel(source)) {
        if (error) *error = L"that folder is not a colibri model (no config.json or gguf.json)";
        return false;
    }
    std::wstring dest = Join(g_set.PrimaryRoot(), Name(source));
    if (DirExists(dest) || FileExists(dest)) {
        if (error) *error = L"a model named " + Name(source) + L" is already in the library";
        return false;
    }
    EnsureDir(Parent(dest));
    job.Report(L"linking " + Name(source), 0.f, true);
    ProcResult r = RunProcess(L"cmd.exe", {L"/c", L"mklink", L"/J", dest, source}, L"", 30000);
    if (r.code != 0 || !DirExists(dest)) {
        if (error) *error = L"cannot create the link: " + Trim(Widen(r.out));
        return false;
    }
    job.Done(L"linked");
    return true;
}

bool MoveModel(const std::wstring& source, const std::wstring& destRoot, Job& job, std::wstring* error) {
    if (!DirExists(destRoot)) {
        if (error) *error = L"that destination does not exist";
        return false;
    }
    std::wstring dest = Join(destRoot, Name(source));
    if (Lower(dest) == Lower(source)) {
        if (error) *error = L"the model is already in that folder";
        return false;
    }
    if (MoveNeedsCopy(source, dest)) {
        std::wstring room;
        if (!CheckRoomFor(destRoot, (unsigned long long)(DirSize(source) * 1.02), &room)) {
            if (error) *error = room;
            return false;
        }
    }
    job.Report(L"moving " + Name(source), 0.f, false);
    return MoveTree(source, dest,
                    [&job](float p, const std::wstring& file) {
                        job.Report(L"moving " + file, p);
                    },
                    &job.cancel, error);
}

bool DeleteModel(const std::wstring& path, std::wstring& trashed, Job& job, std::wstring* error) {
    // only inside a folder the library knows
    std::wstring root;
    for (const auto& r : g_set.roots)
        if (Lower(path) != Lower(r) && Lower(path).rfind(Lower(r) + L"\\", 0) == 0) root = r;
    if (root.empty()) {
        if (error) *error = L"the model is outside the library folders: refusing to touch it";
        return false;
    }

    // The trash sits in the same root, so moving into it is a rename: no copy of a
    // 10 GB model, no second copy on the disk. ScanModels skips dot-folders, so a
    // deleted model does not come back as a library entry.
    const std::wstring trash = Join(root, L".kopac-trash");
    if (!EnsureDir(trash)) {
        if (error) *error = L"could not create the trash folder " + trash;
        return false;
    }
    SYSTEMTIME now;
    GetLocalTime(&now);
    wchar_t stamp[32];
    swprintf(stamp, 32, L"%04d%02d%02d-%02d%02d%02d", now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute,
             now.wSecond);
    trashed = Join(trash, std::wstring(stamp) + L"-" + Name(path));
    job.Report(L"moving " + Name(path) + L" to the trash", 0.f, false);
    if (!MoveTree(path, trashed,
                  [&job](float p, const std::wstring& file) { job.Report(L"moving " + file, p); },
                  &job.cancel, error))
        return false;
    job.Report(L"in the trash: " + trashed, 1.f, false);
    return true;
}

bool RestoreModel(const std::wstring& trashed, const std::wstring& original, Job& job, std::wstring* error) {
    if (!DirExists(trashed)) {
        if (error) *error = L"the deleted model is no longer in the trash";
        return false;
    }
    if (DirExists(original) || FileExists(original)) {
        if (error) *error = L"something else is at " + original + L": move it away, then Undo again";
        return false;
    }
    if (!DirExists(Parent(original))) {
        if (error) *error = L"the folder it came from is gone: " + Parent(original);
        return false;
    }
    job.Report(L"restoring " + Name(original), 0.f, false);
    return MoveTree(trashed, original,
                    [&job](float p, const std::wstring& file) { job.Report(L"restoring " + file, p); },
                    &job.cancel, error);
}

bool MoveNeedsCopy(const std::wstring& from, const std::wstring& to) {
    const std::wstring into = DirExists(to) ? to : Parent(to);
    if (into.empty()) return true;
    return !SameVolume(from, into);
}

bool CheckRoomFor(const std::wstring& folder, unsigned long long bytes, std::wstring* error) {
    const std::wstring where = DirExists(folder) ? folder : Parent(folder);
    const unsigned long long free = DiskFree(where.empty() ? folder : where);
    if (free >= bytes) return true;
    if (error) *error = L"not enough space in " + folder + L": " + HumanBytes(bytes) + L" needed, " +
                         HumanBytes(free) + L" free";
    return false;
}

bool DownloadRoomFor(const std::wstring& folder, const unsigned long long bytes, std::wstring* problem) {
    if (Trim(folder).empty()) {
        if (problem) *problem = L"choose a folder for the download first: the field beside Download";
        return false;
    }
    // Nothing is created here: CheckRoomFor measures the volume of the nearest folder that is
    // there, which for a folder the download will make is its parent.
    return CheckRoomFor(folder, bytes, problem);
}

bool NeedsLibraryRoot(const std::wstring& folder, const std::vector<std::wstring>& roots) {
    std::wstring want = Lower(Trim(folder));
    while (!want.empty() && (want.back() == L'\\' || want.back() == L'/')) want.pop_back();
    if (want.empty()) return true;
    for (const auto& root : roots) {
        std::wstring have = Lower(Trim(root));
        while (!have.empty() && (have.back() == L'\\' || have.back() == L'/')) have.pop_back();
        if (have.empty()) continue;
        if (want == have) return false;
        // a separator has to follow, or C:\\models2 would count as inside C:\\models
        if (want.size() > have.size() && want.compare(0, have.size(), have) == 0 &&
            (want[have.size()] == L'\\' || want[have.size()] == L'/'))
            return false;
    }
    return true;
}

std::wstring IncompleteDownload(const std::wstring& path)
{
    // The .part file is the loudest sign and it names the transfer that stopped, so it is
    // reported before the manifest, which can only say the download was not finished.
    WIN32_FIND_DATAW found{};
    const HANDLE search = FindFirstFileW(Join(path, L"*.part").c_str(), &found);
    if (search != INVALID_HANDLE_VALUE)
    {
        const std::wstring part = found.cFileName;
        FindClose(search);
        return L"the download stopped partway (" + part + L" is still a .part file): " +
               L"Check on the Models page says what is short, and Repair fetches it";
    }
    const wchar_t* const manifests[] = {L".colibri-download.json", L".kopac-download.json"};
    for (const wchar_t* name : manifests)
    {
        json::Value manifest;
        const std::string raw = Narrow(ReadTextFile(Join(path, name)));
        if (raw.empty() || !json::Parse(raw, manifest) || manifest.type != json::Value::Object)
            continue;
        if (manifest.Has("complete") && !manifest.Bool("complete"))
            return L"the download marked itself incomplete: Check on the Models page says " +
                   std::wstring(L"what is short, and Repair fetches it");
    }
    return std::wstring();
}

bool CheckModel(const std::wstring& path, CheckResult& out, Job& job, std::wstring* error) {
    out = CheckResult();
    if (!DirExists(path)) {
        if (error) *error = L"that model's folder is gone";
        return false;
    }
    if (!ContainsModel(path)) {
        if (error) *error = L"that folder is not a colibri model any more";
        return false;
    }

    json::Value manifest;
    const std::string raw = Narrow(ReadTextFile(Join(path, L".colibri-download.json")));
    const bool haveManifest = !raw.empty() && json::Parse(raw, manifest) && manifest.type == json::Value::Object;

    if (haveManifest) {
        out.hasManifest = true;
        std::vector<const json::Value*> listed;
        const json::Value* files = manifest.Get("files");
        if (files && files->type == json::Value::Array)
            for (const auto& f : files->array)
                if (f.type == json::Value::Object) listed.push_back(&f);
        out.files = (int)listed.size();
        unsigned long long wanted = 0, present = 0;
        int seen = 0;
        std::wstring firstProblem, firstCount;
        for (const json::Value* f : listed) {
            if (job.Cancelled()) {
                if (error) *error = L"cancelled";
                return false;
            }
            const std::wstring rel = Widen(f->Str("path"));
            const unsigned long long want = (unsigned long long)f->Num("size", 0);
            job.Report(L"checking " + rel, out.files > 0 ? (float)seen / (float)out.files : 0.f);
            ++seen;
            wanted += want;
            const std::wstring full = Join(path, rel);
            std::error_code ec;
            const bool there = FileExists(full);
            const unsigned long long got = there ? (unsigned long long)fs::file_size(fs::path(full), ec) : 0;
            if (!there) {
                ++out.missing;
                if (firstProblem.empty()) {
                    firstProblem = rel + L" is missing";
                    firstCount = L"missing";
                }
                continue;
            }
            present += got;
            if (ec || got != want) {
                ++out.wrongSize;
                if (firstProblem.empty()) {
                    firstProblem = rel + L" is " + HumanBytes(got) + L" of " + HumanBytes(want);
                    firstCount = L"wrong";
                }
            }
        }
        if (firstProblem.empty() && manifest.Has("complete") && !manifest.Bool("complete"))
            firstProblem = L"the download marked itself incomplete";
        out.problem = firstProblem;
        out.ok = firstProblem.empty();
        if (out.ok) {
            out.detail = L"all " + std::to_wstring(out.files) + L" files match the download manifest (" +
                         HumanBytes(present) + L")";
        } else {
            out.detail = std::to_wstring(out.missing + out.wrongSize) + L" of " + std::to_wstring(out.files) +
                         L" files do not match the manifest (" + HumanBytes(present) + L" of " + HumanBytes(wanted) +
                         L" here)";
        }
        job.Report(L"checked " + Name(path), 1.f, false);
        return true;
    }

    // No manifest: a model somebody put here by hand. Only what can be seen is
    // checked, and the message says so rather than implying a hash was compared.
    std::wstring marker = FileExists(Join(path, L"config.json"))    ? L"config.json"
                          : FileExists(Join(path, L"gguf.json"))    ? L"gguf.json"
                                                                    : L"model_index.json";
    json::Value parsed;
    const std::wstring markerText = ReadTextFile(Join(path, marker));
    std::wstring problem = markerText.empty() || !json::Parse(Narrow(markerText), parsed)
                               ? marker + L" is not readable JSON"
                               : L"";
    std::vector<fs::path> files;
    WalkFiles(fs::path(path), 1, files);
    unsigned long long weights = 0;
    int weightFiles = 0, emptyFiles = 0;
    std::wstring emptyName;
    for (const auto& f : files) {
        std::error_code ec;
        const unsigned long long size = (unsigned long long)fs::file_size(f, ec);
        if (ec || size == 0) {
            ++emptyFiles;
            if (emptyName.empty()) emptyName = f.filename().wstring();
            continue;
        }
        if (WeightFile(f.filename().wstring())) {
            ++weightFiles;
            weights += size;
        }
    }
    // an empty file is the more specific complaint: say which one
    if (problem.empty() && emptyFiles > 0) problem = emptyName + L" is empty";
    if (problem.empty() && weightFiles == 0) problem = L"there are no weight files here, only the descriptors";
    out.problem = problem;
    out.ok = problem.empty();
    out.detail = out.ok ? marker + L" parses and " + std::to_wstring(weightFiles) + L" weight files are there (" +
                         HumanBytes(weights) + L"); no download manifest to compare against"
                      : problem;
    job.Report(L"checked " + Name(path), 1.f, false);
    return true;
}

}  // namespace kopac
