// Part III, D1: the speed step, measured on a warp's FMA lanes (prototype).
//
// Today's compact FloatFmaPipelined runs its compiled gate list on every
// input change. FmaLanesHostPrototype computes on host values instead, once
// per rising clock edge, with Part II's float reference
// (fp::fusedMultiplyAdd, the owner of the rule), and publishes on the delay
// table proven on the unit's gates. One part holds one lane or a whole warp
// of lanes that share one instruction (RM, NEG_PRODUCT, NEG_ADDEND,
// VALID_IN). It is a measuring prototype, not a catalog form.
//
// Equal to the gates, cycle by cycle, for known inputs: a result appears
// `latency` edges after its operands; after reset the gates' registers
// hold 0 and the outputs during the fill are what the rest of the datapath
// makes of those zeros (constants, taken once from the gate list). An
// unknown input makes that lane's result wholly unknown, so the prototype
// may show X where the gates still know some bits, never the reverse (the
// rule of the compact systolic array, § 6.3).
//
//   gpu_lanes_probe MODE [--unit fma|tensor2|tensor4] [--lanes N] [--cycles N]
//                   [--compare MODE] [--fp16] [--no-delays]
//
// MODE: gate (N structural FMAs), gatelist (N of today's compact FMAs),
// host (N one-lane prototypes), warp (one N-lane prototype). With --unit
// tensor2/tensor4 the part is a TensorCore<N,N,N>: gate, gatelist (the
// catalog's compact build) or host (TensorCoreHostPrototype).
// --compare builds a second form beside the first, drives both alike and
// requires every output equal after every cycle. --no-delays (diagnosis
// only) publishes the prototype on the engine's single delay, to separate
// the delay table's cost from the rest. Prints one JSON object.
// Run one probe at a time under a memory cap: a gate lane is about 120 MB.
#include "analysis/CircuitTimingAnalyzer.hpp"
#include "components/BasicComponent.hpp"
#include "components/ComponentBuilder.tpp"
#include "components/IOComponent.hpp"
#include "components/StructuralNetBuilder.hpp"
#include "components/selection/BuildContext.hpp"
#include "components/selection/BuildManifest.hpp"
#include "components/selection/BuiltinComponentCatalog.hpp"
#include "components/selection/StandardProfiles.hpp"
#include "fp/FloatReference.hpp"
#include "modules/float/FloatUnits.hpp"
#include "modules/memory/DigitalMemory.hpp"
#include "simulator/SimulationTest.hpp"
#include "simulator/Simulator.hpp"
#include "tests/AcceleratorTests.hpp"
#include "tests/TestHelpers.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <fstream>
#include <iostream>
#include <map>
#include <random>
#include <string>

