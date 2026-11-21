#include "modules/gpu/GpuCore.hpp"

#include "../float/FloatLogic.hpp"
#include "components/selection/ComponentCatalog.hpp"
#include "components/selection/FamilyRegistration.hpp"
#include "gpu/GpuIsa.hpp"
#include "gpu/GpuReferenceSimulator.hpp"
#include "modules/gpu/GpuLanes.hpp"
#include "modules/storage/Register.hpp"

#include <map>

namespace circuit::gpu_hw {

using namespace circuit::floating::detail;
using circuit::gpu::Op;

namespace {

// A register whose input is wired after its output is used (state).
struct StateReg {
    std::vector<std::shared_ptr<IOComponent>> parts;
    std::vector<size_t> widths, takes;
    V q;
};
StateReg stateReg(Logic& l, const std::string& name, size_t width, P clk, P rst) {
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
void setD(Logic& l, const StateReg& r, const V& d) {
    if (d.size() != r.q.size()) throw std::logic_error("GPU core: state register width mismatch");
    for (size_t i = 0, first = 0; i < r.parts.size(); ++i) {
        const auto word = widen(l, slice(d, first, r.takes[i]), r.widths[i]);
        l.wire(l.join(word), r.parts[i]->getInputPinDynamic("D"));
        first += r.takes[i];
    }
}

P matches(Logic& l, const V& bits, uint64_t value) {
    V t;
    for (size_t i = 0; i < bits.size(); ++i) t.push_back((value >> i & 1) ? bits[i] : l.inv(bits[i]));
    return allOf(l, t);
}
P isOp(Logic& l, const V& opcode, Op op) { return matches(l, opcode, uint64_t(op)); }
P anyOp(Logic& l, const V& opcode, std::initializer_list<Op> ops) {
    V hits;
    for (Op op : ops) hits.push_back(isOp(l, opcode, op));
    return anyOf(l, hits);
}
// options[index] (options padded with the last).
V select(Logic& l, std::vector<V> options, const V& index) {
    for (size_t k = 0; options.size() > 1; ++k) {
        if (k >= index.size()) return options[0];
        std::vector<V> next;
        for (size_t i = 0; i < options.size(); i += 2)
            next.push_back(i + 1 < options.size() ? choose(l, index[k], options[i], options[i + 1]) : options[i]);
        options = std::move(next);
    }
    return options[0];
}
P bitAt(Logic& l, const V& bits, const V& index) {
    std::vector<V> options;
    for (const auto& b : bits) options.push_back({b});
    return select(l, options, index)[0];
}
V add(Logic& l, const V& a, const V& b) { return slice(addWide(l, a, b, l.bit(false)), 0, a.size()); }
V increment(Logic& l, const V& a) { return slice(addWide(l, a, constantBits(l, 0, a.size()), l.bit(true)), 0, a.size()); }
V decrementOrZero(Logic& l, const V& a) {
    const auto [d, noBorrow] = subtractWide(l, a, constantBits(l, 1, a.size()));
    return choose(l, noBorrow, constantBits(l, 0, a.size()), d);
}
V andWith(Logic& l, const V& bits, P b) { return gateWithBit(l, GateKind::And, bits, b); }
V orWords(Logic& l, const V& a, const V& b) { return gateWords(l, GateKind::Or, a, b); }
V andWords(Logic& l, const V& a, const V& b) { return gateWords(l, GateKind::And, a, b); }
V notWord(Logic& l, const V& a) { return invertAll(l, a); }

enum State : uint64_t { IDLE = 0, FETCH = 1, EXEC = 2, POP = 3, DONE = 4, FAULT = 5, STALL = 6 };
constexpr size_t STACK_DEPTH = 8;
constexpr size_t CONST_WORDS = 128; // constant bank 0: bytes 0-511
constexpr size_t CONST_GROUP = 16;  // words per read group
enum Kind : uint64_t { SYNC_ENTRY = 0, DIV_ENTRY = 1, BRK_ENTRY = 2 };

// The two constants before anything else: Logic creates them on first use,
// and a first use inside a call's arguments would make their names depend
// on the compiler's argument order.
void constantsFirst(Logic& l) {
    l.bit(false);
    l.bit(true);
}

// A 32-bit register whose enable and data are wired later.
std::shared_ptr<IOComponent> wordRegister(Logic& l, ComponentBuilder& b, const std::string& name, P clk, P rst, P enable) {
    auto word = part(b, families::registerWord(32), name);
    l.wire(clk, word->getInputPin("CLK"));
    l.wire(rst, word->getInputPin("RST"));
    l.wire(enable, word->getInputPin("WE"));
    return word;
}

// One-bit outputs of a step, by name.
Widths bitWidths(std::initializer_list<const char*> names) {
    Widths w;
    for (const char* n : names) w.emplace_back(n, 1);
    return w;
}

size_t log2Exact(size_t n) {
    size_t b = 0;
    while ((size_t(1) << b) < n) ++b;
    return b;
}

} // namespace

void simtCorePins(IOComponent* p, size_t threads) {
    for (auto n : {"CLK", "RST"}) p->addPin(n, PinType::INPUT);
    wordPins(p, "VALID_THREADS", PinType::INPUT, threads);
    for (size_t t = 0; t < threads; ++t)
        for (auto n : {"TID_X_", "TID_Y_", "TID_Z_"}) wordPins(p, n + std::to_string(t), PinType::INPUT, 32);
    for (auto n : {"CTAID_X", "CTAID_Y", "CTAID_Z"}) wordPins(p, n, PinType::INPUT, 32);
    p->addPin("CONST_WE", PinType::INPUT);
    wordPins(p, "CONST_ADDR", PinType::INPUT, 7);
    wordPins(p, "CONST_DATA", PinType::INPUT, 32);
    wordPins(p, "INST_LO", PinType::INPUT, 64);
    wordPins(p, "INST_HI", PinType::INPUT, 64);
    p->addPin("MEM_READY", PinType::INPUT);
    wordPins(p, "MEM_DATA_IN", PinType::INPUT, 32);
    wordPins(p, "INST_ADDR", PinType::OUTPUT, 32);
    for (auto n : {"MEM_REQ", "MEM_WRITE"}) p->addPin(n, PinType::OUTPUT);
    wordPins(p, "MEM_ADDR", PinType::OUTPUT, 32);
    wordPins(p, "MEM_DATA_OUT", PinType::OUTPUT, 32);
    wordPins(p, "MEM_SIZE", PinType::OUTPUT, 3);
    wordPins(p, "MEM_SPACE", PinType::OUTPUT, 2);
    wordPins(p, "MEM_THREAD", PinType::OUTPUT, 6);
    p->addPin("RETIRE", PinType::OUTPUT);
    wordPins(p, "RETIRE_PC", PinType::OUTPUT, 32);
    wordPins(p, "RETIRE_EXEC", PinType::OUTPUT, threads);
    for (auto n : {"DONE", "ERROR"}) p->addPin(n, PinType::OUTPUT);
    // Why the core stopped: bit 0 unknown instruction, 1 register beyond R,
    // 2 64/128-bit memory, 3 constant outside bank 0's bytes 0-511, 4 MUFU
    // function, 5 control (stack, guard, BAR), 6 shared-window address, 7 LDC address.
    wordPins(p, "FAULT_CAUSE", PinType::OUTPUT, 8);
}

GpuSimtCore::GpuSimtCore(std::string name, size_t threads, size_t lanes, size_t registers)
    : IOComponent(std::move(name), [threads](IOComponent* p) { simtCorePins(p, threads); }), threads_(threads), lanes_(lanes),
      registers_(registers),
      type_("GpuSimtCore<" + std::to_string(threads) + "," + std::to_string(lanes) + "," + std::to_string(registers) + ">") {
    if (threads % lanes || threads > 32 || registers > 32 || registers < 2 || (registers & (registers - 1)))
        throw std::invalid_argument("GpuSimtCore: unsupported size");
}

void GpuSimtCore::buildInternals(ComponentBuilder& b) {
    // The core is its state registers, register files, constant banks, lanes
    // and slow unit, joined by named steps (the parts the Block fidelity
    // shows as single parts). Inside the steps, every call takes at most one
    // argument that makes parts: GCC and Clang order arguments differently,
    // and part names must not depend on the compiler.
    Logic l(b);
    constantsFirst(l);
    const size_t W = threads_, L = lanes_, R = registers_, passes = W / L;
    const size_t aw = log2Exact(R);
    const size_t pw = std::max<size_t>(1, log2Exact(passes)); // pass index bits
    const size_t tw = std::max<size_t>(1, log2Exact(W));      // thread index bits
    const P clk = readWord(l, *this, "CLK", 1)[0];
    const P rst = readWord(l, *this, "RST", 1)[0];
    const auto validThreads = readWord(l, *this, "VALID_THREADS", W);
    std::vector<V> tid[3];
    for (size_t t = 0; t < W; ++t) {
        tid[0].push_back(readWord(l, *this, "TID_X_" + std::to_string(t), 32));
        tid[1].push_back(readWord(l, *this, "TID_Y_" + std::to_string(t), 32));
        tid[2].push_back(readWord(l, *this, "TID_Z_" + std::to_string(t), 32));
    }
    const V ctaid[3] = {readWord(l, *this, "CTAID_X", 32), readWord(l, *this, "CTAID_Y", 32), readWord(l, *this, "CTAID_Z", 32)};
    const P constWe = readWord(l, *this, "CONST_WE", 1)[0];
    const auto constAddr = readWord(l, *this, "CONST_ADDR", 7);
    const auto constData = readWord(l, *this, "CONST_DATA", 32);
    const auto instLo = readWord(l, *this, "INST_LO", 64);
    const auto instHi = readWord(l, *this, "INST_HI", 64);
    const P memReady = readWord(l, *this, "MEM_READY", 1)[0];
    const auto memDataIn = readWord(l, *this, "MEM_DATA_IN", 32);

    // ---- state ----
    state_.clear();
    auto remember = [&](const std::string& name, const StateReg& r) {
        Held h;
        for (size_t i = 0; i < r.parts.size(); ++i) h.parts.push_back({r.parts[i], r.takes[i]});
        state_[name] = std::move(h);
    };
    auto state = stateReg(l, "STATE", 3, clk, rst);
    auto pc = stateReg(l, "PC", 32, clk, rst);
    auto ir = stateReg(l, "IR", 128, clk, rst);
    auto active = stateReg(l, "ACTIVE", W, clk, rst);
    auto exited = stateReg(l, "EXITED", W, clk, rst);
    auto sub = stateReg(l, "STEP", 6, clk, rst);      // pass, thread or cycle within an instruction
    auto phase = stateReg(l, "PHASE", 1, clk, rst);   // slow unit: 0 start, 1 waiting
    auto wait = stateReg(l, "WAIT", 4, clk, rst);     // stall cycles left
    auto clock = stateReg(l, "CLOCK", 32, clk, rst);
    auto sp = stateReg(l, "SP", 4, clk, rst);
    auto cause = stateReg(l, "FAULT_CAUSE", 8, clk, rst);
    std::vector<StateReg> stackKind, stackPc, stackMask;
    for (size_t i = 0; i < STACK_DEPTH; ++i) {
        stackKind.push_back(stateReg(l, "STACK_KIND_" + std::to_string(i), 2, clk, rst));
        stackPc.push_back(stateReg(l, "STACK_PC_" + std::to_string(i), 32, clk, rst));
        stackMask.push_back(stateReg(l, "STACK_MASK_" + std::to_string(i), W, clk, rst));
    }
    std::vector<StateReg> preds;
    for (size_t t = 0; t < W; ++t) preds.push_back(stateReg(l, "PRED_" + std::to_string(t), 7, clk, rst));
    for (const auto& [name, r] : std::initializer_list<std::pair<const char*, const StateReg*>>{
             {"STATE", &state}, {"PC", &pc}, {"ACTIVE", &active}, {"EXITED", &exited}, {"WAIT", &wait}, {"SP", &sp}, {"FAULT_CAUSE", &cause}})
        remember(name, *r);
    for (size_t i = 0; i < STACK_DEPTH; ++i) {
        remember("STACK_KIND_" + std::to_string(i), stackKind[i]);
        remember("STACK_PC_" + std::to_string(i), stackPc[i]);
        remember("STACK_MASK_" + std::to_string(i), stackMask[i]);
    }
    for (size_t t = 0; t < W; ++t) remember("PRED_" + std::to_string(t), preds[t]);

    // ---- the instruction's fields: wires of the instruction register ----
    const auto& I = ir.q;
    const auto opcode = slice(I, 0, 12);
    const auto guardIdx = slice(I, 12, 3);
    const auto rd = slice(I, 16, 8), ra = slice(I, 24, 8), bField = slice(I, 32, 32), rc = slice(I, 64, 8);
    const auto pdIdx = slice(I, 74, 3), pd2Idx = slice(I, 77, 3), psIdx = slice(I, 80, 3);
    const auto mods = slice(I, 86, gpu::MODIFIER_BITS);
    const auto memSizeCode = slice(mods, 0, 3);
    const auto rb = slice(bField, 0, 8);
    const auto bWord = slice(bField, 2, 7); // B's constant offset as a word index

    // ---- STATE_DECODE: which state the controller is in ----
    const auto st = step(b, l, "STATE_DECODE", "GpuCoreStateDecode", {{"STATE", state.q}},
        bitWidths({"IDLE", "FETCH", "EXEC", "POP", "STALL", "DONE", "FAULT"}),
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            const auto& s = in.at("STATE");
            return {{"IDLE", {matches(g, s, IDLE)}}, {"FETCH", {matches(g, s, FETCH)}}, {"EXEC", {matches(g, s, EXEC)}},
                    {"POP", {matches(g, s, POP)}},   {"STALL", {matches(g, s, STALL)}}, {"DONE", {matches(g, s, DONE)}},
                    {"FAULT", {matches(g, s, FAULT)}}};
        });

