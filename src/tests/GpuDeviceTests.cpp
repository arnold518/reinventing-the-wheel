// Stage 12: whole CUDA programs on the GPU (the stage 12 record). The test
// bench is the world outside the device: the DRAM's data (one array behind
// both memory controllers and the copy engine), host memory, instruction
// memory and the host runtime, which drives the command processor's
// registers as a CUDA program's calls would. Each program is run again on
// the reference simulator (copies as memcpy, launches as runKernel) and
// host memory must come out the same.
#include "tests/GpuTests.hpp"

#include "components/BasicComponent.hpp"
#include "components/selection/BuiltinComponentCatalog.hpp"
#include "components/selection/StandardProfiles.hpp"
#include "gpu/GpuAssembler.hpp"
#include "gpu/GpuReferenceSimulator.hpp"
#include "gpu/Ptx.hpp"
#include "gpu/PtxTranslator.hpp"
#include "modules/gpu/GpuCommandProcessor.hpp"
#include "modules/gpu/GpuCrossbar.hpp"
#include "modules/gpu/GpuDevice.hpp"
#include "modules/gpu/GpuL2.hpp"
#include "modules/gpu/GpuMemoryController.hpp"
#include "tests/AcceleratorTests.hpp"
#include "tests/TestHelpers.hpp"

#include <cstring>
#include <fstream>
#include <iostream>
#include <random>
#include <sstream>

