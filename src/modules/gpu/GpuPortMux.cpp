#include "modules/gpu/GpuPortMux.hpp"

#include "GpuCoreParts.hpp"
#include "components/selection/FamilyRegistration.hpp"

namespace circuit::gpu_hw {

using namespace circuit::floating::detail;
using namespace circuit::gpu_hw::core_parts;

namespace {
// A request without its tag: write 0, atom 1-6, address 7-38, data 39-70,
// size 71-73, space 74-75, thread 76-85.
constexpr size_t BODY_BITS = 86;
}

void portMuxPins(IOComponent* p, size_t ports, size_t u) {
    const size_t down = u + log2Exact(ports);
    for (size_t k = 0; k < ports; ++k) {
        const std::string s = "_" + std::to_string(k);
        for (auto n : {"REQ_VALID", "REQ_WRITE", "RSP_READY"}) p->addPin(n + s, PinType::INPUT);
        wordPins(p, "REQ_TAG" + s, PinType::INPUT, u);
        wordPins(p, "REQ_ATOM" + s, PinType::INPUT, 6);
        wordPins(p, "REQ_ADDR" + s, PinType::INPUT, 32);
        wordPins(p, "REQ_DATA" + s, PinType::INPUT, 32);
        wordPins(p, "REQ_SIZE" + s, PinType::INPUT, 3);
        wordPins(p, "REQ_SPACE" + s, PinType::INPUT, 2);
        wordPins(p, "REQ_THREAD" + s, PinType::INPUT, 10);
        for (auto n : {"REQ_READY", "RSP_VALID"}) p->addPin(n + s, PinType::OUTPUT);
        wordPins(p, "RSP_TAG" + s, PinType::OUTPUT, u);
        wordPins(p, "RSP_DATA" + s, PinType::OUTPUT, 32);
    }
    for (auto n : {"CLK", "RST", "DREQ_READY", "DRSP_VALID"}) p->addPin(n, PinType::INPUT);
    wordPins(p, "DRSP_TAG", PinType::INPUT, down);
    wordPins(p, "DRSP_DATA", PinType::INPUT, 32);
    for (auto n : {"DREQ_VALID", "DREQ_WRITE", "DRSP_READY"}) p->addPin(n, PinType::OUTPUT);
    wordPins(p, "DREQ_TAG", PinType::OUTPUT, down);
    wordPins(p, "DREQ_ATOM", PinType::OUTPUT, 6);
    wordPins(p, "DREQ_ADDR", PinType::OUTPUT, 32);
    wordPins(p, "DREQ_DATA", PinType::OUTPUT, 32);
    wordPins(p, "DREQ_SIZE", PinType::OUTPUT, 3);
    wordPins(p, "DREQ_SPACE", PinType::OUTPUT, 2);
    wordPins(p, "DREQ_THREAD", PinType::OUTPUT, 10);
}

GpuPortMux::GpuPortMux(std::string name, size_t ports, size_t tagBits)
    : IOComponent(std::move(name), [ports, tagBits](IOComponent* p) { portMuxPins(p, ports, tagBits); }), ports_(ports), tagBits_(tagBits),
      type_("GpuPortMux<" + std::to_string(ports) + "," + std::to_string(tagBits) + ">") {
    if (ports < 2 || ports > 8 || (ports & (ports - 1))) throw std::invalid_argument("GpuPortMux: 2, 4 or 8 ports");
}

void GpuPortMux::buildInternals(ComponentBuilder& b) {
    Logic l(b);
    constantsFirst(l);
    const size_t NP = ports_, U = tagBits_, pb = log2Exact(NP), D = U + pb;
    auto num = [](size_t k) { return std::to_string(k); };
    const P clk = readWord(l, *this, "CLK", 1)[0], rst = readWord(l, *this, "RST", 1)[0];
    const P dreqReady = readWord(l, *this, "DREQ_READY", 1)[0], drspValid = readWord(l, *this, "DRSP_VALID", 1)[0];
    const auto drspIn = concat(readWord(l, *this, "DRSP_TAG", D), readWord(l, *this, "DRSP_DATA", 32));

    // ---- state: a queue per requester, the downstream request, the answers ----
    std::vector<Queue> inq;
    std::vector<V> incoming;
    std::vector<P> reqValid, rspReady;
    for (size_t k = 0; k < NP; ++k) {
        const std::string s = "_" + num(k);
        inq.push_back(makeQueue(b, l, "IN" + s + "_", U + BODY_BITS, clk, rst));
        reqValid.push_back(readWord(l, *this, "REQ_VALID" + s, 1)[0]);
        rspReady.push_back(readWord(l, *this, "RSP_READY" + s, 1)[0]);
        V body{readWord(l, *this, "REQ_WRITE" + s, 1)[0]};
        for (auto [n, w] : std::initializer_list<std::pair<const char*, size_t>>{
                 {"REQ_ATOM", 6}, {"REQ_ADDR", 32}, {"REQ_DATA", 32}, {"REQ_SIZE", 3}, {"REQ_SPACE", 2}, {"REQ_THREAD", 10}}) {
            const auto bits = readWord(l, *this, n + s, w);
            body.insert(body.end(), bits.begin(), bits.end());
        }
        incoming.push_back(concat(readWord(l, *this, "REQ_TAG" + s, U), body));
    }
    auto outValid = stateReg(l, "OUT_VALID", 1, clk, rst);
    auto out = heldReg(b, l, "OUT", D + BODY_BITS, clk, rst);
    auto next = stateReg(l, "NEXT", pb, clk, rst); // round robin: the port served first
    const Queue rq = makeQueue(b, l, "ANSWER_", D + 32, clk, rst);
    std::vector<StateReg> rspValid, rsp;
    for (size_t k = 0; k < NP; ++k) {
        rspValid.push_back(stateReg(l, "RSP_VALID_" + num(k), 1, clk, rst));
        rsp.push_back(heldReg(b, l, "RSP_" + num(k), U + 32, clk, rst));
    }

    // ---- PICK: which queue's head moves on to the downstream register ----
    Signals pickIn{{"OUT_VALID", outValid.q}, {"DREQ_READY", {dreqReady}}, {"NEXT", next.q}};
    V heads;
    for (size_t k = 0; k < NP; ++k) {
        heads.push_back(inq[k].v0.q[0]);
        pickIn.push_back({"HEAD_" + num(k), inq[k].e0.q});
    }
    pickIn.push_back({"HEADS", heads});
    Widths pickOut{{"MOVE", 1}, {"OUT_VALID_NEXT", 1}, {"NEXT_NEXT", pb}, {"OUT_D", D + BODY_BITS}, {"TAKEN", NP}};
    const auto pick = step(b, l, "PICK", "GpuMuxPick", pickIn, pickOut,
        [NP, U, pb](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            const P room = g.lor({g.inv(in.at("OUT_VALID")[0]), in.at("DREQ_READY")[0]});
            const auto& heads = in.at("HEADS");
            const auto& start = in.at("NEXT");
            V which = start;
            for (size_t k = NP; k-- > 0;) {
                const auto offset = constantBits(g, k, pb);
                const auto idx = add(g, start, offset);
                const P has = bitAt(g, heads, idx);
                which = choose(g, has, which, idx);
            }
            const P move = g.land({room, anyOf(g, heads)});
            std::vector<V> options;
            for (size_t k = 0; k < NP; ++k) {
                const auto& h = in.at("HEAD_" + std::to_string(k));
                const auto port = constantBits(g, k, pb);
                // The downstream tag: the requester's tag, its number above it.
                options.push_back(concat(concat(slice(h, 0, U), port), slice(h, U, BODY_BITS)));
            }
            V taken;
            for (size_t k = 0; k < NP; ++k) taken.push_back(g.land({move, matches(g, which, k)}));
            const auto after = increment(g, which);
            const P stays = g.land({in.at("OUT_VALID")[0], g.inv(in.at("DREQ_READY")[0])});
            return {{"MOVE", {move}}, {"OUT_VALID_NEXT", {g.lor({move, stays})}}, {"NEXT_NEXT", choose(g, move, start, after)},
                    {"OUT_D", select(g, options, which)}, {"TAKEN", taken}};
        });
    setEnable(l, out, pick.at("MOVE")[0]);
    setD(l, out, pick.at("OUT_D"));
    setD(l, outValid, pick.at("OUT_VALID_NEXT"));
    setD(l, next, pick.at("NEXT_NEXT"));
    for (size_t k = 0; k < NP; ++k) wireQueue(b, l, "IN_QUEUE_" + num(k), inq[k], reqValid[k], incoming[k], pick.at("TAKEN")[k]);

    // ---- ROUTE: the first answer goes to the requester its tag names ----
    Signals routeIn{{"HEAD_VALID", rq.v0.q}, {"HEAD", rq.e0.q}};
    for (size_t k = 0; k < NP; ++k) {
        routeIn.push_back({"VALID_" + num(k), rspValid[k].q});
        routeIn.push_back({"READY_" + num(k), {rspReady[k]}});
    }
    Widths routeOut{{"CONSUME", 1}};
    for (size_t k = 0; k < NP; ++k) {
        routeOut.push_back({"LOAD_" + num(k), 1});
        routeOut.push_back({"VALID_NEXT_" + num(k), 1});
    }
    const auto route = step(b, l, "ROUTE", "GpuMuxRoute", routeIn, routeOut,
        [NP, U, pb](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            const P head = in.at("HEAD_VALID")[0];
            const auto port = slice(in.at("HEAD"), U, pb);
            Signals out;
            V loads;
            Signals rest;
            for (size_t k = 0; k < NP; ++k) {
                const std::string s = "_" + std::to_string(k);
                const P v = in.at("VALID" + s)[0], ready = in.at("READY" + s)[0];
                const P free = g.lor({g.inv(v), ready});
                const P load = g.land({g.land({head, matches(g, port, k)}), free});
                const P stays = g.land({v, g.inv(ready)});
                loads.push_back(load);
                rest.push_back({"LOAD" + s, {load}});
                rest.push_back({"VALID_NEXT" + s, {g.lor({load, stays})}});
            }
            out.push_back({"CONSUME", {anyOf(g, loads)}});
            out.insert(out.end(), rest.begin(), rest.end());
            return out;
        });
    wireQueue(b, l, "ANSWER_QUEUE", rq, drspValid, drspIn, route.at("CONSUME")[0]);
    const auto answer = concat(slice(rq.e0.q, 0, U), slice(rq.e0.q, D, 32));
    for (size_t k = 0; k < NP; ++k) {
        setEnable(l, rsp[k], route.at("LOAD_" + num(k))[0]);
        setD(l, rsp[k], answer);
        setD(l, rspValid[k], route.at("VALID_NEXT_" + num(k)));
    }

    // ---- outputs: registers only ----
    for (size_t k = 0; k < NP; ++k) {
        const std::string s = "_" + num(k);
        const P ready = l.inv(inq[k].v1.q[0]);
        driveWord(l, {ready}, *this, "REQ_READY" + s);
        driveWord(l, rspValid[k].q, *this, "RSP_VALID" + s);
        driveWord(l, slice(rsp[k].q, 0, U), *this, "RSP_TAG" + s);
        driveWord(l, slice(rsp[k].q, U, 32), *this, "RSP_DATA" + s);
    }
    const P answerReady = l.inv(rq.v1.q[0]);
    driveWord(l, {answerReady}, *this, "DRSP_READY");
    driveWord(l, outValid.q, *this, "DREQ_VALID");
    driveWord(l, slice(out.q, 0, D), *this, "DREQ_TAG");
    const size_t o = D;
    driveWord(l, slice(out.q, o, 1), *this, "DREQ_WRITE");
    driveWord(l, slice(out.q, o + 1, 6), *this, "DREQ_ATOM");
    driveWord(l, slice(out.q, o + 7, 32), *this, "DREQ_ADDR");
    driveWord(l, slice(out.q, o + 39, 32), *this, "DREQ_DATA");
    driveWord(l, slice(out.q, o + 71, 3), *this, "DREQ_SIZE");
    driveWord(l, slice(out.q, o + 74, 2), *this, "DREQ_SPACE");
    driveWord(l, slice(out.q, o + 76, 10), *this, "DREQ_THREAD");
    l.finish();
}

} // namespace circuit::gpu_hw

namespace circuit::families {
const ComponentFamily& gpuPortMux(size_t ports, size_t tagBits) {
    if (ports != 4 || tagBits != 4) throw std::invalid_argument("GpuPortMux: the instance is 4 ports of 4-bit tags");
    static const ComponentFamily family{"gpu.port-mux.p4.u4", "GpuPortMux<4,4>", [](IOComponent* p) { circuit::gpu_hw::portMuxPins(p, 4, 4); },
        [](const std::string& n, const std::shared_ptr<BuildContext>& c) { return Component::createWithContext<circuit::gpu_hw::GpuPortMux>(c, n, 4, 4); },
        nullptr};
    return family;
}
} // namespace circuit::families
