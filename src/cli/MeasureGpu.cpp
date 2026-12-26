// Campaign 3: the GPU's measurements (docs/records/2026-11-30-campaign-3.md).
// Every run is compact (each part with a compact form uses it) in the timing
// profile CIRCUITSIM_TIMING_PROFILE (unit by default), and checked against the
// reference simulator. Prints one JSON object on stdout; progress on stderr.
//
//   circuitsim measure gpu --kernel NAME [--sms 1|2|4]
//       A whole kernel on gpu.device.sN, data already in GPU memory (no copy
//       engine). NAME: vector_add, sum, transpose, stencil, matmul0..2 (the
//       shapes of the CPU's float matrix multiply), mlp (the CPU's float
//       MNIST MLP on its image). The data are the CPU programs' own
//       (tools/accelerator/guest/float_kernels.h).
//   circuitsim measure gpu --chase shared|l1|l2|dram [--turns T]
//       Load latency on the 2-SM GPU: one thread follows a chain of loads,
//       T turns of 8 loads and then 2T; the difference per load.
//   circuitsim measure gpu --hide KERNEL --warps 1|2|4|8 --latency L [--tags 1|4|16]
//       64 threads in blocks of W warps of 8 on gpu.sub-partition.n8.w8.l4
//       .r32 with memory L cycles away. KERNEL: saxpy, conv3x3_relu,
//       collatz_steps.
//   circuitsim measure gpu --clock UNIT [--arrival A] [--pass outputs]
//       The safe-clock analyzer on one compact unit: sm (the GPU's), sm-tensor
//       (32 threads), crossbar, l2, memory-controller, command-processor. A
//       unit's inputs change A ticks after the rising edge (default the
//       flip-flop's clock-to-output), as a neighbour's outputs would; reset is
//       held off. With --pass outputs the outputs are captured with a setup of
//       10,000, so the period less 10,000 is the latest output's arrival.
//   circuitsim measure gpu --tensor wmma|lanes --n 16|32 [--latency L]
//       D = A x B + C on the 32-thread SM, by the tensor unit (wmma_gemm,
//       FP16 A and B) or by FP32 lanes (gemm_lanes, the same values).
#include "Commands.hpp"
#include "analysis/CircuitTimingAnalyzer.hpp"
#include "components/BasicComponent.hpp"
#include "components/TimingProfile.hpp"
#include "fp/FloatReference.hpp"
#include "gpu/Ptx.hpp"
#include "gpu/PtxTranslator.hpp"
#include "modules/gpu/GpuCommandProcessor.hpp"
#include "modules/gpu/GpuCrossbar.hpp"
#include "modules/gpu/GpuDevice.hpp"
#include "modules/gpu/GpuL2.hpp"
#include "modules/gpu/GpuMemoryController.hpp"
#include "modules/gpu/GpuSm.hpp"
#include "modules/gpu/GpuSubPartition.hpp"
#include "runtime/GpuHost.hpp"
#include "cases/GpuTests.hpp"

#include "float_kernels.h"
#include "images.h"
#include "model_float.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <numeric>
#include <random>
#include <sstream>
#include <string>
#include <vector>

namespace {
using namespace circuit;
using namespace circuit::gpu;
using accelerator::test::Rig;

const auto START = std::chrono::steady_clock::now();
double seconds() { return std::chrono::duration<double>(std::chrono::steady_clock::now() - START).count(); }

void require(bool ok, const std::string& why) {
    if (!ok) throw std::runtime_error(why);
}

TranslatedKernel kernelOf(const std::string& file, const std::string& name) {
    std::ifstream in(std::string(GPU_FIXTURE_DIR) + "/" + file + ".ptx");
    require(bool(in), "cannot read " + file + ".ptx");
    std::stringstream s;
    s << in.rdbuf();
    return translate(ptx::parse(s.str()).kernel(name), {Binary::Pascal});
}

std::vector<float> randoms(size_t n) {
    std::vector<float> v(n);
    for (auto& x : v) x = fk_random();
    return v;
}

uint32_t bitsOf(float f) {
    uint32_t b;
    std::memcpy(&b, &f, 4);
    return b;
}

// The largest difference from the CPU's result, relative to its size (at
// least 1). The GPU's binary fuses multiplies and adds and sums in another
// order, so it need not match bit for bit.
double difference(const std::vector<float>& got, const std::vector<float>& want) {
    double worst = 0;
    for (size_t i = 0; i < want.size(); ++i)
        worst = std::max(worst, std::fabs(double(got[i]) - want[i]) / std::max(1.0, std::fabs(double(want[i]))));
    return worst;
}

std::string profileName() { return timing::activeTimingProfile().name; }

// ---- whole kernels on the GPU ----

struct Device {
    Rig rig;
    runtime::GpuHost host;
    std::vector<runtime::GpuLaunchCounters> launches;

