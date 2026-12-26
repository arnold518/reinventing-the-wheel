#pragma once
// The world around the GPU (`gpu.device.s1`, `.s2`, `.s4`) and the host
// runtime's calls: the DRAM's data (one array behind both memory controllers
// and the copy engine), host memory, instruction memory, and malloc, memcpy
// and launch through the command processor's registers, as a CUDA program's
// calls would. Every launch also runs on the reference simulator (4-thread
// warps, the device's), whose memory every check compares against. Used by
// the device tests and by `circuitsim measure gpu`.
#include "gpu/GpuReferenceSimulator.hpp"
#include "gpu/PtxTranslator.hpp"
#include "components/selection/BuildProfile.hpp"
#include "cases/AcceleratorTests.hpp"

#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

namespace circuit::runtime {

// The profile the GPU's whole programs run in: every part with a compact form
// uses it, the named steps included.
BuildProfile gpuCompactProfile();

struct GpuHostOptions {
    size_t sms = 2;                   // the device's SMs: 1, 2 or 4
    uint32_t dramBytes = 1u << 20;
    uint32_t hostBytes = 1u << 16;
    uint64_t busyLimit = 2000000;     // cycles one command may stay busy
};

// One launch: from the doorbell until the device is idle again.
struct GpuLaunchCounters {
    uint64_t cycles = 0;
    uint64_t warpInstructions = 0;      // dispatched by the SMs
    uint64_t referenceInstructions = 0; // issued by the reference simulator
    uint64_t l2Hits = 0, l2Misses = 0;  // the L2 is emptied at each launch
    uint64_t rowHits = 0, rowMisses = 0;
};

class GpuHost {
public:
    explicit GpuHost(accelerator::test::Rig& rig, GpuHostOptions options = {});

    // cudaMalloc: both the device's memory and the reference's (the same addresses).
    uint32_t malloc(uint32_t bytes);
    // Host memory: a bump allocator.
    uint32_t hostAlloc(uint32_t bytes);
    template <class T> void hostStore(uint32_t at, const std::vector<T>& v) { std::memcpy(&hostMemory_[at], v.data(), v.size() * sizeof(T)); }
    template <class T> std::vector<T> hostLoad(uint32_t at, size_t n) const {
        std::vector<T> v(n);
        std::memcpy(v.data(), &hostMemory_[at], n * sizeof(T));
        return v;
    }
    // Copies through the device's copy engine.
    void memcpyToDevice(uint32_t gpu, uint32_t host, uint32_t bytes);
    // Copies back from the device, checking it against the reference's memory first.
    void memcpyToHost(uint32_t host, uint32_t gpu, uint32_t bytes);
    // Data already in GPU memory before the run: no copy engine, no cycles.
    void preload(uint32_t gpu, const void* data, uint32_t bytes);
    template <class T> void preload(uint32_t gpu, const std::vector<T>& v) { preload(gpu, v.data(), uint32_t(v.size() * sizeof(T))); }
    // The device's memory must equal the reference's.
    void check(uint32_t gpu, uint32_t bytes) const;
    template <class T> std::vector<T> deviceLoad(uint32_t gpu, size_t n) const { return dram_.load<T>(gpu, n); }

    GpuLaunchCounters launch(const gpu::TranslatedKernel& k, gpu::Dim3 grid, gpu::Dim3 block, const std::vector<uint32_t>& params);

    uint64_t cycles() const { return cycles_; }
    uint64_t dispatches() const { return dispatches_; }
    uint64_t referenceInstructions() const { return referenceInstructions_; }
    uint64_t out(const std::string& n) const { return rig_.out(n); }

    // Called every progressEvery cycles while a command runs.
    std::function<void(uint64_t cycles, uint64_t dispatches)> progress;
    uint64_t progressEvery = 1000;

private:
    void tick();
    void copy(uint32_t dir, uint32_t host, uint32_t gpu, uint32_t bytes);
    void writeRegister(uint32_t r, uint32_t v);
    void waitIdle();
    void cycle();
    uint64_t sum(const char* counter) const;

    accelerator::test::Rig& rig_;
    GpuHostOptions options_;
    gpu::GlobalMemory dram_;
    std::vector<uint8_t> hostMemory_;
    gpu::GlobalMemory reference_;
    const gpu::Program* program_ = nullptr;
    uint32_t hostNext_ = 0x100;
    uint32_t localBase_ = 0, localBytes_ = 0;
    uint64_t cycles_ = 0, dispatches_ = 0, referenceInstructions_ = 0;
};

} // namespace circuit::runtime