    // ---- DECODE: what kind of instruction the register holds ----
    const auto dec = step(b, l, "DECODE", "GpuCoreDecode", {{"IR", I}},
        bitWidths({"INT", "FP", "SLOW", "S2R", "SHFL", "VOTE", "XBAR", "LDC", "LOAD", "STORE", "MEM", "BRA", "EXIT", "SSY", "PBK",
                   "SYNC", "BRK", "BAR", "CONTROL", "LOCAL_OP", "GENERIC_OP", "WRITES_PRED", "WRITES_RD", "RD_RZ", "RA_RZ", "RB_RZ",
                   "RC_RZ", "B_IMM", "B_CONST", "GUARDED", "U8", "S8", "U16", "S16", "UNKNOWN", "REG_BEYOND", "WIDE_MEM",
                   "CONST_BAD", "MUFU_BAD", "DECODE_FAULT"}),
        [aw](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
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
            const P isSlow = anyOp(g, opcode, {Op::FDIV, Op::FSQRT, Op::MUFU, Op::I2F, Op::F2I});
            const P isS2R = isOp(g, opcode, Op::S2R), isShfl = isOp(g, opcode, Op::SHFL), isVote = isOp(g, opcode, Op::VOTE);
            const P isXbar = anyOf(g, {isS2R, isShfl, isVote});
            const P isLdc = isOp(g, opcode, Op::LDC);
            const P isLoad = anyOp(g, opcode, {Op::LDG, Op::LDL, Op::LD});
            const P isStore = anyOp(g, opcode, {Op::STG, Op::STL, Op::ST});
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
            const auto memSizeCode = slice(mods, 0, 3);
            const P wideMem = g.land({isMem, g.lor({matches(g, memSizeCode, 5), matches(g, memSizeCode, 6)})});
            const P constHigh = g.lor({anyOf(g, slice(bField, 16, 5)), anyOf(g, slice(bField, 9, 7))});
            const P constBad = g.land({bConst, constHigh});
            const auto mufuFn = slice(mods, 0, 4);
            const P mufuKnown = g.lor({matches(g, mufuFn, 4), matches(g, mufuFn, 8)});
            const P mufuBad = g.land({isOp(g, opcode, Op::MUFU), g.inv(mufuKnown)});
            const P unknown = g.inv(known);
            const P decodeFault = anyOf(g, {unknown, regBeyond, wideMem, constBad, mufuBad});
            const P alwaysTrue = g.land({matches(g, guardIdx, 7), g.inv(guardNeg)});
            return {{"INT", {isInt}}, {"FP", {isFp}}, {"SLOW", {isSlow}}, {"S2R", {isS2R}}, {"SHFL", {isShfl}}, {"VOTE", {isVote}},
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
        });
    auto D = [&](const char* name) { return dec.at(name)[0]; };
    auto S = [&](const char* name) { return st.at(name)[0]; };

    // ---- constant bank 0: 128 words (bytes 0-511), written before the launch ----
    Widths constEnables;
    for (size_t i = 0; i < CONST_WORDS; ++i) constEnables.push_back({"WE_" + std::to_string(i), 1});
    const auto constWrite = step(b, l, "CONST_WRITE", "GpuCoreConstWrite", {{"WE", {constWe}}, {"ADDR", constAddr}}, constEnables,
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            Signals out;
            for (size_t i = 0; i < CONST_WORDS; ++i) {
                const P here = matches(g, in.at("ADDR"), i);
                out.push_back({"WE_" + std::to_string(i), {g.land({in.at("WE")[0], here})}});
            }
            return out;
        });
    std::vector<V> constWords;
    for (size_t i = 0; i < CONST_WORDS; ++i) {
        const std::string n = "CONST_" + std::to_string(i);
        auto word = wordRegister(l, b, n, clk, rst, constWrite.at("WE_" + std::to_string(i))[0]);
        wireWord(l, constData, word, "D");
        constWords.push_back(partWord(l, word, "Q", 32));
        remember(n, StateReg{{word}, {32}, {32}, constWords.back()});
    }
    // A read of the constant bank by a 7-bit word index: eight groups of 16
    // words, then one of eight (every group and every final choice share one
    // compiled program). Two reads: B's constant for the whole warp, here,
    // and the served thread's LDC, below.
    auto readConstant = [&](const std::string& prefix, const V& index) {
        std::vector<V> groups;
        for (size_t gi = 0; gi < CONST_WORDS / CONST_GROUP; ++gi) {
            Signals in{{"INDEX", slice(index, 0, 4)}};
            for (size_t i = 0; i < CONST_GROUP; ++i) in.push_back({"WORD_" + std::to_string(i), constWords[gi * CONST_GROUP + i]});
            groups.push_back(step(b, l, prefix + "_READ_" + std::to_string(gi), "GpuCoreConstRead", in, {{"Y", 32}},
                [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
                    constantsFirst(g);
                    std::vector<V> words;
                    for (size_t i = 0; i < CONST_GROUP; ++i) words.push_back(in.at("WORD_" + std::to_string(i)));
                    return {{"Y", select(g, words, in.at("INDEX"))}};
                },
                "group").at("Y"));
        }
        Signals in{{"INDEX", slice(index, 4, 3)}};
        for (size_t gi = 0; gi < groups.size(); ++gi) in.push_back({"GROUP_" + std::to_string(gi), groups[gi]});
        return step(b, l, prefix + "_SELECT", "GpuCoreConstSelect", in, {{"Y", 32}},
            [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
                constantsFirst(g);
                std::vector<V> groups;
                for (size_t gi = 0; gi < CONST_WORDS / CONST_GROUP; ++gi) groups.push_back(in.at("GROUP_" + std::to_string(gi)));
                return {{"Y", select(g, groups, in.at("INDEX"))}};
            },
            "select").at("Y");
    };
    const auto constB = readConstant("CONST_B", bWord);

