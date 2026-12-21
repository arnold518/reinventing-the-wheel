// The GPU's crossbar (Part III stage 12; the stage 12 record): S SMs' memory
// ports (the L1's downstream port, § 8.5) to K L2 slices. Lines are
// interleaved: line L goes to slice L mod K. A request keeps its tag with
// the SM's number above it; an answer (a fill's words in order) goes back
// to the SM its tag names. A two-entry queue per SM and per slice, one
// request per slice and one answer per SM each cycle, round robin; every
// output comes from a register (the register rule).
//
// Local accesses (space 1, a thread's own memory) become global ones as they
// enter: thread t of SM s uses slot 1024 s + t of LOCAL_SIZE bytes from
// LOCAL_BASE (the command processor's registers).
//
// Pins (SMs s, slices k):
//   from SM s, in: REQ_VALID_s, REQ_TAG_s[4], REQ_WRITE_s, REQ_LINE_s, REQ_ADDR_s[32], REQ_DATA_s[32],
//        REQ_SIZE_s[3], REQ_SPACE_s[2], REQ_THREAD_s[10], REQ_ATOM_s[6], RSP_READY_s
//   to SM s, out: REQ_READY_s, RSP_VALID_s, RSP_TAG_s[4], RSP_DATA_s[32], RSP_BEAT_s[3], RSP_LAST_s
//   to slice k, out: SREQ_VALID_k, SREQ_TAG_k[4 + log2 S], SREQ_WRITE_k, SREQ_LINE_k, SREQ_ADDR_k[32],
//        SREQ_DATA_k[32], SREQ_SIZE_k[3], SREQ_SPACE_k[2], SREQ_THREAD_k[10], SREQ_ATOM_k[6], SRSP_READY_k
//   from slice k, in: SREQ_READY_k, SRSP_VALID_k, SRSP_TAG_k[4 + log2 S], SRSP_DATA_k[32], SRSP_BEAT_k[3], SRSP_LAST_k
//   in: LOCAL_BASE[32], LOCAL_SIZE[32]
#include "modules/gpu/GpuCrossbar.hpp"

#include "GpuCoreParts.hpp"
#include "components/selection/FamilyRegistration.hpp"

