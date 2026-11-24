#pragma once
// Helpers and named-step bodies shared by the GPU cores (stage 8's
// GpuSimtCore and stage 9's GpuSubPartition): each rule has one owner, and a
// step built from the same body under the same type shares one compiled program.
#include "../float/FloatLogic.hpp"
#include "components/selection/ComponentCatalog.hpp"
#include "gpu/GpuIsa.hpp"
#include "gpu/GpuReferenceSimulator.hpp"
#include "modules/storage/Register.hpp"

namespace circuit::gpu_hw::core_parts {

using namespace circuit::floating::detail;
using circuit::gpu::Op;


// A register whose input is wired after its output is used (state).
struct StateReg {
    std::vector<std::shared_ptr<IOComponent>> parts;
    std::vector<size_t> widths, takes;
    V q;
};
inline StateReg stateReg(Logic& l, const std::string& name, size_t width, P clk, P rst) {
    StateReg r;
    const P one = l.bit(true);
    for (size_t first = 0, k = 0; first < width; ++k) {
        const size_t take = std::min<size_t>(32, width - first);
        const size_t w = take <= 5 ? take : take <= 8 ? 8 : take <= 16 ? 16 : 32;
        auto reg = l.reg(width <= 32 ? name : name + "_" + std::to_string(k), w, clk, rst, one);
        const auto bits = l.split(reg->getOutputPinDynamic("Q"));
        r.q.insert(r.q.end(), bits.begin(), bits.begin() + take);
        r.parts.push_back(reg);
        r.widths.push_back(w);
        r.takes.push_back(take);
        first += take;
    }
    return r;
}
inline void setD(Logic& l, const StateReg& r, const V& d) {
    if (d.size() != r.q.size()) throw std::logic_error("GPU core: state register width mismatch");
    for (size_t i = 0, first = 0; i < r.parts.size(); ++i) {
        const auto word = widen(l, slice(d, first, r.takes[i]), r.widths[i]);
        l.wire(l.join(word), r.parts[i]->getInputPinDynamic("D"));
        first += r.takes[i];
    }
}

inline P matches(Logic& l, const V& bits, uint64_t value) {
    V t;
    for (size_t i = 0; i < bits.size(); ++i) t.push_back((value >> i & 1) ? bits[i] : l.inv(bits[i]));
    return allOf(l, t);
}
inline P isOp(Logic& l, const V& opcode, Op op) { return matches(l, opcode, uint64_t(op)); }
inline P anyOp(Logic& l, const V& opcode, std::initializer_list<Op> ops) {
    V hits;
    for (Op op : ops) hits.push_back(isOp(l, opcode, op));
    return anyOf(l, hits);
}
// options[index] (options padded with the last).
inline V select(Logic& l, std::vector<V> options, const V& index) {
    for (size_t k = 0; options.size() > 1; ++k) {
        if (k >= index.size()) return options[0];
        std::vector<V> next;
        for (size_t i = 0; i < options.size(); i += 2)
            next.push_back(i + 1 < options.size() ? choose(l, index[k], options[i], options[i + 1]) : options[i]);
        options = std::move(next);
    }
    return options[0];
}
inline P bitAt(Logic& l, const V& bits, const V& index) {
    std::vector<V> options;
    for (const auto& b : bits) options.push_back({b});
    return select(l, options, index)[0];
}
inline V add(Logic& l, const V& a, const V& b) { return slice(addWide(l, a, b, l.bit(false)), 0, a.size()); }
inline V increment(Logic& l, const V& a) { return slice(addWide(l, a, constantBits(l, 0, a.size()), l.bit(true)), 0, a.size()); }
inline V decrementOrZero(Logic& l, const V& a) {
    const auto [d, noBorrow] = subtractWide(l, a, constantBits(l, 1, a.size()));
    return choose(l, noBorrow, constantBits(l, 0, a.size()), d);
}
inline V andWith(Logic& l, const V& bits, P b) { return gateWithBit(l, GateKind::And, bits, b); }
inline V orWords(Logic& l, const V& a, const V& b) { return gateWords(l, GateKind::Or, a, b); }
inline V andWords(Logic& l, const V& a, const V& b) { return gateWords(l, GateKind::And, a, b); }
inline V notWord(Logic& l, const V& a) { return invertAll(l, a); }

constexpr size_t STACK_DEPTH = 8;
constexpr size_t CONST_WORDS = 128; // constant bank 0: bytes 0-511
constexpr size_t CONST_GROUP = 16;  // words per read group
enum Kind : uint64_t { SYNC_ENTRY = 0, DIV_ENTRY = 1, BRK_ENTRY = 2 };

// The two constants before anything else: Logic creates them on first use,
// and a first use inside a call's arguments would make their names depend
// on the compiler's argument order.
inline void constantsFirst(Logic& l) {
    l.bit(false);
    l.bit(true);
}

// A 32-bit register whose enable and data are wired later.
inline std::shared_ptr<IOComponent> wordRegister(Logic& l, ComponentBuilder& b, const std::string& name, P clk, P rst, P enable) {
    auto word = part(b, families::registerWord(32), name);
    l.wire(clk, word->getInputPin("CLK"));
    l.wire(rst, word->getInputPin("RST"));
    l.wire(enable, word->getInputPin("WE"));
    return word;
}

// One-bit outputs of a step, by name.
inline Widths bitWidths(std::initializer_list<const char*> names) {
    Widths w;
    for (const char* n : names) w.emplace_back(n, 1);
    return w;
}

inline size_t log2Exact(size_t n) {
    size_t b = 0;
    while ((size_t(1) << b) < n) ++b;
    return b;
}


// The DECODE step's outputs: what kind of instruction IR holds. With
// `shared` (stage 10's sub-partition), also SHARED_OP (LDS, STS) and
// PORT_MEM (a load or store through the data port).
inline Widths decodeOutputs(bool shared = false) {
    Widths w = bitWidths({"INT", "FP", "SLOW", "S2R", "SHFL", "VOTE", "XBAR", "LDC", "LOAD", "STORE", "MEM", "BRA", "EXIT", "SSY", "PBK",
                   "SYNC", "BRK", "BAR", "CONTROL", "LOCAL_OP", "GENERIC_OP", "WRITES_PRED", "WRITES_RD", "RD_RZ", "RA_RZ", "RB_RZ",
                   "RC_RZ", "B_IMM", "B_CONST", "GUARDED", "U8", "S8", "U16", "S16", "UNKNOWN", "REG_BEYOND", "WIDE_MEM",
                   "CONST_BAD", "MUFU_BAD", "DECODE_FAULT"});
    if (shared) {
        w.push_back({"SHARED_OP", 1});
        w.push_back({"PORT_MEM", 1});
        // Stage 11: atomics. ATOM: operation (bits 0-3), atomic (4), signed (5);
        // SIZE_CODE: the access size (32 bits for an atomic).
        w.push_back({"ATOMIC", 1});
        w.push_back({"ATOM", 6});
        w.push_back({"SIZE_CODE", 3});
    }
    return w;
}

// With `shared`, LDS and STS are loads and stores of the shared window (32
// bits only: another size is an access size not built, WIDE_MEM). With
// `tensor` (a 32-thread sub-partition, stage 11), HMMA is a slow instruction.
inline StepBody decodeBody(size_t aw, bool shared = false, bool tensor = false) {
    return [aw, shared, tensor](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            const auto& I = in.at("IR");
            const auto opcode = slice(I, 0, 12), guardIdx = slice(I, 12, 3);
            const P guardNeg = I[15];
            const auto rd = slice(I, 16, 8), ra = slice(I, 24, 8), bField = slice(I, 32, 32), rc = slice(I, 64, 8);
            const auto bForm = slice(I, 72, 2), mods = slice(I, 86, gpu::MODIFIER_BITS);
            const auto rb = slice(bField, 0, 8);
            const P bReg = matches(g, bForm, 0), bImm = matches(g, bForm, 1), bConst = matches(g, bForm, 2);
            const P isInt = anyOp(g, opcode, {Op::IADD3, Op::IMAD, Op::LEA, Op::LOP3, Op::SHF, Op::ISETP, Op::IMNMX, Op::POPC, Op::FLO,
                                              Op::SEL, Op::FSEL, Op::MOV, Op::PLOP3});
            const P isFp = anyOp(g, opcode, {Op::FADD, Op::FMUL, Op::FFMA, Op::FSETP, Op::FMNMX});
            P isSlow = anyOp(g, opcode, {Op::FDIV, Op::FSQRT, Op::MUFU, Op::I2F, Op::F2I});
            if (tensor) isSlow = g.lor({isSlow, isOp(g, opcode, Op::HMMA)});
            const P isS2R = isOp(g, opcode, Op::S2R), isShfl = isOp(g, opcode, Op::SHFL), isVote = isOp(g, opcode, Op::VOTE);
            const P isXbar = anyOf(g, {isS2R, isShfl, isVote});
            const P isLdc = isOp(g, opcode, Op::LDC);
            // With `shared`, ATOMG and ATOMS are loads (they return the old word) and RED a store.
            const P isLoad = shared ? anyOp(g, opcode, {Op::LDG, Op::LDL, Op::LD, Op::LDS, Op::ATOMG, Op::ATOMS})
                                    : anyOp(g, opcode, {Op::LDG, Op::LDL, Op::LD});
            const P isStore = shared ? anyOp(g, opcode, {Op::STG, Op::STL, Op::ST, Op::STS, Op::RED}) : anyOp(g, opcode, {Op::STG, Op::STL, Op::ST});
            const P isMem = anyOf(g, {isLoad, isStore, isLdc});
            const P isBra = isOp(g, opcode, Op::BRA), isExit = isOp(g, opcode, Op::EXIT), isSsy = isOp(g, opcode, Op::SSY);
            const P isPbk = isOp(g, opcode, Op::PBK), isSync = isOp(g, opcode, Op::SYNC), isBrk = isOp(g, opcode, Op::BRK);
            const P isBar = isOp(g, opcode, Op::BAR), isNop = anyOp(g, opcode, {Op::NOP, Op::MEMBAR});
            const P isControl = anyOf(g, {isBra, isExit, isSsy, isPbk, isSync, isBrk, isBar, isNop});
            const P known = anyOf(g, {isInt, isFp, isSlow, isXbar, isMem, isControl});
            const P writesPred = anyOp(g, opcode, {Op::ISETP, Op::PLOP3, Op::FSETP, Op::SHFL, Op::VOTE});
            const P writesAny = anyOf(g, {isInt, isFp, isSlow, isXbar, isLoad, isLdc});
            const P writesOnlyPred = anyOp(g, opcode, {Op::ISETP, Op::PLOP3, Op::FSETP});
            const P writesRd = g.land({writesAny, g.inv(writesOnlyPred)});
            const P raRz = matches(g, ra, 255), rbRz = matches(g, rb, 255), rcRz = matches(g, rc, 255), rdRz = matches(g, rd, 255);
            // A register beyond R (RZ excepted) is a fault.
            auto beyond = [&](const V& r, P rz) {
                const P high = anyOf(g, slice(r, aw, 8 - aw));
                return g.land({g.inv(rz), high});
            };
            const P rdBeyond = beyond(rd, rdRz), raBeyond = beyond(ra, raRz), rcBeyond = beyond(rc, rcRz), rbBeyond = beyond(rb, rbRz);
            const P regBeyond = anyOf(g, {rdBeyond, raBeyond, rcBeyond, g.land({bReg, rbBeyond})});
            auto memSizeCode = slice(mods, 0, 3);
            P isAtomic = nullptr, atomBad = nullptr;
            if (shared) {
                // An atomic's modifiers are its operation and type; it is 32 bits wide.
                isAtomic = anyOp(g, opcode, {Op::ATOMG, Op::ATOMS, Op::RED});
                const auto atomOp = slice(mods, 0, 4), atomType = slice(mods, 4, 3);
                const P typeOk = g.lor({matches(g, atomType, 0), matches(g, atomType, 1)});
                const P opHigh = g.land({atomOp[3], anyOf(g, slice(atomOp, 0, 3))}); // 9 (CAS) and above
                atomBad = g.land({isAtomic, g.lor({g.inv(typeOk), opHigh})});
                const auto word = constantBits(g, 4, 3);
                memSizeCode = choose(g, isAtomic, memSizeCode, word);
            }
            P wideMem = g.land({isMem, g.lor({matches(g, memSizeCode, 5), matches(g, memSizeCode, 6)})});
            P isSharedOp = nullptr;
            if (shared) {
                isSharedOp = anyOp(g, opcode, {Op::LDS, Op::STS, Op::ATOMS});
                const P notWord = g.inv(matches(g, memSizeCode, 4));
                wideMem = g.lor({wideMem, g.land({isSharedOp, notWord})});
                wideMem = g.lor({wideMem, atomBad});
            }
            const P constHigh = g.lor({anyOf(g, slice(bField, 16, 5)), anyOf(g, slice(bField, 9, 7))});
            const P constBad = g.land({bConst, constHigh});
            const auto mufuFn = slice(mods, 0, 4);
            // RCP and SQRT; with `shared` (stage 11's special-function unit) also EX2, LG2 and RSQ.
            const P mufuKnown = shared ? anyOf(g, {matches(g, mufuFn, 4), matches(g, mufuFn, 8), matches(g, mufuFn, 2), matches(g, mufuFn, 3),
                                                   matches(g, mufuFn, 5)})
                                       : g.lor({matches(g, mufuFn, 4), matches(g, mufuFn, 8)});
            const P mufuBad = g.land({isOp(g, opcode, Op::MUFU), g.inv(mufuKnown)});
            const P unknown = g.inv(known);
            const P decodeFault = anyOf(g, {unknown, regBeyond, wideMem, constBad, mufuBad});
            const P alwaysTrue = g.land({matches(g, guardIdx, 7), g.inv(guardNeg)});
            Signals out{{"INT", {isInt}}, {"FP", {isFp}}, {"SLOW", {isSlow}}, {"S2R", {isS2R}}, {"SHFL", {isShfl}}, {"VOTE", {isVote}},
                    {"XBAR", {isXbar}}, {"LDC", {isLdc}}, {"LOAD", {isLoad}}, {"STORE", {isStore}}, {"MEM", {isMem}},
                    {"BRA", {isBra}}, {"EXIT", {isExit}}, {"SSY", {isSsy}}, {"PBK", {isPbk}}, {"SYNC", {isSync}},
                    {"BRK", {isBrk}}, {"BAR", {isBar}}, {"CONTROL", {isControl}},
                    {"LOCAL_OP", {anyOp(g, opcode, {Op::LDL, Op::STL})}}, {"GENERIC_OP", {anyOp(g, opcode, {Op::LD, Op::ST})}},
                    {"WRITES_PRED", {writesPred}}, {"WRITES_RD", {writesRd}}, {"RD_RZ", {rdRz}}, {"RA_RZ", {raRz}},
                    {"RB_RZ", {rbRz}}, {"RC_RZ", {rcRz}}, {"B_IMM", {bImm}}, {"B_CONST", {bConst}},
                    {"GUARDED", {g.inv(alwaysTrue)}}, {"U8", {matches(g, memSizeCode, 0)}}, {"S8", {matches(g, memSizeCode, 1)}},
                    {"U16", {matches(g, memSizeCode, 2)}}, {"S16", {matches(g, memSizeCode, 3)}}, {"UNKNOWN", {unknown}},
                    {"REG_BEYOND", {regBeyond}}, {"WIDE_MEM", {wideMem}}, {"CONST_BAD", {constBad}}, {"MUFU_BAD", {mufuBad}},
                    {"DECODE_FAULT", {decodeFault}}};
            if (shared) {
                out.push_back({"SHARED_OP", {isSharedOp}});
                out.push_back({"PORT_MEM", {g.land({isMem, g.inv(isSharedOp)})}});
                out.push_back({"ATOMIC", {isAtomic}});
                const P isSigned = matches(g, slice(mods, 4, 3), 1);
                out.push_back({"ATOM", concat(slice(mods, 0, 4), V{isAtomic, isSigned})});
                out.push_back({"SIZE_CODE", memSizeCode});
            }
            return out;
        };
}

inline StepBody laneInputsBody(size_t passes) {
    return [passes](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
                Signals out;
                for (const char* name : {"A", "B", "C", "PS", "PQ", "PR"}) {
                    std::vector<V> options;
                    for (size_t k = 0; k < passes; ++k) options.push_back(in.at(std::string(name) + "_" + std::to_string(k)));
                    out.push_back({name, select(g, options, in.at("PASS"))});
                }
                return out;
            };
}

inline StepBody memoryBody() {
    return [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            const auto raw = add(g, in.at("A"), in.at("B_FIELD"));
            const P genericOp = in.at("GENERIC_OP")[0];
            const P inLocalWindow = matches(g, slice(raw, 24, 8), gpu::LOCAL_WINDOW >> 24);
            const P inSharedWindow = matches(g, slice(raw, 24, 8), gpu::SHARED_WINDOW >> 24);
            const P genericLocal = g.land({genericOp, inLocalWindow});
            const P local = g.lor({in.at("LOCAL_OP")[0], genericLocal});
            auto addr = raw;
            const P keepHigh = g.inv(genericLocal);
            for (size_t i = 24; i < 32; ++i) addr[i] = g.land({raw[i], keepHigh});
            const P memHere = g.land({in.at("IN_EXEC")[0], in.at("MEM")[0]});
            const P isLdc = in.at("LDC")[0], threadExec = in.at("THREAD_EXEC")[0];
            const P request = g.land({g.land({memHere, threadExec}), g.inv(isLdc)});
            const P fault = g.land({request, g.land({genericOp, inSharedWindow})});
            // LDC: a 32-bit constant in bank 0's bytes 0-511.
            const P ldcOutside = g.lor({anyOf(g, slice(raw, 9, 23)), anyOf(g, slice(raw, 0, 2))});
            const P ldcFault = g.land({g.land({memHere, g.land({isLdc, threadExec})}), ldcOutside});
            return {{"ADDR", addr}, {"LOCAL", {local}}, {"REQUEST", {request}}, {"WRITE", {g.land({request, in.at("STORE")[0]})}},
                    {"FAULT", {fault}}, {"LDC_INDEX", slice(raw, 2, 7)}, {"LDC_FAULT", {ldcFault}}};
        };
}

inline StepBody loadBody() {
    return [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            const auto& data = in.at("DATA");
            const P s8 = in.at("S8")[0], s16 = in.at("S16")[0];
            V b8 = slice(data, 0, 8), b16 = slice(data, 0, 16);
            const P sign8 = g.land({s8, data[7]}), sign16 = g.land({s16, data[15]});
            while (b8.size() < 32) b8.push_back(sign8);
            while (b16.size() < 32) b16.push_back(sign16);
            const P is8 = g.lor({in.at("U8")[0], s8}), is16 = g.lor({in.at("U16")[0], s16});
            const auto wide = choose(g, is16, data, b16);
            const auto loaded = choose(g, is8, wide, b8);
            const auto& ldcValue = in.at("LDC_VALUE");
            return {{"Y", choose(g, in.at("LDC")[0], loaded, ldcValue)}};
        };
}

inline StepBody crossbarBody(size_t W) {
    return [W](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            const P zero = g.bit(false), one = g.bit(true);
            const auto& exec = in.at("EXEC");
            const auto& mods = in.at("MODS");
            std::vector<V> aVal;
            for (size_t t = 0; t < W; ++t) aVal.push_back(in.at("A_" + std::to_string(t)));
            const auto sr = slice(mods, 0, 8);
            // VOTE over the executing threads.
            V votes, allTerms;
            for (size_t t = 0; t < W; ++t) votes.push_back(g.land({exec[t], in.at("PS_" + std::to_string(t))[0]}));
            for (size_t t = 0; t < W; ++t) allTerms.push_back(g.lor({g.inv(exec[t]), in.at("PS_" + std::to_string(t))[0]}));
            const P anyVote = anyOf(g, votes);
            const P allVote = allOf(g, allTerms);
            const auto voteMode = slice(mods, 0, 2);
            const auto allOrAny = choose(g, voteMode[0], V{allVote}, V{anyVote});
            const V equal{g.lor({allVote, g.inv(anyVote)})};
            const P voteResult = choose(g, voteMode[1], allOrAny, equal)[0];
            const auto ballot = widen(g, votes, 32);
            const auto mode = slice(mods, 0, 2);
            const auto clamp = slice(mods, 2, 13);
            const auto cval = slice(clamp, 0, 5), segmask = slice(clamp, 8, 5);
            const auto notSegmask = notWord(g, segmask);
            const P isS2R = in.at("S2R")[0], isShfl = in.at("SHFL")[0], isVote = in.at("VOTE")[0];
            const size_t lw = log2Exact(W);
            Signals out;
            for (size_t t = 0; t < W; ++t) {
                const std::string n = std::to_string(t);
                const auto lane = constantBits(g, t, 5);
                const auto laneNumber = constantBits(g, t, 32);
                const auto sel = select(g, {laneNumber, in.at("TID_X_" + n), in.at("TID_Y_" + n), in.at("TID_Z_" + n), in.at("CTAID_X"),
                                            in.at("CTAID_Y"), in.at("CTAID_Z"), in.at("CLOCK")},
                                        slice(sr, 0, 3));
                // SHFL: PTX's rule (lanes of 5 bits).
                const auto& bv = in.at("B_" + n);
                const auto minLane = andWords(g, lane, segmask);
                const auto maxLane = orWords(g, minLane, andWords(g, cval, notSegmask));
                const auto idxJ = orWords(g, minLane, andWords(g, bv, notSegmask));
                const auto lane6 = widen(g, lane, 6);
                const auto bv6 = widen(g, bv, 6);
                const auto notBv6 = invertAll(g, bv6);
                const auto upJ6 = slice(addWide(g, lane6, notBv6, one), 0, 6); // lane − b
                const P upNegative = upJ6[5];
                const auto downJ6 = slice(addWide(g, lane6, bv6, zero), 0, 6);
                const auto bflyJ = gateWords(g, GateKind::Xor, lane, bv);
                const auto max6 = widen(g, maxLane, 6);
                // j <= maxLane: no borrow of maxLane − j.
                auto le = [&](const V& j6) { return subtractWide(g, max6, j6).second; };
                auto ge = [&](const V& j6) { return subtractWide(g, j6, max6).second; };
                const auto idx6 = widen(g, idxJ, 6);
                const auto bfly6 = widen(g, bflyJ, 6);
                const P pIdx = le(idx6), pDown = le(downJ6), pBfly = le(bfly6);
                const P upInRange = ge(upJ6);
                const P pUp = g.land({g.inv(upNegative), upInRange});
                const auto j6 = select(g, {idx6, upJ6, downJ6, bfly6}, mode);
                const P pv = select(g, {{pIdx}, {pUp}, {pDown}, {pBfly}}, mode)[0];
                const P jInWarp = g.inv(anyOf(g, slice(j6, lw, 6 - lw)));
                const auto jIdx = slice(j6, 0, std::max<size_t>(1, lw));
                const P jThread = bitAt(g, in.at("VALID"), jIdx);
                const P jValid = g.land({jInWarp, jThread});
                const P take = g.land({pv, jValid});
                const auto source = select(g, aVal, jIdx);
                const auto shflValue = choose(g, take, aVal[t], source);
                const auto noValue = constantBits(g, 0, 32);
                V y = choose(g, isS2R, noValue, sel);
                y = choose(g, isShfl, y, shflValue);
                y = choose(g, isVote, y, ballot);
                out.push_back({"Y_" + n, y});
                out.push_back({"PD_" + n, choose(g, isVote, V{pv}, V{voteResult})});
            }
            return out;
        };
}

inline StepBody stackReadBody() {
    return [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            const auto& sp = in.at("SP");
            std::vector<V> kinds, pcs, masks;
            for (size_t i = 0; i < STACK_DEPTH; ++i) {
                kinds.push_back(in.at("KIND_" + std::to_string(i)));
                pcs.push_back(in.at("PC_" + std::to_string(i)));
                masks.push_back(in.at("MASK_" + std::to_string(i)));
            }
            const auto spPrev = decrementOrZero(g, sp);
            const auto topIdx = slice(spPrev, 0, 3);
            V brkPresent, aboveBrk;
            for (size_t i = 0; i < STACK_DEPTH; ++i) {
                const auto index = constantBits(g, i, 4);
                const P inStack = g.inv(subtractWide(g, index, sp).second); // i < sp
                const P isBreak = matches(g, kinds[i], BRK_ENTRY);
                brkPresent.push_back(g.land({inStack, isBreak}));
            }
            for (size_t i = 0; i < STACK_DEPTH; ++i) aboveBrk.push_back(g.inv(anyOf(g, slice(brkPresent, i, STACK_DEPTH - i))));
            return {{"TOP_KIND", select(g, kinds, topIdx)}, {"TOP_PC", select(g, pcs, topIdx)}, {"TOP_MASK", select(g, masks, topIdx)},
                    {"EMPTY", {matches(g, sp, 0)}}, {"FULL", {matches(g, sp, STACK_DEPTH)}}, {"ANY_BRK", {anyOf(g, brkPresent)}},
                    {"ABOVE_BRK", aboveBrk}};
        };
}

inline StepBody stackWriteBody() {
    return [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            auto f = [&](const char* name) { return in.at(name)[0]; };
            const auto& sp = in.at("SP");
            const P pushing = f("PUSHING"), diverges = f("DIVERGES");
            const auto divKind = constantBits(g, DIV_ENTRY, 2);
            const auto syncKind = constantBits(g, SYNC_ENTRY, 2);
            const auto brkKind = constantBits(g, BRK_ENTRY, 2);
            const auto syncOrDiv = choose(g, f("SSY"), divKind, syncKind);
            const auto pushKind = choose(g, f("PBK"), syncOrDiv, brkKind);
            const auto pushPc = choose(g, diverges, in.at("TARGET"), in.at("NEXT"));
            const auto notExec = notWord(g, in.at("EXEC"));
            const auto notTaken = andWords(g, in.at("ACTIVE"), notExec);
            const auto pushMask = choose(g, diverges, in.at("ACTIVE"), notTaken);
            Signals out;
            for (size_t i = 0; i < STACK_DEPTH; ++i) {
                const std::string n = std::to_string(i);
                const P here = g.land({pushing, matches(g, sp, i)});
                out.push_back({"KIND_NEXT_" + n, choose(g, here, in.at("KIND_" + n), pushKind)});
                out.push_back({"PC_NEXT_" + n, choose(g, here, in.at("PC_" + n), pushPc)});
                V m = in.at("MASK_" + n);
                const auto cleared = andWords(g, m, notExec);
                m = choose(g, f("EXIT_HERE"), m, cleared);
                const P breakClears = g.land({f("BRK_HERE"), in.at("ABOVE_BRK")[i]});
                const auto clearedAgain = andWords(g, m, notExec);
                m = choose(g, breakClears, m, clearedAgain);
                m = choose(g, here, m, pushMask);
                out.push_back({"MASK_NEXT_" + n, m});
            }
            const auto spUp = increment(g, sp);
            const auto spDown = decrementOrZero(g, sp);
            const P grows = g.land({pushing, g.inv(f("FULL"))});
            V nextSp = choose(g, grows, sp, spUp);
            const P shrinks = g.land({f("POP"), g.inv(f("EMPTY"))});
            nextSp = choose(g, shrinks, nextSp, spDown);
            out.push_back({"SP_NEXT", nextSp});
            return out;
        };
}

// A register loaded only when its WE input (wired later) is high.
inline StateReg heldReg(ComponentBuilder& b, Logic& l, const std::string& name, size_t width, P clk, P rst) {
    StateReg r;
    for (size_t first = 0, k = 0; first < width; ++k) {
        const size_t take = std::min<size_t>(32, width - first);
        const size_t w = take <= 5 ? take : take <= 8 ? 8 : take <= 16 ? 16 : 32;
        auto reg = part(b, families::registerWord(w), width <= 32 ? name : name + "_" + std::to_string(k));
        l.wire(clk, reg->getInputPin("CLK"));
        l.wire(rst, reg->getInputPin("RST"));
        const auto bits = l.split(reg->getOutputPinDynamic("Q"));
        r.q.insert(r.q.end(), bits.begin(), bits.begin() + take);
        r.parts.push_back(reg);
        r.widths.push_back(w);
        r.takes.push_back(take);
        first += take;
    }
    return r;
}
inline void setEnable(Logic& l, const StateReg& r, P enable) {
    for (const auto& p : r.parts) l.wire(enable, p->getInputPin("WE"));
}

inline P same(Logic& g, const V& a, const V& b) {
    const auto x = gateWords(g, GateKind::Xor, a, b);
    return g.inv(anyOf(g, x));
}

// One output per name: the input NAME_k chosen by INDEX (k < count).
inline StepBody selectBody(size_t count, std::vector<std::string> names) {
    return [count, names](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
        constantsFirst(g);
        Signals out;
        for (const auto& n : names) {
            std::vector<V> options;
            for (size_t k = 0; k < count; ++k) options.push_back(in.at(n + "_" + std::to_string(k)));
            out.push_back({n, select(g, options, in.at("INDEX"))});
        }
        return out;
    };
}

// A queue of two registers: READY while the second is empty (from a register).
struct Queue {
    StateReg v0, v1, e0, e1;
};
inline Queue makeQueue(ComponentBuilder& b, Logic& l, const std::string& name, size_t width, P clk, P rst) {
    return {stateReg(l, name + "0_VALID", 1, clk, rst), stateReg(l, name + "1_VALID", 1, clk, rst), heldReg(b, l, name + "0", width, clk, rst),
            heldReg(b, l, name + "1", width, clk, rst)};
}
// `inValid`: an entry is offered; `consume`: the head leaves at this edge.
inline void wireQueue(ComponentBuilder& b, Logic& l, const std::string& name, const Queue& q, P inValid, const V& incoming, P consume) {
    const size_t width = incoming.size();
    const auto s = step(b, l, name, "GpuQueue2",
        {{"V0", q.v0.q}, {"V1", q.v1.q}, {"IN_VALID", {inValid}}, {"CONSUME", {consume}}, {"E1", q.e1.q}, {"INCOMING", incoming}},
        {{"E0_LOAD", 1}, {"E0_D", width}, {"V0_NEXT", 1}, {"E1_LOAD", 1}, {"V1_NEXT", 1}},
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            auto f = [&](const char* n) { return in.at(n)[0]; };
            const P rb0 = f("V0"), rb1 = f("V1");
            const P arrive = g.land({f("IN_VALID"), g.inv(rb1)});
            const P consume = g.land({f("CONSUME"), rb0});
            const P fill = g.land({g.inv(rb0), arrive});
            const P stays = g.land({rb0, g.inv(consume)});
            const P refilled = g.land({consume, g.lor({rb1, arrive})});
            const P e1Load = g.land({arrive, stays});
            const P v1Next = g.lor({g.land({rb1, g.inv(consume)}), e1Load});
            const auto e0D = choose(g, rb1, in.at("INCOMING"), in.at("E1"));
            return {{"E0_LOAD", {g.lor({fill, consume})}}, {"E0_D", e0D}, {"V0_NEXT", {anyOf(g, {stays, refilled, fill})}},
                    {"E1_LOAD", {e1Load}}, {"V1_NEXT", {v1Next}}};
        },
        "queue");
    setEnable(l, q.e0, s.at("E0_LOAD")[0]);
    setD(l, q.e0, s.at("E0_D"));
    setEnable(l, q.e1, s.at("E1_LOAD")[0]);
    setD(l, q.e1, incoming);
    setD(l, q.v0, s.at("V0_NEXT"));
    setD(l, q.v1, s.at("V1_NEXT"));
}


