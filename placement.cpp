// placement.cpp - see placement.h. Detection reads Windows, the decision is arithmetic.
#include "placement.h"

#include <windows.h>

#include <algorithm>
#include <utility>

#include "core.h"

namespace kopac {
namespace {

// Headroom: a model that exactly fills a device leaves nothing for the context, the KV cache
// or the next model, and the engine then dies mid-load instead of saying it did not fit.
constexpr double kVramFill = 0.85;
constexpr double kRamFill = 0.85;
// The share of the weights that has to stay in memory when the rest streams: the dense part.
// The reference calls this the dense part next to an expert cache (ModelWeights/Catalog.cpp).
constexpr double kDenseShare = 0.34;

unsigned long long Fits(unsigned long long free, double fill) {
    return (unsigned long long)((double)free * fill);
}

std::wstring CpuName() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", 0, KEY_READ,
                      &key) != ERROR_SUCCESS)
        return std::wstring();
    wchar_t buffer[256] = {0};
    DWORD size = sizeof(buffer) - sizeof(wchar_t);
    DWORD type = 0;
    std::wstring name;
    if (RegQueryValueExW(key, L"ProcessorNameString", nullptr, &type, reinterpret_cast<LPBYTE>(buffer), &size) ==
            ERROR_SUCCESS &&
        type == REG_SZ)
        name = Trim(buffer);
    RegCloseKey(key);
    return name;
}

// "NVIDIA GeForce RTX 3060, 12288" per line: the name and the VRAM in MiB.
void GpusFromNvidiaSmi(std::vector<GpuInfo>& out) {
    const ProcResult result =
        RunProcess(L"nvidia-smi", {L"--query-gpu=name,memory.total", L"--format=csv,noheader,nounits"}, L"", 6000);
    if (!result.started || result.code != 0) return;
    const std::wstring text = Trim(Widen(result.out));
    size_t pos = 0;
    while (pos < text.size()) {
        size_t end = text.find_first_of(L"\r\n", pos);
        if (end == std::wstring::npos) end = text.size();
        const std::wstring line = Trim(text.substr(pos, end - pos));
        pos = end + 1;
        const size_t comma = line.rfind(L',');
        if (comma == std::wstring::npos) continue;
        GpuInfo gpu;
        gpu.name = Trim(line.substr(0, comma));
        const unsigned long long mib = _wcstoui64(Trim(line.substr(comma + 1)).c_str(), nullptr, 10);
        gpu.vramBytes = mib * 1024ull * 1024ull;
        if (!gpu.name.empty()) out.push_back(std::move(gpu));
    }
}

// No NVIDIA driver to ask: the active display adapters still tell model and name, and a card
// that does not report its memory is placed in RAM rather than guessed into VRAM.
void GpusFromDisplayAdapters(std::vector<GpuInfo>& out) {
    for (DWORD i = 0; i < 16; ++i) {
        DISPLAY_DEVICEW device;
        device.cb = sizeof(device);
        if (!EnumDisplayDevicesW(nullptr, i, &device, 0)) break;
        if ((device.StateFlags & DISPLAY_DEVICE_ACTIVE) == 0) continue;
        const std::wstring name = Trim(device.DeviceString);
        if (name.empty()) continue;
        const bool known = std::any_of(out.begin(), out.end(), [&](const GpuInfo& g) { return g.name == name; });
        if (!known) out.push_back({name, 0});
    }
}

std::wstring Gb(unsigned long long bytes) { return HumanBytes(bytes); }

struct Budget {
    std::vector<unsigned long long> vram;   // per GPU, what is left
    unsigned long long ram = 0;
};

Placement Take(unsigned long long bytes, const Hardware& hardware, Budget& budget, unsigned long long freeDisk) {
    Placement placement;
    placement.bytes = bytes;
    if (bytes == 0) {
        // A folder nobody measured: the engine loads what is there, so nothing is claimed and
        // the page does not pretend to know what it cannot.
        placement.where = Residency::Ram;
        placement.reason = L"size not measured yet: the engine loads what the folder holds";
        return placement;
    }

    // VRAM first: the fastest place, and the one the reference fills before RAM.
    int best = -1;
    for (size_t i = 0; i < budget.vram.size(); ++i) {
        if (bytes > Fits(budget.vram[i], kVramFill)) continue;
        if (best < 0 || budget.vram[i] > budget.vram[best]) best = (int)i;
    }
    if (best >= 0) {
        placement.where = Residency::Vram;
        placement.gpu = best;
        placement.reason = L"fits in " + Gb(bytes) + L" of the " + Gb(budget.vram[(size_t)best]) + L" of VRAM left on " +
                           (hardware.gpus[(size_t)best].name.empty() ? std::wstring(L"the GPU")
                                                                     : hardware.gpus[(size_t)best].name);
        budget.vram[(size_t)best] -= bytes;
        return placement;
    }

    if (bytes <= Fits(budget.ram, kRamFill)) {
        placement.where = Residency::Ram;
        placement.reason = L"fits in " + Gb(bytes) + L" of the " + Gb(budget.ram) + L" of free RAM";
        budget.ram -= bytes;
        return placement;
    }

    // Not in memory whole: the dense part stays in RAM and the experts are read from disk,
    // which is what the reference's catalog calls a model that streams from the SSD.
    const unsigned long long dense = (unsigned long long)((double)bytes * kDenseShare);
    if (dense <= Fits(budget.ram, kRamFill)) {
        placement.where = Residency::Disk;
        placement.reason = L"streams the experts from disk: the " + Gb(dense) + L" dense part stays in RAM";
        budget.ram -= dense;
        return placement;
    }

    placement.where = Residency::TooBig;
    placement.reason = L"needs " + Gb(bytes) + L": " + Gb(budget.ram) + L" of free RAM and " +
                       Gb(freeDisk) + L" on disk are not enough";
    return placement;
}

}  // namespace

Hardware DetectHardware() {
    Hardware hardware;
    MEMORYSTATUSEX memory;
    memory.dwLength = sizeof(memory);
    if (GlobalMemoryStatusEx(&memory)) {
        hardware.ramTotal = memory.ullTotalPhys;
        hardware.ramFree = memory.ullAvailPhys;
    }
    hardware.cpu = CpuName();
    hardware.cores = (int)GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    GpusFromNvidiaSmi(hardware.gpus);
    if (hardware.gpus.empty()) GpusFromDisplayAdapters(hardware.gpus);
    return hardware;
}

std::wstring ResidencyLabel(const Residency where) {
    switch (where) {
        case Residency::Vram: return L"VRAM";
        case Residency::Ram: return L"RAM";
        case Residency::Disk: return L"disk";
        case Residency::TooBig: return L"too big";
    }
    return L"RAM";
}

Placement PlanResidency(const unsigned long long bytes, const Hardware& hardware, const unsigned long long freeDisk) {
    return PlanAll({bytes}, hardware, freeDisk).front();
}

std::vector<Placement> PlanAll(const std::vector<unsigned long long>& sizes, const Hardware& hardware,
                               const unsigned long long freeDisk) {
    Budget budget;
    budget.ram = hardware.ramFree;
    for (const auto& gpu : hardware.gpus) budget.vram.push_back(gpu.vramBytes);
    std::vector<Placement> out;
    out.reserve(sizes.size());
    for (const auto bytes : sizes) out.push_back(Take(bytes, hardware, budget, freeDisk));
    return out;
}

}  // namespace kopac