    // ---- each thread's R registers (R0 writable; RZ is not a register) and its operands ----
    std::vector<std::vector<std::shared_ptr<IOComponent>>> regs(W);
    std::vector<V> aVal, bVal, cVal, guard, psVal, pqVal, prVal;
    for (size_t t = 0; t < W; ++t) {
        Signals opIn{{"RA", slice(ra, 0, aw)}, {"RB", slice(rb, 0, aw)}, {"RC_INDEX", slice(rc, 0, aw)}};
        for (size_t r = 0; r < R; ++r) {
            const std::string n = "R_" + std::to_string(t) + "_" + std::to_string(r);
            regs[t].push_back(part(b, families::registerWord(32), n));
            l.wire(clk, regs[t][r]->getInputPin("CLK"));
            l.wire(rst, regs[t][r]->getInputPin("RST"));
            const auto q = partWord(l, regs[t][r], "Q", 32);
            remember(n, StateReg{{regs[t][r]}, {32}, {32}, q});
            opIn.push_back({"R_" + std::to_string(r), q});
        }
        for (auto& [pin, bits] : Signals{{"CONST_B", constB}, {"B_FIELD", bField}, {"PRED", preds[t].q}, {"RA_RZ", {D("RA_RZ")}},
                                         {"RB_RZ", {D("RB_RZ")}}, {"RC_RZ", {D("RC_RZ")}}, {"B_IMM", {D("B_IMM")}},
                                         {"B_CONST", {D("B_CONST")}}, {"GUARD", slice(I, 12, 4)}, {"PS", slice(I, 80, 4)},
                                         {"PQ_PR", slice(mods, 0, 8)}})
            opIn.push_back({pin, bits});
        const auto ops = step(b, l, "OPERANDS_" + std::to_string(t), "GpuCoreOperands", opIn,
            {{"A", 32}, {"B", 32}, {"C", 32}, {"GUARD", 1}, {"PS", 1}, {"PQ", 1}, {"PR", 1}},
            [R](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
                constantsFirst(g);
                // Three reads of the thread's registers.
                std::vector<V> words;
                for (size_t r = 0; r < R; ++r) words.push_back(in.at("R_" + std::to_string(r)));
                const auto rs1 = select(g, words, in.at("RA"));
                const auto rs2 = select(g, words, in.at("RB"));
                const auto rcData = select(g, words, in.at("RC_INDEX"));
                const auto a = andWith(g, rs1, g.inv(in.at("RA_RZ")[0]));
                const auto rbValue = andWith(g, rs2, g.inv(in.at("RB_RZ")[0]));
                const auto immOrReg = choose(g, in.at("B_IMM")[0], rbValue, in.at("B_FIELD"));
                const auto bv = choose(g, in.at("B_CONST")[0], immOrReg, in.at("CONST_B"));
                const auto c = andWith(g, rcData, g.inv(in.at("RC_RZ")[0]));
                // Predicates; index 7 is PT.
                V p = in.at("PRED");
                p.push_back(g.bit(true));
                auto predicate = [&](const V& field) {
                    const P chosen = bitAt(g, p, slice(field, 0, 3));
                    return g.lx({chosen, field[3]});
                };
                const auto& pqpr = in.at("PQ_PR");
                return {{"A", a}, {"B", bv}, {"C", c}, {"GUARD", {predicate(in.at("GUARD"))}}, {"PS", {predicate(in.at("PS"))}},
                        {"PQ", {predicate(slice(pqpr, 0, 4))}}, {"PR", {predicate(slice(pqpr, 4, 4))}}};
            },
            "thread");
        aVal.push_back(ops.at("A"));
        bVal.push_back(ops.at("B"));
        cVal.push_back(ops.at("C"));
        guard.push_back(ops.at("GUARD"));
        psVal.push_back(ops.at("PS"));
        pqVal.push_back(ops.at("PQ"));
        prVal.push_back(ops.at("PR"));
    }
    V guardBits;
    for (size_t t = 0; t < W; ++t) guardBits.push_back(guard[t][0]);
    const auto exec = step(b, l, "EXEC", "GpuCoreExec", {{"ACTIVE", active.q}, {"GUARD", guardBits}}, {{"EXEC", W}},
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            return {{"EXEC", andWords(g, in.at("ACTIVE"), in.at("GUARD"))}};
        }).at("EXEC");

