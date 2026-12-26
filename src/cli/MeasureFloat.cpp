// Campaign 2 (end of Part II): the cost and accuracy of floating point.
// Questions and method: docs/records/2026-11-09-gpu-and-ai-accelerator-roadmap.md,
// "Owner: RV32F in Part II; campaign 2 in detail". Built with
// -ffp-contract=off: the host's float arithmetic is then IEEE single
// precision, each operation rounded to nearest even (FloatReferenceTest
// checks the host against the bit-exact reference).
//
//   circuitsim measure float --cost
//       A. Gates and the longest settling delay of each unit (all gates,
//          the active timing profile), with its multiply-adds per edge.
//   circuitsim measure float --accuracy MNIST_DIR [--images N] [--bench K]
//       B. The trained MLP and CNN (tools/accelerator/guest/model_float.h)
//          on the MNIST test set (raw idx files in MNIST_DIR): FP32; FP16
//          with FP32 sums as Volta's tensor core computes them; FP16 with
//          FP32 sums rounded step by step (IEEE). K dot products of the
//          first images also run on the simulated DotProductUnit<4> and
//          FloatFma<FP32> (compact) and must equal the host bit for bit.
//   circuitsim measure float --numerics [--trials N]
//       C. Chained dot products of length 4–256 in four value families:
//          the error of the Volta model, an FP32 FMA chain and FP16
//          throughout, against the exact sum.
//   circuitsim measure float --program NAME --core soft|hard
//       D. tests/fixtures/accelerator/NAME-<core>.elf on the CPU alone
//          (RV32IM with software floats, or RV32IMF), compact, SRAM, the
//          default bus and multiplier; the results checked against the
//          host running the same kernels.
#include "Commands.hpp"
#include "SaveFile.hpp"
#include "fp/FloatReference.hpp"
#include "modules/float/FloatUnits.hpp"
#include "modules/accelerator/MatrixParts.hpp"
#include "modules/rv32im/RV32IMCore.hpp"
#include "modules/rv32f/RV32IMFCore.hpp"
#include "runtime/AcceleratorGuest.hpp"
#include "analysis/CircuitTimingAnalyzer.hpp"
#include "components/BasicComponent.hpp"
#include "components/TimingProfile.hpp"
#include "catalog/BuiltinComponentCatalog.hpp"
#include "components/selection/StandardProfiles.hpp"
#include "simulator/Simulator.hpp"
#include "simulator/Event.hpp"
#include "cases/AcceleratorTests.hpp"
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <random>
#include <sstream>
#include <vector>

#include "float_kernels.h"
#include "model_float.h"
#include "images.h"
#include "harness/SettledSweep.hpp"