namespace circuit::gpu_test {

namespace {

using circuit::accelerator::test::Rig;
using namespace circuit::gpu;

void require(bool ok, const std::string& why) {
    if (!ok) throw std::runtime_error(why);
}

class DeviceCheck : public StandaloneVerificationTest {
    std::string name_;
    std::function<void()> check_;
public:
    DeviceCheck(std::string n, std::function<void()> f) : name_(std::move(n)), check_(std::move(f)) {}
    std::string getTestName() const override { return name_; }
    void verifyResults() override {
        BasicComponent::resetSetupViolations();
        check_();
        require(BasicComponent::setupViolations() == 0, "GPU device check observed setup violations");
    }
};

std::string readText(const std::string& path) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("cannot read " + path);
    std::stringstream s;
    s << in.rdbuf();
    return s.str();
}

uint32_t atomicApply(unsigned op, bool isSigned, uint32_t old, uint32_t v) {
    switch (op) {
    case 0: return old + v;
    case 1: return isSigned ? uint32_t(std::min(int32_t(old), int32_t(v))) : std::min(old, v);
    case 2: return isSigned ? uint32_t(std::max(int32_t(old), int32_t(v))) : std::max(old, v);
    case 3: return old >= v ? 0 : old + 1;
    case 4: return (old == 0 || old > v) ? v : old - 1;
    case 5: return old & v;
    case 6: return old | v;
    case 7: return old ^ v;
    default: return v;
    }
}

TranslatedKernel kernelOf(const std::string& file, const std::string& name) {
    const auto module = ptx::parse(readText(std::string(GPU_FIXTURE_DIR) + "/" + file + ".ptx"));
    return translate(module.kernel(name), {Binary::Pascal});
}

// The world around the GPU, and the runtime's calls.
class Host {
public:
    explicit Host(Rig& rig) : rig_(rig), dram_(1 << 20), hostMemory_(1 << 16, 0), reference_(1 << 20) {
        rig_.drive({{"RST", 1}, {"REG_WE", 0}});
        tick();
        rig_.drive({{"RST", 0}});
    }
    // cudaMalloc: both the device's memory and the reference's (the same addresses).
    uint32_t malloc(uint32_t bytes) {
        const uint32_t a = dram_.allocate(bytes);
        const uint32_t r = reference_.allocate(bytes);
        require(a == r, "host: the reference's allocation differs");
        return a;
    }
    // Host memory: a bump allocator.
    uint32_t hostAlloc(uint32_t bytes) {
        const uint32_t a = hostNext_;
        hostNext_ += (bytes + 255) & ~255u;
        require(hostNext_ <= hostMemory_.size(), "host: out of host memory");
        return a;
    }
    template <class T> void hostStore(uint32_t at, const std::vector<T>& v) { std::memcpy(&hostMemory_[at], v.data(), v.size() * sizeof(T)); }
    template <class T> std::vector<T> hostLoad(uint32_t at, size_t n) const {
        std::vector<T> v(n);
        std::memcpy(v.data(), &hostMemory_[at], n * sizeof(T));
        return v;
    }
    void memcpyToDevice(uint32_t gpu, uint32_t host, uint32_t bytes) {
        reference_.write(gpu, &hostMemory_[host], bytes);
        copy(0, host, gpu, bytes);
    }
    // Copies back from the device, checking it against the reference's memory first.
    void memcpyToHost(uint32_t host, uint32_t gpu, uint32_t bytes) {
        copy(1, host, gpu, bytes);
        std::vector<uint8_t> want(bytes);
        reference_.read(gpu, want.data(), bytes);
        require(std::memcmp(&hostMemory_[host], want.data(), bytes) == 0, "host: the copy back differs from the reference simulator's memory");
    }
    void launch(const TranslatedKernel& k, Dim3 grid, Dim3 block, const std::vector<uint32_t>& params) {
        require(params.size() <= 8, "host: at most 8 parameter words");
        program_ = &k.program;
        // Local memory: 1,024 thread slots per SM (the crossbar's mapping).
        if (k.localBytesPerThread) {
            const uint32_t bytes = 2 * 1024 * k.localBytesPerThread;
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
        writeRegister(31, 1);
        waitIdle();
    }
    uint64_t cycles() const { return cycles_; }
    uint64_t dispatches() const { return dispatches_; }
    uint64_t referenceInstructions() const { return referenceInstructions_; }
    uint64_t out(const std::string& n) const { return rig_.out(n); }

private:
    void tick() {
        for (uint64_t level : {0u, 1u, 0u}) {
            rig_.drive({{"CLK", level}});
            rig_.sim.advanceAndRecord(rig_.now += 9000);
        }
    }
    void copy(uint32_t dir, uint32_t host, uint32_t gpu, uint32_t bytes) {
        writeRegister(16, dir);
        writeRegister(17, host);
        writeRegister(18, gpu);
        writeRegister(19, bytes);
        writeRegister(31, 2);
        waitIdle();
    }
    void writeRegister(uint32_t r, uint32_t v) {
        rig_.drive({{"REG_WE", 1}, {"REG_ADDR", r}, {"REG_DATA", v}});
        cycle();
        rig_.drive({{"REG_WE", 0}});
    }
    void waitIdle() {
        cycle(); // the doorbell's command starts
        for (uint64_t n = 0; rig_.out("BUSY"); ++n) {
            require(n < 2000000, "host: the device stays busy");
            if (rig_.out("ERROR")) {
                std::ostringstream e;
                e << "host: the device stopped on an error, causes 0x" << std::hex << rig_.out("FAULT_CAUSE_0") << " / 0x" << rig_.out("FAULT_CAUSE_1");
                throw std::runtime_error(e.str());
            }
            cycle();
        }
    }
    // One cycle: every port the device shows is answered, then the clock edge.
    void cycle() {
        std::map<std::string, uint64_t> in;
        for (size_t s = 0; s < 2; ++s) {
            const std::string n = "_" + std::to_string(s);
            const uint64_t at = rig_.out("INST_ADDR" + n) / 16;
            Word128 w{};
            if (program_ && at < program_->instructions.size()) w = encode(program_->instructions[at]);
            in["INST_LO" + n] = w.lo;
            in["INST_HI" + n] = w.hi;
        }
        static const unsigned sizes[] = {1, 1, 2, 2, 4, 8, 16, 0};
        for (size_t k = 0; k < 2; ++k) {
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
            if (rig_.out("HMEM_WRITE")) {
                const uint32_t v = uint32_t(rig_.out("HMEM_DATA"));
                std::memcpy(&hostMemory_[addr], &v, 4);
            } else {
                std::memcpy(&h, &hostMemory_[addr], 4);
            }
        }
        if (rig_.out("GMEM_EN")) {
            const uint32_t addr = uint32_t(rig_.out("GMEM_ADDR"));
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
        for (size_t s = 0; s < 2; ++s) dispatches_ += rig_.out("DISPATCH_" + std::to_string(s));
        tick();
        ++cycles_;
    }

    Rig& rig_;
    GlobalMemory dram_;
    std::vector<uint8_t> hostMemory_;
    GlobalMemory reference_;
    const Program* program_ = nullptr;
    uint32_t hostNext_ = 0x100;
    uint32_t localBase_ = 0, localBytes_ = 0;
    uint64_t cycles_ = 0, dispatches_ = 0, referenceInstructions_ = 0;
};

uint32_t floatBits(float f) {
    uint32_t b;
    std::memcpy(&b, &f, 4);
    return b;
}

// The register rule (the memory-protocol record) for stage 12's units:
// none of their outputs depends on one of their inputs except through a
// register (the counters and the command processor's ERROR, which is the
// SMs' fault seen by the host, are not protocol outputs).
void deviceRegisterRule(const BuildProfile& profile) {
    for (const auto& family : {families::gpuCrossbar(2, 2), families::gpuL2(5), families::gpuMemoryController(), families::gpuCommandProcessor(2)}) {
        Rig rig(std::string(family.id()), profile);
        std::vector<std::string> outputs;
        for (const auto& [name, pin] : rig.root->getAllOutputPins()) {
            if (name.find("HITS") != std::string::npos || name.find("MISSES") != std::string::npos || name == "FILLS" || name == "ERROR") continue;
            outputs.push_back(name);
        }
        size_t walked = 0;
        const auto found = combinationalSource(rig.root, outputs, walked);
        require(found.empty(), "register rule: " + std::string(family.id()) + " " + found + " through no register");
        std::cout << "register rule, " << family.id() << ": " << outputs.size() << " outputs come from registers (" << walked << " parts walked)\n";
    }
}

// Three programs, each a host program of CUDA calls.
void devicePrograms() {
    const auto profile = BuildProfileBuilder("gpu-compact-children")
                             .addRule(preferFidelity(Fidelity::Behavioral, ProfileSelector::any()))
                             .addRule(preferFidelity(Fidelity::Behavioral, ProfileSelector::contract("block.step")))
                             .unavailablePolicy(UnavailableFidelityPolicy::UseOnlyAvailableAndRecordException)
                             .build();
    deviceRegisterRule(profile);
    const char* filter = std::getenv("GPU_CORE_FILTER");
    auto wanted = [&](const char* n) { return !filter || std::string(filter) == n; };
    std::mt19937 rng(41);
    std::uniform_real_distribution<float> d(-4, 4);
    auto report = [](const std::string& name, const Host& h, uint64_t before) {
        require(h.dispatches() == h.referenceInstructions(), "GpuDevice " + name + ": a different number of warp instructions than the reference");
        std::cout << "GpuDevice " << name << ": " << h.cycles() - before << " cycles, " << h.dispatches() << " warp instructions dispatched (the "
                  << "reference ran " << h.referenceInstructions() << "), L2 hits " << h.out("L2_HITS_0") + h.out("L2_HITS_1") << ", misses "
                  << h.out("L2_MISSES_0") + h.out("L2_MISSES_1") << ", DRAM row hits " << h.out("ROW_HITS_0") + h.out("ROW_HITS_1") << ", misses "
                  << h.out("ROW_MISSES_0") + h.out("ROW_MISSES_1") << "\n";
    };
    if (wanted("saxpy")) {
        Rig rig(std::string(families::gpuDevice().id()), profile);
        Host host(rig);
        const uint32_t n = 100;
        std::vector<float> x(n), y(n);
        for (auto& v : x) v = d(rng);
        for (auto& v : y) v = d(rng);
        const uint32_t hx = host.hostAlloc(4 * n), hy = host.hostAlloc(4 * n);
        host.hostStore(hx, x);
        host.hostStore(hy, y);
        const uint32_t gx = host.malloc(4 * n), gy = host.malloc(4 * n);
        host.memcpyToDevice(gx, hx, 4 * n);
        host.memcpyToDevice(gy, hy, 4 * n);
        const auto k = kernelOf("vector_add", "saxpy");
        host.launch(k, {(n + 15) / 16, 1, 1}, {16, 1, 1}, {floatBits(2.5f), gx, gy, n});
        host.memcpyToHost(hy, gy, 4 * n);
        report("saxpy (100 elements, 7 blocks)", host, 0);
    }
    if (wanted("histogram256")) {
        Rig rig(std::string(families::gpuDevice().id()), profile);
        Host host(rig);
        const uint32_t n = 256;
        std::vector<uint8_t> data(n);
        for (auto& v : data) v = uint8_t(rng() % 24);
        const uint32_t hd = host.hostAlloc(n), hb = host.hostAlloc(4 * 256);
        host.hostStore(hd, data);
        host.hostStore(hb, std::vector<uint32_t>(256, 0));
        const uint32_t gd = host.malloc(n), gb = host.malloc(4 * 256);
        host.memcpyToDevice(gd, hd, n);
        host.memcpyToDevice(gb, hb, 4 * 256);
        const auto k = kernelOf("histogram", "histogram256");
        host.launch(k, {4, 1, 1}, {16, 1, 1}, {gd, n, gb});
        host.memcpyToHost(hb, gb, 4 * 256);
        report("histogram256 (256 bytes, 4 blocks; atomics from both SMs)", host, 0);
    }
    if (wanted("block_sum")) {
        Rig rig(std::string(families::gpuDevice().id()), profile);
        Host host(rig);
        const uint32_t n = 64;
        std::vector<float> x(n);
        for (auto& v : x) v = d(rng);
        const uint32_t hx = host.hostAlloc(4 * n), hs = host.hostAlloc(4);
        host.hostStore(hx, x);
        const uint32_t gx = host.malloc(4 * n), gp = host.malloc(4 * 4), gs = host.malloc(4);
        host.memcpyToDevice(gx, hx, 4 * n);
        const auto k = kernelOf("reduction", "block_sum");
        // Two launches: 4 partial sums, then their sum.
        host.launch(k, {4, 1, 1}, {16, 1, 1}, {gx, gp, n});
        host.launch(k, {1, 1, 1}, {16, 1, 1}, {gp, gs, 4});
        host.memcpyToHost(hs, gs, 4);
        report("block_sum twice (64 floats, 4 blocks, then 1)", host, 0);
    }
    if (wanted("stencil5")) {
        // Per-thread local memory (the weights), mapped by the crossbar.
        Rig rig(std::string(families::gpuDevice().id()), profile);
        Host host(rig);
        const uint32_t n = 40;
        std::vector<float> x(n);
        for (auto& v : x) v = d(rng);
        const uint32_t hx = host.hostAlloc(4 * n), hy = host.hostAlloc(4 * n);
        host.hostStore(hx, x);
        const uint32_t gx = host.malloc(4 * n), gy = host.malloc(4 * n);
        host.memcpyToDevice(gx, hx, 4 * n);
        const auto k = kernelOf("stencil", "stencil5");
        host.launch(k, {3, 1, 1}, {16, 1, 1}, {gx, gy, n, 2, 2});
        host.memcpyToHost(hy, gy, 4 * n);
        report("stencil5 (40 floats, 3 blocks; weights in local memory)", host, 0);
    }
}

} // namespace

void appendGpuDeviceTests(std::vector<TestRegistryEntry>& entries) {
    entries.push_back({"GpuDeviceTest", "GpuDeviceTest", RegisteredTestKind::Integration, {}, {}, {"simulation", "gpu"},
        [] { return std::make_unique<DeviceCheck>("GpuDeviceTest", [] { devicePrograms(); }); }, false});
}

} // namespace circuit::gpu_test