namespace {
namespace fp = circuit::fp;
using circuit::memory_device::Bits;
constexpr auto L = LogicValue::LOW, H = LogicValue::HIGH, X = LogicValue::UNKNOWN;

bool laneInput(const std::string& p) { return p == "A" || p == "B" || p == "C"; }
bool laneOutput(const std::string& p) { return p == "Y" || p == "FLAGS"; }
// Lane i's pin: the unit's own name for one lane, NAME_i for a warp.
std::string lanePin(const std::string& p, size_t lane, size_t lanes) {
    return lanes == 1 ? p : p + "_" + std::to_string(lane);
}
void lanePins(IOComponent* p, fp::Format f, size_t lanes) {
    p->addPin("CLK", PinType::INPUT);
    p->addPin("RST", PinType::INPUT);
    for (size_t i = 0; i < lanes; ++i)
        for (auto n : {"A", "B", "C"}) p->addPinDynamic(lanePin(n, i, lanes), PinType::INPUT, f.width());
    p->addPin("NEG_PRODUCT", PinType::INPUT);
    p->addPin("NEG_ADDEND", PinType::INPUT);
    p->addPin<3>("RM", PinType::INPUT);
    p->addPin("VALID_IN", PinType::INPUT);
    for (size_t i = 0; i < lanes; ++i) {
        p->addPinDynamic(lanePin("Y", i, lanes), PinType::OUTPUT, f.width());
        p->addPin<5>(lanePin("FLAGS", i, lanes), PinType::OUTPUT);
    }
    p->addPin("VALID_OUT", PinType::OUTPUT);
}

// What the gate list gives, taken once per format: the delay table and the
// outputs during the fill after reset.
struct Reference {
    size_t latency = 0;
    circuit::PartDelays delays;
    std::vector<Bits> fill_y, fill_flags;   // index: register position the zeros started in
};
const Reference& reference(fp::Format f) {
    static std::map<size_t, Reference> cache;
    if (auto it = cache.find(f.width()); it != cache.end()) return it->second;
    Reference r;
    r.latency = f.width() == 16 ? 6 : 4;
    circuit::accelerator::test::Rig rig(circuit::families::floatFmaPipelined(f), true);
    const auto part = std::dynamic_pointer_cast<BasicComponent>(rig.root);
    if (!part || !part->getDelays()) throw std::runtime_error("the compact FMA has no delay table");
    r.delays = *part->getDelays();
    r.fill_y.resize(r.latency);
    r.fill_flags.resize(r.latency);
    // The Rig's reset edge leaves every register 0: the output register's
    // zeros are on Y now; after edge j those of position latency − 1 − j.
    for (size_t j = 0; j < r.latency; ++j) {
        if (j) rig.cycle();
        r.fill_y[r.latency - 1 - j] = rig.root->getOutputPinDynamic("Y")->getValueAsVector();
        r.fill_flags[r.latency - 1 - j] = rig.root->getOutputPinDynamic("FLAGS")->getValueAsVector();
    }
    return cache.emplace(f.width(), std::move(r)).first->second;
}
// The unit's table for N lanes: a lane pin's entries once per lane.
circuit::PartDelays laneDelays(const circuit::PartDelays& one, size_t lanes) {
    using circuit::PartDelays;
    PartDelays d = one;
    d.twin = nullptr;
    d.evidence = one.evidence + " (per lane, FmaLanesHostPrototype)";
    if (lanes == 1) return d;
    const auto names = [&](const std::string& p) {
        std::vector<std::string> out;
        if (laneInput(p) || laneOutput(p)) for (size_t i = 0; i < lanes; ++i) out.push_back(lanePin(p, i, lanes));
        else out.push_back(p);
        return out;
    };
    const auto arcs = [&](const std::vector<PartDelays::Arc>& in) {
        std::vector<PartDelays::Arc> out;
        for (const auto& a : in) {
            const bool both = (laneInput(a.input) || laneOutput(a.input)) && laneOutput(a.output);
            if (both) for (size_t i = 0; i < lanes; ++i) out.push_back({lanePin(a.input, i, lanes), lanePin(a.output, i, lanes), a.delay});
            else for (const auto& i : names(a.input)) for (const auto& o : names(a.output)) out.push_back({i, o, a.delay});
        }
        return out;
    };
    d.arcs = arcs(one.arcs);
    for (auto& [value, list] : d.arcs_by_control) list = arcs(one.arcs_by_control.at(value));
    d.launches.clear();
    for (const auto& [p, range] : one.launches) for (const auto& n : names(p)) d.launches[n] = range;
    d.setup.clear();
    for (const auto& [p, t] : one.setup) for (const auto& n : names(p)) d.setup[n] = t;
    return d;
}

uint64_t value(const Bits& bits, bool& known) {
    uint64_t v = 0;
    for (size_t i = 0; i < bits.size(); ++i) {
        if (bits[i] == H) v |= uint64_t{1} << i;
        else if (bits[i] != L) known = false;
    }
    return v;
}
Bits bitsOf(uint64_t v, size_t width) {
    Bits b(width);
    for (size_t i = 0; i < width; ++i) b[i] = (v >> i) & 1 ? H : L;
    return b;
}
bool binaryValue(LogicValue v) { return v == L || v == H; }

class FmaLanesHostPrototype final : public circuit::memory_device::Primitive {
public:
    FmaLanesHostPrototype(std::string name, fp::Format f, size_t lanes)
        : Primitive(std::move(name), "FmaLanesHostPrototype<" + std::to_string(lanes) + ">",
                    [f, lanes](IOComponent* p) { lanePins(p, f, lanes); }),
          format_(f), lanes_(lanes), ref_(reference(f)), slots_(ref_.latency, Slot(lanes)) {}
    // After the pins exist, as the gate-list part does.
    // --no-delays (diagnosis only): the engine's single delay instead.
    static inline bool no_delays = false;
    void attachDelays() { if (!no_delays) setDelays(laneDelays(ref_.delays, lanes_)); }
    void evaluate(SimulationTime time, Simulator& sim) override {
        if (pins_.empty()) cachePins();
        const auto rst = rst_->getValue(), clk = clk_->getValue();
        const bool edge = previous_clock_ == L && clk == H;
        previous_clock_ = clk;
        if (rst == H) {
            for (size_t p = 0; p < slots_.size(); ++p) slots_[p].reset(p);
        } else if (rst != L) {
            for (auto& s : slots_) s.unknown();
        } else if (edge) {
            // The output slot leaves; every slot moves one register on.
            std::rotate(slots_.rbegin(), slots_.rbegin() + 1, slots_.rend());
            capture(slots_.front());
        } else if (published_once_) {
            return;   // between edges nothing inside changes
        }
        publishOutput(sim, time);
        published_once_ = true;
    }

private:
    enum class Kind : uint8_t { Unknown, Reset, Value };
    struct Lane { Kind kind = Kind::Unknown; uint8_t born = 0; uint64_t y = 0; uint8_t flags = 0; };
    struct Slot {
        explicit Slot(size_t lanes) : lanes(lanes) {}
        LogicValue valid = X;
        std::vector<Lane> lanes;
        void reset(size_t position) {
            valid = L;
            for (auto& l : lanes) l = {Kind::Reset, uint8_t(position), 0, 0};
        }
        void unknown() {
            valid = X;
            for (auto& l : lanes) l.kind = Kind::Unknown;
        }
    };
    void cachePins() {
        clk_ = getInputPinDynamic("CLK");
        rst_ = getInputPinDynamic("RST");
        rm_ = getInputPinDynamic("RM");
        np_ = getInputPinDynamic("NEG_PRODUCT");
        na_ = getInputPinDynamic("NEG_ADDEND");
        valid_ = getInputPinDynamic("VALID_IN");
        for (size_t i = 0; i < lanes_; ++i) {
            pins_.push_back({getInputPinDynamic(lanePin("A", i, lanes_)), getInputPinDynamic(lanePin("B", i, lanes_)),
                             getInputPinDynamic(lanePin("C", i, lanes_))});
            y_names_.push_back(lanePin("Y", i, lanes_));
            flag_names_.push_back(lanePin("FLAGS", i, lanes_));
        }
    }
    void capture(Slot& s) {
        bool shared_known = true;
        const unsigned rm = unsigned(value(rm_->getValueAsVector(), shared_known));
        const auto np = np_->getValue(), na = na_->getValue();
        shared_known = shared_known && binaryValue(np) && binaryValue(na);
        const auto valid = valid_->getValue();
        s.valid = binaryValue(valid) ? valid : X;
        const auto mode = rm <= 4 ? fp::Rounding(rm) : fp::Rounding::TowardZero;   // 5–7 round toward zero
        for (size_t i = 0; i < lanes_; ++i) {
            bool known = shared_known;
            const uint64_t a = value(pins_[i][0]->getValueAsVector(), known), b = value(pins_[i][1]->getValueAsVector(), known),
                           c = value(pins_[i][2]->getValueAsVector(), known);
            auto& lane = s.lanes[i];
            if (!known) { lane.kind = Kind::Unknown; continue; }
            const auto r = fp::fusedMultiplyAdd(format_, a, b, c, mode, np == H, na == H);
            lane = {Kind::Value, 0, r.bits, r.flags};
        }
    }
    void publishOutput(Simulator& sim, SimulationTime time) {
        const auto& out = slots_.back();
        const size_t w = format_.width();
        for (size_t i = 0; i < lanes_; ++i) {
            const auto& lane = out.lanes[i];
            switch (lane.kind) {
            case Kind::Value:
                publish(sim, time, y_names_[i], bitsOf(lane.y, w));
                publish(sim, time, flag_names_[i], bitsOf(lane.flags, 5));
                break;
            case Kind::Reset:
                publish(sim, time, y_names_[i], ref_.fill_y[lane.born]);
                publish(sim, time, flag_names_[i], ref_.fill_flags[lane.born]);
                break;
            case Kind::Unknown:
                publish(sim, time, y_names_[i], Bits(w, X));
                publish(sim, time, flag_names_[i], Bits(5, X));
                break;
            }
        }
        publish(sim, time, "VALID_OUT", out.valid);
    }