namespace {
using namespace circuit;

// --- A. Cost -------------------------------------------------------------

size_t gates(const std::shared_ptr<Component>& c) {
    const std::string type = c->getTypeName();
    if (type == "Rewire" || type == "ConstantValue") return 0;
    if (c->getChildren().empty()) return 1;
    size_t n = 0;
    for (const auto& child : c->getChildren()) n += gates(child);
    return n;
}
SimulationTime latest(const PartDelays& d) {
    SimulationTime worst = 0;
    for (const auto& arc : d.arcs) worst = std::max(worst, arc.delay.maximum);
    for (const auto& [_, range] : d.launches) worst = std::max(worst, range.maximum);
    return worst;
}
// `timed_with` builds the part again for its timing, with the listed
// contracts in their compact forms (each runs on the delay table proven on
// its gates), when timing the whole gate-level part is too large.
void costRow(std::ostream& out, bool& first, const std::string& name, const ComponentFamily& f, double macs, bool timing,
             const std::string& note, ParameterMap p = {}, const std::vector<std::string>& timed_with = {}) {
    auto root = builtinComponentCatalog().createRoot(f.request("PART", p), strictAllStructural()).root;
    out << (first ? "" : ",\n") << "  {\"part\": \"" << name << "\", \"gates\": " << gates(root) << ", \"macs_per_edge\": " << macs;
    if (timing && !timed_with.empty()) {
        std::vector<ProfileRule> rules;
        for (const auto& contract : timed_with) rules.push_back(preferFidelity(Fidelity::Behavioral, ProfileSelector::contract(contract)));
        const auto profile = withProfileOverrides(strictAllStructural(), std::move(rules), "cost-timing");
        root.reset();
        root = builtinComponentCatalog().createRoot(f.request("PART", std::move(p)), profile).root;
        out << ", \"timed_with_compact\": \"" << timed_with.front() << "\"";
    }
    if (timing) {
        auto io = std::dynamic_pointer_cast<IOComponent>(root);
        if (io && io->getAllInputPins().contains("CLK")) {
            // A clocked part between registers: inputs change just after a
            // rising edge, outputs are captured at the next one.
            analysis::ClockSpecification clock;
            clock.clock_pin = "PART.CLK";
            for (const auto& [pin, _] : io->getAllInputPins()) if (pin != "CLK") {
                analysis::ClockInputConstraint input;
                input.pin = "PART." + pin;
                input.binary_values = true;
                if (pin == "RST") input.fixed_value = 0;
                else { input.edge = analysis::ClockEdge::Rising; input.delay = {1, 1}; }
                clock.inputs.push_back(input);
            }
            for (const auto& [pin, _] : io->getAllOutputPins()) clock.outputs.push_back({"PART." + pin, analysis::ClockEdge::Rising, 0, 0});
            clock.maximum_nodes = 4000000;   // the 4 x 4 x 4 tensor core is 382,138 gates
            clock.maximum_edges = 16000000;
            const auto report = analysis::CircuitTimingAnalyzer::safeClock(root, clock);
            for (const auto& line : report.diagnostics) std::cerr << name << ": " << line << '\n';
            out << ", \"clock_status\": \"" << analysis::clockTimingStatusName(report.status) << "\", \"safe_period\": "
                << report.safe_period_ticks.value_or(0) << ", \"limiting\": \"" << report.limiting_constraint << "\"";
        } else {
            analysis::SettlingOptions options;
            const auto d = analysis::CircuitTimingAnalyzer::delays(root, options);
            out << ", \"latest_delay\": " << latest(d);
        }
    }
    out << ", \"note\": \"" << note << "\"}" << std::flush;
    std::cerr << name << " measured\n";
    first = false;
}
int cost() {
    std::ostream& out = std::cout;
    out << "{\"profile\": \"" << timing::activeTimingProfile().name << "\", \"parts\": [\n";
    bool first = true;
    costRow(out, first, "MacCell", families::MacCell, 1, true, "int8 x int8 + int32, registered");
    for (const auto f : {fp::FP16, fp::FP32}) {
        const std::string n = floating::formatName(f);
        costRow(out, first, "FloatFma<" + n + ">", families::floatFma(f), 1, true, "one rounding, combinational");
        costRow(out, first, "FloatAdder<" + n + ">", families::floatAdder(f), 0, true, "combinational");
        costRow(out, first, "FloatMultiplier<" + n + ">", families::floatMultiplier(f), 0, true, "combinational");
        costRow(out, first, "FloatFmaPipelined<" + n + ">", families::floatFmaPipelined(f), 1, true,
                f == fp::FP16 ? "6 edges (Volta HFMA2)" : "4 edges (Volta FFMA)");
    }
    costRow(out, first, "DotProductUnit<4>", families::dotProductUnit(4), 4, true, "FP16 x 4 + FP32, Volta numerics");
    costRow(out, first, "DotProductUnitPipelined<4>", families::dotProductUnitPipelined(4), 4, true, "the same in two stages");
    costRow(out, first, "SystolicArray<4>", families::systolicArray(4), 16, true, "int8, weight-stationary");
    costRow(out, first, "TensorCore<4,4,4>", families::tensorCore(4), 64, true, "one 4x4x4 step per edge", {}, {"tensor.dot-product-pipelined.4"});
    costRow(out, first, "FloatExecuteUnit", families::FloatExecuteUnit, 0, true, "RV32F arithmetic");
    costRow(out, first, "FloatRegisterFile", families::FloatRegisterFile, 0, false, "32 x 32 bits, 3 read ports");
    costRow(out, first, "RV32IMFiveStageCore", families::RV32IMFiveStageCore, 0, false, "array multiplier", {{"multiplier", "array"}});
    costRow(out, first, "RV32IMFFiveStageCore", families::RV32IMFFiveStageCore, 0, false, "array multiplier", {{"multiplier", "array"}});
    out << "\n]}\n";
    return 0;
}

// --- B. Accuracy ---------------------------------------------------------

uint64_t number(const std::vector<LogicValue>& v) {
    uint64_t n = 0;
    for (size_t i = 0; i < v.size(); ++i) {
        if (v[i] == LogicValue::HIGH) n |= uint64_t{1} << i;
        else if (v[i] != LogicValue::LOW) throw std::runtime_error("unknown bit in a simulated result");
    }
    return n;
}
BuildProfile compactProfile() { return accelerator::test::compactProfile(); }

const float* asFloats(const uint32_t* bits) { return reinterpret_cast<const float*>(bits); }
std::vector<uint8_t> readIdx(const std::string& path, size_t header) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot read " + path + " (gunzip the MNIST test files there)");
    std::vector<uint8_t> all((std::istreambuf_iterator<char>(in)), {});
    return std::vector<uint8_t>(all.begin() + std::ptrdiff_t(header), all.end());
}
uint16_t half(float v) {
    uint32_t b;
    std::memcpy(&b, &v, 4);
    return uint16_t(fp::convert(fp::FP32, fp::FP16, b).bits);
}
float single(uint64_t bits) { float v; uint32_t b = uint32_t(bits); std::memcpy(&v, &b, 4); return v; }
float widen(uint16_t h) { return single(fp::convert(fp::FP16, fp::FP32, h).bits); }
uint32_t bitsOf(float v) { uint32_t b; std::memcpy(&b, &v, 4); return b; }

