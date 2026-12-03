// library.h - the model library on this disk: scan, add, link, move, delete.
#pragma once

#include <windows.h>

#include <string>
#include <vector>

#include "core.h"

namespace kopac {

struct ModelInfo {
    std::wstring path;
    std::wstring name;
    std::wstring family;
    unsigned long long bytes = 0;
    bool complete = false;
    bool inUse = false;
    bool isLink = false;
};

bool ContainsModel(const std::wstring& folder);
// roots = nullptr scans g_set.roots; pass a snapshot to scan off the UI thread
void ScanModels(std::vector<ModelInfo>& out, const std::vector<std::wstring>* roots = nullptr);

bool AddLibraryRoot(const std::wstring& folder, std::wstring* error);
bool MoveModelIn(const std::wstring& source, Job& job, std::wstring* error);
bool LinkModelIn(const std::wstring& source, Job& job, std::wstring* error);
bool MoveModel(const std::wstring& source, const std::wstring& destRoot, Job& job, std::wstring* error);
// A delete is reversible: the folder is renamed into <root>\.kopac-trash (same volume,
// so it is a rename and not a copy) where the library scan does not look, and `trashed`
// comes back as the path Undo needs. Nothing is erased from disk here.
bool DeleteModel(const std::wstring& path, std::wstring& trashed, Job& job, std::wstring* error);
// Undo: puts the folder back where it was, and refuses if something took that place.
bool RestoreModel(const std::wstring& trashed, const std::wstring& original, Job& job, std::wstring* error);

// How a model's files compare with what was downloaded. `coli setup` leaves
// .colibri-download.json in the model folder listing every file with its size and
// hash; a model somebody moved in by hand has no manifest, so there the check falls
// back to what can be seen without it: the descriptor parses and the weights exist.
struct CheckResult {
    bool ok = false;
    bool hasManifest = false;
    int files = 0;        // files the manifest lists
    int missing = 0;      // of those, not on disk
    int wrongSize = 0;    // of those, the wrong number of bytes
    std::wstring detail;  // one line: the verdict, or the count of what disagrees
    std::wstring problem;  // the first thing wrong; empty when the model is whole
};

bool CheckModel(const std::wstring& path, CheckResult& out, Job& job, std::wstring* error);

/// Why a folder cannot serve yet, or empty when it looks finished. A transfer that
/// stopped leaves the bytes it had in a .part file, and the manifest it wrote (when it got
/// that far) says complete: false. `coli serve` only answers with an exit status when the
/// engine stops on a shard it cannot read, so Start asks this first.
std::wstring IncompleteDownload(const std::wstring& path);

// A move inside one volume is a rename and needs no room at all; across volumes it is
// a copy, so the destination has to have the space before it starts.
bool MoveNeedsCopy(const std::wstring& from, const std::wstring& to);

// Whether a download of `bytes` can go into `folder`, and the sentence when it cannot. The
// folder does not have to exist yet: the console makes it, so the room that counts is on the
// volume its parent is on.
bool DownloadRoomFor(const std::wstring& folder, unsigned long long bytes, std::wstring* problem);

// True when `folder` sits outside every library root, so weights downloaded there would land
// on the disk and never appear in Models until the folder itself is a root.
bool NeedsLibraryRoot(const std::wstring& folder, const std::vector<std::wstring>& roots);
bool CheckRoomFor(const std::wstring& folder, unsigned long long bytes, std::wstring* error);

}  // namespace kopac