    // ---- integer and FP32 lanes, pass by pass ----
    const auto passBits = slice(sub.q, 0, pw);
    std::vector<V> intY, fpY;
    std::vector<P> intPd, intPd2, fpPd, fpPd2;
    std::vector<std::shared_ptr<IOComponent>> fpLanes;
    for (size_t j = 0; j < L; ++j) {
        Signals laneIn{{"PASS", passBits}};
        for (size_t k = 0; k < passes; ++k) {
            const size_t t = k * L + j;
            const std::string n = std::to_string(k);
            laneIn.push_back({"A_" + n, aVal[t]});
            laneIn.push_back({"B_" + n, bVal[t]});
            laneIn.push_back({"C_" + n, cVal[t]});
            laneIn.push_back({"PS_" + n, psVal[t]});
            laneIn.push_back({"PQ_" + n, pqVal[t]});
            laneIn.push_back({"PR_" + n, prVal[t]});
        }
        const auto li = step(b, l, "LANE_INPUTS_" + std::to_string(j), "GpuCoreLaneInputs", laneIn,
            {{"A", 32}, {"B", 32}, {"C", 32}, {"PS", 1}, {"PQ", 1}, {"PR", 1}},
            [passes](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
                Signals out;
                for (const char* name : {"A", "B", "C", "PS", "PQ", "PR"}) {
                    std::vector<V> options;
                    for (size_t k = 0; k < passes; ++k) options.push_back(in.at(std::string(name) + "_" + std::to_string(k)));
                    out.push_back({name, select(g, options, in.at("PASS"))});
                }
                return out;
            },
            "lane");
        auto lane = part(b, circuit::families::gpuIntegerLane(), "INT_LANE_" + std::to_string(j));
        wireWord(l, opcode, lane, "OPCODE");
        wireWord(l, mods, lane, "MODS");
        for (const char* name : {"A", "B", "C", "PS", "PQ", "PR"}) wireWord(l, li.at(name), lane, name);
        intY.push_back(partWord(l, lane, "Y", 32));
        intPd.push_back(partWord(l, lane, "PD", 1)[0]);
        intPd2.push_back(partWord(l, lane, "PD2", 1)[0]);
        auto fpl = part(b, circuit::families::gpuFloatLane(), "FP_LANE_" + std::to_string(j));
        l.wire(clk, fpl->getInputPin("CLK"));
        l.wire(rst, fpl->getInputPin("RST"));
        wireWord(l, opcode, fpl, "OPCODE");
        wireWord(l, mods, fpl, "MODS");
        for (const char* name : {"A", "B", "C", "PS"}) wireWord(l, li.at(name), fpl, name);
        fpY.push_back(partWord(l, fpl, "Y", 32));
        fpPd.push_back(partWord(l, fpl, "PD", 1)[0]);
        fpPd2.push_back(partWord(l, fpl, "PD2", 1)[0]);
        fpLanes.push_back(fpl);
    }

    // ---- THREAD_SELECT: the thread being served (slow unit, memory, LDC) ----
    Signals threadIn{{"STEP", sub.q}, {"EXEC", exec}};
    for (size_t t = 0; t < W; ++t) {
        threadIn.push_back({"A_" + std::to_string(t), aVal[t]});
        threadIn.push_back({"B_" + std::to_string(t), bVal[t]});
        threadIn.push_back({"C_" + std::to_string(t), cVal[t]});
    }
    const auto served = step(b, l, "THREAD_SELECT", "GpuCoreThreadSelect", threadIn, {{"A", 32}, {"B", 32}, {"C", 32}, {"EXEC", 1}},
        [W, tw](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            const auto& s = in.at("STEP");
            const auto index = slice(s, 0, tw);
            const P inRange = g.inv(anyOf(g, slice(s, tw, 6 - tw)));
            Signals out;
            for (const char* name : {"A", "B", "C"}) {
                std::vector<V> options;
                for (size_t t = 0; t < W; ++t) options.push_back(in.at(std::string(name) + "_" + std::to_string(t)));
                out.push_back({name, select(g, options, index)});
            }
            const P execBit = bitAt(g, in.at("EXEC"), index);
            out.push_back({"EXEC", {g.land({execBit, inRange})}});
            return out;
        });
    const auto threadIdx = slice(sub.q, 0, tw);
    const P threadExec = served.at("EXEC")[0];

    // The slow unit (START and TAKE from CONTROL, below).
    auto slow = part(b, circuit::families::gpuSlowUnit(), "SLOW_UNIT");
    l.wire(clk, slow->getInputPin("CLK"));
    l.wire(rst, slow->getInputPin("RST"));
    wireWord(l, opcode, slow, "OPCODE");
    wireWord(l, mods, slow, "MODS");
    wireWord(l, served.at("A"), slow, "A");
    wireWord(l, served.at("B"), slow, "B");
    const P slowDone = partWord(l, slow, "DONE", 1)[0];
    const auto slowY = partWord(l, slow, "Y", 32);