// A dense layer y = x · W + b in one of three arithmetics.
enum class Mode { FP32, Volta, Fp16Ieee };
std::vector<float> dense(const std::vector<float>& x, const float* w, const float* b, size_t inputs, size_t outputs, Mode mode, bool relu) {
    std::vector<float> y(outputs);
    std::vector<uint16_t> xh(inputs);
    if (mode != Mode::FP32) for (size_t k = 0; k < inputs; ++k) xh[k] = half(x[k]);
    for (size_t j = 0; j < outputs; ++j) {
        float s;
        if (mode == Mode::FP32) {
            s = 0.0f;
            for (size_t k = 0; k < inputs; ++k) s = s + x[k] * w[k * outputs + j];
        } else if (mode == Mode::Fp16Ieee) {
            s = 0.0f;
            for (size_t k = 0; k < inputs; ++k) s = s + widen(xh[k]) * widen(half(w[k * outputs + j]));   // exact product, one rounding per sum
        } else {
            // Chained 4-element steps of the tensor core, the sum carried in FP32.
            uint32_t acc = 0;
            for (size_t k = 0; k < inputs; k += 4) {
                uint16_t a[4] = {0, 0, 0, 0}, wb[4] = {0, 0, 0, 0};
                for (size_t r = 0; r < 4 && k + r < inputs; ++r) { a[r] = xh[k + r]; wb[r] = half(w[(k + r) * outputs + j]); }
                acc = uint32_t(fp::voltaDotProduct(a, wb, 4, acc));
            }
            s = single(acc);
        }
        s = s + b[j];
        y[j] = relu ? (s > 0.0f ? s : 0.0f) : s;
    }
    return y;
}
// 3 × 3 convolution, stride 2, as model.py's im2col: K in (ky, kx, channel) order.
std::vector<float> conv(const std::vector<float>& x, size_t size, size_t channels, const float* w, const float* b, size_t filters, Mode mode) {
    const size_t out = (size - 3) / 2 + 1;
    std::vector<float> y(out * out * filters);
    std::vector<float> patch(9 * channels);
    for (size_t oy = 0; oy < out; ++oy)
        for (size_t ox = 0; ox < out; ++ox) {
            for (size_t ky = 0; ky < 3; ++ky)
                for (size_t kx = 0; kx < 3; ++kx)
                    for (size_t c = 0; c < channels; ++c)
                        patch[(ky * 3 + kx) * channels + c] = x[((2 * oy + ky) * size + (2 * ox + kx)) * channels + c];
            const auto v = dense(patch, w, b, 9 * channels, filters, mode, true);
            for (size_t f = 0; f < filters; ++f) y[(oy * out + ox) * filters + f] = v[f];
        }
    return y;
}
size_t argmax(const std::vector<float>& v) { return size_t(std::max_element(v.begin(), v.end()) - v.begin()); }

