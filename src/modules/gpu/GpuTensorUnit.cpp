// The tensor unit (Part III stage 11; the stage 11 record): one HMMA step
// of a 32-thread warp on Part II's 4 x 4 x 4 tensor core (tensor.core.4).
//
// HMMA.Tq's results are C/D register q: rows 4(q/2) .. 4(q/2) + 3 and
// columns 8(q%2) .. 8(q%2) + 7, thread t holding (t/8, t%8) of them. Pass p
// (0, 1) gives the tensor core the tile's columns 4p .. 4p + 3:
//   A_ROW_i: row 4(q/2) + i, held by threads 2I and 2I + 1 (I the row);
//   B_COL_j: column J = 8(q%2) + 4p + j, its k-th value the half J%2 of
//            thread 8k + J/2;
//   C_i_j:   thread 8i + 4p + j, which also receives D_i_j.
//   in:  CLK, RST, START, TAKE, TILE[3], A_t, B_t, C_t [32] (t < 32)
//   out: D_t [32] (t < 32), DONE, BUSY
#include "modules/gpu/GpuTensorUnit.hpp"

#include "GpuCoreParts.hpp"
#include "modules/float/FloatUnits.hpp"

namespace circuit::gpu_hw {

using namespace circuit::floating::detail;
using namespace circuit::gpu_hw::core_parts;

namespace {
constexpr size_t THREADS = 32;
std::string num(size_t k) { return std::to_string(k); }
} // namespace

void tensorUnitPins(IOComponent* p) {
    for (auto n : {"CLK", "RST", "START", "TAKE"}) p->addPin(n, PinType::INPUT);
    wordPins(p, "TILE", PinType::INPUT, 3);
    for (size_t t = 0; t < THREADS; ++t)
        for (auto n : {"A_", "B_", "C_"}) wordPins(p, n + num(t), PinType::INPUT, 32);
    for (size_t t = 0; t < THREADS; ++t) wordPins(p, "D_" + num(t), PinType::OUTPUT, 32);
    p->addPin("DONE", PinType::OUTPUT);
    p->addPin("BUSY", PinType::OUTPUT);
}

GpuTensorUnit::GpuTensorUnit(std::string name) : IOComponent(std::move(name), tensorUnitPins) {}

void GpuTensorUnit::buildInternals(ComponentBuilder& b) {
    Logic l(b);
    constantsFirst(l);
    const P clk = readWord(l, *this, "CLK", 1)[0], rst = readWord(l, *this, "RST", 1)[0];
    const P start = readWord(l, *this, "START", 1)[0], take = readWord(l, *this, "TAKE", 1)[0];
    const auto tile = readWord(l, *this, "TILE", 3);
    std::vector<V> a, bw, c;
    for (size_t t = 0; t < THREADS; ++t) {
        a.push_back(readWord(l, *this, "A_" + num(t), 32));
        bw.push_back(readWord(l, *this, "B_" + num(t), 32));
        c.push_back(readWord(l, *this, "C_" + num(t), 32));
    }
    // FEED: 0 idle, 1 giving pass 0, 2 giving pass 1, 3 waiting for the results.
    auto feed = stateReg(l, "FEED", 2, clk, rst);
    auto outPass = stateReg(l, "OUT_PASS", 1, clk, rst);
    auto done = stateReg(l, "DONE", 1, clk, rst);

    // ---- GATHER: the tensor core's operands for this pass ----
    Signals gatherIn{{"TILE", tile}, {"FEED", feed.q}};
    for (size_t t = 0; t < THREADS; ++t) {
        gatherIn.push_back({"A_" + num(t), a[t]});
        gatherIn.push_back({"B_" + num(t), bw[t]});
        gatherIn.push_back({"C_" + num(t), c[t]});
    }
    Widths gatherOut{{"VALID", 1}};
    for (size_t i = 0; i < 4; ++i) gatherOut.push_back({"A_ROW_" + num(i), 64});
    for (size_t j = 0; j < 4; ++j) gatherOut.push_back({"B_COL_" + num(j), 64});
    for (size_t i = 0; i < 4; ++i)
        for (size_t j = 0; j < 4; ++j) gatherOut.push_back({"C_" + num(i) + "_" + num(j), 32});
    const auto gather = step(b, l, "GATHER", "GpuTensorGather", gatherIn, gatherOut,
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            const auto& q = in.at("TILE");
            const auto& fd = in.at("FEED");
            const P pass = matches(g, fd, 2);
            const P valid = g.lor({matches(g, fd, 1), pass});
            auto word = [&](const char* n, size_t t) -> const V& { return in.at(n + num(t)); };
            Signals out{{"VALID", {valid}}};
            // A_ROW_i: the row block q/2 (four choices).
            for (size_t i = 0; i < 4; ++i) {
                std::vector<V> options;
                for (size_t rb = 0; rb < 4; ++rb) {
                    const size_t I = 4 * rb + i;
                    options.push_back(concat(word("A_", 2 * I), word("A_", 2 * I + 1)));
                }
                out.push_back({"A_ROW_" + num(i), select(g, options, slice(q, 1, 2))});
            }
            // B_COL_j: the column half q%2 and the pass (four choices, index pass * 2 + q%2).
            for (size_t j = 0; j < 4; ++j) {
                std::vector<V> options;
                for (size_t p = 0; p < 2; ++p)
                    for (size_t ch = 0; ch < 2; ++ch) {
                        const size_t J = 8 * ch + 4 * p + j;
                        V col;
                        for (size_t k = 0; k < 4; ++k) {
                            const auto half = slice(word("B_", 8 * k + J / 2), 16 * (J % 2), 16);
                            col.insert(col.end(), half.begin(), half.end());
                        }
                        options.push_back(col); // index 2p + ch
                    }
                out.push_back({"B_COL_" + num(j), select(g, options, V{q[0], pass})});
            }
            // C_i_j: thread 8i + 4p + j.
            for (size_t i = 0; i < 4; ++i)
                for (size_t j = 0; j < 4; ++j)
                    out.push_back({"C_" + num(i) + "_" + num(j), choose(g, pass, word("C_", 8 * i + j), word("C_", 8 * i + 4 + j))});
            return out;
        });

