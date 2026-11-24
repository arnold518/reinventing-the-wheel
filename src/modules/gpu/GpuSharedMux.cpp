// Joins P sub-partitions' shared ports into the shared memory's one port
// (Part III stage 11; the stage 11 record). Each sub-partition has at most
// one shared request outstanding, so each port holds one request; one moves
// on at a time, round robin, and its answer goes back to its port. Every
// output comes from a register (the register rule of § 8.5).
//
// Pins (P ports p, W threads t):
//   from port p, in: SH_REQ_VALID_p, SH_REQ_WRITE_p, SH_REQ_ATOM_p[6],
//        SH_REQ_MASK_p[W], SH_REQ_ADDR_p_t[16], SH_REQ_DATA_p_t[32]
//   to port p, out: SH_REQ_READY_p, SH_RSP_VALID_p, SH_RSP_DATA_p_t[32], SH_FAULT_p
//   to the shared memory, out: REQ_VALID, REQ_WRITE, REQ_ATOM[6], REQ_MASK[W],
//        REQ_ADDR_t[16], REQ_DATA_t[32]
//   from it, in: REQ_READY, RSP_VALID, RSP_DATA_t[32], FAULT
#include "modules/gpu/GpuSharedMux.hpp"

#include "GpuCoreParts.hpp"
#include "components/selection/FamilyRegistration.hpp"