int accuracy(const std::string& dir, size_t limit, size_t bench) {
    const auto pixels = readIdx(dir + "/t10k-images-idx3-ubyte", 16), labels_all = readIdx(dir + "/t10k-labels-idx1-ubyte", 8);
    const size_t count = std::min(limit, labels_all.size());
    const Mode modes[3] = {Mode::FP32, Mode::Volta, Mode::Fp16Ieee};
    const char* names[3] = {"fp32", "fp16_volta", "fp16_ieee"};
    size_t mlp_right[3] = {}, cnn_right[3] = {}, mlp_agree[3] = {}, cnn_agree[3] = {};
    for (size_t i = 0; i < count; ++i) {
        std::vector<float> x(784);
        for (size_t k = 0; k < 784; ++k) x[k] = float(pixels[i * 784 + k]) / 255.0f;
        size_t mlp_answer[3], cnn_answer[3];
        for (int m = 0; m < 3; ++m) {
            const auto hidden = dense(x, asFloats(fmlp_w1), asFloats(fmlp_b1), 784, 64, modes[m], true);
            mlp_answer[m] = argmax(dense(hidden, asFloats(fmlp_w2), asFloats(fmlp_b2), 64, 10, modes[m], false));
            const auto a1 = conv(x, 28, 1, asFloats(fcnn_c1), asFloats(fcnn_d1), 8, modes[m]);
            const auto a2 = conv(a1, 13, 8, asFloats(fcnn_c2), asFloats(fcnn_d2), 16, modes[m]);
            cnn_answer[m] = argmax(dense(a2, asFloats(fcnn_f), asFloats(fcnn_e), 576, 10, modes[m], false));
            mlp_right[m] += mlp_answer[m] == labels_all[i];
            cnn_right[m] += cnn_answer[m] == labels_all[i];
        }
        for (int m = 0; m < 3; ++m) { mlp_agree[m] += mlp_answer[m] == mlp_answer[0]; cnn_agree[m] += cnn_answer[m] == cnn_answer[0]; }
        if (i % 1000 == 999) std::cerr << i + 1 << " images\n";
    }
    // The simulated units on dot products of the first layer of the first images.
    size_t bench_dot = 0, bench_fma = 0;
    if (bench) {
        test::SettledSweep dot(families::dotProductUnit(4), compactProfile());
        test::SettledSweep fma(families::floatFma(fp::FP32), compactProfile());
        for (size_t i = 0; i < 2 && bench_dot < bench; ++i) {
            std::vector<uint16_t> xh(784);
            for (size_t k = 0; k < 784; ++k) xh[k] = half(float(pixels[i * 784 + k]) / 255.0f);
            for (size_t j = 0; j < 64 && bench_dot < bench; ++j) {
                uint32_t acc = 0, acc32 = 0;
                for (size_t k = 0; k < 784; k += 4) {
                    std::map<std::string, uint64_t> in{{"C", acc}};
                    uint16_t a[4], w[4];
                    for (size_t r = 0; r < 4; ++r) {
                        a[r] = xh[k + r]; w[r] = half(asFloats(fmlp_w1)[(k + r) * 64 + j]);
                        in["A_" + std::to_string(r)] = a[r]; in["B_" + std::to_string(r)] = w[r];
                    }
                    const auto got = dot.evaluate(dot.binary(in));
                    acc = uint32_t(fp::voltaDotProduct(a, w, 4, acc));
                    if (number(got.at("D")) != acc) throw std::runtime_error("DotProductUnit<4> differs from the host model");
                    for (size_t r = 0; r < 4; ++r) {
                        const uint32_t xa = bitsOf(float(pixels[i * 784 + k + r]) / 255.0f), wb = bitsOf(asFloats(fmlp_w1)[(k + r) * 64 + j]);
                        const auto f = fma.evaluate(fma.binary({{"A", xa}, {"B", wb}, {"C", acc32}, {"RM", 0}, {"NEG_PRODUCT", 0}, {"NEG_ADDEND", 0}}));
                        acc32 = uint32_t(fp::fusedMultiplyAdd(fp::FP32, xa, wb, acc32).bits);
                        if (number(f.at("Y")) != acc32) throw std::runtime_error("FloatFma<FP32> differs from the reference");
                        ++bench_fma;
                    }
                }
                ++bench_dot;
            }
        }
    }
    std::cout << "{\"images\": " << count;
    for (int m = 0; m < 3; ++m)
        std::cout << ", \"mlp_" << names[m] << "\": " << double(mlp_right[m]) / count << ", \"cnn_" << names[m] << "\": " << double(cnn_right[m]) / count
                  << ", \"mlp_" << names[m] << "_agrees_fp32\": " << double(mlp_agree[m]) / count << ", \"cnn_" << names[m]
                  << "_agrees_fp32\": " << double(cnn_agree[m]) / count;
    std::cout << ", \"bench_dot_products\": " << bench_dot << ", \"bench_fma_steps\": " << bench_fma << "}\n";
    return 0;
}