// ---- atomics (stage 11) ----
// The value an atomic writes, from the word before it (`old`) and the
// thread's operand (`v`): op 0 ADD, 1 MIN, 2 MAX, 3 INC, 4 DEC, 5 AND, 6 OR,
// 7 XOR, 8 EXCH (the reference simulator's meaning for U32 and S32; MIN and
// MAX compare signed when `isSigned`).
inline V atomicResult(Logic& g, const V& op, P isSigned, const V& old, const V& v) {
    const auto sum = add(g, old, v);
    // Unsigned order: old >= v exactly when old − v does not borrow.
    const P oldAtLeast = subtractWide(g, old, v).second;
    // Signed order: the same with the sign bits flipped.
    V oldFlip = old, vFlip = v;
    oldFlip[31] = g.inv(old[31]);
    vFlip[31] = g.inv(v[31]);
    const P oldAtLeastSigned = subtractWide(g, oldFlip, vFlip).second;
    const P atLeast = choose(g, isSigned, V{oldAtLeast}, V{oldAtLeastSigned})[0];
    const auto minimum = choose(g, atLeast, old, v);
    const auto maximum = choose(g, atLeast, v, old);
    const auto oldPlus = increment(g, old);
    const auto zero = constantBits(g, 0, 32);
    const auto inc = choose(g, oldAtLeast, oldPlus, zero);                // old >= v ? 0 : old + 1
    const P oldZero = g.inv(anyOf(g, old));
    const P oldAbove = g.land({oldAtLeast, g.inv(same(g, old, v))});      // old > v
    const auto oldMinus = slice(subtractWide(g, old, constantBits(g, 1, 32)).first, 0, 32);
    const auto dec = choose(g, g.lor({oldZero, oldAbove}), oldMinus, v); // (old == 0 || old > v) ? v : old − 1
    const auto andV = andWords(g, old, v);
    const auto orV = orWords(g, old, v);
    const auto xorV = gateWords(g, GateKind::Xor, old, v);
    return select(g, {sum, minimum, maximum, inc, dec, andV, orV, xorV, v}, op);
}

} // namespace circuit::gpu_hw::core_parts