    explicit Device(size_t sms)
        : rig(std::string(families::gpuDevice(sms).id()), runtime::gpuCompactProfile()), host(rig, options(sms)) {
        host.progressEvery = 2000;
        host.progress = [](uint64_t cycles, uint64_t dispatches) {
            std::cerr << seconds() << " s: " << cycles << " cycles, " << dispatches << " warp instructions" << std::endl;
        };
    }
    static runtime::GpuHostOptions options(size_t sms) {
        runtime::GpuHostOptions o;
        o.sms = sms;
        o.busyLimit = 100000000;
        return o;
    }
    uint32_t data(const std::vector<float>& v) {
        const uint32_t at = host.malloc(uint32_t(4 * v.size()));
        host.preload(at, v);
        return at;
    }
    uint32_t room(size_t words) { return host.malloc(uint32_t(4 * words)); }
    void launch(const TranslatedKernel& k, Dim3 grid, Dim3 block, const std::vector<uint32_t>& params) {
        launches.push_back(host.launch(k, grid, block, params));
        const auto& c = launches.back();
        require(c.warpInstructions == c.referenceInstructions, "the GPU dispatched a different number of warp instructions than the reference ran");
    }
    // The output in GPU memory: exactly the reference simulator's.
    std::vector<float> result(uint32_t at, size_t words) {
        host.check(at, uint32_t(4 * words));
        return host.deviceLoad<float>(at, words);
    }
};

constexpr uint32_t BLOCK = 16; // the device SM's 4 warps of 4

int kernel(const std::string& name, size_t sms) {
    Device d(sms);
    const double built = seconds();
    std::cerr << "built in " << built << " s" << std::endl;
    std::vector<float> got, want;
    uint64_t work = 0; // multiply-adds or elements
    fk_seed = 0x2545f491u;
    if (name == "vector_add" || name == "sum" || name == "transpose" || name == "stencil") {
        constexpr uint32_t N = 1024;
        const auto a = randoms(N), b = randoms(N);
        want.assign(name == "sum" ? 1 : N, 0.0f);
        work = N;
        if (name == "vector_add") {
            fk_vector_add(a.data(), b.data(), want.data(), N);
            const uint32_t pa = d.data(a), pb = d.data(b), pc = d.room(N);
            d.launch(kernelOf("vector_add", "vector_add"), {N / BLOCK, 1, 1}, {BLOCK, 1, 1}, {pa, pb, pc, N});
            got = d.result(pc, N);
        } else if (name == "sum") {
            want[0] = fk_sum(a.data(), N);
            const auto k = kernelOf("reduction", "block_sum");
            const uint32_t pa = d.data(a), p1 = d.room(N / BLOCK), p2 = d.room(N / BLOCK / BLOCK), p3 = d.room(1);
            d.launch(k, {N / BLOCK, 1, 1}, {BLOCK, 1, 1}, {pa, p1, N});
            d.launch(k, {N / BLOCK / BLOCK, 1, 1}, {BLOCK, 1, 1}, {p1, p2, N / BLOCK});
            d.launch(k, {1, 1, 1}, {BLOCK, 1, 1}, {p2, p3, N / BLOCK / BLOCK});
            got = d.result(p3, 1);
        } else if (name == "transpose") {
            fk_transpose(a.data(), want.data(), 32, 32);
            const uint32_t pa = d.data(a), pc = d.room(N);
            d.launch(kernelOf("transpose", "transpose"), {32 / BLOCK, 32, 1}, {BLOCK, 1, 1}, {pa, pc, 32, 32});
            got = d.result(pc, N);
        } else {
            fk_stencil5(a.data(), want.data(), N);
            const uint32_t pa = d.data(a), pc = d.room(N);
            d.launch(kernelOf("stencil", "stencil5"), {N / BLOCK, 1, 1}, {BLOCK, 1, 1}, {pa, pc, N, 2, 2});
            got = d.result(pc, N);
        }
    } else if (name.size() == 7 && name.rfind("matmul", 0) == 0) {
        const size_t pick = size_t(name[6] - '0');
        require(pick < 3, "matmul0, matmul1 or matmul2");
        const uint32_t shapes[3][3] = {{4, 32, 16}, {8, 64, 32}, {16, 64, 64}};
        std::vector<float> x, w;
        for (size_t s = 0; s <= pick; ++s) { // the CPU program draws every shape's operands in turn
            x = randoms(shapes[s][0] * shapes[s][1]);
            w = randoms(shapes[s][1] * shapes[s][2]);
        }
        const uint32_t rows = shapes[pick][0], inner = shapes[pick][1], cols = shapes[pick][2];
        work = uint64_t(rows) * inner * cols;
        want.assign(rows * cols, 0.0f);
        fk_matmul(x.data(), w.data(), want.data(), rows, inner, cols);
        const uint32_t pa = d.data(x), pb = d.data(w), pc = d.room(rows * cols);
        d.launch(kernelOf("matmul", "matmul"), {(cols + BLOCK - 1) / BLOCK, rows, 1}, {BLOCK, 1, 1}, {pa, pb, pc, rows, inner, cols});
        got = d.result(pc, rows * cols);
    } else if (name == "mlp") {
        std::vector<float> image(784), w1(784 * 64), w2(64 * 10), b1(64), b2(10);
        for (uint32_t k = 0; k < 784; ++k) image[k] = float(images[k]) / 127.0f;
        auto word = [](const uint32_t* p, size_t i) {
            float f;
            std::memcpy(&f, &p[i], 4);
            return f;
        };
        // The model's weights are (inputs, outputs); the kernel's W is (outputs, inputs).
        for (size_t i = 0; i < 784; ++i)
            for (size_t j = 0; j < 64; ++j) w1[j * 784 + i] = word(fmlp_w1, i * 64 + j);
        for (size_t i = 0; i < 64; ++i)
            for (size_t j = 0; j < 10; ++j) w2[j * 64 + i] = word(fmlp_w2, i * 10 + j);
        for (size_t j = 0; j < 64; ++j) b1[j] = word(fmlp_b1, j);
        for (size_t j = 0; j < 10; ++j) b2[j] = word(fmlp_b2, j);
        {
            std::vector<float> m1(784 * 64), m2(64 * 10), hidden(64);
            for (size_t i = 0; i < m1.size(); ++i) m1[i] = word(fmlp_w1, i);
            for (size_t i = 0; i < m2.size(); ++i) m2[i] = word(fmlp_w2, i);
            want.assign(10, 0.0f);
            fk_mlp(image.data(), m1.data(), b1.data(), m2.data(), b2.data(), hidden.data(), want.data());
        }
        work = 784 * 64 + 64 * 10;
        const auto dense = kernelOf("mlp_cnn", "dense");
        const uint32_t px = d.data(image), pw1 = d.data(w1), pb1 = d.data(b1), pw2 = d.data(w2), pb2 = d.data(b2), ph = d.room(64),
                       py = d.room(10);
        d.launch(dense, {64 / BLOCK, 1, 1}, {BLOCK, 1, 1}, {pw1, px, pb1, ph, 784, 64, 1});
        d.launch(dense, {1, 1, 1}, {BLOCK, 1, 1}, {pw2, ph, pb2, py, 64, 10, 0});
        got = d.result(py, 10);
        require(std::max_element(got.begin(), got.end()) - got.begin() == std::max_element(want.begin(), want.end()) - want.begin(),
                "the GPU's digit differs from the CPU's");
    } else
        throw std::invalid_argument("unknown kernel " + name);
    const double error = difference(got, want);
    require(error < 1e-3, "the GPU's result differs from the CPU's by " + std::to_string(error));
    uint64_t total = 0;
    std::cout << "{\"kernel\": \"" << name << "\", \"sms\": " << sms << ", \"profile\": \"" << profileName() << "\", \"work\": " << work
              << ", \"launches\": [";
    for (size_t i = 0; i < d.launches.size(); ++i) {
        const auto& c = d.launches[i];
        total += c.cycles;
        std::cout << (i ? ", " : "") << "{\"cycles\": " << c.cycles << ", \"warp_instructions\": " << c.warpInstructions << ", \"l2_hits\": "
                  << c.l2Hits << ", \"l2_misses\": " << c.l2Misses << ", \"row_hits\": " << c.rowHits << ", \"row_misses\": " << c.rowMisses << "}";
    }
    std::cout << "], \"cycles\": " << total << ", \"difference_from_cpu\": " << error << ", \"setup_violations\": "
              << BasicComponent::setupViolations() << ", \"host_seconds\": " << seconds() << "}" << std::endl;
    return BasicComponent::setupViolations() ? 2 : 0;
}

// ---- load latency ----

int chase(const std::string& where, uint32_t turns) {
    Device d(2);
    // A ring of `lines` 32-byte lines (the L1's and L2's line), one word of
    // each visited in a random order. The L1 holds 16 lines, the two L2
    // slices 64.
    const std::map<std::string, uint32_t> sizes{{"shared", 256}, {"l1", 8}, {"l2", 32}, {"dram", 512}};
    require(sizes.contains(where), "--chase shared|l1|l2|dram");
    const uint32_t lines = sizes.at(where);
    std::vector<uint32_t> order(lines);
    std::iota(order.begin(), order.end(), 0u);
    std::mt19937 rng(11);
    std::shuffle(order.begin() + 1, order.end(), rng);
    std::vector<uint64_t> cycles;
    const bool shared = where == "shared";
    const auto k = kernelOf("pointer_chase", shared ? "chase_shared" : "chase");
    const uint32_t out = d.room(1);
    uint32_t start = 0, ring = 0;
    if (shared) {
        std::vector<uint32_t> next(lines); // element numbers, in shared memory
        for (uint32_t i = 0; i < lines; ++i) next[order[i]] = order[(i + 1) % lines];
        ring = d.host.malloc(4 * lines);
        d.host.preload(ring, next);
    } else {
        ring = d.host.malloc(32 * lines);
        std::vector<uint32_t> words(8 * lines, 0);
        for (uint32_t i = 0; i < lines; ++i) words[8 * order[i]] = ring + 32 * order[(i + 1) % lines];
        d.host.preload(ring, words);
        start = ring;
    }
    for (uint32_t t : {turns, 2 * turns}) {
        if (shared)
            d.launch(k, {1, 1, 1}, {1, 1, 1}, {ring, out, lines, t});
        else
            d.launch(k, {1, 1, 1}, {1, 1, 1}, {start, out, t});
        d.host.check(out, 4);
        cycles.push_back(d.launches.back().cycles);
    }
    const auto& c = d.launches.back();
    std::cout << "{\"chase\": \"" << where << "\", \"lines\": " << lines << ", \"turns\": " << turns << ", \"cycles\": [" << cycles[0] << ", "
              << cycles[1] << "], \"cycles_per_load\": " << double(cycles[1] - cycles[0]) / (8.0 * turns) << ", \"l2_hits\": " << c.l2Hits
              << ", \"l2_misses\": " << c.l2Misses << ", \"row_hits\": " << c.rowHits << ", \"row_misses\": " << c.rowMisses
              << ", \"setup_violations\": " << BasicComponent::setupViolations() << ", \"profile\": \"" << profileName()
              << "\", \"host_seconds\": " << seconds() << "}" << std::endl;
    return 0;
}

// ---- warps against memory latency (sub-partition) ----

int hide(const std::string& name, uint32_t warps, int latency, size_t tags) {
    const size_t N = 8, W = 8, L = 4, R = 32;
    const uint32_t T = 64; // threads in all
    auto floats = [](GlobalMemory& m, size_t n, uint32_t seed) {
        std::mt19937 rng(seed);
        std::uniform_real_distribution<float> dist(-4, 4);
        std::vector<float> v(n);
        for (auto& x : v) x = dist(rng);
        const uint32_t a = m.allocate(uint32_t(4 * n));
        m.store(a, v);
        return a;
    };
    GlobalMemory base(1 << 16);
    KernelLaunch launch;
    launch.block = {uint32_t(W) * warps, 1, 1};
    launch.grid = {T / launch.block.x, 1, 1};
    std::string file;
    if (name == "saxpy") {
        file = "vector_add";
        const uint32_t x = floats(base, T, 1), y = floats(base, T, 2);
        launch.param(1.5f).param(x).param(y).param(int32_t(T));
    } else if (name == "conv3x3_relu") {
        file = "mlp_cnn";
        const uint32_t img = floats(base, 6 * 10, 7), k = floats(base, 9 * 2, 8), b = floats(base, 2, 9), out = base.allocate(4 * 2 * 4 * 8);
        launch.param(img).param(int32_t(6)).param(int32_t(10)).param(k).param(b).param(out).param(int32_t(2));
    } else if (name == "collatz_steps") {
        file = "divergent";
        std::vector<int32_t> v(T);
        for (uint32_t i = 0; i < T; ++i) v[i] = int32_t(i % 9 + 3);
        const uint32_t a = base.allocate(4 * T);
        base.store(a, v);
        launch.param(a).param(int32_t(T));
    } else
        throw std::invalid_argument("--hide saxpy|conv3x3_relu|collatz_steps");
    const auto k = kernelOf(file, name);
    launch.localBytesPerThread = k.localBytesPerThread;
    GlobalMemory reference = base;
    ReferenceOptions o;
    o.warpSize = unsigned(W);
    const RunStats rs = runKernel(k.program, launch, reference, o);
    Rig rig(std::string(families::gpuSubPartition(N, W, L, R, tags).id()), runtime::gpuCompactProfile());
    GlobalMemory got = base;
    const auto run = gpu_test::runSubPartitionLaunch(rig, N, W, k.program, launch, got, latency);
    require(got.bytes() == reference.bytes(), "GPU memory differs from the reference simulator's");
    std::cout << "{\"hide\": \"" << name << "\", \"warps\": " << warps << ", \"latency\": " << latency << ", \"tags\": " << tags
              << ", \"cycles\": " << run.cycles << ", \"dispatches\": " << run.dispatches << ", \"reference_instructions\": " << rs.warpInstructions
              << ", \"requests\": " << run.requests << ", \"setup_violations\": " << BasicComponent::setupViolations() << ", \"profile\": \""
              << profileName() << "\", \"host_seconds\": " << seconds() << "}" << std::endl;
    return 0;
}

// ---- the certified clock of a compact unit ----

int clockOf(const std::string& what, SimulationTime arrival, bool outputPass) {
    const std::map<std::string, std::string> units{
        {"sm", std::string(families::gpuSm(1, 4, 4, 2, 16, 4, 1).id())},
        {"sm-tensor", std::string(families::gpuSm(1, 2, 32, 16, 32, 4, 1).id())},
        {"crossbar", std::string(families::gpuCrossbar(2, 2).id())},
        {"l2", std::string(families::gpuL2(5).id())},
        {"memory-controller", std::string(families::gpuMemoryController().id())},
        {"command-processor", std::string(families::gpuCommandProcessor(2).id())}};
    if (!units.contains(what)) throw std::invalid_argument("--clock sm|sm-tensor|crossbar|l2|memory-controller|command-processor");
    const std::string contract = units.at(what);
    Rig rig(contract, runtime::gpuCompactProfile());
    std::cerr << "built in " << seconds() << " s" << std::endl;
    const auto& ff = timing::activeTimingProfile().flip_flop;
    if (arrival < ff.clock_to_output_maximum) arrival = ff.clock_to_output_maximum;
    analysis::ClockSpecification clock;
    clock.clock_pin = "DUT.CLK";
    clock.maximum_nodes = 5000000;
    clock.maximum_edges = 20000000;
    for (const auto& [name, pin] : rig.root->getAllInputPins()) {
        if (name == "CLK") continue;
        analysis::ClockInputConstraint input;
        input.pin = "DUT." + name;
        input.binary_values = true;
        if (name == "RST")
            input.fixed_value = 0;
        else {
            input.edge = analysis::ClockEdge::Rising;
            input.delay = {ff.clock_to_output_minimum, arrival};
        }
        clock.inputs.push_back(input);
    }
    const SimulationTime marker = outputPass ? 10000 : 0;
    for (const auto& [name, pin] : rig.root->getAllOutputPins()) clock.outputs.push_back({"DUT." + name, analysis::ClockEdge::Rising, marker, 0});
    const auto report = analysis::CircuitTimingAnalyzer::safeClock(rig.root, clock);
    for (size_t i = 0; i < report.diagnostics.size() && i < 20; ++i) std::cerr << report.diagnostics[i] << '\n';
    for (size_t i = 0; i < report.dependency_cycle.size() && i < 40; ++i) std::cerr << "cycle: " << report.dependency_cycle[i] << '\n';
    for (const auto& pin : report.critical_path) std::cerr << "path: " << pin << '\n';
    std::cout << "{\"clock\": \"" << what << "\", \"contract\": \"" << contract << "\", \"pass\": \"" << (outputPass ? "outputs" : "period")
              << "\", \"arrival\": " << arrival << ", \"status\": \"" << analysis::clockTimingStatusName(report.status)
              << "\", \"period_ticks\": " << report.safe_period_ticks.value_or(0) << ", \"nodes\": " << report.node_count
              << ", \"setup_checks\": " << report.checked_setup_relationships << ", \"hold_checks\": " << report.checked_hold_relationships
              << ", \"limiting\": \"" << report.limiting_constraint << "\", \"profile\": \"" << profileName() << "\", \"host_seconds\": "
              << seconds() << "}" << std::endl;
    return 0;
}

// ---- tensor unit against FP32 lanes (32-thread SM) ----

int tensor(const std::string& how, uint32_t n, int latency) {
    require(n == 16 || n == 32, "--n 16 or 32");
    // The operands of the tensor test: FP16 values of moderate size, FP32 C.
    std::mt19937 rng(3);
    std::vector<uint16_t> A(n * n), B(n * n);
    for (auto* m : {&A, &B})
        for (auto& v : *m) v = uint16_t((rng() & 1) << 15 | (12 + rng() % 6) << 10 | (rng() & 0x3ff));
    std::vector<float> C(n * n);
    std::uniform_real_distribution<float> dist(-2, 2);
    for (auto& v : C) v = dist(rng);
    auto single = [](uint16_t h) {
        const uint32_t bits = uint32_t(fp::convert(fp::FP16, fp::FP32, h).bits);
        float f;
        std::memcpy(&f, &bits, 4);
        return f;
    };
    std::vector<float> fa(n * n), fb(n * n), want(n * n);
    for (size_t i = 0; i < A.size(); ++i) fa[i] = single(A[i]), fb[i] = single(B[i]);
    for (size_t i = 0; i < n; ++i)
        for (size_t j = 0; j < n; ++j) {
            double s = C[i * n + j];
            for (size_t k = 0; k < n; ++k) s += double(fa[i * n + k]) * fb[k * n + j];
            want[i * n + j] = float(s);
        }
    GlobalMemory base(1 << 16);
    KernelLaunch launch;
    uint32_t pd = 0;
    TranslatedKernel k;
    if (how == "wmma") {
        k = kernelOf("wmma_gemm", "wmma_gemm");
        const uint32_t pa = base.allocate(n * n * 2), pb = base.allocate(n * n * 2), pc = base.allocate(n * n * 4);
        pd = base.allocate(n * n * 4);
        base.write(pa, A.data(), n * n * 2);
        base.write(pb, B.data(), n * n * 2);
        base.write(pc, C.data(), n * n * 4);
        launch.grid = {n / 16, n / 16, 1};
        launch.block = {32, 1, 1}; // one warp per 16 x 16 tile
        launch.param(pa).param(pb).param(pc).param(pd).param(n);
    } else if (how == "lanes") {
        k = kernelOf("matmul", "gemm_lanes");
        const uint32_t pa = base.allocate(n * n * 4), pb = base.allocate(n * n * 4), pc = base.allocate(n * n * 4);
        pd = base.allocate(n * n * 4);
        base.store(pa, fa);
        base.store(pb, fb);
        base.store(pc, C);
        launch.grid = {n * n / 64, 1, 1};
        launch.block = {64, 1, 1}; // the SM's two warps
        launch.param(pa).param(pb).param(pc).param(pd).param(n).param(uint32_t(n == 16 ? 4 : 5));
    } else
        throw std::invalid_argument("--tensor wmma|lanes");
    launch.sharedBytes = k.sharedBytes;
    launch.localBytesPerThread = k.localBytesPerThread;
    GlobalMemory reference = base;
    ReferenceOptions o;
    o.warpSize = 32;
    const RunStats rs = runKernel(k.program, launch, reference, o);
    const size_t SP = 1, N = 2, W = 32, L = 16, R = 32, T = 4, KB = 1;
    Rig rig(std::string(families::gpuSm(SP, N, W, L, R, T, KB).id()), runtime::gpuCompactProfile());
    std::cerr << "built in " << seconds() << " s" << std::endl;
    GlobalMemory got = base;
    const auto run = gpu_test::runSmLaunch(rig, SP, N, W, k.program, launch, got, latency);
    require(got.bytes() == reference.bytes(), "GPU memory differs from the reference simulator's");
    const double error = difference(got.load<float>(pd, n * n), want);
    require(error < 1e-2, "the result differs from double-precision arithmetic by " + std::to_string(error));
    std::cout << "{\"tensor\": \"" << how << "\", \"n\": " << n << ", \"latency\": " << latency << ", \"work\": " << uint64_t(n) * n * n
              << ", \"cycles\": " << run.cycles << ", \"warp_instructions\": " << rs.warpInstructions << ", \"requests\": " << run.requests
              << ", \"line_fills\": " << run.fills << ", \"difference_from_double\": " << error << ", \"setup_violations\": "
              << BasicComponent::setupViolations() << ", \"profile\": \"" << profileName() << "\", \"host_seconds\": " << seconds() << "}"
              << std::endl;
    return 0;
}

} // namespace