// --- C. Numerics ---------------------------------------------------------

// The exact sum of FP16 products as a multiple of 2^-48 (fits 128 bits for
// these lengths), and as a long double.
long double exactSum(const std::vector<uint16_t>& a, const std::vector<uint16_t>& b) {
    __int128 total = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        const auto p = fp::multiply(fp::Format{11, 52}, fp::convert(fp::FP16, fp::Format{11, 52}, a[i]).bits,
                                    fp::convert(fp::FP16, fp::Format{11, 52}, b[i]).bits);   // exact in binary64
        double v;
        std::memcpy(&v, &p.bits, 8);
        total += __int128(std::ldexp((long double)v, 48));
    }
    return std::ldexp((long double)total, -48);
}
int numerics(size_t trials) {
    std::mt19937_64 rng(20261113);
    std::normal_distribution<double> normal(0.0, 1.0);
    std::uniform_real_distribution<double> uniform(0.0, 1.0);
    const char* families[4] = {"uniform", "normal", "wide", "cancelling"};
    std::cout << "{\"trials\": " << trials << ", \"rows\": [\n";
    bool first = true;
    for (size_t length : {4u, 16u, 64u, 256u})
        for (int family = 0; family < 4; ++family) {
            double sum_error[3] = {}, max_error[3] = {};
            size_t counted[3] = {}, overflows = 0;
            for (size_t t = 0; t < trials; ++t) {
                std::vector<uint16_t> a(length), b(length);
                for (size_t i = 0; i < length; ++i) {
                    double x, y;
                    if (family == 0) { x = uniform(rng); y = uniform(rng); }
                    else if (family == 1) { x = normal(rng); y = normal(rng); }
                    // Wide exponents: each operand 2^-12 … 2^3 (products up to 2^6, so
                    // 256 of them stay below FP16's largest value).
                    else if (family == 2) { x = std::ldexp(uniform(rng) + 1, int(rng() % 15) - 12) * ((rng() & 1) ? -1 : 1); y = std::ldexp(uniform(rng) + 1, int(rng() % 15) - 12); }
                    else { x = uniform(rng) + 0.5; y = (i % 2 ? -1.0 : 1.0) * (1.0 + std::ldexp(uniform(rng), -8)); }
                    a[i] = half(float(x)); b[i] = half(float(y));
                    if (family == 3 && i % 2) a[i] = a[i - 1];   // pairs x·y and −x·y(1 + ε)
                }
                const long double exact = exactSum(a, b);
                if (exact == 0) continue;
                // Volta: 4 at a time, FP32 carried. FP32 FMA chain. FP16 throughout.
                uint32_t volta = 0, chain = 0;
                uint16_t sixteen = 0;
                for (size_t k = 0; k < length; k += 4) volta = uint32_t(fp::voltaDotProduct(&a[k], &b[k], std::min<size_t>(4, length - k), volta));
                for (size_t k = 0; k < length; ++k) {
                    chain = uint32_t(fp::fusedMultiplyAdd(fp::FP32, fp::convert(fp::FP16, fp::FP32, a[k]).bits, fp::convert(fp::FP16, fp::FP32, b[k]).bits, chain).bits);
                    sixteen = uint16_t(fp::fusedMultiplyAdd(fp::FP16, a[k], b[k], sixteen).bits);
                }
                const long double results[3] = {single(volta), single(chain), widen(sixteen)};
                for (int m = 0; m < 3; ++m) {
                    if (!std::isfinite(double(results[m]))) { ++overflows; continue; }   // FP16 past 65,504
                    const double e = double(std::fabs((results[m] - exact) / exact));
                    sum_error[m] += e;
                    max_error[m] = std::max(max_error[m], e);
                    ++counted[m];
                }
            }
            std::cout << (first ? "" : ",\n") << "  {\"length\": " << length << ", \"values\": \"" << families[family] << "\"";
            const char* names[3] = {"volta", "fp32_fma", "fp16"};
            for (int m = 0; m < 3; ++m)
                std::cout << ", \"" << names[m] << "_mean\": " << sum_error[m] / double(std::max<size_t>(counted[m], 1)) << ", \"" << names[m]
                          << "_max\": " << max_error[m];
            std::cout << ", \"overflows\": " << overflows << "}" << std::flush;
            first = false;
        }
    std::cout << "\n]}\n";
    return 0;
}