    fp::Format format_;
    size_t lanes_;
    const Reference& ref_;
    std::vector<Slot> slots_;   // front: first register; back: the output register
    LogicValue previous_clock_ = X;
    bool published_once_ = false;
    std::shared_ptr<PinBase> clk_, rst_, rm_, np_, na_, valid_;
    std::vector<std::array<std::shared_ptr<PinBase>, 3>> pins_;
    std::vector<std::string> y_names_, flag_names_;
};

// N lanes behind the warp's pins: N catalog FMAs (gate, gatelist), N
// one-lane prototypes (host) or one N-lane prototype (warp).
class FmaLanes final : public IOComponent {
public:
    FmaLanes(std::string name, fp::Format f, size_t lanes, std::string mode)
        : IOComponent(std::move(name), [f, lanes](IOComponent* p) { lanePins(p, f, lanes); }), format_(f), lanes_(lanes),
          mode_(std::move(mode)) {}
    const char* getTypeName() const override { return "FmaLanes"; }
    void buildInternals(ComponentBuilder& b) override {
        circuit::detail::StructuralWiring w(b);
        const auto shared = {"CLK", "RST", "NEG_PRODUCT", "NEG_ADDEND", "RM", "VALID_IN"};
        if (mode_ == "warp") {
            auto part = b.addNewComponent<FmaLanesHostPrototype>("LANES", format_, lanes_);
            part->attachDelays();
            for (const auto& [n, p] : getAllInputPins()) w.connect(p, part->getInputPinDynamic(n));
            for (const auto& [n, p] : getAllOutputPins()) w.connect(part->getOutputPinDynamic(n), p);
        } else {
            for (size_t i = 0; i < lanes_; ++i) {
                const std::string name = "LANE_" + std::to_string(i);
                std::shared_ptr<IOComponent> lane;
                if (mode_ == "host") {
                    auto host = b.addNewComponent<FmaLanesHostPrototype>(name, format_, 1);
                    host->attachDelays();
                    lane = host;
                } else lane = b.add(circuit::families::floatFmaPipelined(format_), name);
                for (auto n : shared) w.connect(getInputPinDynamic(n), lane->getInputPinDynamic(n));
                for (auto n : {"A", "B", "C"}) w.connect(getInputPinDynamic(lanePin(n, i, lanes_)), lane->getInputPinDynamic(n));
                for (auto n : {"Y", "FLAGS"}) w.connect(lane->getOutputPinDynamic(n), getOutputPinDynamic(lanePin(n, i, lanes_)));
                if (i == 0) w.connect(lane->getOutputPinDynamic("VALID_OUT"), getOutputPinDynamic("VALID_OUT"));
            }
        }
        w.finish();
    }

private:
    fp::Format format_;
    size_t lanes_;
    std::string mode_;
};

// The tensor core on host values (prototype): the same pins as the catalog's
// TensorCore<N,N,N>; at each rising edge every D_i_j of the step taken
// then is fp::voltaDotProduct(A row i, B column j, C_i_j), and a queue of
// three slots stands for the gates' operand, dot-product and D registers.
// The delay table is derived by the timing analysis from the compact
// structure (registers and two-stage dot-product units with proven tables);
// the fill after reset is taken once from that structure.
struct TensorReference {
    circuit::PartDelays delays;
    std::vector<std::vector<Bits>> fill;   // [register position][element i*n+j]
};
const TensorReference& tensorReference(size_t n) {
    static std::map<size_t, TensorReference> cache;
    if (auto it = cache.find(n); it != cache.end()) return it->second;
    TensorReference r;
    circuit::accelerator::test::Rig rig(circuit::families::tensorCore(n), true);
    circuit::analysis::SettlingOptions options;
    options.fixed_inputs["RST"] = 0;
    std::vector<std::string> diagnostics;
    r.delays = circuit::analysis::CircuitTimingAnalyzer::delays(rig.root, options, "", &diagnostics);
    if (r.delays.empty())
        throw std::runtime_error("tensor core delays: " + (diagnostics.empty() ? std::string("none") : diagnostics.front()));
    r.delays.twin = nullptr;
    r.delays.evidence = "derived by the timing analysis from the compact TensorCore structure (TensorCoreHostPrototype)";
    r.fill.assign(3, {});
    for (size_t step = 0; step < 3; ++step) {
        if (step) rig.cycle();
        for (size_t i = 0; i < n; ++i)
            for (size_t j = 0; j < n; ++j)
                r.fill[2 - step].push_back(rig.root->getOutputPinDynamic("D_" + std::to_string(i) + "_" + std::to_string(j))->getValueAsVector());
    }
    return cache.emplace(n, std::move(r)).first->second;
}

class TensorCoreHostPrototype final : public circuit::memory_device::Primitive {
public:
    TensorCoreHostPrototype(std::string name, size_t n)
        : Primitive(std::move(name), "TensorCoreHostPrototype<" + std::to_string(n) + ">",
                    circuit::families::tensorCore(n).pinInitializer()),
          n_(n), ref_(tensorReference(n)), slots_(3, Slot(n * n)) {}
    void attachDelays() { setDelays(ref_.delays); }
    void evaluate(SimulationTime time, Simulator& sim) override {
        if (!clk_) cachePins();
        const auto rst = rst_->getValue(), clk = clk_->getValue();
        const bool edge = previous_clock_ == L && clk == H;
        previous_clock_ = clk;
        if (rst == H) {
            for (size_t p = 0; p < slots_.size(); ++p) slots_[p].reset(p);
        } else if (rst != L) {
            for (auto& s : slots_) s.unknown();
        } else if (edge) {
            std::rotate(slots_.rbegin(), slots_.rbegin() + 1, slots_.rend());
            capture(slots_.front());
        } else if (published_once_) {
            return;
        }
        const auto& out = slots_.back();
        for (size_t e = 0; e < n_ * n_; ++e) {
            const auto& d = out.elements[e];
            publish(sim, time, d_names_[e], d.kind == Kind::Value ? bitsOf(d.bits, 32)
                                            : d.kind == Kind::Reset ? ref_.fill[d.born][e] : Bits(32, X));
        }
        publish(sim, time, "VALID_OUT", out.valid);
        published_once_ = true;
    }

private:
    enum class Kind : uint8_t { Unknown, Reset, Value };
    struct Element { Kind kind = Kind::Unknown; uint8_t born = 0; uint32_t bits = 0; };
    struct Slot {
        explicit Slot(size_t count) : elements(count) {}
        LogicValue valid = X;
        std::vector<Element> elements;
        void reset(size_t position) { valid = L; for (auto& e : elements) e = {Kind::Reset, uint8_t(position), 0}; }
        void unknown() { valid = X; for (auto& e : elements) e.kind = Kind::Unknown; }
    };
    void cachePins() {
        clk_ = getInputPinDynamic("CLK");
        rst_ = getInputPinDynamic("RST");
        valid_ = getInputPinDynamic("VALID_IN");
        for (size_t i = 0; i < n_; ++i) rows_.push_back(getInputPinDynamic("A_ROW_" + std::to_string(i)));
        for (size_t j = 0; j < n_; ++j) cols_.push_back(getInputPinDynamic("B_COL_" + std::to_string(j)));
        for (size_t i = 0; i < n_; ++i)
            for (size_t j = 0; j < n_; ++j) {
                const std::string ij = std::to_string(i) + "_" + std::to_string(j);
                c_.push_back(getInputPinDynamic("C_" + ij));
                d_names_.push_back("D_" + ij);
            }
    }
    // A row or column: K FP16 values, value r in bits 16r..16r+15.
    bool halves(const std::shared_ptr<PinBase>& pin, std::vector<uint16_t>& out) const {
        bool known = true;
        const uint64_t v = value(pin->getValueAsVector(), known);
        for (size_t r = 0; r < n_; ++r) out[r] = uint16_t(v >> (16 * r));
        return known;
    }
    void capture(Slot& s) {
        const auto valid = valid_->getValue();
        s.valid = binaryValue(valid) ? valid : X;
        std::vector<std::vector<uint16_t>> a(n_, std::vector<uint16_t>(n_)), b(n_, std::vector<uint16_t>(n_));
        std::vector<char> row_known(n_), col_known(n_);
        for (size_t i = 0; i < n_; ++i) row_known[i] = halves(rows_[i], a[i]);
        for (size_t j = 0; j < n_; ++j) col_known[j] = halves(cols_[j], b[j]);
        for (size_t i = 0; i < n_; ++i)
            for (size_t j = 0; j < n_; ++j) {
                bool known = row_known[i] && col_known[j];
                const uint32_t c = uint32_t(value(c_[i * n_ + j]->getValueAsVector(), known));
                auto& e = s.elements[i * n_ + j];
                e = known ? Element{Kind::Value, 0, uint32_t(fp::voltaDotProduct(a[i].data(), b[j].data(), n_, c))} : Element{};
            }
    }