namespace circuit::gpu_hw {

using namespace circuit::floating::detail;
using namespace circuit::gpu_hw::core_parts;

void sharedMuxPins(IOComponent* p, size_t ports, size_t threads) {
    for (auto n : {"CLK", "RST", "REQ_READY", "RSP_VALID", "FAULT"}) p->addPin(n, PinType::INPUT);
    for (size_t t = 0; t < threads; ++t) wordPins(p, "RSP_DATA_" + std::to_string(t), PinType::INPUT, 32);
    for (auto n : {"REQ_VALID", "REQ_WRITE"}) p->addPin(n, PinType::OUTPUT);
    wordPins(p, "REQ_ATOM", PinType::OUTPUT, 6);
    wordPins(p, "REQ_MASK", PinType::OUTPUT, threads);
    for (size_t t = 0; t < threads; ++t) {
        wordPins(p, "REQ_ADDR_" + std::to_string(t), PinType::OUTPUT, 16);
        wordPins(p, "REQ_DATA_" + std::to_string(t), PinType::OUTPUT, 32);
    }
    for (size_t k = 0; k < ports; ++k) {
        const std::string s = "_" + std::to_string(k);
        for (auto n : {"SH_REQ_VALID", "SH_REQ_WRITE"}) p->addPin(n + s, PinType::INPUT);
        wordPins(p, "SH_REQ_ATOM" + s, PinType::INPUT, 6);
        wordPins(p, "SH_REQ_MASK" + s, PinType::INPUT, threads);
        for (size_t t = 0; t < threads; ++t) {
            wordPins(p, "SH_REQ_ADDR" + s + "_" + std::to_string(t), PinType::INPUT, 16);
            wordPins(p, "SH_REQ_DATA" + s + "_" + std::to_string(t), PinType::INPUT, 32);
        }
        for (auto n : {"SH_REQ_READY", "SH_RSP_VALID", "SH_FAULT"}) p->addPin(n + s, PinType::OUTPUT);
        for (size_t t = 0; t < threads; ++t) wordPins(p, "SH_RSP_DATA" + s + "_" + std::to_string(t), PinType::OUTPUT, 32);
    }
}

GpuSharedMux::GpuSharedMux(std::string name, size_t ports, size_t threads)
    : IOComponent(std::move(name), [ports, threads](IOComponent* p) { sharedMuxPins(p, ports, threads); }), ports_(ports), threads_(threads),
      type_("GpuSharedMux<" + std::to_string(ports) + "," + std::to_string(threads) + ">") {}

void GpuSharedMux::buildInternals(ComponentBuilder& b) {
    Logic l(b);
    constantsFirst(l);
    const size_t NP = ports_, W = threads_, pb = log2Exact(NP), BITS = 1 + 6 + W + 48 * W;
    auto num = [](size_t k) { return std::to_string(k); };
    auto in1 = [&](const std::string& n) { return readWord(l, *this, n, 1)[0]; };
    const P clk = in1("CLK"), rst = in1("RST"), memReady = in1("REQ_READY"), memRsp = in1("RSP_VALID"), memFault = in1("FAULT");
    V memData;
    for (size_t t = 0; t < W; ++t) {
        const auto d = readWord(l, *this, "RSP_DATA_" + num(t), 32);
        memData.insert(memData.end(), d.begin(), d.end());
    }

    // ---- state ----
    std::vector<StateReg> bufValid, buf;
    std::vector<V> incoming;
    std::vector<P> reqValid;
    for (size_t k = 0; k < NP; ++k) {
        const std::string s = "_" + num(k);
        bufValid.push_back(stateReg(l, "BUF_VALID" + s, 1, clk, rst));
        buf.push_back(heldReg(b, l, "BUF" + s, BITS, clk, rst));
        reqValid.push_back(in1("SH_REQ_VALID" + s));
        V r{in1("SH_REQ_WRITE" + s)};
        for (const auto& [n, w] : std::initializer_list<std::pair<std::string, size_t>>{{"SH_REQ_ATOM" + s, 6}, {"SH_REQ_MASK" + s, W}}) {
            const auto bits = readWord(l, *this, n, w);
            r.insert(r.end(), bits.begin(), bits.end());
        }
        for (size_t t = 0; t < W; ++t) {
            const auto a = readWord(l, *this, "SH_REQ_ADDR" + s + "_" + num(t), 16);
            const auto d = readWord(l, *this, "SH_REQ_DATA" + s + "_" + num(t), 32);
            r.insert(r.end(), a.begin(), a.end());
            r.insert(r.end(), d.begin(), d.end());
        }
        incoming.push_back(r);
    }
    auto outValid = stateReg(l, "OUT_VALID", 1, clk, rst);
    auto busy = stateReg(l, "BUSY", 1, clk, rst); // a request at the shared memory, its answer not yet back
    auto owner = stateReg(l, "OWNER", pb, clk, rst);
    auto next = stateReg(l, "NEXT", pb, clk, rst);
    auto out = heldReg(b, l, "OUT", BITS, clk, rst);
    auto answer = heldReg(b, l, "ANSWER", 32 * W, clk, rst);
    auto fault = stateReg(l, "FAULT", 1, clk, rst);
    std::vector<StateReg> rspValid;
    for (size_t k = 0; k < NP; ++k) rspValid.push_back(stateReg(l, "RSP_VALID_" + num(k), 1, clk, rst));

    // ---- CONTROL: take requests into the ports' buffers, send one, route its answer ----
    Signals cin{{"BUSY", busy.q}, {"OUT_VALID", outValid.q}, {"MEM_READY", {memReady}}, {"MEM_RSP", {memRsp}}, {"OWNER", owner.q},
                {"NEXT", next.q}, {"MEM_FAULT", {memFault}}, {"FAULT", fault.q}};
    V bufBits, inBits;
    for (size_t k = 0; k < NP; ++k) {
        bufBits.push_back(bufValid[k].q[0]);
        inBits.push_back(reqValid[k]);
    }
    cin.push_back({"BUF_VALID", bufBits});
    cin.push_back({"IN_VALID", inBits});
    Widths cout{{"SEND", 1}, {"OUT_VALID_NEXT", 1}, {"BUSY_NEXT", 1}, {"OWNER_NEXT", pb}, {"NEXT_NEXT", pb}, {"ANSWER_LOAD", 1}, {"FAULT_NEXT", 1},
                {"TAKE", NP}, {"BUF_VALID_NEXT", NP}, {"RSP_VALID_NEXT", NP}};
    const auto ctl = step(b, l, "CONTROL", "GpuSharedMuxControl", cin, cout,
        [NP, pb](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            auto f = [&](const char* n) { return in.at(n)[0]; };
            const P busy = f("BUSY");
            const auto& bufs = in.at("BUF_VALID");
            const auto& start = in.at("NEXT");
            V which = start;
            for (size_t k = NP; k-- > 0;) {
                const auto offset = constantBits(g, k, pb);
                const auto idx = add(g, start, offset);
                const P has = bitAt(g, bufs, idx);
                which = choose(g, has, which, idx);
            }
            const P send = g.land({g.inv(busy), anyOf(g, bufs)});
            const P accepted = g.land({f("OUT_VALID"), f("MEM_READY")});
            const P outNext = g.lor({send, g.land({f("OUT_VALID"), g.inv(f("MEM_READY"))})});
            (void)accepted;
            const P answered = g.land({busy, f("MEM_RSP")});
            V busyNext = choose(g, answered, V{busy}, V{g.bit(false)});
            busyNext = choose(g, send, busyNext, V{g.bit(true)});
            V take, bufNext, rspNext;
            for (size_t k = 0; k < NP; ++k) {
                const P sent = g.land({send, matches(g, which, k)});
                const P accept = g.land({in.at("IN_VALID")[k], g.inv(bufs[k])});
                take.push_back(accept);
                const P kept = g.land({bufs[k], g.inv(sent)});
                bufNext.push_back(g.lor({kept, accept}));
                rspNext.push_back(g.land({answered, matches(g, in.at("OWNER"), k)}));
            }
            const auto after = increment(g, which);
            return {{"SEND", {send}}, {"OUT_VALID_NEXT", {outNext}}, {"BUSY_NEXT", busyNext}, {"OWNER_NEXT", choose(g, send, in.at("OWNER"), which)},
                    {"NEXT_NEXT", choose(g, send, start, after)}, {"ANSWER_LOAD", {answered}}, {"FAULT_NEXT", {g.lor({f("FAULT"), f("MEM_FAULT")})}},
                    {"TAKE", take}, {"BUF_VALID_NEXT", bufNext}, {"RSP_VALID_NEXT", rspNext}};
        });
    // The buffer of the port sent, chosen in its own step: in pieces of 64
    // bits (a step's word is at most 128 bits).
    Signals sel{{"INDEX", ctl.at("OWNER_NEXT")}};
    std::vector<std::string> pieces;
    Widths selOut;
    for (size_t first = 0, c = 0; first < BITS; first += 64, ++c) {
        const size_t width = std::min<size_t>(64, BITS - first);
        pieces.push_back("PIECE" + num(c));
        selOut.push_back({pieces.back(), width});
        for (size_t k = 0; k < NP; ++k) sel.push_back({pieces.back() + "_" + num(k), slice(buf[k].q, first, width)});
    }
    const auto selected = step(b, l, "SELECT", "GpuSharedMuxSelect", sel, selOut, selectBody(NP, pieces));
    V chosen;
    for (const auto& n : pieces) chosen = concat(chosen, selected.at(n));
    setEnable(l, out, ctl.at("SEND")[0]);
    setD(l, out, chosen);
    setD(l, outValid, ctl.at("OUT_VALID_NEXT"));
    setD(l, busy, ctl.at("BUSY_NEXT"));
    setD(l, owner, ctl.at("OWNER_NEXT"));
    setD(l, next, ctl.at("NEXT_NEXT"));
    setEnable(l, answer, ctl.at("ANSWER_LOAD")[0]);
    setD(l, answer, memData);
    setD(l, fault, ctl.at("FAULT_NEXT"));
    for (size_t k = 0; k < NP; ++k) {
        setEnable(l, buf[k], ctl.at("TAKE")[k]);
        setD(l, buf[k], incoming[k]);
        setD(l, bufValid[k], {ctl.at("BUF_VALID_NEXT")[k]});
        setD(l, rspValid[k], {ctl.at("RSP_VALID_NEXT")[k]});
    }

    // ---- outputs: registers only ----
    driveWord(l, outValid.q, *this, "REQ_VALID");
    driveWord(l, slice(out.q, 0, 1), *this, "REQ_WRITE");
    driveWord(l, slice(out.q, 1, 6), *this, "REQ_ATOM");
    driveWord(l, slice(out.q, 7, W), *this, "REQ_MASK");
    for (size_t t = 0; t < W; ++t) {
        driveWord(l, slice(out.q, 7 + W + 48 * t, 16), *this, "REQ_ADDR_" + num(t));
        driveWord(l, slice(out.q, 7 + W + 48 * t + 16, 32), *this, "REQ_DATA_" + num(t));
    }
    for (size_t k = 0; k < NP; ++k) {
        const std::string s = "_" + num(k);
        const P ready = l.inv(bufValid[k].q[0]);
        driveWord(l, {ready}, *this, "SH_REQ_READY" + s);
        driveWord(l, rspValid[k].q, *this, "SH_RSP_VALID" + s);
        driveWord(l, fault.q, *this, "SH_FAULT" + s);
        for (size_t t = 0; t < W; ++t) driveWord(l, slice(answer.q, 32 * t, 32), *this, "SH_RSP_DATA" + s + "_" + num(t));
    }
    l.finish();
}

} // namespace circuit::gpu_hw

namespace circuit::families {
const ComponentFamily& gpuSharedMux(size_t ports, size_t threads) {
    if (ports != 4 || threads != 8) throw std::invalid_argument("GpuSharedMux: the instance is 4 ports of 8 threads");
    static const ComponentFamily family{"gpu.shared-mux.p4.w8", "GpuSharedMux<4,8>", [](IOComponent* p) { circuit::gpu_hw::sharedMuxPins(p, 4, 8); },
        [](const std::string& n, const std::shared_ptr<BuildContext>& c) {
            return Component::createWithContext<circuit::gpu_hw::GpuSharedMux>(c, n, 4, 8);
        },
        nullptr};
    return family;
}
} // namespace circuit::families