    // ---- MEMORY: address Ra + offset; generic addresses in the local window are local ----
    const auto mem = step(b, l, "MEMORY", "GpuCoreMemory",
        {{"A", served.at("A")}, {"B_FIELD", bField}, {"IN_EXEC", {S("EXEC")}}, {"MEM", {D("MEM")}}, {"LDC", {D("LDC")}},
         {"STORE", {D("STORE")}}, {"LOCAL_OP", {D("LOCAL_OP")}}, {"GENERIC_OP", {D("GENERIC_OP")}}, {"THREAD_EXEC", {threadExec}}},
        {{"ADDR", 32}, {"LOCAL", 1}, {"REQUEST", 1}, {"WRITE", 1}, {"FAULT", 1}, {"LDC_INDEX", 7}, {"LDC_FAULT", 1}},
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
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
        });
    const P memRequest = mem.at("REQUEST")[0];
    Signals loadIn{{"DATA", memDataIn}, {"U8", {D("U8")}}, {"S8", {D("S8")}}, {"U16", {D("U16")}}, {"S16", {D("S16")}},
                   {"LDC", {D("LDC")}}, {"LDC_VALUE", readConstant("CONST_LDC", mem.at("LDC_INDEX"))}};
    // ---- LOAD: zero or sign extension of 8- and 16-bit data, or the LDC constant ----
    const auto loadY = step(b, l, "LOAD", "GpuCoreLoad", loadIn, {{"Y", 32}},
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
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
        }).at("Y");

    // ---- CROSSBAR: S2R, SHFL, VOTE, every thread at once ----
    Signals xbarIn{{"EXEC", exec}, {"VALID", validThreads}, {"MODS", slice(mods, 0, 15)}, {"S2R", {D("S2R")}}, {"SHFL", {D("SHFL")}},
                   {"VOTE", {D("VOTE")}}, {"CTAID_X", ctaid[0]}, {"CTAID_Y", ctaid[1]}, {"CTAID_Z", ctaid[2]}, {"CLOCK", clock.q}};
    for (size_t t = 0; t < W; ++t) {
        const std::string n = std::to_string(t);
        xbarIn.push_back({"A_" + n, aVal[t]});
        xbarIn.push_back({"B_" + n, slice(bVal[t], 0, 5)});
        xbarIn.push_back({"PS_" + n, psVal[t]});
        xbarIn.push_back({"TID_X_" + n, tid[0][t]});
        xbarIn.push_back({"TID_Y_" + n, tid[1][t]});
        xbarIn.push_back({"TID_Z_" + n, tid[2][t]});
    }
    Widths xbarOut;
    for (size_t t = 0; t < W; ++t) {
        xbarOut.push_back({"Y_" + std::to_string(t), 32});
        xbarOut.push_back({"PD_" + std::to_string(t), 1});
    }
    const auto xbar = step(b, l, "CROSSBAR", "GpuCoreCrossbar", xbarIn, xbarOut,
        [W](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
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
        });

    // ---- STACK_READ: the top entry and where the break entries are ----
    Signals stackIn{{"SP", sp.q}};
    for (size_t i = 0; i < STACK_DEPTH; ++i) {
        const std::string n = std::to_string(i);
        stackIn.push_back({"KIND_" + n, stackKind[i].q});
        stackIn.push_back({"PC_" + n, stackPc[i].q});
        stackIn.push_back({"MASK_" + n, stackMask[i].q});
    }
    const auto top = step(b, l, "STACK_READ", "GpuCoreStackRead", stackIn,
        {{"TOP_KIND", 2}, {"TOP_PC", 32}, {"TOP_MASK", W}, {"EMPTY", 1}, {"FULL", 1}, {"ANY_BRK", 1}, {"ABOVE_BRK", STACK_DEPTH}},
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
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
        });

    // ---- CONTROL: completion, branches, faults and every counter's next value ----
    const auto ctl = step(b, l, "CONTROL", "GpuCoreControl",
        {{"IDLE", {S("IDLE")}}, {"FETCH", {S("FETCH")}}, {"EXEC", {S("EXEC")}}, {"POP", {S("POP")}}, {"STALL", {S("STALL")}},
         {"IN_FAULT", {S("FAULT")}}, {"STATE", state.q}, {"STEP", sub.q}, {"PHASE", phase.q}, {"WAIT", wait.q}, {"PC", pc.q},
         {"ACTIVE", active.q}, {"EXITED", exited.q}, {"EXEC_MASK", exec}, {"VALID", validThreads}, {"B_FIELD", bField},
         {"STALL_COUNT", slice(instHi, 41, 4)}, {"CAUSE", cause.q}, {"CLOCK", clock.q}, {"INT", {D("INT")}}, {"FP", {D("FP")}},
         {"SLOW", {D("SLOW")}}, {"XBAR", {D("XBAR")}}, {"MEM", {D("MEM")}}, {"LDC", {D("LDC")}}, {"BRA", {D("BRA")}},
         {"EXIT", {D("EXIT")}}, {"SSY", {D("SSY")}}, {"PBK", {D("PBK")}}, {"SYNC", {D("SYNC")}}, {"BRK", {D("BRK")}},
         {"BAR", {D("BAR")}}, {"CONTROL", {D("CONTROL")}}, {"GUARDED", {D("GUARDED")}}, {"UNKNOWN", {D("UNKNOWN")}},
         {"REG_BEYOND", {D("REG_BEYOND")}}, {"WIDE_MEM", {D("WIDE_MEM")}}, {"CONST_BAD", {D("CONST_BAD")}},
         {"MUFU_BAD", {D("MUFU_BAD")}}, {"DECODE_FAULT", {D("DECODE_FAULT")}}, {"EMPTY", top.at("EMPTY")}, {"FULL", top.at("FULL")},
         {"TOP_KIND", top.at("TOP_KIND")}, {"TOP_PC", top.at("TOP_PC")}, {"TOP_MASK", top.at("TOP_MASK")},
         {"ANY_BRK", top.at("ANY_BRK")}, {"THREAD_EXEC", {threadExec}}, {"SLOW_DONE", {slowDone}}, {"MEM_REQUEST", {memRequest}},
         {"MEM_READY", {memReady}}, {"MEM_FAULT", mem.at("FAULT")}, {"LDC_FAULT", mem.at("LDC_FAULT")}},
        {{"STATE_NEXT", 3}, {"STEP_NEXT", 6}, {"PHASE_NEXT", 1}, {"WAIT_NEXT", 4}, {"PC_NEXT", 32}, {"ACTIVE_NEXT", W},
         {"EXITED_NEXT", W}, {"CAUSE_NEXT", 8}, {"CLOCK_NEXT", 32}, {"COMPLETE", 1}, {"FAULT", 1}, {"PUSHING", 1}, {"DIVERGES", 1},
         {"EXIT_HERE", 1}, {"BRK_HERE", 1}, {"SLOW_START", 1}, {"SLOW_TAKE", 1}, {"MEM_WRITING", 1}, {"FP_VALID", 1},
         {"FP_OUT", 1}, {"FP_OUT_PASS", pw}, {"TARGET", 32}, {"NEXT", 32}},
        [W, passes, pw](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            auto f = [&](const char* name) { return in.at(name)[0]; };
            const P zero = g.bit(false), one = g.bit(true);
            const P inIdle = f("IDLE"), inFetch = f("FETCH"), inExec = f("EXEC"), inPop = f("POP"), inStall = f("STALL");
            const P inFault = f("IN_FAULT");
            const auto& sub = in.at("STEP");
            const auto& active = in.at("ACTIVE");
            const auto& exited = in.at("EXITED");
            const auto& exec = in.at("EXEC_MASK");
            const P phase = f("PHASE");
            const P isInt = f("INT"), isFp = f("FP"), isSlow = f("SLOW"), isXbar = f("XBAR"), isMem = f("MEM"), isLdc = f("LDC");
            const P isBra = f("BRA"), isExit = f("EXIT"), isSsy = f("SSY"), isPbk = f("PBK"), isSync = f("SYNC"), isBrk = f("BRK");
            const P isBar = f("BAR"), isControl = f("CONTROL"), guarded = f("GUARDED");
            const P stackEmpty = f("EMPTY"), stackFull = f("FULL"), anyBrk = f("ANY_BRK");
            const P threadExec = f("THREAD_EXEC");
            // The step within the instruction, and completion.
            const P lastPass = matches(g, sub, passes - 1);
            const P fpLast = matches(g, sub, passes - 1 + 4);
            const P threadLast = matches(g, sub, W - 1);
            const P slowHere = g.land({inExec, isSlow});
            const P slowStart = g.land({g.land({slowHere, threadExec}), g.inv(phase)});
            const P slowWriting = g.land({g.land({slowHere, phase}), f("SLOW_DONE")});
            const P memHere = g.land({inExec, isMem});
            const P memAnswered = g.land({f("MEM_REQUEST"), f("MEM_READY")});
            const P ldcHere = g.land({isLdc, threadExec});
            const P memWriting = g.land({memHere, g.lor({memAnswered, ldcHere})});
            const P slowSkips = g.land({g.inv(phase), g.inv(threadExec)});
            const P slowAdvance = g.land({slowHere, g.lor({slowSkips, slowWriting})});
            const P memAdvance = g.land({memHere, g.lor({g.inv(threadExec), memWriting})});
            const P threadAdvance = g.lor({slowAdvance, memAdvance});
            const P intDone = g.land({g.land({inExec, g.lor({isInt, isXbar})}), g.lor({lastPass, isXbar})});
            const P fpDone = g.land({g.land({inExec, isFp}), fpLast});
            const P threadDone = g.land({g.land({threadAdvance, threadLast}), g.lor({isSlow, isMem})});
            const auto notActive = notWord(g, active);
            const auto sameAsActive = gateWords(g, GateKind::Xor, exec, notActive); // all ones when exec == active
            const P takenAll = allOf(g, sameAsActive);
            const P barFault = g.land({isBar, g.inv(takenAll)});
            const P controlHere = g.land({inExec, isControl});
            // Control flow (one cycle).
            const auto sixteen = constantBits(g, 16, 32);
            const auto next = add(g, in.at("PC"), sixteen);
            const auto target = add(g, next, in.at("B_FIELD"));
            const P takenNone = g.inv(anyOf(g, exec));
            const P diverges = g.land({isBra, g.land({g.inv(takenAll), g.inv(takenNone)})});
            const P pushing = g.land({controlHere, g.lor({g.lor({isSsy, isPbk}), diverges})});
            const P syncHere = g.land({controlHere, isSync});
            const P brkHere = g.land({controlHere, isBrk});
            const P exitHere = g.land({controlHere, isExit});
            const P topIsBreak = matches(g, in.at("TOP_KIND"), BRK_ENTRY);
            const P controlFault = g.land({controlHere, anyOf(g, {g.land({pushing, stackFull}), g.land({g.lor({isSsy, isPbk}), guarded}),
                                                                 g.land({isSync, g.lor({stackEmpty, topIsBreak})}),
                                                                 g.land({isSync, guarded}), g.land({isBrk, g.inv(anyBrk)}), barFault})});
            const auto notExec = notWord(g, exec);
            const auto activeAfterExit = andWords(g, active, notExec);
            const P noneLeft = g.inv(anyOf(g, activeAfterExit));
            const P becomesIdle = g.lor({syncHere, g.land({g.lor({exitHere, brkHere}), noneLeft})});
            // The next state.
            const P anyValid = anyOf(g, in.at("VALID"));
            const P fault = g.lor({g.land({inExec, f("DECODE_FAULT")}), g.lor({controlFault, g.lor({f("MEM_FAULT"), f("LDC_FAULT")})})});
            const P complete = g.land({g.inv(fault), g.lor({g.lor({intDone, fpDone}), g.lor({threadDone, controlHere})})});
            const auto notExited = notWord(g, exited);
            const auto resumed = andWords(g, in.at("TOP_MASK"), notExited);
            const P popFound = g.land({inPop, g.land({g.inv(stackEmpty), anyOf(g, resumed)})});
            V nextState = in.at("STATE");
            auto setState = [&](P when, uint64_t s) {
                const auto value = constantBits(g, s, 3);
                nextState = choose(g, when, nextState, value);
            };
            setState(g.land({inIdle, anyValid}), FETCH);
            setState(inFetch, EXEC);
            setState(g.land({complete, g.inv(becomesIdle)}), STALL);
            setState(g.land({complete, becomesIdle}), POP);
            setState(g.land({inStall, g.inv(anyOf(g, slice(in.at("WAIT"), 1, 3)))}), FETCH); // wait <= 1
            setState(popFound, STALL);
            setState(g.land({inPop, stackEmpty}), DONE);
            setState(fault, FAULT);
            const V causeNow = {g.land({inExec, f("UNKNOWN")}), g.land({inExec, f("REG_BEYOND")}), g.land({inExec, f("WIDE_MEM")}),
                                g.land({inExec, f("CONST_BAD")}), g.land({inExec, f("MUFU_BAD")}), controlFault, f("MEM_FAULT"),
                                f("LDC_FAULT")};
            const P newFault = g.land({fault, g.inv(inFault)});
            const auto causeNext = choose(g, newFault, in.at("CAUSE"), causeNow);
            // PC: on to the next instruction, a taken branch, or the resumed entry.
            const P staysForControl = g.land({controlHere, g.lor({syncHere, g.land({isBra, g.inv(takenNone)})})});
            const P pcToNext = g.land({complete, g.inv(staysForControl)});
            V nextPc = choose(g, pcToNext, in.at("PC"), next);
            const P branches = g.land({g.land({g.land({controlHere, isBra}), g.inv(takenNone)}), g.inv(fault)});
            nextPc = choose(g, branches, nextPc, target);
            nextPc = choose(g, popFound, nextPc, in.at("TOP_PC"));
            // Active and exited threads.
            V nextActive = choose(g, inIdle, active, in.at("VALID"));
            const P splits = g.land({controlHere, diverges});
            nextActive = choose(g, splits, nextActive, exec);
            const P leaves = g.land({controlHere, g.lor({exitHere, brkHere})});
            nextActive = choose(g, leaves, nextActive, activeAfterExit);
            const auto noThreads = constantBits(g, 0, W);
            nextActive = choose(g, syncHere, nextActive, noThreads);
            nextActive = choose(g, popFound, nextActive, resumed);
            const auto exitedOr = orWords(g, exited, exec);
            const auto nextExited = choose(g, exitHere, exited, exitedOr);
            // Step, phase, wait, clock.
            const auto incremented = increment(g, sub);
            const P stepping = g.land({inExec, g.lor({g.lor({isInt, isFp}), threadAdvance})});
            V nextSub = choose(g, stepping, sub, incremented);
            const P restart = g.lor({complete, g.inv(inExec)});
            const auto firstStep = constantBits(g, 0, 6);
            nextSub = choose(g, restart, nextSub, firstStep);
            V nextPhase = choose(g, slowStart, V{phase}, V{one});
            nextPhase = choose(g, slowWriting, nextPhase, V{zero});
            const auto waitDown = decrementOrZero(g, in.at("WAIT"));
            const auto nextWait = choose(g, inFetch, waitDown, in.at("STALL_COUNT")); // the fetched instruction's stall
            const auto clockNext = increment(g, in.at("CLOCK"));
            // FP results come out four cycles after issue: the pass written is sub − 4.
            const auto highSteps = slice(sub, pw, 6 - pw);
            const P inPassRange = g.inv(anyOf(g, highSteps));
            const P fpIssuing = g.land({g.land({inExec, isFp}), inPassRange});
            const P fpValid = g.land({fpIssuing, matches(g, highSteps, 0)});
            const auto minusFour = constantBits(g, 64 - 4, 6);
            const auto fpOutStep = slice(addWide(g, sub, minusFour, zero), 0, 6);
            const auto four = constantBits(g, 4, 6);
            const P fpOut = subtractWide(g, sub, four).second; // sub >= 4
            return {{"STATE_NEXT", nextState}, {"STEP_NEXT", nextSub}, {"PHASE_NEXT", nextPhase}, {"WAIT_NEXT", nextWait},
                    {"PC_NEXT", nextPc}, {"ACTIVE_NEXT", nextActive}, {"EXITED_NEXT", nextExited}, {"CAUSE_NEXT", causeNext},
                    {"CLOCK_NEXT", clockNext}, {"COMPLETE", {complete}}, {"FAULT", {fault}}, {"PUSHING", {pushing}},
                    {"DIVERGES", {diverges}}, {"EXIT_HERE", {exitHere}}, {"BRK_HERE", {brkHere}}, {"SLOW_START", {slowStart}},
                    {"SLOW_TAKE", {slowWriting}}, {"MEM_WRITING", {memWriting}}, {"FP_VALID", {fpValid}}, {"FP_OUT", {fpOut}},
                    {"FP_OUT_PASS", slice(fpOutStep, 0, pw)}, {"TARGET", target}, {"NEXT", next}};
        });
    auto C = [&](const char* name) { return ctl.at(name)[0]; };
    for (auto& fpl : fpLanes) wireWord(l, {C("FP_VALID")}, fpl, "VALID_IN");
    wireWord(l, {C("SLOW_START")}, slow, "START");
    wireWord(l, {C("SLOW_TAKE")}, slow, "TAKE");

    // ---- STACK_WRITE: a push writes entry sp; EXIT clears its threads everywhere, BRK above the break entry ----
    Signals pushIn{{"SP", sp.q}, {"PUSHING", {C("PUSHING")}}, {"DIVERGES", {C("DIVERGES")}}, {"SSY", {D("SSY")}}, {"PBK", {D("PBK")}},
                   {"EXIT_HERE", {C("EXIT_HERE")}}, {"BRK_HERE", {C("BRK_HERE")}}, {"POP", {S("POP")}}, {"EMPTY", top.at("EMPTY")},
                   {"FULL", top.at("FULL")}, {"ABOVE_BRK", top.at("ABOVE_BRK")}, {"EXEC", exec}, {"ACTIVE", active.q},
                   {"TARGET", ctl.at("TARGET")}, {"NEXT", ctl.at("NEXT")}};
    for (size_t i = 0; i < STACK_DEPTH; ++i) {
        const std::string n = std::to_string(i);
        pushIn.push_back({"KIND_" + n, stackKind[i].q});
        pushIn.push_back({"PC_" + n, stackPc[i].q});
        pushIn.push_back({"MASK_" + n, stackMask[i].q});
    }
    Widths pushOut{{"SP_NEXT", 4}};
    for (size_t i = 0; i < STACK_DEPTH; ++i) {
        const std::string n = std::to_string(i);
        pushOut.push_back({"KIND_NEXT_" + n, 2});
        pushOut.push_back({"PC_NEXT_" + n, 32});
        pushOut.push_back({"MASK_NEXT_" + n, W});
    }
    const auto stackNext = step(b, l, "STACK_WRITE", "GpuCoreStackWrite", pushIn, pushOut,
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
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
        });
    for (size_t i = 0; i < STACK_DEPTH; ++i) {
        const std::string n = std::to_string(i);
        setD(l, stackKind[i], stackNext.at("KIND_NEXT_" + n));
        setD(l, stackPc[i], stackNext.at("PC_NEXT_" + n));
        setD(l, stackMask[i], stackNext.at("MASK_NEXT_" + n));
    }
    setD(l, sp, stackNext.at("SP_NEXT"));

    // ---- FETCH: the instruction register takes the word at INST_ADDR ----
    const auto irNext = step(b, l, "FETCH", "GpuCoreFetch", {{"FETCH", {S("FETCH")}}, {"IR", I}, {"INST", concat(instLo, instHi)}},
        {{"IR_NEXT", 128}},
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            return {{"IR_NEXT", choose(g, in.at("FETCH")[0], in.at("IR"), in.at("INST"))}};
        }).at("IR_NEXT");
    setD(l, ir, irNext);
    setD(l, state, ctl.at("STATE_NEXT"));
    setD(l, pc, ctl.at("PC_NEXT"));
    setD(l, active, ctl.at("ACTIVE_NEXT"));
    setD(l, exited, ctl.at("EXITED_NEXT"));
    setD(l, sub, ctl.at("STEP_NEXT"));
    setD(l, phase, ctl.at("PHASE_NEXT"));
    setD(l, wait, ctl.at("WAIT_NEXT"));
    setD(l, clock, ctl.at("CLOCK_NEXT"));
    setD(l, cause, ctl.at("CAUSE_NEXT"));

    // ---- WRITEBACK_t: each thread's register write and predicate update ----
    for (size_t t = 0; t < W; ++t) {
        const size_t j = t % L, k = t / L;
        const std::string n = std::to_string(t);
        const auto wb = step(b, l, "WRITEBACK_" + n, "GpuCoreWriteback",
            {{"EXEC", {exec[t]}}, {"INT_Y", intY[j]}, {"INT_PD", {intPd[j]}}, {"INT_PD2", {intPd2[j]}}, {"FP_Y", fpY[j]},
             {"FP_PD", {fpPd[j]}}, {"FP_PD2", {fpPd2[j]}}, {"SLOW_Y", slowY}, {"LOAD_Y", loadY}, {"XBAR_Y", xbar.at("Y_" + n)},
             {"XBAR_PD", xbar.at("PD_" + n)}, {"PRED", preds[t].q}, {"IN_EXEC", {S("EXEC")}}, {"INT", {D("INT")}}, {"FP", {D("FP")}},
             {"XBAR", {D("XBAR")}}, {"PASS", passBits}, {"FP_OUT", {C("FP_OUT")}}, {"FP_OUT_PASS", ctl.at("FP_OUT_PASS")},
             {"SLOW_TAKE", {C("SLOW_TAKE")}}, {"MEM_WRITING", {C("MEM_WRITING")}}, {"LOAD", {D("LOAD")}}, {"LDC", {D("LDC")}},
             {"THREAD", threadIdx}, {"WRITES_RD", {D("WRITES_RD")}}, {"RD_RZ", {D("RD_RZ")}}, {"FAULT", {C("FAULT")}},
             {"WRITES_PRED", {D("WRITES_PRED")}}, {"PD_IDX", pdIdx}, {"PD2_IDX", pd2Idx}, {"RD", slice(rd, 0, aw)},
             {"ME", constantBits(l, t, tw)}, {"MY_PASS", constantBits(l, k, pw)}},
            {{"WE", R}, {"DATA", 32}, {"PRED_NEXT", 7}},
            [R](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
                auto f = [&](const char* name) { return in.at(name)[0]; };
                const P inExec = f("IN_EXEC"), exec = f("EXEC"), isXbar = f("XBAR");
                // Which thread and pass this copy writes are inputs, so every copy shares one program.
                auto same = [&](const V& a, const V& b) { return allOf(g, invertAll(g, gateWords(g, GateKind::Xor, a, b))); };
                const P myPass = same(in.at("PASS"), in.at("MY_PASS"));
                const P intWrite = g.land({g.land({g.land({inExec, f("INT")}), myPass}), exec});
                // FP results come out for sub in [4, P + 3]: pass sub − 4.
                const P fpMyPass = same(in.at("FP_OUT_PASS"), in.at("MY_PASS"));
                const P fpWrite = g.land({g.land({g.land({inExec, f("FP")}), g.land({f("FP_OUT"), fpMyPass})}), exec});
                const P meServed = same(in.at("THREAD"), in.at("ME"));
                const P slowWrite = g.land({f("SLOW_TAKE"), meServed});
                const P memWrite = g.land({g.land({f("MEM_WRITING"), meServed}), g.lor({f("LOAD"), f("LDC")})});
                const P xbarWrite = g.land({g.land({inExec, isXbar}), exec});
                V data = constantBits(g, 0, 32);
                data = choose(g, intWrite, data, in.at("INT_Y"));
                data = choose(g, fpWrite, data, in.at("FP_Y"));
                data = choose(g, slowWrite, data, in.at("SLOW_Y"));
                data = choose(g, memWrite, data, in.at("LOAD_Y"));
                data = choose(g, xbarWrite, data, in.at("XBAR_Y"));
                const P anyWrite = anyOf(g, {intWrite, fpWrite, slowWrite, memWrite, xbarWrite});
                const P fault = f("FAULT");
                const P regWrite = g.land({g.land({anyWrite, f("WRITES_RD")}), g.land({g.inv(f("RD_RZ")), g.inv(fault)})});
                // Predicates.
                P pdValue = g.bit(false), pd2Value = g.bit(false);
                pdValue = choose(g, intWrite, V{pdValue}, V{f("INT_PD")})[0];
                pd2Value = choose(g, intWrite, V{pd2Value}, V{f("INT_PD2")})[0];
                pdValue = choose(g, fpWrite, V{pdValue}, V{f("FP_PD")})[0];
                pd2Value = choose(g, fpWrite, V{pd2Value}, V{f("FP_PD2")})[0];
                pdValue = choose(g, xbarWrite, V{pdValue}, V{f("XBAR_PD")})[0];
                const P predWrite = g.land({g.land({anyWrite, f("WRITES_PRED")}), g.inv(fault)});
                V np = in.at("PRED");
                for (size_t i = 0; i < 7; ++i) {
                    const P toPd = g.land({predWrite, matches(g, in.at("PD_IDX"), i)});
                    const P toPd2 = g.land({g.land({predWrite, matches(g, in.at("PD2_IDX"), i)}), g.inv(isXbar)});
                    np[i] = choose(g, toPd, V{np[i]}, V{pdValue})[0];
                    np[i] = choose(g, toPd2, V{np[i]}, V{pd2Value})[0];
                }
                V enables;
                for (size_t r = 0; r < R; ++r) enables.push_back(g.land({regWrite, matches(g, in.at("RD"), r)}));
                return {{"WE", enables}, {"DATA", data}, {"PRED_NEXT", np}};
            },
            "thread");
        for (size_t r = 0; r < R; ++r) {
            wireWord(l, {wb.at("WE")[r]}, regs[t][r], "WE");
            wireWord(l, wb.at("DATA"), regs[t][r], "D");
        }
        setD(l, preds[t], wb.at("PRED_NEXT"));
    }

    // ---- outputs ----
    driveWord(l, pc.q, *this, "INST_ADDR");
    driveWord(l, {memRequest}, *this, "MEM_REQ");
    driveWord(l, mem.at("WRITE"), *this, "MEM_WRITE");
    driveWord(l, mem.at("ADDR"), *this, "MEM_ADDR");
    driveWord(l, served.at("C"), *this, "MEM_DATA_OUT");
    driveWord(l, memSizeCode, *this, "MEM_SIZE");
    const P noSpace = l.bit(false);
    driveWord(l, {mem.at("LOCAL")[0], noSpace}, *this, "MEM_SPACE");
    driveWord(l, widen(l, threadIdx, 6), *this, "MEM_THREAD");
    driveWord(l, ctl.at("COMPLETE"), *this, "RETIRE");
    driveWord(l, pc.q, *this, "RETIRE_PC");
    driveWord(l, exec, *this, "RETIRE_EXEC");
    driveWord(l, {S("DONE")}, *this, "DONE");
    driveWord(l, {S("FAULT")}, *this, "ERROR");
    driveWord(l, cause.q, *this, "FAULT_CAUSE");
    (void)psIdx;
    (void)guardIdx;
    l.finish();
}

