#include "modules/gpu/GpuL2.hpp"

#include "GpuCoreParts.hpp"
#include "components/selection/FamilyRegistration.hpp"

namespace circuit::gpu_hw {

using namespace circuit::floating::detail;
using namespace circuit::gpu_hw::core_parts;

namespace {

constexpr size_t SETS = 16, WAYS = 2, WORDS = 8, MSHRS = 4, WAITERS = 8, ENTRIES = 8, DTB = 4;
// A line: address bits 5-31; bit 5 chose the slice, bits 6-9 are the set, 10-31 the tag.
constexpr size_t LINE_BITS = 27, TAG_BITS_L1 = 22, SET_BITS = 4;
// A downstream request: tag 0-3, write 4, line 5, address 6-37, data 38-69, size 70-72, space 73-74, thread 75-84,
// atomic field 85-90.
constexpr size_t DQ_BITS = 91;
// A downstream answer: tag 0-3, data 4-35, beat 36-38, last 39.
constexpr size_t MR_BITS = 40;

} // namespace

void l2Pins(IOComponent* p, size_t u) {
    for (auto n : {"CLK", "RST", "REQ_VALID", "REQ_WRITE", "REQ_LINE", "RSP_READY"}) p->addPin(n, PinType::INPUT);
    wordPins(p, "REQ_TAG", PinType::INPUT, u);
    wordPins(p, "REQ_ADDR", PinType::INPUT, 32);
    wordPins(p, "REQ_DATA", PinType::INPUT, 32);
    wordPins(p, "REQ_SIZE", PinType::INPUT, 3);
    wordPins(p, "REQ_SPACE", PinType::INPUT, 2);
    wordPins(p, "REQ_THREAD", PinType::INPUT, 10);
    wordPins(p, "REQ_ATOM", PinType::INPUT, 6);
    for (auto n : {"REQ_READY", "RSP_VALID", "RSP_LAST"}) p->addPin(n, PinType::OUTPUT);
    wordPins(p, "RSP_BEAT", PinType::OUTPUT, 3);
    wordPins(p, "RSP_TAG", PinType::OUTPUT, u);
    wordPins(p, "RSP_DATA", PinType::OUTPUT, 32);
    for (auto n : {"MREQ_VALID", "MREQ_WRITE", "MREQ_LINE", "MRSP_READY"}) p->addPin(n, PinType::OUTPUT);
    wordPins(p, "MREQ_TAG", PinType::OUTPUT, DTB);
    wordPins(p, "MREQ_ADDR", PinType::OUTPUT, 32);
    wordPins(p, "MREQ_DATA", PinType::OUTPUT, 32);
    wordPins(p, "MREQ_SIZE", PinType::OUTPUT, 3);
    wordPins(p, "MREQ_SPACE", PinType::OUTPUT, 2);
    wordPins(p, "MREQ_THREAD", PinType::OUTPUT, 10);
    wordPins(p, "MREQ_ATOM", PinType::OUTPUT, 6);
    for (auto n : {"MREQ_READY", "MRSP_VALID", "MRSP_LAST"}) p->addPin(n, PinType::INPUT);
    wordPins(p, "MRSP_TAG", PinType::INPUT, DTB);
    wordPins(p, "MRSP_DATA", PinType::INPUT, 32);
    wordPins(p, "MRSP_BEAT", PinType::INPUT, 3);
    for (auto n : {"HITS", "MISSES", "FILLS"}) wordPins(p, n, PinType::OUTPUT, 16);
}

GpuL2::GpuL2(std::string name, size_t upstreamTagBits)
    : IOComponent(std::move(name), [upstreamTagBits](IOComponent* p) { l2Pins(p, upstreamTagBits); }), utb_(upstreamTagBits),
      type_("GpuL2<" + std::to_string(upstreamTagBits) + ">") {
    if (upstreamTagBits < 1 || upstreamTagBits > 8) throw std::invalid_argument("GpuL2: 1 to 8 upstream tag bits");
}

void GpuL2::buildInternals(ComponentBuilder& b) {
    Logic l(b);
    constantsFirst(l);
    const size_t U = utb_;
    auto num = [](size_t k) { return std::to_string(k); };
    auto in1 = [&](const char* n) { return readWord(l, *this, n, 1)[0]; };
    const P clk = in1("CLK"), rst = in1("RST");
    const P reqValid = in1("REQ_VALID"), rspReady = in1("RSP_READY"), mreqReady = in1("MREQ_READY"), mrspValid = in1("MRSP_VALID");
    const auto incoming = concat(concat(concat(readWord(l, *this, "REQ_TAG", U), V{in1("REQ_WRITE")}), readWord(l, *this, "REQ_ADDR", 32)),
                                 concat(concat(readWord(l, *this, "REQ_DATA", 32), readWord(l, *this, "REQ_SIZE", 3)),
                                        concat(concat(readWord(l, *this, "REQ_SPACE", 2), readWord(l, *this, "REQ_THREAD", 10)),
                                               concat(readWord(l, *this, "REQ_ATOM", 6), V{in1("REQ_LINE")}))));
    const auto mrIncoming = concat(concat(readWord(l, *this, "MRSP_TAG", DTB), readWord(l, *this, "MRSP_DATA", 32)),
                                   concat(readWord(l, *this, "MRSP_BEAT", 3), V{in1("MRSP_LAST")}));
    // Fields of a request (U + 87 bits): tag, write, address, data, size, space, thread, atomic field, line.
    const size_t REQ_W = U + 87;

    // ---- state ----
    const Queue inq = makeQueue(b, l, "IN", REQ_W, clk, rst);
    const Queue mrq = makeQueue(b, l, "MRSP", MR_BITS, clk, rst);
    std::vector<std::vector<std::vector<std::shared_ptr<IOComponent>>>> dataPart(SETS, std::vector<std::vector<std::shared_ptr<IOComponent>>>(WAYS));
    std::vector<std::vector<std::vector<V>>> dataQ(SETS, std::vector<std::vector<V>>(WAYS));
    std::vector<std::vector<StateReg>> tagReg(SETS), validReg(SETS), reservedReg(SETS);
    std::vector<StateReg> lruReg;
    for (size_t s = 0; s < SETS; ++s) {
        for (size_t w = 0; w < WAYS; ++w) {
            const std::string n = "_" + num(s) + "_" + num(w);
            tagReg[s].push_back(heldReg(b, l, "TAG" + n, TAG_BITS_L1, clk, rst));
            validReg[s].push_back(stateReg(l, "VALID" + n, 1, clk, rst));
            reservedReg[s].push_back(stateReg(l, "RESERVED" + n, 1, clk, rst));
            for (size_t k = 0; k < WORDS; ++k) {
                auto word = part(b, families::registerWord(32), "DATA" + n + "_" + num(k));
                l.wire(clk, word->getInputPin("CLK"));
                l.wire(rst, word->getInputPin("RST"));
                dataPart[s][w].push_back(word);
                dataQ[s][w].push_back(partWord(l, word, "Q", 32));
            }
        }
        lruReg.push_back(stateReg(l, "LRU_" + num(s), 1, clk, rst));
    }
    // Miss entries: valid, answering, line, way, waiter count, next waiter to answer, the waiters (tag, word, byte).
    const size_t WAITER_BITS = U + 6;
    std::vector<StateReg> mValid, mAnswering, mLine, mWay, mCount, mNext, mBeat;
    std::vector<std::vector<StateReg>> mWaiter(MSHRS);
    for (size_t m = 0; m < MSHRS; ++m) {
        const std::string n = "_" + num(m);
        mValid.push_back(stateReg(l, "MISS_VALID" + n, 1, clk, rst));
        mAnswering.push_back(stateReg(l, "MISS_ANSWERING" + n, 1, clk, rst));
        mLine.push_back(heldReg(b, l, "MISS_LINE" + n, LINE_BITS, clk, rst));
        mWay.push_back(heldReg(b, l, "MISS_WAY" + n, 1, clk, rst));
        mCount.push_back(stateReg(l, "MISS_COUNT" + n, 4, clk, rst));
        mNext.push_back(stateReg(l, "MISS_NEXT" + n, 3, clk, rst));
        mBeat.push_back(stateReg(l, "MISS_BEAT" + n, 3, clk, rst));
        for (size_t i = 0; i < WAITERS; ++i) mWaiter[m].push_back(heldReg(b, l, "MISS_WAITER" + n + "_" + num(i), WAITER_BITS, clk, rst));
    }
    std::vector<StateReg> eValid, eTag;
    for (size_t e = 0; e < ENTRIES; ++e) {
        eValid.push_back(stateReg(l, "PASS_VALID_" + num(e), 1, clk, rst));
        eTag.push_back(heldReg(b, l, "PASS_TAG_" + num(e), U, clk, rst));
    }
    auto dqValid = stateReg(l, "DQ_VALID", 1, clk, rst);
    auto dq = heldReg(b, l, "DQ", DQ_BITS, clk, rst);
    auto rspValid = stateReg(l, "RSP_VALID", 1, clk, rst);
    auto rsp = heldReg(b, l, "RSP", U + 36, clk, rst); // tag, data, beat, last
    // The stream: a hit line's words, one per answer.
    auto stValid = stateReg(l, "STREAM_VALID", 1, clk, rst);
    auto stInfo = heldReg(b, l, "STREAM", U + SET_BITS + 1, clk, rst); // tag, set, way
    auto stBeat = stateReg(l, "STREAM_BEAT", 3, clk, rst);
    auto hits = stateReg(l, "HITS", 16, clk, rst), misses = stateReg(l, "MISSES", 16, clk, rst), fills = stateReg(l, "FILLS", 16, clk, rst);

    // ---- fields of the head request and the head answer ----
    const auto& in0 = inq.e0.q;
    const auto reqTag = slice(in0, 0, U);
    const P reqWrite = in0[U];
    const auto addr = slice(in0, U + 1, 32);
    const auto reqData = slice(in0, U + 33, 32), reqSize = slice(in0, U + 65, 3), reqSpace = slice(in0, U + 68, 2);
    const auto reqThread = slice(in0, U + 70, 10);
    const auto reqAtom = slice(in0, U + 80, 6);
    const P reqLine = in0[U + 86];
    const auto& mr0 = mrq.e0.q;
    const auto mrTag = slice(mr0, 0, DTB), mrData = slice(mr0, 4, 32), mrBeat = slice(mr0, 36, 3);
    const P mrLast = mr0[39];

    // ---- LOOKUP: hit or miss in the head request's set, and the way a fill would take ----
    Signals lookIn{{"ADDR", addr}};
    for (size_t s = 0; s < SETS; ++s) {
        for (size_t w = 0; w < WAYS; ++w) {
            const std::string n = "_" + num(s) + "_" + num(w);
            lookIn.push_back({"TAG" + n, tagReg[s][w].q});
            lookIn.push_back({"VALID" + n, validReg[s][w].q});
            lookIn.push_back({"RESERVED" + n, reservedReg[s][w].q});
        }
        lookIn.push_back({"LRU_" + num(s), lruReg[s].q});
    }
    const auto look = step(b, l, "LOOKUP", "GpuL2Lookup", lookIn, bitWidths({"HIT", "HIT_WAY", "VICTIM", "VICTIM_OK"}),
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            const auto& a = in.at("ADDR");
            const auto set = slice(a, 6, SET_BITS), tag = slice(a, 10, TAG_BITS_L1);
            V hit, valid, reserved;
            for (size_t w = 0; w < WAYS; ++w) {
                std::vector<V> tags;
                V v, r;
                for (size_t s = 0; s < SETS; ++s) {
                    const std::string n = "_" + std::to_string(s) + "_" + std::to_string(w);
                    tags.push_back(in.at("TAG" + n));
                    v.push_back(in.at("VALID" + n)[0]);
                    r.push_back(in.at("RESERVED" + n)[0]);
                }
                const auto t = select(g, tags, set);
                const P vw = bitAt(g, v, set);
                valid.push_back(vw);
                reserved.push_back(bitAt(g, r, set));
                hit.push_back(g.land({vw, same(g, t, tag)}));
            }
            V lrus;
            for (size_t s = 0; s < SETS; ++s) lrus.push_back(in.at("LRU_" + std::to_string(s))[0]);
            const P lru = bitAt(g, lrus, set);
            // A free way first; else the least recently used one, unless a fill holds it.
            const P free0 = g.land({g.inv(valid[0]), g.inv(reserved[0])});
            const P free1 = g.land({g.inv(valid[1]), g.inv(reserved[1])});
            const P lruHeld = choose(g, lru, V{reserved[0]}, V{reserved[1]})[0];
            const P byLru = choose(g, lruHeld, V{lru}, V{g.inv(lru)})[0];
            V victim = choose(g, free1, V{byLru}, V{g.bit(true)});
            victim = choose(g, free0, victim, V{g.bit(false)});
            const P ok = g.inv(g.land({reserved[0], reserved[1]}));
            return {{"HIT", {g.lor({hit[0], hit[1]})}}, {"HIT_WAY", {hit[1]}}, {"VICTIM", victim}, {"VICTIM_OK", {ok}}};
        });
    auto LK = [&](const char* n) { return look.at(n)[0]; };