    size_t n_;
    const TensorReference& ref_;
    std::vector<Slot> slots_;
    LogicValue previous_clock_ = X;
    bool published_once_ = false;
    std::shared_ptr<PinBase> clk_, rst_, valid_;
    std::vector<std::shared_ptr<PinBase>> rows_, cols_, c_;
    std::vector<std::string> d_names_;
};

double rssMegabytes() {
    std::ifstream status("/proc/self/status");
    for (std::string line; std::getline(status, line);)
        if (line.rfind("VmRSS:", 0) == 0) return std::stod(line.substr(6)) / 1024.0;
    return 0;
}
size_t countParts(const std::shared_ptr<Component>& c) {
    size_t n = 1;
    for (const auto& child : c->getChildren()) n += countParts(child);
    return n;
}

// The accelerator tests' rig around a root built here: every input on a
// wire, a 1000-tick step per input change, a three-step clock, one reset edge.
struct Harness {
    std::shared_ptr<IOComponent> root;
    Simulator sim;
    std::map<std::string, std::shared_ptr<WireBase>> inputs;
    SimulationTime now = 0;
    // FMA lanes (unit 0) or a TensorCore<unit> (gate: structural; gatelist:
    // the catalog's compact build; host: the prototype).
    Harness(fp::Format f, size_t lanes, const std::string& mode, size_t unit = 0) {
        using namespace circuit;
        const auto profile = std::make_shared<const BuildProfile>(
            mode == "gate" ? strictAllStructural() : accelerator::test::compactProfile());
        if (unit && mode == "host") {
            auto part = Component::create<TensorCoreHostPrototype>("DUT", unit);
            part->attachDelays();
            root = part;
        } else if (unit) {
            root = std::dynamic_pointer_cast<IOComponent>(
                builtinComponentCatalog().createRoot(families::tensorCore(unit).request("DUT"), *profile).root);
        } else {
            auto scope = BuildContext::rootScope(builtinComponentCatalog(), profile,
                                                 std::make_shared<BuildManifest>(profile->name(), profile->fingerprint()));
            root = Component::createWithContext<FmaLanes>(scope, "DUT", f, lanes, mode);
        }
        ComponentBuilder b(root);
        for (auto& [n, p] : root->getAllInputPins()) inputs[n] = b.addNewWireDynamic("IN_" + n, p->getWidth(), nullptr, {p});
        for (auto& [n, p] : root->getAllOutputPins()) b.addNewWireDynamic("OUT_" + n, p->getWidth(), p, {});
        sim.setHistoryRecordingEnabled(false);
        SimulationTest::scheduleInitialEventsForTree(root, sim);
        for (auto& [n, p] : inputs) sim.scheduleEvent(makeTestWireUpdate(0, p, TestValue(uint64_t(n == "RST"))));
        sim.advanceAndRecord(now = 1000);
        cycle();
        drive({{"RST", 0}});
    }
    void drive(const std::map<std::string, uint64_t>& values) {
        for (auto& [n, x] : values) sim.scheduleEvent(makeTestWireUpdate(now + 1, inputs.at(n), TestValue(x)));
        sim.advanceAndRecord(now += 1000);
    }
    void cycle() { drive({{"CLK", 0}}); drive({{"CLK", 1}}); drive({{"CLK", 0}}); }
};
}  // namespace