uint64_t GpuSimtCore::read(const std::string& name) const {
    const auto it = state_.find(name);
    if (it == state_.end()) throw std::logic_error("GpuSimtCore is not built");
    uint64_t value = 0;
    size_t first = 0;
    for (const auto& [weak, bits] : it->second.parts) {
        const auto part = weak.lock();
        if (!part) throw std::logic_error("GpuSimtCore: a state register is gone");
        const uint64_t word = part->getOutputPinDynamic("Q")->getValueAsUInt64();
        value |= (word & ((uint64_t(1) << bits) - 1)) << first;
        first += bits;
    }
    return value;
}

WarpState GpuSimtCore::snapshotWarpState() const {
    WarpState s;
    s.pc = uint32_t(read("PC"));
    s.active = read("ACTIVE");
    s.exited = read("EXITED");
    s.stallLeft = unsigned(read("WAIT"));
    const uint64_t state = read("STATE");
    s.done = state == DONE;
    s.fault = state == FAULT;
    s.faultCause = uint8_t(read("FAULT_CAUSE"));
    const uint64_t depth = std::min<uint64_t>(read("SP"), STACK_DEPTH);
    for (uint64_t i = 0; i < depth; ++i) {
        const std::string k = std::to_string(i);
        s.stack.push_back({WarpStackKind(read("STACK_KIND_" + k)), uint32_t(read("STACK_PC_" + k)), read("STACK_MASK_" + k)});
    }
    for (size_t t = 0; t < threads_; ++t) {
        s.predicates.push_back(uint8_t(read("PRED_" + std::to_string(t))));
        std::vector<uint32_t> words;
        for (size_t r = 0; r < registers_; ++r) words.push_back(uint32_t(read("R_" + std::to_string(t) + "_" + std::to_string(r))));
        s.registers.push_back(std::move(words));
    }
    return s;
}

} // namespace circuit::gpu_hw