// --- D. Programs ---------------------------------------------------------

// The host's results of a float workload (the same kernels).
std::vector<uint32_t> hostResults(const std::string& name) {
    fk_seed = 0x2545f491u;
    std::vector<uint32_t> r;
    if (name == "fmatmul") {
        static float x[16 * 64], w[64 * 64], out[16 * 64];
        const uint32_t shapes[3][3] = {{4, 32, 16}, {8, 64, 32}, {16, 64, 64}};
        for (const auto& s : shapes) {
            for (uint32_t i = 0; i < s[0] * s[1]; ++i) x[i] = fk_random();
            for (uint32_t i = 0; i < s[1] * s[2]; ++i) w[i] = fk_random();
            fk_matmul(x, w, out, s[0], s[1], s[2]);
            r.push_back(fk_checksum(out, s[0] * s[2]));
        }
    } else if (name == "fmlp") {
        float image[784], hidden[64], logits[10];
        for (uint32_t k = 0; k < 784; ++k) image[k] = (float)images[k] / 127.0f;   // the guest's first image (images.h)
        fk_mlp(image, asFloats(fmlp_w1), asFloats(fmlp_b1), asFloats(fmlp_w2), asFloats(fmlp_b2), hidden, logits);
        for (float v : logits) r.push_back(bitsOf(v));
    } else if (name == "fdivsqrt") {
        static float vectors[256 * 3], points[48 * 2];
        for (auto& v : vectors) v = fk_random();
        for (auto& v : points) v = fk_random();
        fk_normalize(vectors, 256);
        r.push_back(fk_checksum(vectors, 256 * 3));
        r.push_back(bitsOf(fk_distances(points, 48)));
    } else if (name == "fkernels") {
        static float a[1024], b[1024], c[1024];
        for (auto& v : a) v = fk_random();
        for (auto& v : b) v = fk_random();
        fk_vector_add(a, b, c, 1024);
        r.push_back(fk_checksum(c, 1024));
        r.push_back(bitsOf(fk_sum(a, 1024)));
        fk_transpose(a, c, 32, 32);
        r.push_back(fk_checksum(c, 1024));
        fk_stencil5(a, c, 1024);
        r.push_back(fk_checksum(c, 1024));
    } else throw std::invalid_argument("unknown float program " + name);
    return r;
}

