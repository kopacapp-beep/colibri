// placement.h - where a model can run on this machine: in VRAM, in RAM, or with its experts
// streaming from disk. The reference's ModelWeights page decides this per model (dense part
// in RAM, experts from the SSD, see Assess in Catalog.cpp); this is the same decision, sized
// for the colibri engine and checked without a window.
//
// Several models can be served at once, each on the component it fits: PlanAll hands out VRAM
// and RAM in turn and remembers what the earlier models took, so the second model does not
// claim the memory the first one is already using.
#pragma once

#include <string>
#include <vector>

namespace kopac {

struct GpuInfo {
    std::wstring name;
    unsigned long long vramBytes = 0;   // 0 when the adapter did not say
};

struct Hardware {
    unsigned long long ramTotal = 0;
    unsigned long long ramFree = 0;
    std::wstring cpu;
    int cores = 0;
    std::vector<GpuInfo> gpus;
};

// This machine, right now: memory, cpu, and the GPUs with their VRAM (nvidia-smi, then the
// display adapters when there is no NVIDIA driver to ask).
Hardware DetectHardware();

enum class Residency { Vram, Ram, Disk, TooBig };

struct Placement {
    Residency where = Residency::Ram;
    int gpu = -1;                     // which GPU holds it, when it is in VRAM
    unsigned long long bytes = 0;     // the weights it was sized for
    std::wstring reason;              // one sentence: why there, in GB a person can read
};

// "VRAM" / "RAM" / "disk" / "too big": the pill on a model's row.
std::wstring ResidencyLabel(Residency where);

// One model. `bytes == 0` (a folder whose size was never taken) is not an error: the engine
// loads what is there, so it is placed in RAM and says so.
Placement PlanResidency(unsigned long long bytes, const Hardware& hardware, unsigned long long freeDisk);

// The same decision for several models served at once, in the order given: each takes its
// share of VRAM or RAM, and the ones after it see what is left.
std::vector<Placement> PlanAll(const std::vector<unsigned long long>& sizes, const Hardware& hardware,
                               unsigned long long freeDisk);

}  // namespace kopac