namespace circuit::families {
namespace {
template <size_t W, size_t L, size_t R> const ComponentFamily& coreFamily() {
    static const std::string id = "gpu.simt-core.w" + std::to_string(W) + ".l" + std::to_string(L) + ".r" + std::to_string(R);
    static const std::string type = "GpuSimtCore<" + std::to_string(W) + "," + std::to_string(L) + "," + std::to_string(R) + ">";
    static const ComponentFamily family{id, type, [](IOComponent* p) { circuit::gpu_hw::simtCorePins(p, W); },
        [](const std::string& n, const std::shared_ptr<BuildContext>& c) {
            return Component::createWithContext<circuit::gpu_hw::GpuSimtCore>(c, n, W, L, R);
        },
        nullptr};
    return family;
}
} // namespace
const ComponentFamily& gpuSimtCore(size_t threads, size_t lanes, size_t registers) {
    if (threads == 4 && lanes == 2 && registers == 16) return coreFamily<4, 2, 16>();
    if (threads == 8 && lanes == 4 && registers == 32) return coreFamily<8, 4, 32>();
    if (threads == 32 && lanes == 16 && registers == 32) return coreFamily<32, 16, 32>();
    throw std::invalid_argument("GpuSimtCore: instances are (4, 2, 16), (8, 4, 32) and (32, 16, 32)");
}
} // namespace circuit::families