int program(const std::string& name, const std::string& core, SaveFile* save) {
    runtime::AcceleratorRunOptions o;
    o.matrix = 0;
    o.memory = "sram";
    o.float_core = core == "hard";
    if (core != "soft" && core != "hard") throw std::invalid_argument("--core soft|hard");
    if (save) {
        // The compact RV32IMF core is built from stage parts that do not declare their state.
        if (o.float_core) throw std::invalid_argument("--save works with --core soft only");
        o.resume = save->existing();
        o.save_at = [&](uint64_t) { return save->due(); };
        o.on_save = [&](uint64_t cycle, std::vector<uint8_t> bytes) { save->write(cycle, bytes); };
    }
    const auto r = runtime::runAcceleratorGuest(runtime::acceleratorFixture(name + "-" + core), o);
    const auto expected = hostResults(name);
    bool same = r.halted && !r.trapped;
    for (size_t i = 0; i < expected.size(); ++i) same = same && r.word(64 + i) == expected[i];
    std::cout << "{\"program\": \"" << name << "\", \"core\": \"" << core << "\", \"cycles\": " << r.cycles << ", \"instructions\": " << r.instructions
              << ", \"sections\": [";
    for (uint32_t s = 0; s < r.word(4); ++s) std::cout << (s ? ", " : "") << r.word(6 + s);
    std::cout << "], \"results_match_host\": " << (same ? "true" : "false") << ", \"setup_violations\": " << r.setup_violations
              << ", \"run_seconds\": " << r.run_seconds << "}\n";
    return same ? 0 : 2;
}

} // namespace

int measureFloat(int argc, char** argv) {
    try {
        std::map<std::string, std::string> a;
        for (int i = 1; i < argc; ++i) {
            const std::string key = argv[i];
            if (key == "--cost" || key == "--numerics") a[key] = "1";
            else if (i + 1 < argc) a[key] = argv[++i];
            else throw std::invalid_argument("Missing value for " + key);
        }
        if (a.contains("--cost")) return cost();
        if (a.contains("--accuracy")) return accuracy(a["--accuracy"], a.contains("--images") ? std::stoul(a["--images"]) : 10000,
                                                      a.contains("--bench") ? std::stoul(a["--bench"]) : 16);
        if (a.contains("--numerics")) return numerics(a.contains("--trials") ? std::stoul(a["--trials"]) : 2000);
        if (a.contains("--program")) return program(a["--program"], a.contains("--core") ? a["--core"] : "soft",
                                                        SaveFile::fromOptions(a["--save"], a["--save-every"]).get());
        throw std::invalid_argument("Usage: circuitsim measure float --cost | --accuracy MNIST_DIR [--images N] [--bench K] | --numerics [--trials N] | "
                                    "--program NAME --core soft|hard [--save FILE [--save-every SECONDS]]");
    } catch (const SaveFile::Stopped&) {
        return SaveFile::STOPPED;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
