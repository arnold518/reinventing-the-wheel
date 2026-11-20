#include "modules/gpu/GpuCore.hpp"

#include "../float/FloatLogic.hpp"
#include "components/selection/ComponentCatalog.hpp"
#include "components/selection/FamilyRegistration.hpp"
#include "gpu/GpuIsa.hpp"
#include "gpu/GpuReferenceSimulator.hpp"
#include "modules/gpu/GpuLanes.hpp"
#include "modules/storage/RegisterFile.hpp"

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
V counterBits(Logic& l, uint64_t v, size_t w) { return constantBits(l, v, w); }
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
enum Kind : uint64_t { SYNC_ENTRY = 0, DIV_ENTRY = 1, BRK_ENTRY = 2 };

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
    Logic l(b);
    const size_t W = threads_, L = lanes_, R = registers_, passes = W / L;
    const size_t aw = log2Exact(R);
    const P clk = readWord(l, *this, "CLK", 1)[0];
    const P rst = readWord(l, *this, "RST", 1)[0];
    const P zero = l.bit(false), one = l.bit(true);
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
    registerFiles_.clear();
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
    const auto& S = state.q;
    const P inIdle = matches(l, S, IDLE), inFetch = matches(l, S, FETCH), inExec = matches(l, S, EXEC), inPop = matches(l, S, POP);
    const P inStall = matches(l, S, STALL), inDone = matches(l, S, DONE), inFault = matches(l, S, FAULT);

    // ---- decode ----
    const auto& I = ir.q;
    const auto opcode = slice(I, 0, 12);
    const auto guardIdx = slice(I, 12, 3);
    const P guardNeg = I[15];
    const auto rd = slice(I, 16, 8), ra = slice(I, 24, 8), bField = slice(I, 32, 32), rc = slice(I, 64, 8);
    const auto bForm = slice(I, 72, 2);
    const auto pdIdx = slice(I, 74, 3), pd2Idx = slice(I, 77, 3), psIdx = slice(I, 80, 3);
    const P psNeg = I[83];
    const auto mods = slice(I, 86, gpu::MODIFIER_BITS);
    const auto stallField = slice(I, 105, 4);
    const P bReg = matches(l, bForm, 0), bImm = matches(l, bForm, 1), bConst = matches(l, bForm, 2);
    const auto rb = slice(bField, 0, 8);

    const P isInt = anyOp(l, opcode, {Op::IADD3, Op::IMAD, Op::LEA, Op::LOP3, Op::SHF, Op::ISETP, Op::IMNMX, Op::POPC, Op::FLO,
                                      Op::SEL, Op::FSEL, Op::MOV, Op::PLOP3});
    const P isFp = anyOp(l, opcode, {Op::FADD, Op::FMUL, Op::FFMA, Op::FSETP, Op::FMNMX});
    const P isSlow = anyOp(l, opcode, {Op::FDIV, Op::FSQRT, Op::MUFU, Op::I2F, Op::F2I});
    const P isS2R = isOp(l, opcode, Op::S2R), isShfl = isOp(l, opcode, Op::SHFL), isVote = isOp(l, opcode, Op::VOTE);
    const P isXbar = anyOf(l, {isS2R, isShfl, isVote});
    const P isLdc = isOp(l, opcode, Op::LDC);
    const P isLoad = anyOp(l, opcode, {Op::LDG, Op::LDL, Op::LD});
    const P isStore = anyOp(l, opcode, {Op::STG, Op::STL, Op::ST});
    const P isMem = anyOf(l, {isLoad, isStore, isLdc});
    const P isBra = isOp(l, opcode, Op::BRA), isExit = isOp(l, opcode, Op::EXIT), isSsy = isOp(l, opcode, Op::SSY);
    const P isPbk = isOp(l, opcode, Op::PBK), isSync = isOp(l, opcode, Op::SYNC), isBrk = isOp(l, opcode, Op::BRK);
    const P isBar = isOp(l, opcode, Op::BAR), isNop = anyOp(l, opcode, {Op::NOP, Op::MEMBAR});
    const P isControl = anyOf(l, {isBra, isExit, isSsy, isPbk, isSync, isBrk, isBar, isNop});
    const P known = anyOf(l, {isInt, isFp, isSlow, isXbar, isMem, isControl});
    const P writesPred = anyOp(l, opcode, {Op::ISETP, Op::PLOP3, Op::FSETP, Op::SHFL, Op::VOTE});
    const P writesRd = l.land({anyOf(l, {isInt, isFp, isSlow, isXbar, isLoad, isLdc}), l.inv(anyOp(l, opcode, {Op::ISETP, Op::PLOP3, Op::FSETP}))});
    const P rdIsRz = matches(l, rd, 255);
    // Faults: registers beyond R; unsupported forms.
    auto beyond = [&](const V& r) { return l.land({l.inv(matches(l, r, 255)), anyOf(l, slice(r, aw, 8 - aw))}); };
    const auto memSizeCode = slice(mods, 0, 3);
    const P wideMem = l.land({isMem, l.lor({matches(l, memSizeCode, 5), matches(l, memSizeCode, 6)})});
    const P constBad = l.land({bConst, l.lor({anyOf(l, slice(bField, 16, 5)), anyOf(l, slice(bField, 9, 7))})});
    const auto mufuFn = slice(mods, 0, 4);
    const P mufuBad = l.land({isOp(l, opcode, Op::MUFU), l.inv(l.lor({matches(l, mufuFn, 4), matches(l, mufuFn, 8)}))});
    const P regBeyond = anyOf(l, {beyond(rd), beyond(ra), beyond(rc), l.land({bReg, beyond(rb)})});
    const P decodeFault = anyOf(l, {l.inv(known), regBeyond, wideMem, constBad, mufuBad});

    // ---- constant bank 0: four 32-word files ----
    std::vector<std::shared_ptr<IOComponent>> constBanks;
    const auto bWord = slice(bField, 2, 7); // B's constant offset as a word index
    std::vector<V> constUniform, constIndexed;
    for (size_t k = 0; k < 4; ++k) constBanks.push_back(part(b, circuit::storage::registerFile(32, 32, {false}), "CONST_" + std::to_string(k)));
    (void)constIndexed;

    // ---- register files: two copies per thread, written together ----
    std::vector<std::shared_ptr<IOComponent>> rfA, rfB;
    std::vector<V> aVal, bVal, cVal, guard, psVal, pqVal, prVal;
    const P raRz = matches(l, ra, 255), rbRz = matches(l, rb, 255), rcRz = matches(l, rc, 255);
    for (size_t t = 0; t < W; ++t) {
        rfA.push_back(part(b, circuit::storage::registerFile(32, R, {false}), "RF_" + std::to_string(t) + "_A"));
        rfB.push_back(part(b, circuit::storage::registerFile(32, R, {false}), "RF_" + std::to_string(t) + "_B"));
        registerFiles_.push_back(rfA.back());
    }
    // Constant reads: uniform (B's constant) on RS1, per-thread (LDC) on RS2 (address set below).
    for (size_t k = 0; k < 4; ++k) {
        auto& bank = constBanks[k];
        l.wire(clk, bank->getInputPin("CLK"));
        l.wire(rst, bank->getInputPin("RST"));
        const P bankSel = matches(l, slice(constAddr, 5, 2), k);
        wireWord(l, {l.land({constWe, bankSel})}, bank, "REG_WRITE");
        wireWord(l, slice(constAddr, 0, 5), bank, "RD_ADDR");
        wireWord(l, constData, bank, "WRITE_DATA");
        wireWord(l, slice(bWord, 0, 5), bank, "RS1_ADDR");
        constUniform.push_back(partWord(l, bank, "RS1_DATA", 32));
    }
    const auto constB = select(l, constUniform, slice(bWord, 5, 2));
    for (size_t t = 0; t < W; ++t) {
        for (auto* rf : {&rfA[t], &rfB[t]}) {
            l.wire(clk, (*rf)->getInputPin("CLK"));
            l.wire(rst, (*rf)->getInputPin("RST"));
        }
        wireWord(l, slice(ra, 0, aw), rfA[t], "RS1_ADDR");
        wireWord(l, slice(rb, 0, aw), rfA[t], "RS2_ADDR");
        wireWord(l, slice(rc, 0, aw), rfB[t], "RS1_ADDR");
        wireWord(l, slice(rc, 0, aw), rfB[t], "RS2_ADDR");
        const auto rs1 = partWord(l, rfA[t], "RS1_DATA", 32), rs2 = partWord(l, rfA[t], "RS2_DATA", 32);
        const auto rcData = partWord(l, rfB[t], "RS1_DATA", 32);
        aVal.push_back(andWith(l, rs1, l.inv(raRz)));
        const auto rbValue = andWith(l, rs2, l.inv(rbRz));
        bVal.push_back(choose(l, bConst, choose(l, bImm, rbValue, bField), constB));
        cVal.push_back(andWith(l, rcData, l.inv(rcRz)));
        // Predicates (index 7: PT).
        V p = preds[t].q;
        p.push_back(one);
        guard.push_back({l.lx({bitAt(l, p, guardIdx), guardNeg})});
        psVal.push_back({l.lx({bitAt(l, p, psIdx), psNeg})});
        pqVal.push_back({l.lx({bitAt(l, p, slice(mods, 0, 3)), mods[3]})});
        prVal.push_back({l.lx({bitAt(l, p, slice(mods, 4, 3)), mods[7]})});
    }
    V guardBits, exec;
    for (size_t t = 0; t < W; ++t) guardBits.push_back(guard[t][0]);
    exec = andWords(l, active.q, guardBits);

    // ---- integer and FP32 lanes, pass by pass ----
    const auto passBits = slice(sub.q, 0, std::max<size_t>(1, log2Exact(passes)));
    auto passOf = [&](const std::vector<V>& perThread, size_t j, const V& passIndex) {
        std::vector<V> options;
        for (size_t k = 0; k < passes; ++k) options.push_back(perThread[k * L + j]);
        return select(l, options, passIndex);
    };
    std::vector<V> intY, fpY;
    std::vector<P> intPd, intPd2, fpPd, fpPd2;
    // FP results come out four cycles later: the pass being written is sub − 4.
    const auto fpOutPass = slice(slice(addWide(l, sub.q, constantBits(l, 64 - 4, 6), zero), 0, 6), 0, passBits.size());
    const P fpIssuing = l.land({l.land({inExec, isFp}), l.inv(anyOf(l, slice(sub.q, passBits.size(), 6 - passBits.size())))});
    const P fpInPassRange = matches(l, slice(sub.q, passBits.size(), 6 - passBits.size()), 0);
    const P fpOut = subtractWide(l, sub.q, constantBits(l, 4, 6)).second; // sub >= 4
    for (size_t j = 0; j < L; ++j) {
        auto lane = part(b, circuit::families::gpuIntegerLane(), "INT_LANE_" + std::to_string(j));
        wireWord(l, opcode, lane, "OPCODE");
        wireWord(l, mods, lane, "MODS");
        wireWord(l, passOf(aVal, j, passBits), lane, "A");
        wireWord(l, passOf(bVal, j, passBits), lane, "B");
        wireWord(l, passOf(cVal, j, passBits), lane, "C");
        wireWord(l, passOf(psVal, j, passBits), lane, "PS");
        wireWord(l, passOf(pqVal, j, passBits), lane, "PQ");
        wireWord(l, passOf(prVal, j, passBits), lane, "PR");
        intY.push_back(partWord(l, lane, "Y", 32));
        intPd.push_back(partWord(l, lane, "PD", 1)[0]);
        intPd2.push_back(partWord(l, lane, "PD2", 1)[0]);
        auto fpl = part(b, circuit::families::gpuFloatLane(), "FP_LANE_" + std::to_string(j));
        l.wire(clk, fpl->getInputPin("CLK"));
        l.wire(rst, fpl->getInputPin("RST"));
        wireWord(l, {l.land({fpIssuing, fpInPassRange})}, fpl, "VALID_IN");
        wireWord(l, opcode, fpl, "OPCODE");
        wireWord(l, mods, fpl, "MODS");
        wireWord(l, passOf(aVal, j, passBits), fpl, "A");
        wireWord(l, passOf(bVal, j, passBits), fpl, "B");
        wireWord(l, passOf(cVal, j, passBits), fpl, "C");
        wireWord(l, passOf(psVal, j, passBits), fpl, "PS");
        fpY.push_back(partWord(l, fpl, "Y", 32));
        fpPd.push_back(partWord(l, fpl, "PD", 1)[0]);
        fpPd2.push_back(partWord(l, fpl, "PD2", 1)[0]);
    }

    // ---- the thread being served (slow unit, memory, LDC) ----
    const auto threadIdx = slice(sub.q, 0, std::max<size_t>(1, log2Exact(W)));
    const P threadInRange = l.inv(anyOf(l, slice(sub.q, threadIdx.size(), 6 - threadIdx.size())));
    const auto threadA = select(l, aVal, threadIdx), threadB = select(l, bVal, threadIdx), threadC = select(l, cVal, threadIdx);
    const P threadExec = l.land({bitAt(l, exec, threadIdx), threadInRange});

    // The slow unit.
    auto slow = part(b, circuit::families::gpuSlowUnit(), "SLOW_UNIT");
    l.wire(clk, slow->getInputPin("CLK"));
    l.wire(rst, slow->getInputPin("RST"));
    const P slowHere = l.land({inExec, isSlow});
    const P slowStart = l.land({l.land({slowHere, threadExec}), l.inv(phase.q[0])});
    const P slowDone = partWord(l, slow, "DONE", 1)[0];
    const P slowWriting = l.land({l.land({slowHere, phase.q[0]}), slowDone});
    wireWord(l, {slowStart}, slow, "START");
    wireWord(l, {slowWriting}, slow, "TAKE");
    wireWord(l, opcode, slow, "OPCODE");
    wireWord(l, mods, slow, "MODS");
    wireWord(l, threadA, slow, "A");
    wireWord(l, threadB, slow, "B");
    const auto slowY = partWord(l, slow, "Y", 32);

    // Memory: address Ra + offset; generic addresses in the local window are local.
    const auto memAddrRaw = add(l, threadA, bField);
    const P isLocalOp = anyOp(l, opcode, {Op::LDL, Op::STL});
    const P isGenericOp = anyOp(l, opcode, {Op::LD, Op::ST});
    const P inLocalWindow = matches(l, slice(memAddrRaw, 24, 8), gpu::LOCAL_WINDOW >> 24);
    const P inSharedWindow = matches(l, slice(memAddrRaw, 24, 8), gpu::SHARED_WINDOW >> 24);
    const P local = l.lor({isLocalOp, l.land({isGenericOp, inLocalWindow})});
    auto memAddr = memAddrRaw;
    for (size_t i = 24; i < 32; ++i) memAddr[i] = l.land({memAddrRaw[i], l.inv(l.land({isGenericOp, inLocalWindow}))});
    const P memHere = l.land({inExec, isMem});
    const P memRequest = l.land({l.land({memHere, threadExec}), l.inv(isLdc)});
    const P memFault = l.land({memRequest, l.land({isGenericOp, inSharedWindow})});
    // Loads: zero or sign extension of 8- and 16-bit data.
    const P s8 = matches(l, memSizeCode, 1), s16 = matches(l, memSizeCode, 3), u8 = matches(l, memSizeCode, 0), u16 = matches(l, memSizeCode, 2);
    V loaded = memDataIn;
    {
        V b8 = slice(memDataIn, 0, 8), b16 = slice(memDataIn, 0, 16);
        const P sign8 = l.land({s8, memDataIn[7]}), sign16 = l.land({s16, memDataIn[15]});
        while (b8.size() < 32) b8.push_back(sign8);
        while (b16.size() < 32) b16.push_back(sign16);
        loaded = choose(l, l.lor({u8, s8}), choose(l, l.lor({u16, s16}), memDataIn, b16), b8);
    }
    // LDC: the thread's constant (32-bit), on the banks' second port.
    const auto ldcAddr = add(l, threadA, bField);
    const P ldcFault = l.land({l.land({memHere, l.land({isLdc, threadExec})}), l.lor({anyOf(l, slice(ldcAddr, 9, 23)), anyOf(l, slice(ldcAddr, 0, 2))})});
    std::vector<V> constPerThread;
    for (size_t k = 0; k < 4; ++k) {
        wireWord(l, slice(ldcAddr, 2, 5), constBanks[k], "RS2_ADDR");
        constPerThread.push_back(partWord(l, constBanks[k], "RS2_DATA", 32));
    }
    const auto ldcValue = select(l, constPerThread, slice(ldcAddr, 7, 2));
    const P memWriting = l.land({memHere, l.lor({l.land({memRequest, memReady}), l.land({isLdc, threadExec})})});

    // ---- S2R, SHFL, VOTE: every thread at once ----
    std::vector<V> xbarY;
    std::vector<P> xbarPd;
    {
        const auto sr = slice(mods, 0, 8);
        // VOTE over the executing threads.
        V votes;
        for (size_t t = 0; t < W; ++t) votes.push_back(l.land({exec[t], psVal[t][0]}));
        const P anyVote = anyOf(l, votes);
        V allTerms;
        for (size_t t = 0; t < W; ++t) allTerms.push_back(l.lor({l.inv(exec[t]), psVal[t][0]}));
        const P allVote = allOf(l, allTerms);
        const auto voteMode = slice(mods, 0, 2);
        const P voteResult = choose(l, voteMode[1], choose(l, voteMode[0], V{allVote}, V{anyVote}), V{l.lor({allVote, l.inv(anyVote)})})[0];
        const auto ballot = widen(l, votes, 32);
        const auto mode = slice(mods, 0, 2);
        const auto clamp = slice(mods, 2, 13);
        const auto cval = slice(clamp, 0, 5), segmask = slice(clamp, 8, 5);
        for (size_t t = 0; t < W; ++t) {
            const auto lane = constantBits(l, t, 5);
            const auto sel = select(l, {constantBits(l, t, 32), tid[0][t], tid[1][t], tid[2][t], ctaid[0], ctaid[1], ctaid[2], clock.q},
                                    slice(sr, 0, 3));
            // SHFL: PTX's rule (lanes of 5 bits).
            const auto bv = slice(bVal[t], 0, 5);
            const auto minLane = andWords(l, lane, segmask);
            const auto maxLane = orWords(l, minLane, andWords(l, cval, notWord(l, segmask)));
            const auto idxJ = orWords(l, minLane, andWords(l, bv, notWord(l, segmask)));
            const auto upJ6 = slice(addWide(l, widen(l, lane, 6), invertAll(l, widen(l, bv, 6)), one), 0, 6); // lane − b
            const P upNegative = upJ6[5];
            const auto downJ6 = slice(addWide(l, widen(l, lane, 6), widen(l, bv, 6), zero), 0, 6);
            const auto bflyJ = gateWords(l, GateKind::Xor, lane, bv);
            // j <= maxLane (j of 6 bits): no borrow of maxLane − j.
            auto le = [&](const V& j6) { return subtractWide(l, widen(l, maxLane, 6), j6).second; };
            auto ge = [&](const V& j6) { return subtractWide(l, j6, widen(l, maxLane, 6)).second; };
            const P pIdx = le(widen(l, idxJ, 6)), pUp = l.land({l.inv(upNegative), ge(upJ6)}), pDown = le(downJ6), pBfly = le(widen(l, bflyJ, 6));
            const auto j6 = select(l, {widen(l, idxJ, 6), upJ6, downJ6, widen(l, bflyJ, 6)}, mode);
            const P pv = select(l, {{pIdx}, {pUp}, {pDown}, {pBfly}}, mode)[0];
            const P jInWarp = l.inv(anyOf(l, slice(j6, log2Exact(W), 6 - log2Exact(W))));
            const auto jIdx = slice(j6, 0, std::max<size_t>(1, log2Exact(W)));
            const P jValid = l.land({jInWarp, bitAt(l, validThreads, jIdx)});
            const P take = l.land({pv, jValid});
            const auto shflValue = choose(l, take, aVal[t], select(l, aVal, jIdx));
            V y = choose(l, isS2R, constantBits(l, 0, 32), sel);
            y = choose(l, isShfl, y, shflValue);
            y = choose(l, isVote, y, ballot);
            xbarY.push_back(y);
            xbarPd.push_back(choose(l, isVote, V{pv}, V{voteResult})[0]);
        }
    }

    // ---- the step within the instruction, and completion ----
    const P lastPass = matches(l, slice(sub.q, 0, 6), passes - 1);
    const P fpLast = matches(l, sub.q, passes - 1 + 4);
    const P threadLast = matches(l, sub.q, W - 1);
    const P threadAdvance = l.lor({l.land({slowHere, l.lor({l.land({l.inv(phase.q[0]), l.inv(threadExec)}), slowWriting})}),
                                   l.land({memHere, l.lor({l.inv(threadExec), memWriting})})});
    const P intDone = l.land({l.land({inExec, l.lor({isInt, isXbar})}), l.lor({lastPass, isXbar})});
    const P fpDone = l.land({l.land({inExec, isFp}), fpLast});
    const P threadDone = l.land({l.land({threadAdvance, threadLast}), l.lor({isSlow, isMem})});
    const P barFault = l.land({isBar, l.inv(allOf(l, gateWords(l, GateKind::Xor, exec, notWord(l, active.q))))}); // exec != active
    const P controlHere = l.land({inExec, isControl});

    // ---- control flow (one cycle) ----
    const auto next = add(l, pc.q, constantBits(l, 16, 32));
    const auto target = add(l, next, bField);
    const P takenAll = allOf(l, gateWords(l, GateKind::Xor, exec, notWord(l, active.q)));
    const P takenNone = l.inv(anyOf(l, exec));
    const P diverges = l.land({isBra, l.land({l.inv(takenAll), l.inv(takenNone)})});
    const P guarded = l.inv(l.land({matches(l, guardIdx, 7), l.inv(guardNeg)}));
    // Stack facts.
    const auto spNext = increment(l, sp.q);
    const auto spPrev = decrementOrZero(l, sp.q);
    const P stackEmpty = matches(l, sp.q, 0);
    const P stackFull = matches(l, sp.q, STACK_DEPTH);
    std::vector<V> kinds, pcs, masks;
    for (size_t i = 0; i < STACK_DEPTH; ++i) {
        kinds.push_back(stackKind[i].q);
        pcs.push_back(stackPc[i].q);
        masks.push_back(stackMask[i].q);
    }
    const auto topIdx = slice(spPrev, 0, 3);
    const auto topKind = select(l, kinds, topIdx), topPc = select(l, pcs, topIdx), topMask = select(l, masks, topIdx);
    // Entries above the topmost break entry (BRK clears its threads from them).
    std::vector<P> inStack, aboveBrk;
    V brkPresent;
    for (size_t i = 0; i < STACK_DEPTH; ++i) {
        // i < sp
        inStack.push_back(l.inv(subtractWide(l, constantBits(l, i, 4), sp.q).second));
    }
    for (size_t i = 0; i < STACK_DEPTH; ++i) brkPresent.push_back(l.land({inStack[i], matches(l, kinds[i], BRK_ENTRY)}));
    for (size_t i = 0; i < STACK_DEPTH; ++i) {
        V atOrAbove;
        for (size_t j = i; j < STACK_DEPTH; ++j) atOrAbove.push_back(brkPresent[j]);
        aboveBrk.push_back(l.inv(anyOf(l, atOrAbove)));
    }
    const P anyBrk = anyOf(l, brkPresent);
    const P pushing = l.land({controlHere, l.lor({l.lor({isSsy, isPbk}), diverges})});
    const P syncHere = l.land({controlHere, isSync});
    const P brkHere = l.land({controlHere, isBrk});
    const P exitHere = l.land({controlHere, isExit});
    const P controlFault = l.land({controlHere, anyOf(l, {l.land({pushing, stackFull}), l.land({l.lor({isSsy, isPbk}), guarded}),
                                                         l.land({isSync, l.lor({stackEmpty, matches(l, topKind, BRK_ENTRY)})}),
                                                         l.land({isSync, guarded}), l.land({isBrk, l.inv(anyBrk)}), barFault})});
    const auto activeAfterExit = andWords(l, active.q, notWord(l, exec));
    const P becomesIdle = l.lor({syncHere, l.land({l.lor({exitHere, brkHere}), l.inv(anyOf(l, activeAfterExit))})});

    // ---- next state ----
    const P anyValid = anyOf(l, validThreads);
    const P fault = l.lor({l.land({inExec, decodeFault}), l.lor({controlFault, l.lor({memFault, ldcFault})})});
    const P complete = l.land({l.inv(fault), l.lor({l.lor({intDone, fpDone}), l.lor({threadDone, controlHere})})});
    const P popFound = l.land({inPop, l.land({l.inv(stackEmpty), anyOf(l, andWords(l, topMask, notWord(l, exited.q)))})});
    V nextState = state.q;
    auto setState = [&](P when, uint64_t s) { nextState = choose(l, when, nextState, constantBits(l, s, 3)); };
    setState(l.land({inIdle, anyValid}), FETCH);
    setState(inFetch, EXEC);
    setState(l.land({complete, l.inv(becomesIdle)}), STALL);
    setState(l.land({complete, becomesIdle}), POP);
    setState(l.land({inStall, l.inv(anyOf(l, slice(wait.q, 1, 3)))}), FETCH); // wait <= 1
    setState(popFound, STALL);
    setState(l.land({inPop, stackEmpty}), DONE);
    setState(fault, FAULT);
    setD(l, state, nextState);
    const V causeNow = {l.land({inExec, l.inv(known)}), l.land({inExec, regBeyond}), l.land({inExec, wideMem}), l.land({inExec, constBad}),
                        l.land({inExec, mufuBad}), controlFault, memFault, ldcFault};
    setD(l, cause, choose(l, l.land({fault, l.inv(inFault)}), cause.q, causeNow));

    // PC and IR.
    V nextPc = pc.q;
    const P pcToNext = l.land({complete, l.inv(l.land({controlHere, l.lor({syncHere, l.land({isBra, l.inv(takenNone)})})}))});
    nextPc = choose(l, pcToNext, nextPc, next);
    nextPc = choose(l, l.land({l.land({l.land({controlHere, isBra}), l.inv(takenNone)}), l.inv(fault)}), nextPc, target);
    nextPc = choose(l, popFound, nextPc, topPc);
    setD(l, pc, nextPc);
    setD(l, ir, choose(l, inFetch, ir.q, concat(instLo, instHi)));

    // Active and exited threads.
    V nextActive = active.q;
    nextActive = choose(l, inIdle, nextActive, validThreads);
    nextActive = choose(l, l.land({controlHere, diverges}), nextActive, exec);
    nextActive = choose(l, l.land({controlHere, l.lor({exitHere, brkHere})}), nextActive, activeAfterExit);
    nextActive = choose(l, syncHere, nextActive, constantBits(l, 0, W));
    nextActive = choose(l, popFound, nextActive, andWords(l, topMask, notWord(l, exited.q)));
    setD(l, active, nextActive);
    setD(l, exited, choose(l, exitHere, exited.q, orWords(l, exited.q, exec)));

    // The stack: a push writes entry sp; EXIT clears its threads everywhere, BRK above the break entry.
    const auto pushKind = choose(l, isPbk, choose(l, isSsy, constantBits(l, DIV_ENTRY, 2), constantBits(l, SYNC_ENTRY, 2)),
                                 constantBits(l, BRK_ENTRY, 2));
    const auto pushPc = choose(l, diverges, target, next);
    const auto pushMask = choose(l, diverges, active.q, andWords(l, active.q, notWord(l, exec)));
    for (size_t i = 0; i < STACK_DEPTH; ++i) {
        const P here = l.land({pushing, matches(l, sp.q, i)});
        setD(l, stackKind[i], choose(l, here, kinds[i], pushKind));
        setD(l, stackPc[i], choose(l, here, pcs[i], pushPc));
        V m = masks[i];
        m = choose(l, exitHere, m, andWords(l, m, notWord(l, exec)));
        m = choose(l, l.land({brkHere, aboveBrk[i]}), m, andWords(l, m, notWord(l, exec)));
        m = choose(l, here, m, pushMask);
        setD(l, stackMask[i], m);
    }
    V nextSp = sp.q;
    nextSp = choose(l, l.land({pushing, l.inv(stackFull)}), nextSp, spNext);
    nextSp = choose(l, l.land({inPop, l.inv(stackEmpty)}), nextSp, spPrev);
    setD(l, sp, nextSp);

    // Step, phase, wait, clock.
    V nextSub = increment(l, sub.q);
    const P stepping = l.land({inExec, l.lor({l.lor({isInt, isFp}), threadAdvance})});
    nextSub = choose(l, stepping, sub.q, nextSub);
    nextSub = choose(l, l.lor({complete, l.inv(inExec)}), nextSub, constantBits(l, 0, 6));
    setD(l, sub, nextSub);
    V nextPhase = phase.q;
    nextPhase = choose(l, slowStart, nextPhase, V{one});
    nextPhase = choose(l, slowWriting, nextPhase, V{zero});
    setD(l, phase, nextPhase);
    V nextWait = decrementOrZero(l, wait.q);
    nextWait = choose(l, inFetch, nextWait, slice(instHi, 41, 4)); // the fetched instruction's stall
    (void)stallField;
    setD(l, wait, nextWait);
    setD(l, clock, increment(l, clock.q));

    // ---- write back ----
    for (size_t t = 0; t < W; ++t) {
        const size_t j = t % L, k = t / L;
        const P myPass = matches(l, passBits, k);
        const P intWrite = l.land({l.land({l.land({inExec, isInt}), myPass}), exec[t]});
        // FP results come out for sub in [4, P + 3]: pass sub − 4.
        const P fpWrite = l.land({l.land({l.land({inExec, isFp}), l.land({fpOut, matches(l, fpOutPass, k)})}), exec[t]});
        const P meServed = matches(l, threadIdx, t);
        const P slowWrite = l.land({slowWriting, meServed});
        const P memWrite = l.land({l.land({memWriting, meServed}), l.lor({isLoad, isLdc})});
        const P xbarWrite = l.land({l.land({inExec, isXbar}), exec[t]});
        V data = constantBits(l, 0, 32);
        data = choose(l, intWrite, data, intY[j]);
        data = choose(l, fpWrite, data, fpY[j]);
        data = choose(l, slowWrite, data, slowY);
        data = choose(l, memWrite, data, choose(l, isLdc, loaded, ldcValue));
        data = choose(l, xbarWrite, data, xbarY[t]);
        const P anyWrite = anyOf(l, {intWrite, fpWrite, slowWrite, memWrite, xbarWrite});
        const P regWrite = l.land({l.land({anyWrite, writesRd}), l.land({l.inv(rdIsRz), l.inv(fault)})});
        for (auto& rf : {rfA[t], rfB[t]}) {
            wireWord(l, {regWrite}, rf, "REG_WRITE");
            wireWord(l, slice(rd, 0, aw), rf, "RD_ADDR");
            wireWord(l, data, rf, "WRITE_DATA");
        }
        // Predicates.
        P pdValue = l.bit(false), pd2Value = l.bit(false);
        pdValue = choose(l, intWrite, V{pdValue}, V{intPd[j]})[0];
        pd2Value = choose(l, intWrite, V{pd2Value}, V{intPd2[j]})[0];
        pdValue = choose(l, fpWrite, V{pdValue}, V{fpPd[j]})[0];
        pd2Value = choose(l, fpWrite, V{pd2Value}, V{fpPd2[j]})[0];
        pdValue = choose(l, xbarWrite, V{pdValue}, V{xbarPd[t]})[0];
        const P predWrite = l.land({l.land({anyWrite, writesPred}), l.inv(fault)});
        V np = preds[t].q;
        for (size_t i = 0; i < 7; ++i) {
            const P toPd = l.land({predWrite, matches(l, pdIdx, i)});
            const P toPd2 = l.land({l.land({predWrite, matches(l, pd2Idx, i)}), l.inv(isXbar)});
            np[i] = choose(l, toPd, V{np[i]}, V{pdValue})[0];
            np[i] = choose(l, toPd2, V{np[i]}, V{pd2Value})[0];
        }
        setD(l, preds[t], np);
    }

    // ---- outputs ----
    driveWord(l, pc.q, *this, "INST_ADDR");
    driveWord(l, {memRequest}, *this, "MEM_REQ");
    driveWord(l, {l.land({memRequest, isStore})}, *this, "MEM_WRITE");
    driveWord(l, memAddr, *this, "MEM_ADDR");
    driveWord(l, threadC, *this, "MEM_DATA_OUT");
    driveWord(l, memSizeCode, *this, "MEM_SIZE");
    driveWord(l, {local, zero}, *this, "MEM_SPACE");
    driveWord(l, widen(l, threadIdx, 6), *this, "MEM_THREAD");
    driveWord(l, {complete}, *this, "RETIRE");
    driveWord(l, pc.q, *this, "RETIRE_PC");
    driveWord(l, exec, *this, "RETIRE_EXEC");
    driveWord(l, {inDone}, *this, "DONE");
    driveWord(l, {inFault}, *this, "ERROR");
    driveWord(l, cause.q, *this, "FAULT_CAUSE");
    (void)counterBits;
    (void)isNop;
    (void)takenAll;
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
        const auto file = std::dynamic_pointer_cast<RegisterStateView>(registerFiles_.at(t).lock());
        if (!file) throw std::logic_error("GpuSimtCore: a register file has no register-state view");
        std::vector<uint32_t> words;
        for (const auto& bits : file->getRegisterStateAtTime(MAX_SIMULATION_TIME)) {
            uint32_t w = 0;
            for (size_t i = 0; i < bits.size() && i < 32; ++i)
                if (bits[i] == LogicValue::HIGH) w |= uint32_t(1) << i;
            words.push_back(w);
        }
        words.resize(registers_, 0);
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
    throw std::invalid_argument("GpuSimtCore: instances are (4, 2, 16) and (8, 4, 32)");
}
} // namespace circuit::families