int measureGpu(int argc, char** argv) {
    try {
        std::map<std::string, std::string> a{{"--sms", "2"}, {"--turns", "64"}, {"--warps", "1"}, {"--latency", "100"}, {"--tags", "16"},
                                             {"--n", "16"}};
        for (int i = 1; i < argc; i += 2) {
            require(i + 1 < argc, std::string("missing value for ") + argv[i]);
            a[argv[i]] = argv[i + 1];
        }
        BasicComponent::resetSetupViolations();
        if (a.contains("--kernel")) return kernel(a["--kernel"], std::stoul(a["--sms"]));
        if (a.contains("--chase")) return chase(a["--chase"], uint32_t(std::stoul(a["--turns"])));
        if (a.contains("--clock"))
            return clockOf(a["--clock"], a.contains("--arrival") ? std::stoull(a["--arrival"]) : 0, a["--pass"] == "outputs");
        if (a.contains("--hide"))
            return hide(a["--hide"], uint32_t(std::stoul(a["--warps"])), std::stoi(a["--latency"]), std::stoul(a["--tags"]));
        if (a.contains("--tensor")) return tensor(a["--tensor"], uint32_t(std::stoul(a["--n"])), std::stoi(a["--latency"]));
        throw std::invalid_argument("usage: circuitsim measure gpu --kernel NAME [--sms S] | --chase WHERE [--turns T] | "
                                    "--hide KERNEL --warps W --latency L [--tags T] | --tensor wmma|lanes --n N [--latency L]");
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