int main(int argc, char** argv) {
    using clock = std::chrono::steady_clock;
    try {
        if (argc < 2) throw std::invalid_argument("Usage: gpu_lanes_probe gate|gatelist|host|warp [--lanes N] [--cycles N] [--compare MODE] [--fp16]");
        const std::string mode = argv[1];
        size_t lanes = 1, cycles = 200, unit = 0;
        std::string compare;
        fp::Format format = fp::FP32;
        for (int i = 2; i < argc; ++i) {
            const std::string key = argv[i];
            if (key == "--lanes" && i + 1 < argc) lanes = std::stoul(argv[++i]);
            else if (key == "--cycles" && i + 1 < argc) cycles = std::stoul(argv[++i]);
            else if (key == "--compare" && i + 1 < argc) compare = argv[++i];
            else if (key == "--fp16") format = fp::FP16;
            else if (key == "--no-delays") FmaLanesHostPrototype::no_delays = true;
            else if (key == "--unit" && i + 1 < argc) {
                const std::string u = argv[++i];
                unit = u == "tensor2" ? 2 : u == "tensor4" ? 4 : u == "fma" ? 0 : throw std::invalid_argument("--unit fma, tensor2 or tensor4");
            }
            else throw std::invalid_argument("unknown argument " + key);
        }
        for (const auto& m : {mode, compare})
            if (!m.empty() && m != "gate" && m != "gatelist" && m != "host" && m != "warp")
                throw std::invalid_argument("mode is gate, gatelist, host or warp");
        if ((mode == "gate" || compare == "gate") && lanes > 4)
            throw std::invalid_argument("at most 4 gate-level lanes (about 120 MB each)");
        if (unit && (mode == "warp" || compare == "warp")) throw std::invalid_argument("a tensor core has no warp mode");
        if (unit == 4 && (mode == "gate" || compare == "gate"))
            throw std::invalid_argument("TensorCore<4,4,4> at gates does not fit this host's memory; compare with gatelist");
        if (unit) lanes = 1;
        const double rss_start = rssMegabytes();
        const auto t0 = clock::now();
        Harness dut(format, lanes, mode, unit);
        const double build_s = std::chrono::duration<double>(clock::now() - t0).count();
        const double rss_built = rssMegabytes();
        std::unique_ptr<Harness> other = compare.empty() ? nullptr : std::make_unique<Harness>(format, lanes, compare, unit);

        std::vector<std::string> data;
        for (const auto& [name, wire] : dut.inputs)
            if (name != "CLK" && name != "RST") data.push_back(name);
        std::mt19937_64 rng(1);
        // A quarter of the operands are special: zeros, infinities, NaNs
        // (quiet and signalling), subnormals and the normal range's edges.
        const auto specialsOf = [](fp::Format f) {
            const uint64_t E = f.exponent_bits, F = f.fraction_bits, sign = uint64_t{1} << (E + F);
            const uint64_t inf = ((uint64_t{1} << E) - 1) << F, one = uint64_t((1u << (E - 1)) - 1) << F;
            std::vector<uint64_t> specials{0, inf, inf | (uint64_t{1} << (F - 1)), inf | 1, 1, (uint64_t{1} << F) - 1,
                                           uint64_t{1} << F, inf - 1, one, one | 1};
            for (size_t i = 0, n = specials.size(); i < n; ++i) specials.push_back(specials[i] | sign);
            return specials;
        };
        const auto fp16_specials = specialsOf(fp::FP16), fp32_specials = specialsOf(fp::FP32), specials = specialsOf(format);
        const auto pick = [&](const std::vector<uint64_t>& from, uint64_t mask) {
            const uint64_t r = rng();
            return r % 4 == 0 ? from[(r >> 8) % from.size()] : rng() & mask;
        };
        const auto operand = [&](const std::string& name) -> uint64_t {
            if (name.starts_with("A_ROW_") || name.starts_with("B_COL_")) {   // K FP16 values
                uint64_t v = 0;
                for (size_t r = 0; r < unit; ++r) v |= pick(fp16_specials, 0xffff) << (16 * r);
                return v;
            }
            if (name.starts_with("C_")) return pick(fp32_specials, 0xffffffffu);
            return pick(specials, ~uint64_t{0});
        };
        size_t compared = 0, valid_results = 0;
        double other_s = 0;
        BasicComponent::resetSetupViolations();
        auto step = [&] {
            std::map<std::string, uint64_t> values;
            for (const auto& name : data) values[name] = name[0] == 'A' || name[0] == 'B' || name[0] == 'C' ? operand(name) : rng();
            values["VALID_IN"] = (values["VALID_IN"] % 4) != 0;
            dut.drive(values);
            dut.cycle();
            if (dut.root->getOutputPin("VALID_OUT")->getValue() == LogicValue::HIGH) ++valid_results;
            if (!other) return;
            const auto g0 = clock::now();
            other->drive(values);
            other->cycle();
            other_s += std::chrono::duration<double>(clock::now() - g0).count();
            for (const auto& [name, pin] : dut.root->getAllOutputPins())
                if (pin->getValueAsVector() != other->root->getOutputPinDynamic(name)->getValueAsVector())
                    throw std::runtime_error(mode + " differs from " + compare + " at " + name + " after cycle " + std::to_string(compared));
            ++compared;
        };
        for (int i = 0; i < 5; ++i) step();   // past reset and the first fill
        dut.sim.resetPerformanceCounters();
        const auto t1 = clock::now();
        other_s = 0;
        for (size_t i = 0; i < cycles; ++i) step();
        const double run_s = std::chrono::duration<double>(clock::now() - t1).count() - other_s;
        const auto& c = dut.sim.getPerformanceCounters();
        std::cout << "{\"mode\": \"" << mode << "\", \"format\": \"" << (format.width() == 16 ? "fp16" : "fp32")
                  << "\", \"unit\": \"" << (unit ? "tensor" + std::to_string(unit) : std::string("fma")) << "\", \"lanes\": " << lanes << ", \"parts\": " << countParts(dut.root) << ", \"build_s\": " << build_s
                  << ", \"rss_start_mb\": " << rss_start << ", \"rss_built_mb\": " << rss_built << ", \"cycles\": " << cycles
                  << ", \"run_s\": " << run_s << ", \"us_per_cycle\": " << 1e6 * run_s / double(cycles)
                  << ", \"cycles_per_s\": " << double(cycles) / run_s
                  << ", \"lane_cycles_per_s\": " << double(cycles * lanes) / run_s
                  << ", \"events_per_cycle\": " << double(c.processed_events) / double(cycles)
                  << ", \"evaluations_per_cycle\": " << double(c.processed_component_evaluations) / double(cycles)
                  << ", \"us_per_event\": " << (c.processed_events ? 1e6 * run_s / double(c.processed_events) : 0.0)
                  << ", \"valid_results\": " << valid_results << ", \"setup_violations\": " << BasicComponent::setupViolations()
                  << ", \"delay_table\": " << (FmaLanesHostPrototype::no_delays ? "false" : "true") << ", \"compared_with\": \"" << compare << "\", \"compared_cycles\": " << compared
                  << ", \"rss_end_mb\": " << rssMegabytes() << "}\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "gpu_lanes_probe: " << e.what() << "\n";
        return 1;
    }
}