    // ---- MISS_MATCH: a miss entry for the head request's line, and a free one ----
    Signals matchIn{{"LINE", slice(addr, 5, LINE_BITS)}};
    for (size_t m = 0; m < MSHRS; ++m) {
        const std::string n = "_" + num(m);
        matchIn.push_back({"VALID" + n, mValid[m].q});
        matchIn.push_back({"ANSWERING" + n, mAnswering[m].q});
        matchIn.push_back({"LINE" + n, mLine[m].q});
        matchIn.push_back({"COUNT" + n, mCount[m].q});
    }
    Widths matchOut = bitWidths({"MATCH", "ROOM", "ANY_FREE", "LINE_BUSY"});
    matchOut.push_back({"MATCH_INDEX", 2});
    matchOut.push_back({"FREE_INDEX", 2});
    matchOut.push_back({"MATCH_COUNT", 4});
    const auto match = step(b, l, "MISS_MATCH", "GpuL2Match", matchIn, matchOut,
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            V filling, busy, free;
            for (size_t m = 0; m < MSHRS; ++m) {
                const std::string n = "_" + std::to_string(m);
                const P v = in.at("VALID" + n)[0];
                const P sameLine = same(g, in.at("LINE" + n), in.at("LINE"));
                busy.push_back(g.land({v, sameLine}));
                filling.push_back(g.land({busy.back(), g.inv(in.at("ANSWERING" + n)[0])}));
                free.push_back(g.inv(v));
            }
            V matchIdx = constantBits(g, 0, 2), freeIdx = constantBits(g, 0, 2);
            V count = constantBits(g, 0, 4);
            for (size_t m = MSHRS; m-- > 0;) {
                const auto k = constantBits(g, m, 2);
                matchIdx = choose(g, filling[m], matchIdx, k);
                count = choose(g, filling[m], count, in.at("COUNT_" + std::to_string(m)));
                freeIdx = choose(g, free[m], freeIdx, k);
            }
            const P room = g.inv(count[3]); // fewer than 8 waiters
            return {{"MATCH", {anyOf(g, filling)}}, {"ROOM", {room}}, {"ANY_FREE", {anyOf(g, free)}}, {"LINE_BUSY", {anyOf(g, busy)}},
                    {"MATCH_INDEX", matchIdx}, {"FREE_INDEX", freeIdx}, {"MATCH_COUNT", count}};
        });
    auto MT = [&](const char* n) { return match.at(n)[0]; };

    // ---- ANSWER_PICK: the first miss entry whose line has arrived, and its next waiter ----
    Signals pickIn;
    for (size_t m = 0; m < MSHRS; ++m) {
        const std::string n = "_" + num(m);
        pickIn.push_back({"VALID" + n, mValid[m].q});
        pickIn.push_back({"ANSWERING" + n, mAnswering[m].q});
        pickIn.push_back({"LINE" + n, mLine[m].q});
        pickIn.push_back({"WAY" + n, mWay[m].q});
        pickIn.push_back({"COUNT" + n, mCount[m].q});
        pickIn.push_back({"NEXT" + n, mNext[m].q});
        pickIn.push_back({"BEAT" + n, mBeat[m].q});
        for (size_t i = 0; i < WAITERS; ++i) pickIn.push_back({"WAITER" + n + "_" + num(i), mWaiter[m][i].q});
    }
    const auto pick = step(b, l, "ANSWER_PICK", "GpuL2AnswerPick", pickIn,
        {{"ANY", 1}, {"M", 2}, {"SET", SET_BITS}, {"WAY", 1}, {"WORD", 3}, {"BYTE", 2}, {"TAG", U}, {"LAST", 1}, {"IS_LINE", 1}, {"BEAT", 3},
         {"BEAT_LAST", 1}},
        [U](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            V answering;
            for (size_t m = 0; m < MSHRS; ++m) {
                const std::string n = "_" + std::to_string(m);
                answering.push_back(g.land({in.at("VALID" + n)[0], in.at("ANSWERING" + n)[0]}));
            }
            V idx = constantBits(g, 0, 2);
            for (size_t m = MSHRS; m-- > 0;) {
                const auto k = constantBits(g, m, 2);
                idx = choose(g, answering[m], idx, k);
            }
            auto of = [&](const std::string& field) {
                std::vector<V> options;
                for (size_t m = 0; m < MSHRS; ++m) options.push_back(in.at(field + "_" + std::to_string(m)));
                return select(g, options, idx);
            };
            const auto line = of("LINE"), way = of("WAY"), count = of("COUNT"), next = of("NEXT"), beat = of("BEAT");
            std::vector<V> waiters;
            for (size_t m = 0; m < MSHRS; ++m) {
                std::vector<V> list;
                for (size_t i = 0; i < WAITERS; ++i) list.push_back(in.at("WAITER_" + std::to_string(m) + "_" + std::to_string(i)));
                waiters.push_back(select(g, list, next));
            }
            const auto w = select(g, waiters, idx);
            const auto nextPlus = increment(g, widen(g, next, 4));
            const P last = same(g, nextPlus, count);
            // A line waiter is answered with the line's 8 words, one per answer.
            const P isLine = w[U + 5];
            const P beatLast = g.lor({g.inv(isLine), matches(g, beat, 7)});
            const auto word = choose(g, isLine, slice(w, U, 3), beat);
            const auto zero2 = constantBits(g, 0, 2);
            const auto byte = choose(g, isLine, slice(w, U + 3, 2), zero2);
            const auto zero3 = constantBits(g, 0, 3);
            return {{"ANY", {anyOf(g, answering)}}, {"M", idx}, {"SET", slice(line, 1, SET_BITS)}, {"WAY", way}, {"WORD", word},
                    {"BYTE", byte}, {"TAG", slice(w, 0, U)}, {"LAST", {g.land({last, beatLast})}}, {"IS_LINE", {isLine}},
                    {"BEAT", choose(g, isLine, zero3, beat)}, {"BEAT_LAST", {beatLast}}};
        });
    auto PK = [&](const char* n) { return pick.at(n)[0]; };

    // ---- READ_HIT, READ_ANSWER: a word of a line (raw, and shifted so the addressed bytes are lowest) ----
    auto readWordAt = [&](const std::string& name, const V& set, const V& way, const V& word, const V& byte) {
        Signals in{{"SET", set}, {"WAY", way}, {"WORD", word}, {"BYTE", byte}};
        for (size_t s = 0; s < SETS; ++s)
            for (size_t w = 0; w < WAYS; ++w)
                for (size_t k = 0; k < WORDS; ++k) in.push_back({"D_" + num((s * WAYS + w) * WORDS + k), dataQ[s][w][k]});
        return step(b, l, name, "GpuL2Read", in, {{"RAW", 32}, {"Y", 32}},
            [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
                constantsFirst(g);
                std::vector<V> all;
                for (size_t i = 0; i < SETS * WAYS * WORDS; ++i) all.push_back(in.at("D_" + std::to_string(i)));
                const auto index = concat(concat(in.at("WORD"), in.at("WAY")), in.at("SET"));
                const auto raw = select(g, all, index);
                std::vector<V> shifted;
                for (size_t k = 0; k < 4; ++k) {
                    V s = slice(raw, 8 * k, 32 - 8 * k);
                    while (s.size() < 32) s.push_back(g.bit(false));
                    shifted.push_back(s);
                }
                return {{"RAW", raw}, {"Y", select(g, shifted, in.at("BYTE"))}};
            },
            "read");
    };
    const auto hitRead = readWordAt("READ_HIT", slice(addr, 6, SET_BITS), {LK("HIT_WAY")}, slice(addr, 2, 3), slice(addr, 0, 2));
    const auto ansRead = readWordAt("READ_ANSWER", pick.at("SET"), pick.at("WAY"), pick.at("WORD"), pick.at("BYTE"));
    const auto zeroByte = constantBits(l, 0, 2);
    const auto streamRead = readWordAt("READ_STREAM", slice(stInfo.q, U, SET_BITS), slice(stInfo.q, U + SET_BITS, 1), stBeat.q, zeroByte);

    // ---- DECIDE: what the L1 does this cycle ----
    V eValidBits;
    for (size_t e = 0; e < ENTRIES; ++e) eValidBits.push_back(eValid[e].q[0]);
    Widths decideOut = bitWidths({"G_ANSWER", "G_PASS", "G_HIT", "ATTACH", "ALLOC", "STORE", "LOCAL", "CONSUME_IN", "SEND", "MR_POP",
                                  "MR_FILL", "FILL_LAST", "STORE_HIT", "DQ_VALID_NEXT", "RSP_VALID_NEXT", "RSP_LOAD", "ATOMIC_HIT",
                                  "G_STREAM", "STREAM_START"});
    decideOut.push_back({"ENTRY", 3});
    const auto dec = step(b, l, "DECIDE", "GpuL2Decide",
        {{"IN_VALID", inq.v0.q}, {"WRITE", {reqWrite}}, {"ATOMIC", {reqAtom[4]}}, {"SPACE", reqSpace}, {"HIT", {LK("HIT")}},
         {"VICTIM_OK", {LK("VICTIM_OK")}},
         {"MATCH", {MT("MATCH")}}, {"ROOM", {MT("ROOM")}}, {"ANY_FREE", {MT("ANY_FREE")}}, {"LINE_BUSY", {MT("LINE_BUSY")}},
         {"ANSWER_ANY", {PK("ANY")}}, {"MR_VALID", mrq.v0.q}, {"MR_TAG", mrTag}, {"MR_LAST", {mrLast}}, {"RSP_VALID", rspValid.q}, {"RSP_READY", {rspReady}},
         {"DQ_VALID", dqValid.q}, {"MREQ_READY", {mreqReady}}, {"ENTRY_VALID", eValidBits}, {"LINE", {reqLine}}, {"STREAM_VALID", stValid.q}},
        decideOut,
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            auto f = [&](const char* n) { return in.at(n)[0]; };
            const P rspFree = g.lor({g.inv(f("RSP_VALID")), f("RSP_READY")});
            const P gAnswer = g.land({f("ANSWER_ANY"), rspFree});
            const auto& mrTag = in.at("MR_TAG");
            const P isFill = g.inv(g.lor({mrTag[2], mrTag[3]})); // tags 0-3: the miss entries' fills
            const P mrFill = g.land({f("MR_VALID"), isFill});
            const P mrPass = g.land({f("MR_VALID"), g.inv(isFill)});
            const P gPass = g.land({g.land({mrPass, rspFree}), g.inv(gAnswer)});
            const P dqFree = g.lor({g.inv(f("DQ_VALID")), f("MREQ_READY")});
            const auto& ev = in.at("ENTRY_VALID");
            V entry = constantBits(g, 0, 3);
            for (size_t e = ENTRIES; e-- > 0;) {
                const auto k = constantBits(g, e, 3);
                entry = choose(g, g.inv(ev[e]), entry, k);
            }
            const P anyEntry = g.inv(allOf(g, ev));
            const P inValid = f("IN_VALID"), write = f("WRITE");
            const P local = matches(g, in.at("SPACE"), 1);
            const P global = g.inv(local);
            // A global atomic takes the store's path (it writes memory) and drops the line.
            const P atomic = f("ATOMIC");
            const P gload = g.land({g.land({inValid, global}), g.inv(g.lor({write, atomic}))});
            const P gstore = g.land({g.land({inValid, global}), g.lor({write, atomic})});
            const P hit = f("HIT");
            // The stream's next word after answers and passes; a line hit starts a stream (when none runs).
            const P streaming = f("STREAM_VALID");
            const P gStream = g.land({g.land({streaming, rspFree}), g.inv(g.lor({gAnswer, gPass}))});
            const P rspForHit = g.land({rspFree, g.inv(anyOf(g, {gAnswer, gPass, gStream}))});
            const P lineReq = f("LINE");
            const P lineHit = g.land({g.land({gload, hit}), g.land({lineReq, g.inv(streaming)})});
            const P wordHit = g.land({g.land({gload, hit}), g.land({g.inv(lineReq), rspForHit})});
            const P gHit = g.lor({lineHit, wordHit});
            const P miss = g.land({gload, g.inv(hit)});
            const P attach = g.land({miss, g.land({f("MATCH"), f("ROOM")})});
            const P canAlloc = g.land({g.land({f("ANY_FREE"), f("VICTIM_OK")}), dqFree});
            const P alloc = g.land({g.land({miss, g.inv(f("MATCH"))}), canAlloc});
            const P passRoom = g.land({dqFree, anyEntry});
            const P store = g.land({g.land({gstore, g.inv(f("LINE_BUSY"))}), passRoom});
            const P localOk = g.land({g.land({inValid, local}), passRoom});
            const P send = anyOf(g, {alloc, store, localOk});
            const P consumeIn = anyOf(g, {gHit, attach, alloc, store, localOk});
            const P stays = g.land({f("DQ_VALID"), g.inv(f("MREQ_READY"))});
            const P rspLoad = anyOf(g, {gAnswer, gPass, gStream, wordHit});
            const P rspStays = g.land({f("RSP_VALID"), g.inv(f("RSP_READY"))});
            return {{"G_ANSWER", {gAnswer}}, {"G_PASS", {gPass}}, {"G_HIT", {gHit}}, {"ATTACH", {attach}}, {"ALLOC", {alloc}},
                    {"STORE", {store}}, {"LOCAL", {localOk}}, {"CONSUME_IN", {consumeIn}}, {"SEND", {send}},
                    {"MR_POP", {g.lor({mrFill, gPass})}}, {"MR_FILL", {mrFill}}, {"FILL_LAST", {g.land({mrFill, f("MR_LAST")})}},
                    {"STORE_HIT", {g.land({g.land({store, hit}), g.inv(atomic)})}}, {"ATOMIC_HIT", {g.land({g.land({store, hit}), atomic})}},
                    {"DQ_VALID_NEXT", {g.lor({send, stays})}}, {"RSP_VALID_NEXT", {g.lor({rspLoad, rspStays})}}, {"RSP_LOAD", {rspLoad}},
                    {"ENTRY", entry}, {"G_STREAM", {gStream}}, {"STREAM_START", {lineHit}}};
        });
    auto DC = [&](const char* n) { return dec.at(n)[0]; };
    wireQueue(b, l, "IN_QUEUE", inq, reqValid, incoming, DC("CONSUME_IN"));
    const auto stream = step(b, l, "STREAM_CONTROL", "GpuL2Stream", {{"VALID", stValid.q}, {"BEAT", stBeat.q}, {"START", {DC("STREAM_START")}},
                                                             {"SENT", {DC("G_STREAM")}}},
        {{"VALID_NEXT", 1}, {"BEAT_NEXT", 3}},
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            const P sent = in.at("SENT")[0], start = in.at("START")[0];
            const P last = g.land({sent, matches(g, in.at("BEAT"), 7)});
            V valid = choose(g, last, in.at("VALID"), V{g.bit(false)});
            valid = choose(g, start, valid, V{g.bit(true)});
            const auto up = increment(g, in.at("BEAT"));
            const auto zero = constantBits(g, 0, 3);
            V beat = choose(g, sent, in.at("BEAT"), up);
            beat = choose(g, start, beat, zero);
            return {{"VALID_NEXT", valid}, {"BEAT_NEXT", beat}};
        });
    setD(l, stValid, stream.at("VALID_NEXT"));
    setD(l, stBeat, stream.at("BEAT_NEXT"));
    setEnable(l, stInfo, DC("STREAM_START"));
    setD(l, stInfo, concat(concat(reqTag, slice(addr, 6, SET_BITS)), V{LK("HIT_WAY")}));
    wireQueue(b, l, "MRSP_QUEUE", mrq, mrspValid, mrIncoming, DC("MR_POP"));

    // ---- DOWN_REQUEST: the downstream request register ----
    const auto down = step(b, l, "DOWN_REQUEST", "GpuL2DownRequest",
        {{"ALLOC", {DC("ALLOC")}}, {"FREE_INDEX", match.at("FREE_INDEX")}, {"ENTRY", dec.at("ENTRY")}, {"WRITE", {reqWrite}}, {"ADDR", addr},
         {"DATA", reqData}, {"SIZE", reqSize}, {"SPACE", reqSpace}, {"THREAD", reqThread}, {"ATOM", reqAtom}},
        {{"DQ", DQ_BITS}},
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            const P alloc = in.at("ALLOC")[0];
            // Pass tags are 4 + entry (4-11): they never meet the fills' tags 0-3.
            V passTag = constantBits(g, 4, 4);
            passTag = add(g, passTag, widen(g, in.at("ENTRY"), 4));
            const auto fillTag = widen(g, in.at("FREE_INDEX"), 4);
            const auto tag = choose(g, alloc, passTag, fillTag);
            const P write = g.land({in.at("WRITE")[0], g.inv(alloc)});
            V lineAddr = in.at("ADDR");
            for (size_t i = 0; i < 5; ++i) lineAddr[i] = g.bit(false);
            const auto a = choose(g, alloc, in.at("ADDR"), lineAddr);
            const auto four = constantBits(g, 4, 3); // a fill reads whole words
            const auto size = choose(g, alloc, in.at("SIZE"), four);
            const auto zeroAtom = constantBits(g, 0, 6);
            const auto atom = choose(g, alloc, in.at("ATOM"), zeroAtom);
            const auto dq = concat(concat(concat(tag, V{write, alloc}), concat(a, in.at("DATA"))),
                                   concat(concat(concat(size, in.at("SPACE")), in.at("THREAD")), atom));
            return {{"DQ", dq}};
        });
    setEnable(l, dq, DC("SEND"));
    setD(l, dq, down.at("DQ"));
    setD(l, dqValid, dec.at("DQ_VALID_NEXT"));

    // ---- PASS entries: a store's or local access's upstream tag, until memory answers ----
    // A pass answer's tag is 4 + its entry.
    auto passIndexOf = [](Logic& g, const V& tag) {
        const auto minusFour = constantBits(g, 16 - 4, 4);
        return slice(add(g, tag, minusFour), 0, 3);
    };
    Signals entryIn{{"MR_TAG", mrTag}};
    for (size_t e = 0; e < ENTRIES; ++e) entryIn.push_back({"TAG_" + num(e), eTag[e].q});
    const auto passTag = step(b, l, "PASS_TAG", "GpuL2PassTag", entryIn, {{"TAG", U}},
        [passIndexOf](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            std::vector<V> tags;
            for (size_t e = 0; e < ENTRIES; ++e) tags.push_back(in.at("TAG_" + std::to_string(e)));
            const auto index = passIndexOf(g, in.at("MR_TAG"));
            return {{"TAG", select(g, tags, index)}};
        }).at("TAG");
    Widths entOut;
    for (size_t e = 0; e < ENTRIES; ++e) entOut.push_back({"VALID_NEXT_" + num(e), 1});
    entOut.push_back({"ALLOC", ENTRIES});
    const auto ent = step(b, l, "PASS_ENTRIES", "GpuL2PassEntries",
        {{"VALID", eValidBits}, {"STORE", {DC("STORE")}}, {"LOCAL", {DC("LOCAL")}}, {"ENTRY", dec.at("ENTRY")}, {"FREE", {DC("G_PASS")}},
         {"MR_TAG", mrTag}},
        entOut,
        [passIndexOf](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            Signals out;
            V alloc;
            const P take = g.lor({in.at("STORE")[0], in.at("LOCAL")[0]});
            const auto freeIndex = passIndexOf(g, in.at("MR_TAG"));
            for (size_t e = 0; e < ENTRIES; ++e) {
                const P taken = g.land({take, matches(g, in.at("ENTRY"), e)});
                const P freed = g.land({in.at("FREE")[0], matches(g, freeIndex, e)});
                const P kept = g.land({in.at("VALID")[e], g.inv(freed)});
                out.push_back({"VALID_NEXT_" + std::to_string(e), {g.lor({kept, taken})}});
                alloc.push_back(taken);
            }
            out.push_back({"ALLOC", alloc});
            return out;
        });
    for (size_t e = 0; e < ENTRIES; ++e) {
        setD(l, eValid[e], ent.at("VALID_NEXT_" + num(e)));
        setEnable(l, eTag[e], ent.at("ALLOC")[e]);
        setD(l, eTag[e], reqTag);
    }

    // ---- RESPONSE: the upstream answer register ----
    const auto resp = step(b, l, "RESPONSE", "GpuL2Response",
        {{"G_ANSWER", {DC("G_ANSWER")}}, {"G_PASS", {DC("G_PASS")}}, {"G_STREAM", {DC("G_STREAM")}}, {"ANSWER_TAG", pick.at("TAG")},
         {"ANSWER_DATA", ansRead.at("Y")}, {"ANSWER_BEAT", pick.at("BEAT")}, {"ANSWER_LAST", {PK("BEAT_LAST")}}, {"PASS_TAG", passTag},
         {"PASS_DATA", mrData}, {"HIT_TAG", reqTag}, {"HIT_DATA", hitRead.at("Y")}, {"STREAM_TAG", slice(stInfo.q, 0, U)},
         {"STREAM_DATA", streamRead.at("Y")}, {"STREAM_BEAT", stBeat.q}},
        {{"RSP", U + 36}},
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            const auto zero3 = constantBits(g, 0, 3);
            const V lastOne{g.bit(true)};
            auto entry = [&](const char* t, const char* d, const V& beat, const V& last) { return concat(concat(in.at(t), in.at(d)), concat(beat, last)); };
            const auto hit = entry("HIT_TAG", "HIT_DATA", zero3, lastOne);
            const auto pass = entry("PASS_TAG", "PASS_DATA", zero3, lastOne);
            const P streamLast = matches(g, in.at("STREAM_BEAT"), 7);
            const auto streamed = entry("STREAM_TAG", "STREAM_DATA", in.at("STREAM_BEAT"), V{streamLast});
            const auto answer = entry("ANSWER_TAG", "ANSWER_DATA", in.at("ANSWER_BEAT"), in.at("ANSWER_LAST"));
            V r = choose(g, in.at("G_STREAM")[0], hit, streamed);
            r = choose(g, in.at("G_PASS")[0], r, pass);
            r = choose(g, in.at("G_ANSWER")[0], r, answer);
            return {{"RSP", r}};
        });
    setEnable(l, rsp, DC("RSP_LOAD"));
    setD(l, rsp, resp.at("RSP"));
    setD(l, rspValid, dec.at("RSP_VALID_NEXT"));

    // ---- the filling entry: which miss entry the head answer belongs to ----
    const auto fillIndex = slice(mrTag, 0, 2);
    Signals fillIn{{"INDEX", fillIndex}};
    for (size_t m = 0; m < MSHRS; ++m) {
        fillIn.push_back({"LINE_" + num(m), mLine[m].q});
        fillIn.push_back({"WAY_" + num(m), mWay[m].q});
    }
    const auto fillInfo = step(b, l, "FILL_INFO", "GpuL2FillInfo", fillIn, {{"LINE", LINE_BITS}, {"WAY", 1}}, selectBody(MSHRS, {"LINE", "WAY"}));
    const P fillLast = DC("FILL_LAST");

    // ---- MISS_k: each miss entry's state; the waiters' registers ----
    const V waiterD = concat(concat(concat(reqTag, slice(addr, 2, 3)), slice(addr, 0, 2)), V{reqLine});
    for (size_t m = 0; m < MSHRS; ++m) {
        const std::string n = "_" + num(m);
        const auto ms = step(b, l, "MISS" + n, "GpuL2Miss",
            {{"ME", constantBits(l, m, 2)}, {"VALID", mValid[m].q}, {"ANSWERING", mAnswering[m].q}, {"COUNT", mCount[m].q}, {"NEXT", mNext[m].q},
             {"ALLOC", {DC("ALLOC")}}, {"FREE_INDEX", match.at("FREE_INDEX")}, {"ATTACH", {DC("ATTACH")}}, {"MATCH_INDEX", match.at("MATCH_INDEX")},
             {"FILL_LAST", {fillLast}}, {"FILL_INDEX", fillIndex}, {"G_ANSWER", {DC("G_ANSWER")}}, {"ANSWER_M", pick.at("M")},
             {"ANSWER_LAST", {PK("LAST")}}, {"BEAT", mBeat[m].q}, {"BEAT_LAST", {PK("BEAT_LAST")}}},
            {{"VALID_NEXT", 1}, {"ANSWERING_NEXT", 1}, {"COUNT_NEXT", 4}, {"NEXT_NEXT", 3}, {"TAKE", 1}, {"WAITER_WE", WAITERS}, {"FREED", 1},
             {"BEAT_NEXT", 3}},
            [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
                constantsFirst(g);
                auto f = [&](const char* n) { return in.at(n)[0]; };
                const auto& me = in.at("ME");
                const P take = g.land({f("ALLOC"), same(g, in.at("FREE_INDEX"), me)});
                const P attach = g.land({f("ATTACH"), same(g, in.at("MATCH_INDEX"), me)});
                const P filled = g.land({f("FILL_LAST"), same(g, in.at("FILL_INDEX"), me)});
                const P answered = g.land({f("G_ANSWER"), same(g, in.at("ANSWER_M"), me)});
                const P freed = g.land({answered, f("ANSWER_LAST")});
                V valid = choose(g, freed, in.at("VALID"), V{g.bit(false)});
                valid = choose(g, take, valid, V{g.bit(true)});
                V answering = choose(g, filled, in.at("ANSWERING"), V{g.bit(true)});
                answering = choose(g, take, answering, V{g.bit(false)});
                const auto& count = in.at("COUNT");
                const auto countUp = increment(g, count);
                V countNext = choose(g, attach, count, countUp);
                const auto one = constantBits(g, 1, 4);
                countNext = choose(g, take, countNext, one);
                // A waiter is done after its last word; the next waiter starts at beat 0.
                const P waiterDone = g.land({answered, f("BEAT_LAST")});
                const auto nextUp = increment(g, in.at("NEXT"));
                V nextNext = choose(g, waiterDone, in.at("NEXT"), nextUp);
                const auto beatUp = increment(g, in.at("BEAT"));
                const auto beat0 = constantBits(g, 0, 3);
                V beatNext = choose(g, answered, in.at("BEAT"), beatUp);
                beatNext = choose(g, g.lor({waiterDone, take}), beatNext, beat0);
                const auto zero3 = constantBits(g, 0, 3);
                nextNext = choose(g, take, nextNext, zero3);
                V we;
                for (size_t i = 0; i < WAITERS; ++i) {
                    const P first = g.land({take, g.bit(i == 0)});
                    const P atCount = g.land({attach, matches(g, slice(count, 0, 3), i)});
                    we.push_back(g.lor({first, atCount}));
                }
                return {{"VALID_NEXT", valid}, {"ANSWERING_NEXT", answering}, {"COUNT_NEXT", countNext}, {"NEXT_NEXT", nextNext},
                        {"TAKE", {take}}, {"WAITER_WE", we}, {"FREED", {freed}}, {"BEAT_NEXT", beatNext}};
            },
            "miss");
        setD(l, mValid[m], ms.at("VALID_NEXT"));
        setD(l, mAnswering[m], ms.at("ANSWERING_NEXT"));
        setD(l, mCount[m], ms.at("COUNT_NEXT"));
        setD(l, mNext[m], ms.at("NEXT_NEXT"));
        setD(l, mBeat[m], ms.at("BEAT_NEXT"));
        setEnable(l, mLine[m], ms.at("TAKE")[0]);
        setD(l, mLine[m], slice(addr, 5, LINE_BITS));
        setEnable(l, mWay[m], ms.at("TAKE")[0]);
        setD(l, mWay[m], look.at("VICTIM"));
        for (size_t i = 0; i < WAITERS; ++i) {
            setEnable(l, mWaiter[m][i], ms.at("WAITER_WE")[i]);
            setD(l, mWaiter[m][i], waiterD);
        }
    }

    // ---- STORE_MERGE: a store's bytes into the word it hits ----
    const auto merged = step(b, l, "STORE_MERGE", "GpuL2StoreMerge",
        {{"OLD", hitRead.at("RAW")}, {"DATA", reqData}, {"SIZE", reqSize}, {"BYTE", slice(addr, 0, 2)}}, {{"Y", 32}},
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            const auto& size = in.at("SIZE");
            const P one = g.lor({matches(g, size, 0), matches(g, size, 1)});
            const P two = g.lor({matches(g, size, 2), matches(g, size, 3)});
            V y;
            for (size_t k = 0; k < 4; ++k) {
                // Byte k of the word takes data byte (k − byte) when it is one of the stored bytes.
                std::vector<V> options;
                V inStore;
                for (size_t off = 0; off < 4; ++off) {
                    const size_t from = (k + 4 - off) % 4;
                    options.push_back(slice(in.at("DATA"), 8 * from, 8));
                    const bool reach1 = from == 0, reach2 = from <= 1, low = k >= off;
                    const P covered = g.lor({g.land({one, g.bit(reach1 && low)}), g.lor({g.land({two, g.bit(reach2 && low)}),
                                                                                         g.land({g.inv(g.lor({one, two})), g.bit(low)})})});
                    inStore.push_back(covered);
                }
                const auto byteHere = select(g, options, in.at("BYTE"));
                const P stored = bitAt(g, inStore, in.at("BYTE"));
                const auto out = choose(g, stored, slice(in.at("OLD"), 8 * k, 8), byteHere);
                y.insert(y.end(), out.begin(), out.end());
            }
            return {{"Y", y}};
        });

    // ---- LINE_s_w: each line's word writes (a fill's word, or a store hit) ----
    for (size_t s = 0; s < SETS; ++s)
        for (size_t w = 0; w < WAYS; ++w) {
            const std::string n = "_" + num(s) + "_" + num(w);
            Widths out;
            for (size_t k = 0; k < WORDS; ++k) {
                out.push_back({"WE_" + num(k), 1});
                out.push_back({"D_" + num(k), 32});
            }
            const auto lw = step(b, l, "LINE" + n, "GpuL2LineWrite",
                {{"ME_SET", constantBits(l, s, SET_BITS)}, {"ME_WAY", constantBits(l, w, 1)}, {"FILL", {DC("MR_FILL")}},
                 {"FILL_SET", slice(fillInfo.at("LINE"), 1, SET_BITS)}, {"FILL_WAY", fillInfo.at("WAY")}, {"BEAT", mrBeat}, {"BEAT_DATA", mrData},
                 {"STORE", {DC("STORE_HIT")}}, {"STORE_SET", slice(addr, 6, SET_BITS)}, {"STORE_WAY", {LK("HIT_WAY")}}, {"STORE_WORD", slice(addr, 2, 3)},
                 {"MERGED", merged.at("Y")}},
                out,
                [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
                    constantsFirst(g);
                    const P fillHere = g.land({in.at("FILL")[0], g.land({same(g, in.at("FILL_SET"), in.at("ME_SET")), same(g, in.at("FILL_WAY"), in.at("ME_WAY"))})});
                    const P storeHere =
                        g.land({in.at("STORE")[0], g.land({same(g, in.at("STORE_SET"), in.at("ME_SET")), same(g, in.at("STORE_WAY"), in.at("ME_WAY"))})});
                    Signals out;
                    for (size_t k = 0; k < WORDS; ++k) {
                        const P fillWord = g.land({fillHere, matches(g, in.at("BEAT"), k)});
                        const P storeWord = g.land({storeHere, matches(g, in.at("STORE_WORD"), k)});
                        out.push_back({"WE_" + std::to_string(k), {g.lor({fillWord, storeWord})}});
                        out.push_back({"D_" + std::to_string(k), choose(g, fillWord, in.at("MERGED"), in.at("BEAT_DATA"))});
                    }
                    return out;
                },
                "line");
            for (size_t k = 0; k < WORDS; ++k) {
                wireWord(l, lw.at("WE_" + num(k)), dataPart[s][w][k], "WE");
                wireWord(l, lw.at("D_" + num(k)), dataPart[s][w][k], "D");
            }
        }

    // ---- SET_s: valid, reserved, tag and LRU bits of each set ----
    Signals freedIn{{"G_ANSWER", {DC("G_ANSWER")}}, {"ANSWER_LAST", {PK("LAST")}}, {"ANSWER_M", pick.at("M")}};
    for (size_t m = 0; m < MSHRS; ++m) {
        freedIn.push_back({"LINE_" + num(m), mLine[m].q});
        freedIn.push_back({"WAY_" + num(m), mWay[m].q});
    }
    for (size_t s = 0; s < SETS; ++s) {
        const std::string n = "_" + num(s);
        Signals in{{"ME", constantBits(l, s, SET_BITS)}, {"ADDR_SET", slice(addr, 6, SET_BITS)}, {"ALLOC", {DC("ALLOC")}}, {"VICTIM", look.at("VICTIM")},
                   {"HIT", {DC("G_HIT")}}, {"STORE_HIT", {DC("STORE_HIT")}}, {"ATOMIC_HIT", {DC("ATOMIC_HIT")}}, {"HIT_WAY", {LK("HIT_WAY")}},
                   {"FILL_LAST", {fillLast}},
                   {"FILL_SET", slice(fillInfo.at("LINE"), 1, SET_BITS)}, {"FILL_WAY", fillInfo.at("WAY")}, {"LRU", lruReg[s].q}};
        for (size_t w = 0; w < WAYS; ++w) {
            in.push_back({"VALID_" + num(w), validReg[s][w].q});
            in.push_back({"RESERVED_" + num(w), reservedReg[s][w].q});
        }
        in.insert(in.end(), freedIn.begin(), freedIn.end());
        Widths out{{"LRU_NEXT", 1}};
        for (size_t w = 0; w < WAYS; ++w) {
            out.push_back({"VALID_NEXT_" + num(w), 1});
            out.push_back({"RESERVED_NEXT_" + num(w), 1});
            out.push_back({"TAG_WE_" + num(w), 1});
        }
        const auto su = step(b, l, "SET" + n, "GpuL2Set", in, out,
            [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
                constantsFirst(g);
                auto f = [&](const std::string& n) { return in.at(n)[0]; };
                const auto& me = in.at("ME");
                const P here = same(g, in.at("ADDR_SET"), me);
                const P allocHere = g.land({f("ALLOC"), here});
                const P touchHere = g.land({g.lor({f("HIT"), f("STORE_HIT")}), here});
                const P lastAnswer = g.land({f("G_ANSWER"), f("ANSWER_LAST")});
                const P fillHere = g.land({f("FILL_LAST"), same(g, in.at("FILL_SET"), me)});
                Signals out;
                // LRU: the way not used last.
                V lru = in.at("LRU");
                lru = choose(g, touchHere, lru, V{g.inv(f("HIT_WAY"))});
                lru = choose(g, allocHere, lru, V{g.inv(f("VICTIM"))});
                out.push_back({"LRU_NEXT", lru});
                for (size_t w = 0; w < WAYS; ++w) {
                    const P wayIs = w ? f("VICTIM") : g.inv(f("VICTIM"));
                    const P fillWay = w ? f("FILL_WAY") : g.inv(f("FILL_WAY"));
                    const P evict = g.land({allocHere, wayIs});
                    const P filled = g.land({fillHere, fillWay});
                    V freedHere;
                    for (size_t m = 0; m < MSHRS; ++m) {
                        const std::string k = "_" + std::to_string(m);
                        const P sameSet = same(g, slice(in.at("LINE" + k), 1, SET_BITS), me);
                        const P sameWay = w ? f("WAY" + k) : g.inv(f("WAY" + k));
                        const P freed = g.land({lastAnswer, matches(g, in.at("ANSWER_M"), m)});
                        freedHere.push_back(g.land({freed, g.land({sameSet, sameWay})}));
                    }
                    // An atomic drops the line it hits (memory holds the new word).
                    const P hitWayIs = w ? f("HIT_WAY") : g.inv(f("HIT_WAY"));
                    const P dropped = g.land({g.land({f("ATOMIC_HIT"), here}), hitWayIs});
                    V valid = choose(g, g.lor({evict, dropped}), in.at("VALID_" + std::to_string(w)), V{g.bit(false)});
                    valid = choose(g, filled, valid, V{g.bit(true)});
                    V reserved = choose(g, anyOf(g, freedHere), in.at("RESERVED_" + std::to_string(w)), V{g.bit(false)});
                    reserved = choose(g, evict, reserved, V{g.bit(true)});
                    out.push_back({"VALID_NEXT_" + std::to_string(w), valid});
                    out.push_back({"RESERVED_NEXT_" + std::to_string(w), reserved});
                    out.push_back({"TAG_WE_" + std::to_string(w), {filled}});
                }
                return out;
            },
            "set");
        setD(l, lruReg[s], su.at("LRU_NEXT"));
        for (size_t w = 0; w < WAYS; ++w) {
            setD(l, validReg[s][w], su.at("VALID_NEXT_" + num(w)));
            setD(l, reservedReg[s][w], su.at("RESERVED_NEXT_" + num(w)));
            setEnable(l, tagReg[s][w], su.at("TAG_WE_" + num(w))[0]);
            setD(l, tagReg[s][w], slice(fillInfo.at("LINE"), 1 + SET_BITS, TAG_BITS_L1));
        }
    }

    // ---- COUNTERS ----
    const auto counters = step(b, l, "COUNTERS", "GpuL2Counters",
        {{"HIT", {DC("G_HIT")}}, {"ATTACH", {DC("ATTACH")}}, {"FILL", {DC("ALLOC")}}, {"HITS", hits.q}, {"MISSES", misses.q},
         {"FILLS", fills.q}},
        {{"HITS", 16}, {"MISSES", 16}, {"FILLS", 16}},
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            Signals out;
            const P miss = g.lor({in.at("ATTACH")[0], in.at("FILL")[0]});
            for (auto [n, when] : std::initializer_list<std::pair<const char*, P>>{{"HITS", in.at("HIT")[0]}, {"MISSES", miss}, {"FILLS", in.at("FILL")[0]}}) {
                const auto up = increment(g, in.at(n));
                out.push_back({n, choose(g, when, in.at(n), up)});
            }
            return out;
        });
    setD(l, hits, counters.at("HITS"));
    setD(l, misses, counters.at("MISSES"));
    setD(l, fills, counters.at("FILLS"));

    // ---- outputs: registers only (the register rule) ----
    const P inReady = l.inv(inq.v1.q[0]);
    driveWord(l, {inReady}, *this, "REQ_READY");
    driveWord(l, rspValid.q, *this, "RSP_VALID");
    driveWord(l, slice(rsp.q, 0, U), *this, "RSP_TAG");
    driveWord(l, slice(rsp.q, U, 32), *this, "RSP_DATA");
    driveWord(l, slice(rsp.q, U + 32, 3), *this, "RSP_BEAT");
    driveWord(l, slice(rsp.q, U + 35, 1), *this, "RSP_LAST");
    driveWord(l, dqValid.q, *this, "MREQ_VALID");
    driveWord(l, slice(dq.q, 0, 4), *this, "MREQ_TAG");
    driveWord(l, slice(dq.q, 4, 1), *this, "MREQ_WRITE");
    driveWord(l, slice(dq.q, 5, 1), *this, "MREQ_LINE");
    driveWord(l, slice(dq.q, 6, 32), *this, "MREQ_ADDR");
    driveWord(l, slice(dq.q, 38, 32), *this, "MREQ_DATA");
    driveWord(l, slice(dq.q, 70, 3), *this, "MREQ_SIZE");
    driveWord(l, slice(dq.q, 73, 2), *this, "MREQ_SPACE");
    driveWord(l, slice(dq.q, 75, 10), *this, "MREQ_THREAD");
    driveWord(l, slice(dq.q, 85, 6), *this, "MREQ_ATOM");
    const P mrReady = l.inv(mrq.v1.q[0]);
    driveWord(l, {mrReady}, *this, "MRSP_READY");
    driveWord(l, hits.q, *this, "HITS");
    driveWord(l, misses.q, *this, "MISSES");
    driveWord(l, fills.q, *this, "FILLS");
    l.finish();
}

} // namespace circuit::gpu_hw

namespace circuit::families {
namespace {
template <size_t U> const ComponentFamily& l2Family() {
    static const std::string id = "gpu.l2.u" + std::to_string(U);
    static const std::string type = "GpuL2<" + std::to_string(U) + ">";
    static const ComponentFamily family{id, type, [](IOComponent* p) { circuit::gpu_hw::l2Pins(p, U); },
        [](const std::string& n, const std::shared_ptr<BuildContext>& c) { return Component::createWithContext<circuit::gpu_hw::GpuL2>(c, n, U); },
        nullptr};
    return family;
}
} // namespace
const ComponentFamily& gpuL2(size_t upstreamTagBits) {
    if (upstreamTagBits == 5) return l2Family<5>();
    if (upstreamTagBits == 6) return l2Family<6>();
    throw std::invalid_argument("GpuL2: the instances take 5 or 6 upstream tag bits (4 and an SM's number)");
}
} // namespace circuit::families