namespace circuit::gpu_hw {

using namespace circuit::floating::detail;
using namespace circuit::gpu_hw::core_parts;

namespace {
// A request without its tag: write 0, line 1, address 2-33, data 34-65, size 66-68, space 69-70, thread 71-80, atom 81-86.
constexpr size_t BODY = 87;
// An answer without its tag: data 0-31, beat 32-34, last 35.
constexpr size_t ANSWER = 36;
const std::vector<std::pair<const char*, size_t>> REQUEST_FIELDS{{"WRITE", 1}, {"LINE", 1}, {"ADDR", 32}, {"DATA", 32}, {"SIZE", 3},
                                                                  {"SPACE", 2}, {"THREAD", 10}, {"ATOM", 6}};
const std::vector<std::pair<const char*, size_t>> ANSWER_FIELDS{{"DATA", 32}, {"BEAT", 3}, {"LAST", 1}};
}

void crossbarPins(IOComponent* p, size_t sms, size_t slices) {
    const size_t down = 4 + log2Exact(sms);
    p->addPin("CLK", PinType::INPUT);
    p->addPin("RST", PinType::INPUT);
    wordPins(p, "LOCAL_BASE", PinType::INPUT, 32);
    wordPins(p, "LOCAL_SIZE", PinType::INPUT, 32);
    for (size_t s = 0; s < sms; ++s) {
        const std::string n = "_" + std::to_string(s);
        p->addPin("REQ_VALID" + n, PinType::INPUT);
        wordPins(p, "REQ_TAG" + n, PinType::INPUT, 4);
        for (const auto& [f, w] : REQUEST_FIELDS) wordPins(p, std::string("REQ_") + f + n, PinType::INPUT, w);
        p->addPin("RSP_READY" + n, PinType::INPUT);
        p->addPin("REQ_READY" + n, PinType::OUTPUT);
        p->addPin("RSP_VALID" + n, PinType::OUTPUT);
        wordPins(p, "RSP_TAG" + n, PinType::OUTPUT, 4);
        for (const auto& [f, w] : ANSWER_FIELDS) wordPins(p, std::string("RSP_") + f + n, PinType::OUTPUT, w);
    }
    for (size_t k = 0; k < slices; ++k) {
        const std::string n = "_" + std::to_string(k);
        p->addPin("SREQ_VALID" + n, PinType::OUTPUT);
        wordPins(p, "SREQ_TAG" + n, PinType::OUTPUT, down);
        for (const auto& [f, w] : REQUEST_FIELDS) wordPins(p, std::string("SREQ_") + f + n, PinType::OUTPUT, w);
        p->addPin("SRSP_READY" + n, PinType::OUTPUT);
        p->addPin("SREQ_READY" + n, PinType::INPUT);
        p->addPin("SRSP_VALID" + n, PinType::INPUT);
        wordPins(p, "SRSP_TAG" + n, PinType::INPUT, down);
        for (const auto& [f, w] : ANSWER_FIELDS) wordPins(p, std::string("SRSP_") + f + n, PinType::INPUT, w);
    }
}

GpuCrossbar::GpuCrossbar(std::string name, size_t sms, size_t slices)
    : IOComponent(std::move(name), [sms, slices](IOComponent* p) { crossbarPins(p, sms, slices); }), sms_(sms), slices_(slices),
      type_("GpuCrossbar<" + std::to_string(sms) + "," + std::to_string(slices) + ">") {
    if (sms < 2 || sms > 4 || (sms & (sms - 1)) || slices < 2 || slices > 4 || (slices & (slices - 1)))
        throw std::invalid_argument("GpuCrossbar: 2 or 4 SMs and slices");
}

void GpuCrossbar::buildInternals(ComponentBuilder& b) {
    Logic l(b);
    constantsFirst(l);
    const size_t NS = sms_, NK = slices_, sb = log2Exact(NS), kb = log2Exact(NK), D = 4 + sb;
    auto num = [](size_t k) { return std::to_string(k); };
    auto in1 = [&](const std::string& n) { return readWord(l, *this, n, 1)[0]; };
    const P clk = in1("CLK"), rst = in1("RST");

    // ---- requests: a queue per SM, a register per slice ----
    std::vector<Queue> rq;
    std::vector<V> heads;
    V headValid;
    for (size_t s = 0; s < NS; ++s) {
        const std::string n = "_" + num(s);
        V body;
        for (const auto& [f, w] : REQUEST_FIELDS) body = concat(body, readWord(l, *this, std::string("REQ_") + f + n, w));
        const auto incoming = concat(readWord(l, *this, "REQ_TAG" + n, 4), body);
        rq.push_back(makeQueue(b, l, "REQ" + n + "_", 4 + BODY, clk, rst));
        heads.push_back(rq.back().e0.q);
        headValid.push_back(rq.back().v0.q[0]);
        (void)incoming;
    }
    std::vector<StateReg> outValid, out, next;
    for (size_t k = 0; k < NK; ++k) {
        outValid.push_back(stateReg(l, "OUT_VALID_" + num(k), 1, clk, rst));
        out.push_back(heldReg(b, l, "OUT_" + num(k), D + BODY, clk, rst));
        next.push_back(stateReg(l, "OUT_NEXT_" + num(k), sb, clk, rst));
    }
    // ROUTE: for each slice, the next SM whose head goes there; an SM's head leaves when its slice takes it.
    Signals routeIn{{"HEAD_VALID", headValid}};
    for (size_t s = 0; s < NS; ++s) routeIn.push_back({"HEAD_" + num(s), heads[s]});
    for (size_t k = 0; k < NK; ++k) {
        routeIn.push_back({"OUT_VALID_" + num(k), outValid[k].q});
        routeIn.push_back({"READY_" + num(k), {in1("SREQ_READY_" + num(k))}});
        routeIn.push_back({"NEXT_" + num(k), next[k].q});
    }
    Widths routeOut{{"TAKEN", NS}};
    for (size_t k = 0; k < NK; ++k) {
        routeOut.push_back({"LOAD_" + num(k), 1});
        routeOut.push_back({"VALID_NEXT_" + num(k), 1});
        routeOut.push_back({"NEXT_NEXT_" + num(k), sb});
        routeOut.push_back({"WHICH_" + num(k), sb});
    }
    const auto route = step(b, l, "REQUEST_ROUTE", "GpuXbarRequestRoute", routeIn, routeOut,
        [NS, NK, sb, kb](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            const auto& hv = in.at("HEAD_VALID");
            Signals out;
            V taken(NS, g.bit(false));
            for (size_t k = 0; k < NK; ++k) {
                const std::string n = "_" + std::to_string(k);
                // SMs whose head is for slice k: the line's low bits (address bits 5 ...).
                V wants;
                for (size_t s = 0; s < NS; ++s) {
                    const auto& h = in.at("HEAD_" + std::to_string(s));
                    const auto line = slice(h, 4 + 2 + 5, kb);
                    wants.push_back(g.land({hv[s], matches(g, line, k)}));
                }
                const auto& start = in.at("NEXT" + n);
                V which = start;
                for (size_t j = NS; j-- > 0;) {
                    const auto offset = constantBits(g, j, sb);
                    const auto idx = add(g, start, offset);
                    const P has = bitAt(g, wants, idx);
                    which = choose(g, has, which, idx);
                }
                const P room = g.lor({g.inv(in.at("OUT_VALID" + n)[0]), in.at("READY" + n)[0]});
                const P load = g.land({room, anyOf(g, wants)});
                for (size_t s = 0; s < NS; ++s) taken[s] = g.lor({taken[s], g.land({load, matches(g, which, s)})});
                const P stays = g.land({in.at("OUT_VALID" + n)[0], g.inv(in.at("READY" + n)[0])});
                const auto after = increment(g, which);
                out.push_back({"LOAD" + n, {load}});
                out.push_back({"VALID_NEXT" + n, {g.lor({load, stays})}});
                out.push_back({"NEXT_NEXT" + n, choose(g, load, start, after)});
                out.push_back({"WHICH" + n, which});
            }
            out.insert(out.begin(), std::make_pair(std::string("TAKEN"), taken));
            return out;
        });
    const auto localBase = readWord(l, *this, "LOCAL_BASE", 32), localSize = readWord(l, *this, "LOCAL_SIZE", 32);
    for (size_t s = 0; s < NS; ++s) {
        const std::string n = "_" + num(s);
        V body;
        for (const auto& [f, w] : REQUEST_FIELDS) body = concat(body, readWord(l, *this, std::string("REQ_") + f + n, w));
        // LOCAL_MAP: a local access's global address, LOCAL_BASE + (1024 s + thread) * LOCAL_SIZE + offset.
        const auto mapped = step(b, l, "LOCAL_MAP" + n, "GpuXbarLocalMap",
            {{"SM", constantBits(l, s, sb)}, {"ADDR", slice(body, 2, 32)}, {"SPACE", slice(body, 69, 2)}, {"THREAD", slice(body, 71, 10)},
             {"BASE", localBase}, {"SIZE", localSize}},
            {{"ADDR", 32}, {"SPACE", 2}},
            [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
                constantsFirst(g);
                const P local = matches(g, in.at("SPACE"), 1);
                const auto slot = concat(in.at("THREAD"), in.at("SM"));
                const auto& size = in.at("SIZE");
                V offset = constantBits(g, 0, 32);
                for (size_t i = 0; i < slot.size(); ++i) {
                    V shifted = constantBits(g, 0, 32);
                    for (size_t k = i; k < 32; ++k) shifted[k] = size[k - i];
                    const auto term = andWith(g, shifted, slot[i]);
                    offset = slice(add(g, offset, term), 0, 32);
                }
                const auto base = slice(add(g, in.at("BASE"), offset), 0, 32);
                const auto address = slice(add(g, base, in.at("ADDR")), 0, 32);
                const auto global = constantBits(g, 0, 2);
                return {{"ADDR", choose(g, local, in.at("ADDR"), address)}, {"SPACE", choose(g, local, in.at("SPACE"), global)}};
            });
        // The body again: write and line, the address, data and size, the space, thread and atomic field.
        const V original = body;
        body = concat(concat(slice(original, 0, 2), mapped.at("ADDR")), slice(original, 34, 35));
        body = concat(concat(body, mapped.at("SPACE")), slice(original, 71, 16));
        wireQueue(b, l, "REQ_QUEUE" + n, rq[s], in1("REQ_VALID" + n), concat(readWord(l, *this, "REQ_TAG" + n, 4), body), route.at("TAKEN")[s]);
    }
    for (size_t k = 0; k < NK; ++k) {
        // The chosen SM's head, its number put above the tag.
        Signals sel{{"INDEX", route.at("WHICH_" + num(k))}};
        std::vector<std::string> pieces;
        Widths selOut;
        const size_t W2 = 4 + BODY;
        for (size_t first = 0, c = 0; first < W2; first += 64, ++c) {
            const size_t width = std::min<size_t>(64, W2 - first);
            pieces.push_back("PIECE" + num(c));
            selOut.push_back({pieces.back(), width});
            for (size_t s = 0; s < NS; ++s) sel.push_back({pieces.back() + "_" + num(s), slice(heads[s], first, width)});
        }
        const auto chosen = step(b, l, "REQUEST_SELECT_" + num(k), "GpuXbarSelect", sel, selOut, selectBody(NS, pieces), "select");
        V head;
        for (const auto& p : pieces) head = concat(head, chosen.at(p));
        const auto withSm = concat(concat(slice(head, 0, 4), route.at("WHICH_" + num(k))), slice(head, 4, BODY));
        setEnable(l, out[k], route.at("LOAD_" + num(k))[0]);
        setD(l, out[k], withSm);
        setD(l, outValid[k], route.at("VALID_NEXT_" + num(k)));
        setD(l, next[k], route.at("NEXT_NEXT_" + num(k)));
    }

    // ---- answers: a queue per slice, a register per SM ----
    std::vector<Queue> aq;
    V aValid;
    std::vector<V> aHeads;
    for (size_t k = 0; k < NK; ++k) {
        aq.push_back(makeQueue(b, l, "ANSWER_" + num(k) + "_", D + ANSWER, clk, rst));
        aValid.push_back(aq.back().v0.q[0]);
        aHeads.push_back(aq.back().e0.q);
    }
    std::vector<StateReg> rspValid, rsp, rnext;
    for (size_t s = 0; s < NS; ++s) {
        rspValid.push_back(stateReg(l, "RSP_VALID_" + num(s), 1, clk, rst));
        rsp.push_back(heldReg(b, l, "RSP_" + num(s), 4 + ANSWER, clk, rst));
        rnext.push_back(stateReg(l, "RSP_NEXT_" + num(s), kb, clk, rst));
    }
    Signals backIn{{"HEAD_VALID", aValid}};
    for (size_t k = 0; k < NK; ++k) backIn.push_back({"HEAD_" + num(k), aHeads[k]});
    for (size_t s = 0; s < NS; ++s) {
        backIn.push_back({"VALID_" + num(s), rspValid[s].q});
        backIn.push_back({"READY_" + num(s), {in1("RSP_READY_" + num(s))}});
        backIn.push_back({"NEXT_" + num(s), rnext[s].q});
    }
    Widths backOut{{"TAKEN", NK}};
    for (size_t s = 0; s < NS; ++s) {
        backOut.push_back({"LOAD_" + num(s), 1});
        backOut.push_back({"VALID_NEXT_" + num(s), 1});
        backOut.push_back({"NEXT_NEXT_" + num(s), kb});
        backOut.push_back({"D_" + num(s), 4 + ANSWER});
    }
    const auto back = step(b, l, "ANSWER_ROUTE", "GpuXbarAnswerRoute", backIn, backOut,
        [NS, NK, sb, kb](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            const auto& hv = in.at("HEAD_VALID");
            Signals out;
            V taken(NK, g.bit(false));
            for (size_t s = 0; s < NS; ++s) {
                const std::string n = "_" + std::to_string(s);
                V wants;
                for (size_t k = 0; k < NK; ++k) {
                    const auto& h = in.at("HEAD_" + std::to_string(k));
                    wants.push_back(g.land({hv[k], matches(g, slice(h, 4, sb), s)}));
                }
                const auto& start = in.at("NEXT" + n);
                V which = start;
                for (size_t j = NK; j-- > 0;) {
                    const auto offset = constantBits(g, j, kb);
                    const auto idx = add(g, start, offset);
                    const P has = bitAt(g, wants, idx);
                    which = choose(g, has, which, idx);
                }
                const P room = g.lor({g.inv(in.at("VALID" + n)[0]), in.at("READY" + n)[0]});
                const P load = g.land({room, anyOf(g, wants)});
                for (size_t k = 0; k < NK; ++k) taken[k] = g.lor({taken[k], g.land({load, matches(g, which, k)})});
                std::vector<V> options;
                for (size_t k = 0; k < NK; ++k) {
                    const auto& h = in.at("HEAD_" + std::to_string(k));
                    options.push_back(concat(slice(h, 0, 4), slice(h, 4 + sb, ANSWER)));
                }
                const P stays = g.land({in.at("VALID" + n)[0], g.inv(in.at("READY" + n)[0])});
                const auto after = increment(g, which);
                out.push_back({"LOAD" + n, {load}});
                out.push_back({"VALID_NEXT" + n, {g.lor({load, stays})}});
                out.push_back({"NEXT_NEXT" + n, choose(g, load, start, after)});
                out.push_back({"D" + n, select(g, options, which)});
            }
            out.insert(out.begin(), std::make_pair(std::string("TAKEN"), taken));
            return out;
        });
    for (size_t k = 0; k < NK; ++k) {
        const std::string n = "_" + num(k);
        V ans = readWord(l, *this, "SRSP_TAG" + n, D);
        for (const auto& [f, w] : ANSWER_FIELDS) ans = concat(ans, readWord(l, *this, std::string("SRSP_") + f + n, w));
        wireQueue(b, l, "ANSWER_QUEUE" + n, aq[k], in1("SRSP_VALID" + n), ans, back.at("TAKEN")[k]);
    }
    for (size_t s = 0; s < NS; ++s) {
        setEnable(l, rsp[s], back.at("LOAD_" + num(s))[0]);
        setD(l, rsp[s], back.at("D_" + num(s)));
        setD(l, rspValid[s], back.at("VALID_NEXT_" + num(s)));
        setD(l, rnext[s], back.at("NEXT_NEXT_" + num(s)));
    }

    // ---- outputs: registers only ----
    for (size_t s = 0; s < NS; ++s) {
        const std::string n = "_" + num(s);
        const P ready = l.inv(rq[s].v1.q[0]);
        driveWord(l, {ready}, *this, "REQ_READY" + n);
        driveWord(l, rspValid[s].q, *this, "RSP_VALID" + n);
        driveWord(l, slice(rsp[s].q, 0, 4), *this, "RSP_TAG" + n);
        size_t at = 4;
        for (const auto& [f, w] : ANSWER_FIELDS) {
            driveWord(l, slice(rsp[s].q, at, w), *this, std::string("RSP_") + f + n);
            at += w;
        }
    }
    for (size_t k = 0; k < NK; ++k) {
        const std::string n = "_" + num(k);
        driveWord(l, outValid[k].q, *this, "SREQ_VALID" + n);
        driveWord(l, slice(out[k].q, 0, D), *this, "SREQ_TAG" + n);
        size_t at = D;
        for (const auto& [f, w] : REQUEST_FIELDS) {
            driveWord(l, slice(out[k].q, at, w), *this, std::string("SREQ_") + f + n);
            at += w;
        }
        const P ready = l.inv(aq[k].v1.q[0]);
        driveWord(l, {ready}, *this, "SRSP_READY" + n);
    }
    l.finish();
}

} // namespace circuit::gpu_hw

namespace circuit::families {
namespace {
template <size_t S> const ComponentFamily& crossbarFamily() {
    static const std::string id = "gpu.crossbar.s" + std::to_string(S) + ".k2";
    static const std::string type = "GpuCrossbar<" + std::to_string(S) + ",2>";
    static const ComponentFamily family{id, type, [](IOComponent* p) { circuit::gpu_hw::crossbarPins(p, S, 2); },
        [](const std::string& n, const std::shared_ptr<BuildContext>& c) { return Component::createWithContext<circuit::gpu_hw::GpuCrossbar>(c, n, S, 2); },
        nullptr};
    return family;
}
} // namespace
const ComponentFamily& gpuCrossbar(size_t sms, size_t slices) {
    if (slices == 2 && sms == 2) return crossbarFamily<2>();
    if (slices == 2 && sms == 4) return crossbarFamily<4>();
    throw std::invalid_argument("GpuCrossbar: the instances are 2 or 4 SMs and 2 slices");
}
} // namespace circuit::families
