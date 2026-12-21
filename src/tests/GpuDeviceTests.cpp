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
#include "gpu/GpuReferenceSimulator.hpp"
#include "gpu/Ptx.hpp"
#include "gpu/PtxTranslator.hpp"
#include "modules/gpu/GpuCommandProcessor.hpp"
#include "modules/gpu/GpuCrossbar.hpp"
#include "modules/gpu/GpuDevice.hpp"
#include "modules/gpu/GpuL2.hpp"
#include "modules/gpu/GpuMemoryController.hpp"
#include "runtime/GpuHost.hpp"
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
using Host = circuit::runtime::GpuHost;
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

TranslatedKernel kernelOf(const std::string& file, const std::string& name) {
    const auto module = ptx::parse(readText(std::string(GPU_FIXTURE_DIR) + "/" + file + ".ptx"));
    return translate(module.kernel(name), {Binary::Pascal});
}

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
    const auto profile = circuit::runtime::gpuCompactProfile();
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

// Campaign 3: the 1- and 4-SM GPUs. The register rule on their new units,
// and saxpy with the stencil (local memory, a slot per SM's thread) on each,
// against the reference simulator.
void deviceSizes() {
    const auto profile = circuit::runtime::gpuCompactProfile();
    for (const auto& family : {families::gpuCrossbar(4, 2), families::gpuL2(6), families::gpuCommandProcessor(1),
                               families::gpuCommandProcessor(4)}) {
        Rig rig(std::string(family.id()), profile);
        std::vector<std::string> outputs;
        for (const auto& [name, pin] : rig.root->getAllOutputPins())
            if (name.find("HITS") == std::string::npos && name.find("MISSES") == std::string::npos && name != "ERROR") outputs.push_back(name);
        size_t walked = 0;
        const auto found = combinationalSource(rig.root, outputs, walked);
        require(found.empty(), "register rule: " + std::string(family.id()) + " " + found + " through no register");
        std::cout << "register rule, " << family.id() << ": " << outputs.size() << " outputs come from registers\n";
    }
    std::mt19937 rng(43);
    std::uniform_real_distribution<float> d(-4, 4);
    for (size_t sms : {1, 4}) {
        Rig rig(std::string(families::gpuDevice(sms).id()), profile);
        circuit::runtime::GpuHostOptions options;
        options.sms = sms;
        Host host(rig, options);
        const uint32_t n = 80;
        std::vector<float> x(n), y(n);
        for (auto& v : x) v = d(rng);
        for (auto& v : y) v = d(rng);
        const uint32_t gx = host.malloc(4 * n), gy = host.malloc(4 * n), gz = host.malloc(4 * n);
        host.preload(gx, x);
        host.preload(gy, y);
        const auto a = host.launch(kernelOf("vector_add", "saxpy"), {(n + 15) / 16, 1, 1}, {16, 1, 1}, {floatBits(2.5f), gx, gy, n});
        host.check(gy, 4 * n);
        const auto b = host.launch(kernelOf("stencil", "stencil5"), {(n + 15) / 16, 1, 1}, {16, 1, 1}, {gy, gz, n, 2, 2});
        host.check(gz, 4 * n);
        require(host.dispatches() == host.referenceInstructions(), "GpuDevice sizes: a different number of warp instructions than the reference");
        std::cout << "GpuDevice<" << sms << ">: saxpy " << a.cycles << " cycles, stencil5 " << b.cycles << " cycles, " << host.dispatches()
                  << " warp instructions\n";
    }
}

} // namespace

void appendGpuDeviceTests(std::vector<TestRegistryEntry>& entries) {
    entries.push_back({"GpuDeviceTest", "GpuDeviceTest", RegisteredTestKind::Integration, {}, {}, {"simulation", "gpu"},
        [] { return std::make_unique<DeviceCheck>("GpuDeviceTest", [] { devicePrograms(); }); }, false});
    entries.push_back({"GpuDeviceSizesTest", "GpuDeviceSizesTest", RegisteredTestKind::Integration, {}, {}, {"simulation", "gpu"},
        [] { return std::make_unique<DeviceCheck>("GpuDeviceSizesTest", [] { deviceSizes(); }); }, false});
}

} // namespace circuit::gpu_test
