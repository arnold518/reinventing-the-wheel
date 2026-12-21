#include "runtime/GpuHost.hpp"

#include "gpu/GpuAssembler.hpp"
#include "components/selection/StandardProfiles.hpp"

#include <map>
#include <sstream>
#include <stdexcept>

namespace circuit::runtime {

using namespace circuit::gpu;

namespace {
void require(bool ok, const std::string& why) {
    if (!ok) throw std::runtime_error(why);
}
constexpr size_t SLICES = 2;
}

BuildProfile gpuCompactProfile() {
    return BuildProfileBuilder("gpu-compact-children")
        .addRule(preferFidelity(Fidelity::Behavioral, ProfileSelector::any()))
        .addRule(preferFidelity(Fidelity::Behavioral, ProfileSelector::contract("block.step")))
        .unavailablePolicy(UnavailableFidelityPolicy::UseOnlyAvailableAndRecordException)
        .build();
}

GpuHost::GpuHost(accelerator::test::Rig& rig, GpuHostOptions options)
    : rig_(rig), options_(options), dram_(options.dramBytes), hostMemory_(options.hostBytes, 0), reference_(options.dramBytes) {
    rig_.drive({{"RST", 1}, {"REG_WE", 0}});
    tick();
    rig_.drive({{"RST", 0}});
}

uint32_t GpuHost::malloc(uint32_t bytes) {
    const uint32_t a = dram_.allocate(bytes);
    const uint32_t r = reference_.allocate(bytes);
    require(a == r, "host: the reference's allocation differs");
    return a;
}

uint32_t GpuHost::hostAlloc(uint32_t bytes) {
    const uint32_t a = hostNext_;
    hostNext_ += (bytes + 255) & ~255u;
    require(hostNext_ <= hostMemory_.size(), "host: out of host memory");
    return a;
}

void GpuHost::memcpyToDevice(uint32_t gpu, uint32_t host, uint32_t bytes) {
    reference_.write(gpu, &hostMemory_[host], bytes);
    copy(0, host, gpu, bytes);
}

void GpuHost::memcpyToHost(uint32_t host, uint32_t gpu, uint32_t bytes) {
    copy(1, host, gpu, bytes);
    std::vector<uint8_t> want(bytes);
    reference_.read(gpu, want.data(), bytes);
    require(std::memcmp(&hostMemory_[host], want.data(), bytes) == 0, "host: the copy back differs from the reference simulator's memory");
}

void GpuHost::preload(uint32_t gpu, const void* data, uint32_t bytes) {
    dram_.write(gpu, data, bytes);
    reference_.write(gpu, data, bytes);
}

void GpuHost::check(uint32_t gpu, uint32_t bytes) const {
    std::vector<uint8_t> got(bytes), want(bytes);
    dram_.read(gpu, got.data(), bytes);
    reference_.read(gpu, want.data(), bytes);
    require(got == want, "host: the device's memory differs from the reference simulator's");
}

uint64_t GpuHost::sum(const char* counter) const {
    uint64_t total = 0;
    for (size_t k = 0; k < SLICES; ++k) total += rig_.out(std::string(counter) + "_" + std::to_string(k));
    return total;
}

GpuLaunchCounters GpuHost::launch(const TranslatedKernel& k, Dim3 grid, Dim3 block, const std::vector<uint32_t>& params) {
    require(params.size() <= 8, "host: at most 8 parameter words");
    program_ = &k.program;
    // Local memory: 1,024 thread slots per SM (the crossbar's mapping).
    if (k.localBytesPerThread) {
        const uint32_t bytes = uint32_t(options_.sms) * 1024 * k.localBytesPerThread;
        if (localBytes_ < bytes) {
            localBase_ = malloc(bytes);
            localBytes_ = bytes;
        }
        writeRegister(20, localBase_);
    }
    KernelLaunch launch;
    launch.grid = grid;
    launch.block = block;
    launch.sharedBytes = k.sharedBytes;
    launch.localBytesPerThread = k.localBytesPerThread;
    for (uint32_t p : params) launch.param(p);
    ReferenceOptions o;
    o.warpSize = 4;
    const RunStats rs = runKernel(k.program, launch, reference_, o);
    referenceInstructions_ += rs.warpInstructions;
    const uint32_t regs[] = {grid.x, grid.y, grid.z, block.x, block.y, block.z, k.localBytesPerThread, uint32_t(params.size())};
    for (uint32_t r = 0; r < 8; ++r) writeRegister(r, regs[r]);
    for (size_t i = 0; i < params.size(); ++i) writeRegister(uint32_t(8 + i), params[i]);
    const uint64_t cycles = cycles_, dispatched = dispatches_, rowHits = sum("ROW_HITS"), rowMisses = sum("ROW_MISSES");
    writeRegister(31, 1);
    waitIdle();
    GpuLaunchCounters c;
    c.cycles = cycles_ - cycles;
    c.warpInstructions = dispatches_ - dispatched;
    c.referenceInstructions = rs.warpInstructions;
    c.l2Hits = sum("L2_HITS");
    c.l2Misses = sum("L2_MISSES");
    // The row counters are 16 bits and wrap.
    c.rowHits = (sum("ROW_HITS") - rowHits) & 0xffff;
    c.rowMisses = (sum("ROW_MISSES") - rowMisses) & 0xffff;
    return c;
}

void GpuHost::tick() {
    for (uint64_t level : {0u, 1u, 0u}) {
        rig_.drive({{"CLK", level}});
        rig_.sim.advanceAndRecord(rig_.now += 9000);
    }
}

void GpuHost::copy(uint32_t dir, uint32_t host, uint32_t gpu, uint32_t bytes) {
    writeRegister(16, dir);
    writeRegister(17, host);
    writeRegister(18, gpu);
    writeRegister(19, bytes);
    writeRegister(31, 2);
    waitIdle();
}

void GpuHost::writeRegister(uint32_t r, uint32_t v) {
    rig_.drive({{"REG_WE", 1}, {"REG_ADDR", r}, {"REG_DATA", v}});
    cycle();
    rig_.drive({{"REG_WE", 0}});
}

void GpuHost::waitIdle() {
    cycle(); // the doorbell's command starts
    for (uint64_t n = 0; rig_.out("BUSY"); ++n) {
        require(n < options_.busyLimit, "host: the device stays busy");
        if (rig_.out("ERROR")) {
            std::ostringstream e;
            e << "host: the device stopped on an error, causes" << std::hex;
            for (size_t s = 0; s < options_.sms; ++s) e << " 0x" << rig_.out("FAULT_CAUSE_" + std::to_string(s));
            throw std::runtime_error(e.str());
        }
        cycle();
    }
}

// One cycle: every port the device shows is answered, then the clock edge.
void GpuHost::cycle() {
    std::map<std::string, uint64_t> in;
    for (size_t s = 0; s < options_.sms; ++s) {
        const std::string n = "_" + std::to_string(s);
        const uint64_t at = rig_.out("INST_ADDR" + n) / 16;
        Word128 w{};
        if (program_ && at < program_->instructions.size()) w = encode(program_->instructions[at]);
        in["INST_LO" + n] = w.lo;
        in["INST_HI" + n] = w.hi;
    }
    static const unsigned sizes[] = {1, 1, 2, 2, 4, 8, 16, 0};
    for (size_t k = 0; k < SLICES; ++k) {
        const std::string n = "_" + std::to_string(k);
        uint32_t data = 0;
        if (rig_.out("DRAM_EN" + n)) {
            require(rig_.out("DRAM_SPACE" + n) == 0, "host: a local access reached the DRAM");
            const uint32_t addr = uint32_t(rig_.out("DRAM_ADDR" + n));
            const unsigned bytes = sizes[rig_.out("DRAM_SIZE" + n)];
            require(uint64_t(addr) + bytes <= dram_.size(), "host: a DRAM access out of range");
            if (rig_.out("DRAM_WRITE" + n)) {
                const uint32_t v = uint32_t(rig_.out("DRAM_DATA" + n));
                std::memcpy(dram_.bytes().data() + addr, &v, bytes);
            } else {
                std::memcpy(&data, dram_.bytes().data() + addr, bytes);
            }
        }
        in["DRAM_DATA_IN" + n] = data;
    }
    uint32_t h = 0, gm = 0;
    if (rig_.out("HMEM_EN")) {
        const uint32_t addr = uint32_t(rig_.out("HMEM_ADDR"));
        require(uint64_t(addr) + 4 <= hostMemory_.size(), "host: a host-memory access out of range");
        if (rig_.out("HMEM_WRITE")) {
            const uint32_t v = uint32_t(rig_.out("HMEM_DATA"));
            std::memcpy(&hostMemory_[addr], &v, 4);
        } else {
            std::memcpy(&h, &hostMemory_[addr], 4);
        }
    }
    if (rig_.out("GMEM_EN")) {
        const uint32_t addr = uint32_t(rig_.out("GMEM_ADDR"));
        require(uint64_t(addr) + 4 <= dram_.size(), "host: a copy out of GPU memory's range");
        if (rig_.out("GMEM_WRITE")) {
            const uint32_t v = uint32_t(rig_.out("GMEM_DATA"));
            std::memcpy(dram_.bytes().data() + addr, &v, 4);
        } else {
            std::memcpy(&gm, dram_.bytes().data() + addr, 4);
        }
    }
    in["HMEM_DATA_IN"] = h;
    in["GMEM_DATA_IN"] = gm;
    rig_.drive(in);
    for (size_t s = 0; s < options_.sms; ++s) dispatches_ += rig_.out("DISPATCH_" + std::to_string(s));
    tick();
    ++cycles_;
    if (progress && progressEvery && cycles_ % progressEvery == 0) progress(cycles_, dispatches_);
}

} // namespace circuit::runtime