    // ---- the tensor core of Part II ----
    auto core = part(b, families::tensorCore(4), "TENSOR_CORE");
    l.wire(clk, core->getInputPin("CLK"));
    l.wire(rst, core->getInputPin("RST"));
    wireWord(l, gather.at("VALID"), core, "VALID_IN");
    for (size_t i = 0; i < 4; ++i) wireWord(l, gather.at("A_ROW_" + num(i)), core, "A_ROW_" + num(i));
    for (size_t j = 0; j < 4; ++j) wireWord(l, gather.at("B_COL_" + num(j)), core, "B_COL_" + num(j));
    for (size_t i = 0; i < 4; ++i)
        for (size_t j = 0; j < 4; ++j) wireWord(l, gather.at("C_" + num(i) + "_" + num(j)), core, "C_" + num(i) + "_" + num(j));
    const P validOut = partWord(l, core, "VALID_OUT", 1)[0];

    // ---- CONTROL: feeding, collecting, the handshake ----
    const auto ctl = step(b, l, "CONTROL", "GpuTensorControl",
        {{"START", {start}}, {"TAKE", {take}}, {"FEED", feed.q}, {"OUT_PASS", outPass.q}, {"DONE", done.q}, {"VALID_OUT", {validOut}}},
        {{"FEED_NEXT", 2}, {"OUT_PASS_NEXT", 1}, {"DONE_NEXT", 1}, {"CAPTURE_0", 1}, {"CAPTURE_1", 1}, {"BUSY", 1}},
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            auto f = [&](const char* n) { return in.at(n)[0]; };
            const auto& fd = in.at("FEED");
            const P idle = matches(g, fd, 0);
            const P begin = g.land({idle, f("START")});
            const P vout = f("VALID_OUT"), second = f("OUT_PASS");
            const P finish = g.land({vout, second});
            // 0 -> 1 on START, 1 -> 2 -> 3, 3 -> 0 when the second pass comes out.
            const auto one = constantBits(g, 1, 2), two = constantBits(g, 2, 2), three = constantBits(g, 3, 2), zero = constantBits(g, 0, 2);
            const P feeding0 = matches(g, fd, 1), feeding1 = matches(g, fd, 2);
            V next = choose(g, begin, fd, one);
            next = choose(g, feeding0, next, two);
            next = choose(g, feeding1, next, three);
            next = choose(g, finish, next, zero);
            const P outNext = g.lx({second, vout}); // the pass coming out next
            const P kept = g.land({f("DONE"), g.inv(f("TAKE"))});
            const P busy = g.lor({g.inv(idle), f("DONE")});
            return {{"FEED_NEXT", next}, {"OUT_PASS_NEXT", {outNext}}, {"DONE_NEXT", {g.lor({finish, kept})}},
                    {"CAPTURE_0", {g.land({vout, g.inv(second)})}}, {"CAPTURE_1", {finish}}, {"BUSY", {busy}}};
        });
    setD(l, feed, ctl.at("FEED_NEXT"));
    setD(l, outPass, ctl.at("OUT_PASS_NEXT"));
    setD(l, done, ctl.at("DONE_NEXT"));

    // ---- the results, held until TAKE ----
    for (size_t t = 0; t < THREADS; ++t) {
        const size_t i = t / 8, p = (t % 8) / 4, j = t % 4;
        auto d = heldReg(b, l, "D_" + num(t), 32, clk, rst);
        setEnable(l, d, ctl.at("CAPTURE_" + num(p))[0]);
        setD(l, d, partWord(l, core, "D_" + num(i) + "_" + num(j), 32));
        driveWord(l, d.q, *this, "D_" + num(t));
    }
    driveWord(l, done.q, *this, "DONE");
    driveWord(l, ctl.at("BUSY"), *this, "BUSY");
    l.finish();
}

} // namespace circuit::gpu_hw

namespace circuit::families {
const ComponentFamily& gpuTensorUnit() {
    static const ComponentFamily family{"gpu.unit.tensor", "GpuTensorUnit", circuit::gpu_hw::tensorUnitPins,
        [](const std::string& n, const std::shared_ptr<BuildContext>& c) { return Component::createWithContext<circuit::gpu_hw::GpuTensorUnit>(c, n); },
        nullptr};
    return family;
}
} // namespace circuit::families
