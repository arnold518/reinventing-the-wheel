#include "modules/gpu/GpuSubPartition.hpp"

#include "GpuCoreParts.hpp"
#include "components/selection/FamilyRegistration.hpp"
#include "modules/gpu/GpuLanes.hpp"
#include "modules/gpu/GpuSfu.hpp"
#include "modules/gpu/GpuTensorUnit.hpp"

#include <map>

namespace circuit::gpu_hw {

using namespace circuit::floating::detail;
using circuit::gpu::Op;
using namespace circuit::gpu_hw::core_parts;

namespace {

enum Global : uint64_t { G_IDLE = 0, G_LAUNCH = 1, G_RUN = 2, G_DONE = 3, G_FAULT = 4 };
enum Datapath : uint64_t { D_FREE = 0, D_COLLECT = 1, D_EXEC = 2, D_POP = 3 };
enum WarpRun : uint64_t { W_OFF = 0, W_RUN = 1, W_BAR = 2, W_POP = 3, W_DONE = 4 };
// A thread's tid.x, tid.y and tid.z, packed: x in bits 0-10, y in 11-21, z in 22-28.
constexpr size_t TID_X_BITS = 11, TID_Y_BITS = 11, TID_Z_BITS = 7, TID_BITS = 29;
constexpr size_t BARRIERS = gpu::NUM_DEPENDENCY_BARRIERS;
constexpr size_t HI = 64; // the instruction's high half starts at bit 64
// The data port's tags (the memory-protocol record): up to 16 requests in flight.
constexpr size_t TAG_BITS = 4;
// The load/store unit's instruction slots: instructions whose requests are not all answered.
constexpr size_t SLOTS = 2;
// The request register: address 0-31, data 32-63, tag 64-67, write 68, size 69-71, space 72-73, thread 74-83,
// atomic field 84-89 (operation 0-3, atomic 4, signed 5; stage 11).
constexpr size_t RQ_BITS = 90;

} // namespace

void subPartitionPins(IOComponent* p, size_t warps, size_t threads) {
    const size_t nw = std::max<size_t>(1, log2Exact(warps));
    for (auto n : {"CLK", "RST", "LAUNCH", "BAR_LOCAL", "BAR_GO"}) p->addPin(n, PinType::INPUT);
    // Stage 11: which of the SM's sub-partitions this is, and log2 of how many.
    wordPins(p, "SP_INDEX", PinType::INPUT, 2);
    wordPins(p, "SP_SHIFT", PinType::INPUT, 2);
    for (auto n : {"CTAID_X", "CTAID_Y", "CTAID_Z"}) wordPins(p, n, PinType::INPUT, 32);
    p->addPin("CONST_WE", PinType::INPUT);
    wordPins(p, "CONST_ADDR", PinType::INPUT, 7);
    wordPins(p, "CONST_DATA", PinType::INPUT, 32);
    wordPins(p, "INST_LO", PinType::INPUT, 64);
    wordPins(p, "INST_HI", PinType::INPUT, 64);
    // The data port: the tagged protocol.
    for (auto n : {"REQ_READY", "RSP_VALID"}) p->addPin(n, PinType::INPUT);
    wordPins(p, "RSP_TAG", PinType::INPUT, TAG_BITS);
    wordPins(p, "RSP_DATA", PinType::INPUT, 32);
    wordPins(p, "INST_ADDR", PinType::OUTPUT, 32);
    p->addPin("FETCH", PinType::OUTPUT);
    for (auto n : {"REQ_VALID", "REQ_WRITE", "RSP_READY"}) p->addPin(n, PinType::OUTPUT);
    wordPins(p, "REQ_TAG", PinType::OUTPUT, TAG_BITS);
    wordPins(p, "REQ_ADDR", PinType::OUTPUT, 32);
    wordPins(p, "REQ_DATA", PinType::OUTPUT, 32);
    wordPins(p, "REQ_SIZE", PinType::OUTPUT, 3);
    wordPins(p, "REQ_SPACE", PinType::OUTPUT, 2);
    wordPins(p, "REQ_THREAD", PinType::OUTPUT, 10);
    wordPins(p, "REQ_ATOM", PinType::OUTPUT, 6);
    p->addPin("DISPATCH", PinType::OUTPUT);
    wordPins(p, "DISPATCH_WARP", PinType::OUTPUT, nw + 2); // the block's warp number
    for (auto n : {"BAR_QUIET", "BAR_ANY"}) p->addPin(n, PinType::OUTPUT);
    wordPins(p, "DISPATCH_PC", PinType::OUTPUT, 32);
    wordPins(p, "DISPATCH_EXEC", PinType::OUTPUT, threads);
    for (auto n : {"DONE", "ERROR"}) p->addPin(n, PinType::OUTPUT);
    // Why the unit stopped: bits 0-7 as GpuSimtCore's FAULT_CAUSE, bit 8 a
    // block with more threads than the sub-partition holds, bit 9 a bad
    // shared-memory address.
    wordPins(p, "FAULT_CAUSE", PinType::OUTPUT, 10);
    // The shared-memory port (stage 10): one warp-wide request at a time.
    for (auto n : {"SH_REQ_READY", "SH_RSP_VALID", "SH_FAULT"}) p->addPin(n, PinType::INPUT);
    for (size_t t = 0; t < threads; ++t) wordPins(p, "SH_RSP_DATA_" + std::to_string(t), PinType::INPUT, 32);
    for (auto n : {"SH_REQ_VALID", "SH_REQ_WRITE"}) p->addPin(n, PinType::OUTPUT);
    wordPins(p, "SH_REQ_ATOM", PinType::OUTPUT, 6);
    wordPins(p, "SH_REQ_MASK", PinType::OUTPUT, threads);
    for (size_t t = 0; t < threads; ++t) {
        wordPins(p, "SH_REQ_ADDR_" + std::to_string(t), PinType::OUTPUT, 16);
        wordPins(p, "SH_REQ_DATA_" + std::to_string(t), PinType::OUTPUT, 32);
    }
}

GpuSubPartition::GpuSubPartition(std::string name, size_t warps, size_t threads, size_t lanes, size_t registers, size_t tags)
    : IOComponent(std::move(name), [warps, threads](IOComponent* p) { subPartitionPins(p, warps, threads); }), warps_(warps),
      threads_(threads), lanes_(lanes), registers_(registers), tags_(tags),
      type_("GpuSubPartition<" + std::to_string(warps) + "," + std::to_string(threads) + "," + std::to_string(lanes) + "," +
            std::to_string(registers) + "," + std::to_string(tags) + ">") {
    if (tags < 1 || tags > 16 || (tags & (tags - 1))) throw std::invalid_argument("GpuSubPartition: 1, 2, 4, 8 or 16 tags");
    const bool pow2 = warps >= 2 && warps <= 8 && !(warps & (warps - 1));
    if (!pow2 || threads % lanes || threads > 32 || (threads & (threads - 1)) || registers > 32 || registers < 4 ||
        (registers & (registers - 1)))
        throw std::invalid_argument("GpuSubPartition: unsupported size");
}

void GpuSubPartition::buildInternals(ComponentBuilder& b) {
    // As GpuSimtCore: state registers, register words, constant bank, lanes
    // and slow unit, joined by named steps; inside the steps every call takes
    // at most one argument that makes parts (part names must not depend on
    // the compiler's argument order).
    Logic l(b);
    constantsFirst(l);
    const size_t N = warps_, W = threads_, L = lanes_, R = registers_, T = tags_, passes = W / L;
    const size_t aw = log2Exact(R), rw = aw - 1, rows = R / 2;
    const size_t nw = std::max<size_t>(1, log2Exact(N));
    const size_t pw = std::max<size_t>(1, log2Exact(passes));
    const size_t tw = std::max<size_t>(1, log2Exact(W));
    // Stage 11's tensor unit, at 32 threads only (the fragment layout names lanes 0-31).
    const bool tensor = W == 32;
    const P clk = readWord(l, *this, "CLK", 1)[0];
    const P rst = readWord(l, *this, "RST", 1)[0];
    const P launchPin = readWord(l, *this, "LAUNCH", 1)[0];
    const P barLocal = readWord(l, *this, "BAR_LOCAL", 1)[0];
    const P barGo = readWord(l, *this, "BAR_GO", 1)[0];
    const auto spIndex = readWord(l, *this, "SP_INDEX", 2);
    const auto spShift = readWord(l, *this, "SP_SHIFT", 2);
    const V ctaid[3] = {readWord(l, *this, "CTAID_X", 32), readWord(l, *this, "CTAID_Y", 32), readWord(l, *this, "CTAID_Z", 32)};
    const P constWe = readWord(l, *this, "CONST_WE", 1)[0];
    const auto constAddr = readWord(l, *this, "CONST_ADDR", 7);
    const auto constData = readWord(l, *this, "CONST_DATA", 32);
    const auto instLo = readWord(l, *this, "INST_LO", 64);
    const auto instHi = readWord(l, *this, "INST_HI", 64);
    const P reqReady = readWord(l, *this, "REQ_READY", 1)[0];
    const P rspValid = readWord(l, *this, "RSP_VALID", 1)[0];
    const auto rspTag = readWord(l, *this, "RSP_TAG", TAG_BITS);
    const auto rspData = readWord(l, *this, "RSP_DATA", 32);
    const P shReqReady = readWord(l, *this, "SH_REQ_READY", 1)[0];
    const P shRspValid = readWord(l, *this, "SH_RSP_VALID", 1)[0];
    const P shFault = readWord(l, *this, "SH_FAULT", 1)[0];
    std::vector<V> shRspData;
    for (size_t t = 0; t < W; ++t) shRspData.push_back(readWord(l, *this, "SH_RSP_DATA_" + std::to_string(t), 32));
    const auto inst = concat(instLo, instHi);
    auto num = [](size_t k) { return std::to_string(k); };

    // ---- state ----
    state_.clear();
    auto remember = [&](const std::string& name, const StateReg& r) {
        Held h;
        for (size_t i = 0; i < r.parts.size(); ++i) h.parts.push_back({r.parts[i], r.takes[i]});
        state_[name] = std::move(h);
    };
    auto gstate = stateReg(l, "GSTATE", 3, clk, rst);
    auto dstate = stateReg(l, "DSTATE", 2, clk, rst);
    auto cur = stateReg(l, "CUR", nw, clk, rst);
    auto lastWarp = stateReg(l, "LAST_WARP", nw, clk, rst);
    auto lastYield = stateReg(l, "LAST_YIELD", 1, clk, rst);
    auto fetchPtr = stateReg(l, "FETCH_PTR", nw, clk, rst);
    auto sub = stateReg(l, "STEP", 6, clk, rst);
    auto clock = stateReg(l, "CLOCK", 32, clk, rst);
    auto cause = stateReg(l, "FAULT_CAUSE", 10, clk, rst);
    auto launchIdx = stateReg(l, "LAUNCH_INDEX", 11, clk, rst);
    auto launchTid = stateReg(l, "LAUNCH_TID", TID_BITS, clk, rst);
    auto launchEnd = stateReg(l, "LAUNCH_END", 1, clk, rst);
    auto ir = heldReg(b, l, "IR", 128, clk, rst);
    auto lsuBusy = stateReg(l, "LSU_BUSY", 1, clk, rst);
    auto lsuPhase = stateReg(l, "LSU_PHASE", 1, clk, rst); // 0 serving a thread, 1 its value waits for a write port
    auto lsuWarp = stateReg(l, "LSU_WARP", nw, clk, rst);
    auto lsuThread = stateReg(l, "LSU_THREAD", 6, clk, rst);
    auto lsuExec = stateReg(l, "LSU_EXEC", W, clk, rst);
    auto lsuIr = heldReg(b, l, "LSU_IR", 128, clk, rst);
    auto lsuData = heldReg(b, l, "LSU_DATA", 32, clk, rst); // an LDC value waiting for a write port
    auto lsuSlot = stateReg(l, "LSU_SLOT", 1, clk, rst);    // the slot the unit's instruction counts in
    // The request register: the data port's request outputs come from it alone.
    auto rqValid = stateReg(l, "RQ_VALID", 1, clk, rst);
    auto rq = heldReg(b, l, "RQ", RQ_BITS, clk, rst);
    // The tag table: for each tag in flight, where its answer goes.
    // Info: warp, thread, rd, U8 S8 U16 S16, writes, slot.
    const size_t infoBase = nw + tw + aw, infoBits = infoBase + 6;
    std::vector<StateReg> tagValid, tagInfo;
    for (size_t k = 0; k < T; ++k) {
        tagValid.push_back(stateReg(l, "TAG_VALID_" + num(k), 1, clk, rst));
        tagInfo.push_back(heldReg(b, l, "TAG_INFO_" + num(k), infoBits, clk, rst));
    }
    // Two response registers (tag and data): RSP_READY while the second is empty.
    auto rb0Valid = stateReg(l, "RSP0_VALID", 1, clk, rst);
    auto rb1Valid = stateReg(l, "RSP1_VALID", 1, clk, rst);
    auto rb0 = heldReg(b, l, "RSP0", TAG_BITS + 32, clk, rst);
    auto rb1 = heldReg(b, l, "RSP1", TAG_BITS + 32, clk, rst);
    // Instruction slots: busy, still sending, requests not yet answered, warp, barrier.
    std::vector<StateReg> slotBusy, slotSending, slotCount, slotWarp, slotBar;
    for (size_t sl = 0; sl < SLOTS; ++sl) {
        slotBusy.push_back(stateReg(l, "SLOT_BUSY_" + num(sl), 1, clk, rst));
        slotSending.push_back(stateReg(l, "SLOT_SENDING_" + num(sl), 1, clk, rst));
        slotCount.push_back(stateReg(l, "SLOT_COUNT_" + num(sl), 6, clk, rst));
        slotWarp.push_back(stateReg(l, "SLOT_WARP_" + num(sl), nw, clk, rst));
        slotBar.push_back(stateReg(l, "SLOT_BAR_" + num(sl), 3, clk, rst));
    }
    V slotBusyBits;
    for (size_t sl = 0; sl < SLOTS; ++sl) slotBusyBits.push_back(slotBusy[sl].q[0]);
    // The shared-memory path: 0 to send, 1 waiting for the answer, 2 writing it back.
    auto shState = stateReg(l, "SH_STATE", 2, clk, rst);
    auto shqValid = stateReg(l, "SHQ_VALID", 1, clk, rst);
    auto shq = heldReg(b, l, "SHQ", 7 + W + 48 * W, clk, rst); // write, atomic field, mask, then each thread's address and data
    auto slowBusy = stateReg(l, "SLOW_BUSY", 1, clk, rst);
    auto slowPhase = stateReg(l, "SLOW_PHASE", 1, clk, rst); // 0 starting a thread, 1 waiting for its result
    auto slowWarp = stateReg(l, "SLOW_WARP", nw, clk, rst);
    auto slowThread = stateReg(l, "SLOW_THREAD", 6, clk, rst);
    auto slowExec = stateReg(l, "SLOW_EXEC", W, clk, rst);
    auto slowIr = heldReg(b, l, "SLOW_IR", 128, clk, rst);
    std::vector<StateReg> opA, opB, opC, lsuA, lsuC, slowA, slowB, slowC;
    for (size_t t = 0; t < W; ++t) {
        opA.push_back(heldReg(b, l, "OP_A_" + num(t), 32, clk, rst));
        opB.push_back(heldReg(b, l, "OP_B_" + num(t), 32, clk, rst));
        opC.push_back(heldReg(b, l, "OP_C_" + num(t), 32, clk, rst));
        lsuA.push_back(heldReg(b, l, "LSU_A_" + num(t), 32, clk, rst));
        lsuC.push_back(heldReg(b, l, "LSU_C_" + num(t), 32, clk, rst));
        slowA.push_back(heldReg(b, l, "SLOW_A_" + num(t), 32, clk, rst));
        slowB.push_back(heldReg(b, l, "SLOW_B_" + num(t), 32, clk, rst));
        if (tensor) slowC.push_back(heldReg(b, l, "SLOW_C_" + num(t), 32, clk, rst));
    }
    for (const auto& [name, r] : std::initializer_list<std::pair<const char*, const StateReg*>>{
             {"GSTATE", &gstate}, {"DSTATE", &dstate}, {"CUR", &cur}, {"FAULT_CAUSE", &cause}, {"LSU_BUSY", &lsuBusy},
             {"SLOW_BUSY", &slowBusy}, {"CLOCK", &clock}})
        remember(name, *r);

    // Each warp's state, predicates, thread ids and registers (two banks:
    // even and odd register numbers).
    struct Warp {
        StateReg wstate, pc, active, exited, valid, wait, ibv, sb, sp, ibuf;
        std::vector<StateReg> kind, spc, mask, pred, tid;
        std::vector<std::vector<std::shared_ptr<IOComponent>>> regs; // [t][r]
        std::vector<std::vector<V>> regQ;
    };
    std::vector<Warp> warp(N);
    for (size_t w = 0; w < N; ++w) {
        auto& x = warp[w];
        const std::string s = "_" + num(w);
        x.wstate = stateReg(l, "WSTATE" + s, 3, clk, rst);
        x.pc = stateReg(l, "PC" + s, 32, clk, rst);
        x.active = stateReg(l, "ACTIVE" + s, W, clk, rst);
        x.exited = stateReg(l, "EXITED" + s, W, clk, rst);
        x.valid = stateReg(l, "VALID" + s, W, clk, rst);
        x.wait = stateReg(l, "WAIT" + s, 4, clk, rst);
        x.ibv = stateReg(l, "IBUF_VALID" + s, 1, clk, rst);
        x.sb = stateReg(l, "SB" + s, 3 * BARRIERS, clk, rst);
        x.ibuf = heldReg(b, l, "IBUF" + s, 128, clk, rst);
        x.sp = heldReg(b, l, "SP" + s, 4, clk, rst);
        for (size_t i = 0; i < STACK_DEPTH; ++i) {
            x.kind.push_back(heldReg(b, l, "STACK_KIND" + s + "_" + num(i), 2, clk, rst));
            x.spc.push_back(heldReg(b, l, "STACK_PC" + s + "_" + num(i), 32, clk, rst));
            x.mask.push_back(heldReg(b, l, "STACK_MASK" + s + "_" + num(i), W, clk, rst));
        }
        for (size_t t = 0; t < W; ++t) {
            x.pred.push_back(heldReg(b, l, "PRED" + s + "_" + num(t), 7, clk, rst));
            x.tid.push_back(heldReg(b, l, "TID" + s + "_" + num(t), TID_BITS, clk, rst));
        }
        x.regs.resize(W);
        x.regQ.resize(W);
        for (size_t t = 0; t < W; ++t)
            for (size_t r = 0; r < R; ++r) {
                const std::string n = "R" + s + "_" + num(t) + "_" + num(r);
                auto reg = part(b, families::registerWord(32), n);
                l.wire(clk, reg->getInputPin("CLK"));
                l.wire(rst, reg->getInputPin("RST"));
                x.regs[t].push_back(reg);
                x.regQ[t].push_back(partWord(l, reg, "Q", 32));
                remember(n, StateReg{{reg}, {32}, {32}, x.regQ[t].back()});
            }
        for (const auto& [name, r] : std::initializer_list<std::pair<std::string, const StateReg*>>{
                 {"WSTATE", &x.wstate}, {"PC", &x.pc}, {"ACTIVE", &x.active}, {"EXITED", &x.exited}, {"WAIT", &x.wait},
                 {"SB", &x.sb}, {"SP", &x.sp}})
            remember(name + s, *r);
        for (size_t i = 0; i < STACK_DEPTH; ++i) {
            remember("STACK_KIND" + s + "_" + num(i), x.kind[i]);
            remember("STACK_PC" + s + "_" + num(i), x.spc[i]);
            remember("STACK_MASK" + s + "_" + num(i), x.mask[i]);
        }
        for (size_t t = 0; t < W; ++t) remember("PRED" + s + "_" + num(t), x.pred[t]);
    }

    // ---- the instruction's fields ----
    const auto& I = ir.q;
    const auto opcode = slice(I, 0, 12);
    const auto rd = slice(I, 16, 8), ra = slice(I, 24, 8), bField = slice(I, 32, 32), rc = slice(I, 64, 8);
    const auto pdIdx = slice(I, 74, 3), pd2Idx = slice(I, 77, 3);
    const auto mods = slice(I, 86, gpu::MODIFIER_BITS);
    const auto memSizeCode = slice(slice(lsuIr.q, 86, gpu::MODIFIER_BITS), 0, 3);
    const auto rb = slice(bField, 0, 8);
    const auto bWord = slice(bField, 2, 7);

    // ---- STATE_DECODE: the unit's and the datapath's states, the current warp ----
    Widths stOut = bitWidths({"G_IDLE", "G_LAUNCH", "G_RUN", "G_DONE", "G_FAULT", "D_FREE", "D_COLLECT", "D_EXEC", "D_POP", "LSU_SERVING",
                              "LSU_WRITING", "SLOW_SERVING"});
    stOut.push_back({"CUR_IS", N});
    const auto st = step(b, l, "STATE_DECODE", "GpuSpStateDecode",
        {{"GSTATE", gstate.q}, {"DSTATE", dstate.q}, {"CUR", cur.q}, {"LSU_BUSY", lsuBusy.q}, {"LSU_PHASE", lsuPhase.q},
         {"SLOW_BUSY", slowBusy.q}, {"SLOW_PHASE", slowPhase.q}},
        stOut,
        [N](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            const auto& gs = in.at("GSTATE");
            const auto& ds = in.at("DSTATE");
            V curIs;
            for (size_t w = 0; w < N; ++w) curIs.push_back(matches(g, in.at("CUR"), w));
            const P lsuBusy = in.at("LSU_BUSY")[0], lsuPhase = in.at("LSU_PHASE")[0];
            const P slowBusy = in.at("SLOW_BUSY")[0], slowPhase = in.at("SLOW_PHASE")[0];
            return {{"G_IDLE", {matches(g, gs, G_IDLE)}}, {"G_LAUNCH", {matches(g, gs, G_LAUNCH)}}, {"G_RUN", {matches(g, gs, G_RUN)}},
                    {"G_DONE", {matches(g, gs, G_DONE)}}, {"G_FAULT", {matches(g, gs, G_FAULT)}}, {"D_FREE", {matches(g, ds, D_FREE)}},
                    {"D_COLLECT", {matches(g, ds, D_COLLECT)}}, {"D_EXEC", {matches(g, ds, D_EXEC)}}, {"D_POP", {matches(g, ds, D_POP)}},
                    {"LSU_SERVING", {g.land({lsuBusy, g.inv(lsuPhase)})}}, {"LSU_WRITING", {g.land({lsuBusy, lsuPhase})}},
                    {"SLOW_SERVING", {g.land({slowBusy, g.inv(slowPhase)})}}, {"CUR_IS", curIs}};
        });
    auto S = [&](const char* name) { return st.at(name)[0]; };

    // ---- WARP_PREPARE_w: what each warp could do this cycle ----
    V ready, needsPop, isMemW, isSlowW, running, atBar, finished, ibvBits;
    for (size_t w = 0; w < N; ++w) {
        const auto& x = warp[w];
        const auto prep = step(b, l, "WARP_PREPARE_" + num(w), "GpuSpWarpPrepare",
            {{"WSTATE", x.wstate.q}, {"IBUF_VALID", x.ibv.q}, {"WAIT", x.wait.q}, {"SB", x.sb.q}, {"OPCODE", slice(x.ibuf.q, 0, 12)},
             {"WAIT_MASK", slice(x.ibuf.q, HI + 52, BARRIERS)}},
            bitWidths({"RUNNING", "NEEDS_POP", "AT_BAR", "FINISHED", "READY", "IS_MEM", "IS_SLOW"}),
            [tensor](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
                constantsFirst(g);
                const auto& ws = in.at("WSTATE");
                const auto& opcode = in.at("OPCODE");
                const P run = matches(g, ws, W_RUN);
                V blocked;
                for (size_t k = 0; k < BARRIERS; ++k) {
                    const P counting = anyOf(g, slice(in.at("SB"), 3 * k, 3));
                    blocked.push_back(g.land({in.at("WAIT_MASK")[k], counting}));
                }
                const P waitDone = g.inv(anyOf(g, in.at("WAIT")));
                const P clear = g.inv(anyOf(g, blocked));
                const P readyNow = g.land({g.land({run, in.at("IBUF_VALID")[0]}), g.land({waitDone, clear})});
                const P off = matches(g, ws, W_OFF);
                const P done = matches(g, ws, W_DONE);
                P slow = anyOp(g, opcode, {Op::FDIV, Op::FSQRT, Op::MUFU, Op::I2F, Op::F2I});
                if (tensor) slow = g.lor({slow, isOp(g, opcode, Op::HMMA)});
                return {{"RUNNING", {run}}, {"NEEDS_POP", {matches(g, ws, W_POP)}}, {"AT_BAR", {matches(g, ws, W_BAR)}},
                        {"FINISHED", {g.lor({off, done})}}, {"READY", {readyNow}},
                        {"IS_MEM", {anyOp(g, opcode, {Op::LDG, Op::LDL, Op::LD, Op::STG, Op::STL, Op::ST, Op::LDC, Op::LDS, Op::STS, Op::ATOMG,
                                                     Op::ATOMS, Op::RED})}},
                        {"IS_SLOW", {slow}}};
            },
            "warp");
        ready.push_back(prep.at("READY")[0]);
        needsPop.push_back(prep.at("NEEDS_POP")[0]);
        isMemW.push_back(prep.at("IS_MEM")[0]);
        isSlowW.push_back(prep.at("IS_SLOW")[0]);
        running.push_back(prep.at("RUNNING")[0]);
        atBar.push_back(prep.at("AT_BAR")[0]);
        finished.push_back(prep.at("FINISHED")[0]);
        ibvBits.push_back(x.ibv.q[0]);
    }

    // ---- SCHEDULE: the warp issued, the warp fetched, the block barrier ----
    Widths schedOut = bitWidths({"ISSUE", "ISSUE_INST", "PICK_POP", "FETCH", "BAR_RELEASE", "ALL_DONE", "BAR_QUIET", "BAR_ANY"});
    for (auto [n, w] : std::initializer_list<std::pair<const char*, size_t>>{{"PICK", nw}, {"FETCH_WARP", nw}, {"ISSUE_HERE", N}, {"FETCH_HERE", N}})
        schedOut.push_back({n, w});
    const auto sched = step(b, l, "SCHEDULE", "GpuSpScheduler",
        {{"READY", ready}, {"NEEDS_POP", needsPop}, {"IS_MEM", isMemW}, {"IS_SLOW", isSlowW}, {"RUNNING", running}, {"AT_BAR", atBar},
         {"FINISHED", finished}, {"IBUF_VALID", ibvBits}, {"CUR_IS", st.at("CUR_IS")}, {"LSU_BUSY", lsuBusy.q}, {"SLOT_BUSY", slotBusyBits},
         {"SLOW_BUSY", slowBusy.q}, {"LAST", lastWarp.q}, {"LAST_YIELD", lastYield.q}, {"FETCH_PTR", fetchPtr.q},
         {"D_FREE", {S("D_FREE")}}, {"G_RUN", {S("G_RUN")}}, {"BAR_LOCAL", {barLocal}}, {"BAR_GO", {barGo}}},
        schedOut,
        [N, nw](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            auto f = [&](const char* name) { return in.at(name)[0]; };
            const P lsuBusy = f("LSU_BUSY"), slowBusy = f("SLOW_BUSY"), free = f("D_FREE"), run = f("G_RUN");
            const P slotsFull = allOf(g, in.at("SLOT_BUSY"));
            const P lsuFull = g.lor({lsuBusy, slotsFull});
            // Candidates: ready warps whose unit is free, and warps to reconverge.
            V cand;
            for (size_t w = 0; w < N; ++w) {
                const P memBlocked = g.land({in.at("IS_MEM")[w], lsuFull});
                const P slowBlocked = g.land({in.at("IS_SLOW")[w], slowBusy});
                const P unitFree = g.inv(g.lor({memBlocked, slowBlocked}));
                cand.push_back(g.lor({g.land({in.at("READY")[w], unitFree}), in.at("NEEDS_POP")[w]}));
            }
            // Round robin after the last warp; the last warp again only when
            // its last instruction had the yield bit set (prefer to stay).
            const auto& last = in.at("LAST");
            V pick = last;
            for (size_t k = N; k >= 1; --k) {
                const auto offset = constantBits(g, k % N, nw);
                const auto idx = add(g, last, offset);
                const P hit = bitAt(g, cand, idx);
                pick = choose(g, hit, pick, idx);
            }
            const P lastReady = bitAt(g, cand, last);
            const P stay = g.land({f("LAST_YIELD"), lastReady});
            pick = choose(g, stay, pick, last);
            const P issue = g.land({g.land({free, run}), anyOf(g, cand)});
            const P pickPop = bitAt(g, in.at("NEEDS_POP"), pick);
            V issueHere;
            for (size_t w = 0; w < N; ++w) issueHere.push_back(g.land({issue, matches(g, pick, w)}));
            // Fetch: one warp whose buffer is empty and that is not in the datapath.
            V wants;
            for (size_t w = 0; w < N; ++w) {
                const P inDatapath = g.land({in.at("CUR_IS")[w], g.inv(free)});
                wants.push_back(g.land({g.land({in.at("RUNNING")[w], g.inv(in.at("IBUF_VALID")[w])}), g.inv(inDatapath)}));
            }
            const auto& ptr = in.at("FETCH_PTR");
            V fw = ptr;
            for (size_t k = N; k >= 1; --k) {
                const auto offset = constantBits(g, k - 1, nw);
                const auto idx = add(g, ptr, offset);
                const P hit = bitAt(g, wants, idx);
                fw = choose(g, hit, fw, idx);
            }
            const P fetch = g.land({run, anyOf(g, wants)});
            V fetchHere;
            for (size_t w = 0; w < N; ++w) fetchHere.push_back(g.land({fetch, matches(g, fw, w)}));
            // BAR.SYNC: released when no warp is still running toward it.
            const P anyRunning = anyOf(g, in.at("RUNNING"));
            const P anyPop = anyOf(g, in.at("NEEDS_POP"));
            // A sub-partition alone releases on its own; on an SM of several the SM decides (BAR_GO).
            const P quiet = g.inv(g.lor({anyRunning, anyPop}));
            const P anyParked = anyOf(g, in.at("AT_BAR"));
            const P localRelease = g.land({anyParked, quiet});
            const P release = choose(g, f("BAR_LOCAL"), V{f("BAR_GO")}, V{localRelease})[0];
            const P unitsIdle = g.inv(anyOf(g, {lsuBusy, slowBusy, anyOf(g, in.at("SLOT_BUSY"))}));
            const P allDone = g.land({g.land({run, allOf(g, in.at("FINISHED"))}), g.land({free, unitsIdle})});
            return {{"ISSUE", {issue}}, {"ISSUE_INST", {g.land({issue, g.inv(pickPop)})}}, {"PICK_POP", {pickPop}}, {"FETCH", {fetch}},
                    {"BAR_RELEASE", {release}}, {"ALL_DONE", {allDone}}, {"BAR_QUIET", {quiet}}, {"BAR_ANY", {anyParked}}, {"PICK", pick},
                    {"FETCH_WARP", fw},
                    {"ISSUE_HERE", issueHere}, {"FETCH_HERE", fetchHere}};
        });
    auto K = [&](const char* name) { return sched.at(name)[0]; };

    // ---- the instruction buffers: one fetch per cycle ----
    for (size_t w = 0; w < N; ++w) {
        setEnable(l, warp[w].ibuf, sched.at("FETCH_HERE")[w]);
        setD(l, warp[w].ibuf, inst);
    }
    Signals fetchIn{{"INDEX", sched.at("FETCH_WARP")}};
    for (size_t w = 0; w < N; ++w) fetchIn.push_back({"PC_" + num(w), warp[w].pc.q});
    const auto fetchAddr = step(b, l, "FETCH_ADDRESS", "GpuSpFetchAddress", fetchIn, {{"PC", 32}}, selectBody(N, {"PC"})).at("PC");

    // ---- ISSUE_SELECT: the picked warp's buffered instruction goes to IR ----
    Signals issueIn{{"INDEX", sched.at("PICK")}};
    for (size_t w = 0; w < N; ++w) issueIn.push_back({"IBUF_" + num(w), warp[w].ibuf.q});
    const auto picked = step(b, l, "ISSUE_SELECT", "GpuSpIssueSelect", issueIn, {{"IBUF", 128}}, selectBody(N, {"IBUF"})).at("IBUF");
    setEnable(l, ir, K("ISSUE_INST"));
    setD(l, ir, picked);

    // ---- WARP_SELECT: the current warp's state for the datapath ----
    std::vector<std::string> curNames{"PC", "ACTIVE", "EXITED", "VALID", "SP"};
    Widths curOut{{"PC", 32}, {"ACTIVE", W}, {"EXITED", W}, {"VALID", W}, {"SP", 4}};
    for (size_t i = 0; i < STACK_DEPTH; ++i) {
        for (auto [n, width] : std::initializer_list<std::pair<const char*, size_t>>{{"KIND", 2}, {"SPC", 32}, {"MASK", W}}) {
            curNames.push_back(std::string(n) + num(i));
            curOut.push_back({curNames.back(), width});
        }
    }
    for (size_t t = 0; t < W; ++t) {
        curNames.push_back("PRED" + num(t));
        curOut.push_back({curNames.back(), 7});
        curNames.push_back("TID" + num(t));
        curOut.push_back({curNames.back(), TID_BITS});
    }
    Signals curIn{{"INDEX", cur.q}};
    for (size_t w = 0; w < N; ++w) {
        const auto& x = warp[w];
        const std::string s = "_" + num(w);
        curIn.push_back({"PC" + s, x.pc.q});
        curIn.push_back({"ACTIVE" + s, x.active.q});
        curIn.push_back({"EXITED" + s, x.exited.q});
        curIn.push_back({"VALID" + s, x.valid.q});
        curIn.push_back({"SP" + s, x.sp.q});
        for (size_t i = 0; i < STACK_DEPTH; ++i) {
            curIn.push_back({"KIND" + num(i) + s, x.kind[i].q});
            curIn.push_back({"SPC" + num(i) + s, x.spc[i].q});
            curIn.push_back({"MASK" + num(i) + s, x.mask[i].q});
        }
        for (size_t t = 0; t < W; ++t) {
            curIn.push_back({"PRED" + num(t) + s, x.pred[t].q});
            curIn.push_back({"TID" + num(t) + s, x.tid[t].q});
        }
    }
    const auto cw = step(b, l, "WARP_SELECT", "GpuSpWarpSelect", curIn, curOut, selectBody(N, curNames));

    // ---- DECODE ----
    const auto dec = step(b, l, "DECODE", "GpuSpDecode", {{"IR", I}}, decodeOutputs(true), decodeBody(aw, true, tensor));
    auto D = [&](const char* name) { return dec.at(name)[0]; };

    // ---- constant bank 0 (as GpuSimtCore) ----
    Widths constEnables;
    for (size_t i = 0; i < CONST_WORDS; ++i) constEnables.push_back({"WE_" + num(i), 1});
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
        const std::string n = "CONST_" + num(i);
        auto word = wordRegister(l, b, n, clk, rst, constWrite.at("WE_" + num(i))[0]);
        wireWord(l, constData, word, "D");
        constWords.push_back(partWord(l, word, "Q", 32));
        remember(n, StateReg{{word}, {32}, {32}, constWords.back()});
    }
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

    // ---- COLLECT_PLAN: which sources each bank's read port serves this cycle ----
    const auto plan = step(b, l, "COLLECT_PLAN", "GpuSpCollectPlan",
        {{"RA", slice(ra, 0, aw)}, {"RB", slice(rb, 0, aw)}, {"RC", slice(rc, 0, aw)}, {"RA_RZ", {D("RA_RZ")}}, {"RB_RZ", {D("RB_RZ")}},
         {"RC_RZ", {D("RC_RZ")}}, {"B_FORM", slice(I, 72, 2)}, {"STEP", slice(sub.q, 0, 2)}, {"IN_COLLECT", {S("D_COLLECT")}}},
        {{"ROW_0", rw}, {"ROW_1", rw}, {"LOAD_A", 1}, {"LOAD_B", 1}, {"LOAD_C", 1}, {"BANK_A", 1}, {"BANK_B", 1}, {"BANK_C", 1},
         {"LAST", 1}},
        [rw](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            const auto &ra = in.at("RA"), &rb = in.at("RB"), &rc = in.at("RC");
            const P zero = g.bit(false);
            const P bReg = matches(g, in.at("B_FORM"), 0);
            const P useA = g.inv(in.at("RA_RZ")[0]);
            const P useB = g.land({bReg, g.inv(in.at("RB_RZ")[0])});
            const P useC = g.inv(in.at("RC_RZ")[0]);
            const P bankA = ra[0], bankB = rb[0], bankC = rc[0];
            // A source waits one cycle for each earlier source in its bank (A, then B, then C).
            const P abSame = g.inv(g.lx({bankA, bankB}));
            const P acSame = g.inv(g.lx({bankA, bankC}));
            const P bcSame = g.inv(g.lx({bankB, bankC}));
            const P slotB = g.land({useA, abSame}); // 0 or 1
            const P cAfterA = g.land({useA, acSame});
            const P cAfterB = g.land({useB, bcSame});
            const V slotC{g.lx({cAfterA, cAfterB}), g.land({cAfterA, cAfterB})}; // 0, 1 or 2
            const auto& c = in.at("STEP");
            const P collect = in.at("IN_COLLECT")[0];
            const P loadA = g.land({g.land({useA, matches(g, c, 0)}), collect});
            const V slotBWord{slotB, zero};
            const P loadB = g.land({g.land({useB, same(g, slotBWord, c)}), collect});
            const P loadC = g.land({g.land({useC, same(g, slotC, c)}), collect});
            const auto rowA = slice(ra, 1, rw), rowB = slice(rb, 1, rw), rowC = slice(rc, 1, rw);
            Signals out;
            for (size_t bank = 0; bank < 2; ++bank) {
                const P inBankA = bank ? bankA : g.inv(bankA);
                const P inBankB = bank ? bankB : g.inv(bankB);
                const P inBankC = bank ? bankC : g.inv(bankC);
                V row = constantBits(g, 0, rw);
                row = choose(g, g.land({loadC, inBankC}), row, rowC);
                row = choose(g, g.land({loadB, inBankB}), row, rowB);
                row = choose(g, g.land({loadA, inBankA}), row, rowA);
                out.push_back({"ROW_" + std::to_string(bank), row});
            }
            // The last cycle: no source left for a later one.
            const P needsSecond = g.lor({g.land({useB, slotB}), g.land({useC, anyOf(g, slotC)})});
            const P needsThird = g.land({useC, slotC[1]});
            const P at0 = matches(g, c, 0), at1 = matches(g, c, 1);
            const P last = anyOf(g, {g.land({at0, g.inv(needsSecond)}), g.land({at1, g.inv(needsThird)}), matches(g, c, 2)});
            out.push_back({"LOAD_A", {loadA}});
            out.push_back({"LOAD_B", {loadB}});
            out.push_back({"LOAD_C", {loadC}});
            out.push_back({"BANK_A", {bankA}});
            out.push_back({"BANK_B", {bankB}});
            out.push_back({"BANK_C", {bankC}});
            out.push_back({"LAST", {last}});
            return out;
        });
    auto Q = [&](const char* name) { return plan.at(name)[0]; };

    // ---- BANK_READ_t_b and COLLECT_t: each thread's two bank ports and its operand latches ----
    for (size_t t = 0; t < W; ++t) {
        V port[2];
        for (size_t bank = 0; bank < 2; ++bank) {
            Signals in{{"WARP", cur.q}, {"ROW", plan.at("ROW_" + num(bank))}};
            for (size_t w = 0; w < N; ++w)
                for (size_t row = 0; row < rows; ++row) in.push_back({"WORD_" + num(w * rows + row), warp[w].regQ[t][2 * row + bank]});
            port[bank] = step(b, l, "BANK_READ_" + num(t) + "_" + num(bank), "GpuSpBankRead", in, {{"Y", 32}},
                [N, rows](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
                    constantsFirst(g);
                    std::vector<V> words;
                    for (size_t k = 0; k < N * rows; ++k) words.push_back(in.at("WORD_" + std::to_string(k)));
                    const auto index = concat(in.at("ROW"), in.at("WARP"));
                    return {{"Y", select(g, words, index)}};
                },
                "bank").at("Y");
        }
        const auto col = step(b, l, "COLLECT_" + num(t), "GpuSpCollect",
            {{"PORT_0", port[0]}, {"PORT_1", port[1]}, {"BANK_A", {Q("BANK_A")}}, {"BANK_B", {Q("BANK_B")}}, {"BANK_C", {Q("BANK_C")}}},
            {{"A", 32}, {"B", 32}, {"C", 32}},
            [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
                constantsFirst(g);
                const auto &p0 = in.at("PORT_0"), &p1 = in.at("PORT_1");
                const auto a = choose(g, in.at("BANK_A")[0], p0, p1);
                const auto bv = choose(g, in.at("BANK_B")[0], p0, p1);
                const auto c = choose(g, in.at("BANK_C")[0], p0, p1);
                return {{"A", a}, {"B", bv}, {"C", c}};
            },
            "thread");
        setEnable(l, opA[t], Q("LOAD_A"));
        setD(l, opA[t], col.at("A"));
        setEnable(l, opB[t], Q("LOAD_B"));
        setD(l, opB[t], col.at("B"));
        setEnable(l, opC[t], Q("LOAD_C"));
        setD(l, opC[t], col.at("C"));
    }

    // ---- OPERANDS_t: the collected words with RZ, immediates, constants and predicates ----
    std::vector<V> aVal, bVal, cVal, guard, psVal, pqVal, prVal;
    for (size_t t = 0; t < W; ++t) {
        const auto ops = step(b, l, "OPERANDS_" + num(t), "GpuSpOperands",
            {{"A_RAW", opA[t].q}, {"B_RAW", opB[t].q}, {"C_RAW", opC[t].q}, {"CONST_B", constB}, {"B_FIELD", bField},
             {"PRED", cw.at("PRED" + num(t))}, {"RA_RZ", {D("RA_RZ")}}, {"RB_RZ", {D("RB_RZ")}}, {"RC_RZ", {D("RC_RZ")}},
             {"B_IMM", {D("B_IMM")}}, {"B_CONST", {D("B_CONST")}}, {"GUARD", slice(I, 12, 4)}, {"PS", slice(I, 80, 4)},
             {"PQ_PR", slice(mods, 0, 8)}},
            {{"A", 32}, {"B", 32}, {"C", 32}, {"GUARD", 1}, {"PS", 1}, {"PQ", 1}, {"PR", 1}},
            [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
                constantsFirst(g);
                const auto a = andWith(g, in.at("A_RAW"), g.inv(in.at("RA_RZ")[0]));
                const auto rbValue = andWith(g, in.at("B_RAW"), g.inv(in.at("RB_RZ")[0]));
                const auto immOrReg = choose(g, in.at("B_IMM")[0], rbValue, in.at("B_FIELD"));
                const auto bv = choose(g, in.at("B_CONST")[0], immOrReg, in.at("CONST_B"));
                const auto c = andWith(g, in.at("C_RAW"), g.inv(in.at("RC_RZ")[0]));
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
    const auto exec = step(b, l, "EXEC", "GpuSpExec", {{"ACTIVE", cw.at("ACTIVE")}, {"GUARD", guardBits}}, {{"EXEC", W}},
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            return {{"EXEC", andWords(g, in.at("ACTIVE"), in.at("GUARD"))}};
        }).at("EXEC");

    // ---- integer and FP32 lanes, pass by pass (as GpuSimtCore) ----
    const auto passBits = slice(sub.q, 0, pw);
    std::vector<V> intY, fpY;
    std::vector<P> intPd, intPd2, fpPd, fpPd2;
    std::vector<std::shared_ptr<IOComponent>> fpLanes;
    for (size_t j = 0; j < L; ++j) {
        Signals laneIn{{"PASS", passBits}};
        for (size_t k = 0; k < passes; ++k) {
            const size_t t = k * L + j;
            const std::string n = num(k);
            laneIn.push_back({"A_" + n, aVal[t]});
            laneIn.push_back({"B_" + n, bVal[t]});
            laneIn.push_back({"C_" + n, cVal[t]});
            laneIn.push_back({"PS_" + n, psVal[t]});
            laneIn.push_back({"PQ_" + n, pqVal[t]});
            laneIn.push_back({"PR_" + n, prVal[t]});
        }
        const auto li = step(b, l, "LANE_INPUTS_" + num(j), "GpuCoreLaneInputs", laneIn,
            {{"A", 32}, {"B", 32}, {"C", 32}, {"PS", 1}, {"PQ", 1}, {"PR", 1}}, laneInputsBody(passes), "lane");
        auto lane = part(b, circuit::families::gpuIntegerLane(), "INT_LANE_" + num(j));
        wireWord(l, opcode, lane, "OPCODE");
        wireWord(l, mods, lane, "MODS");
        for (const char* name : {"A", "B", "C", "PS", "PQ", "PR"}) wireWord(l, li.at(name), lane, name);
        intY.push_back(partWord(l, lane, "Y", 32));
        intPd.push_back(partWord(l, lane, "PD", 1)[0]);
        intPd2.push_back(partWord(l, lane, "PD2", 1)[0]);
        auto fpl = part(b, circuit::families::gpuFloatLane(), "FP_LANE_" + num(j));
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

    // ---- CLOCK_READ: the cycle counter, seen by the crossbar only while an S2R
    // reads it (otherwise every cycle would re-run the whole crossbar) ----
    const auto clockSeen = step(b, l, "CLOCK_READ", "GpuSpClockRead", {{"CLOCK", clock.q}, {"IN_EXEC", {S("D_EXEC")}}, {"S2R", {D("S2R")}}},
        {{"Y", 32}},
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            const P reading = g.land({in.at("IN_EXEC")[0], in.at("S2R")[0]});
            return {{"Y", andWith(g, in.at("CLOCK"), reading)}};
        }).at("Y");

    // ---- CROSSBAR: S2R, SHFL, VOTE for the current warp ----
    Signals xbarIn{{"EXEC", exec}, {"VALID", cw.at("VALID")}, {"MODS", slice(mods, 0, 15)}, {"S2R", {D("S2R")}}, {"SHFL", {D("SHFL")}},
                   {"VOTE", {D("VOTE")}}, {"CTAID_X", ctaid[0]}, {"CTAID_Y", ctaid[1]}, {"CTAID_Z", ctaid[2]}, {"CLOCK", clockSeen}};
    for (size_t t = 0; t < W; ++t) {
        const std::string n = num(t);
        const auto& tid = cw.at("TID" + n);
        xbarIn.push_back({"A_" + n, aVal[t]});
        xbarIn.push_back({"B_" + n, slice(bVal[t], 0, 5)});
        xbarIn.push_back({"PS_" + n, psVal[t]});
        xbarIn.push_back({"TID_X_" + n, widen(l, slice(tid, 0, TID_X_BITS), 32)});
        xbarIn.push_back({"TID_Y_" + n, widen(l, slice(tid, TID_X_BITS, TID_Y_BITS), 32)});
        xbarIn.push_back({"TID_Z_" + n, widen(l, slice(tid, TID_X_BITS + TID_Y_BITS, TID_Z_BITS), 32)});
    }
    Widths xbarOut;
    for (size_t t = 0; t < W; ++t) {
        xbarOut.push_back({"Y_" + num(t), 32});
        xbarOut.push_back({"PD_" + num(t), 1});
    }
    const auto xbar = step(b, l, "CROSSBAR", "GpuCoreCrossbar", xbarIn, xbarOut, crossbarBody(W));

    // ---- STACK_READ: the current warp's stack ----
    Signals stackIn{{"SP", cw.at("SP")}};
    for (size_t i = 0; i < STACK_DEPTH; ++i) {
        stackIn.push_back({"KIND_" + num(i), cw.at("KIND" + num(i))});
        stackIn.push_back({"PC_" + num(i), cw.at("SPC" + num(i))});
        stackIn.push_back({"MASK_" + num(i), cw.at("MASK" + num(i))});
    }
    const auto top = step(b, l, "STACK_READ", "GpuCoreStackRead", stackIn,
        {{"TOP_KIND", 2}, {"TOP_PC", 32}, {"TOP_MASK", W}, {"EMPTY", 1}, {"FULL", 1}, {"ANY_BRK", 1}, {"ABOVE_BRK", STACK_DEPTH}},
        stackReadBody());

    // ---- CONTROL: collection, completion, branches, the current warp's next state ----
    const auto ctl = step(b, l, "CONTROL", "GpuSpControl",
        {{"IN_COLLECT", {S("D_COLLECT")}}, {"IN_EXEC", {S("D_EXEC")}}, {"IN_POP", {S("D_POP")}}, {"COLLECT_LAST", {Q("LAST")}},
         {"STEP", sub.q}, {"PC", cw.at("PC")}, {"ACTIVE", cw.at("ACTIVE")}, {"EXITED", cw.at("EXITED")}, {"EXEC_MASK", exec},
         {"B_FIELD", bField}, {"INT", {D("INT")}}, {"FP", {D("FP")}}, {"SLOW", {D("SLOW")}}, {"XBAR", {D("XBAR")}}, {"MEM", {D("MEM")}},
         {"BRA", {D("BRA")}}, {"EXIT", {D("EXIT")}}, {"SSY", {D("SSY")}}, {"PBK", {D("PBK")}}, {"SYNC", {D("SYNC")}}, {"BRK", {D("BRK")}},
         {"BAR", {D("BAR")}}, {"CONTROL", {D("CONTROL")}}, {"GUARDED", {D("GUARDED")}}, {"UNKNOWN", {D("UNKNOWN")}},
         {"REG_BEYOND", {D("REG_BEYOND")}}, {"WIDE_MEM", {D("WIDE_MEM")}}, {"CONST_BAD", {D("CONST_BAD")}},
         {"MUFU_BAD", {D("MUFU_BAD")}}, {"DECODE_FAULT", {D("DECODE_FAULT")}}, {"EMPTY", top.at("EMPTY")}, {"FULL", top.at("FULL")},
         {"TOP_KIND", top.at("TOP_KIND")}, {"TOP_PC", top.at("TOP_PC")}, {"TOP_MASK", top.at("TOP_MASK")}, {"ANY_BRK", top.at("ANY_BRK")}},
        {{"DSTATE_NEXT", 2}, {"STEP_NEXT", 6}, {"COMPLETE", 1}, {"FAULT", 1}, {"CAUSE_NOW", 6}, {"PC_NEXT", 32}, {"ACTIVE_NEXT", W},
         {"EXITED_NEXT", W}, {"WSTATE_NEXT", 3}, {"UPDATE", 1}, {"PUSHING", 1}, {"DIVERGES", 1}, {"EXIT_HERE", 1}, {"BRK_HERE", 1},
         {"FP_VALID", 1}, {"FP_OUT", 1}, {"FP_OUT_PASS", pw}, {"TARGET", 32}, {"NEXT", 32}, {"TO_LSU", 1}, {"TO_SLOW", 1}},
        [W, passes, pw](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            auto f = [&](const char* name) { return in.at(name)[0]; };
            const P zero = g.bit(false);
            const P inCollect = f("IN_COLLECT"), inExec = f("IN_EXEC"), inPop = f("IN_POP");
            const auto& sub = in.at("STEP");
            const auto& active = in.at("ACTIVE");
            const auto& exited = in.at("EXITED");
            const auto& exec = in.at("EXEC_MASK");
            const P isInt = f("INT"), isFp = f("FP"), isSlow = f("SLOW"), isXbar = f("XBAR"), isMem = f("MEM");
            const P isBra = f("BRA"), isExit = f("EXIT"), isSsy = f("SSY"), isPbk = f("PBK"), isSync = f("SYNC"), isBrk = f("BRK");
            const P isBar = f("BAR"), isControl = f("CONTROL"), guarded = f("GUARDED");
            const P stackEmpty = f("EMPTY"), stackFull = f("FULL"), anyBrk = f("ANY_BRK");
            const P lastPass = matches(g, sub, passes - 1);
            const P fpLast = matches(g, sub, passes - 1 + 4);
            const P memHere = g.land({inExec, isMem});
            const P slowHere = g.land({inExec, isSlow});
            const P intDone = g.land({g.land({inExec, g.lor({isInt, isXbar})}), g.lor({lastPass, isXbar})});
            const P fpDone = g.land({g.land({inExec, isFp}), fpLast});
            const auto notActive = notWord(g, active);
            const auto sameAsActive = gateWords(g, GateKind::Xor, exec, notActive);
            const P takenAll = allOf(g, sameAsActive);
            const P barFault = g.land({isBar, g.inv(takenAll)});
            const P controlHere = g.land({inExec, isControl});
            const auto sixteen = constantBits(g, 16, 32);
            const auto next = add(g, in.at("PC"), sixteen);
            const auto target = add(g, next, in.at("B_FIELD"));
            const P takenNone = g.inv(anyOf(g, exec));
            const P diverges = g.land({isBra, g.land({g.inv(takenAll), g.inv(takenNone)})});
            const P pushing = g.land({controlHere, g.lor({g.lor({isSsy, isPbk}), diverges})});
            const P syncHere = g.land({controlHere, isSync});
            const P brkHere = g.land({controlHere, isBrk});
            const P exitHere = g.land({controlHere, isExit});
            const P barHere = g.land({controlHere, isBar});
            const P topIsBreak = matches(g, in.at("TOP_KIND"), BRK_ENTRY);
            const P controlFault = g.land({controlHere, anyOf(g, {g.land({pushing, stackFull}), g.land({g.lor({isSsy, isPbk}), guarded}),
                                                                 g.land({isSync, g.lor({stackEmpty, topIsBreak})}),
                                                                 g.land({isSync, guarded}), g.land({isBrk, g.inv(anyBrk)}), barFault})});
            const auto notExec = notWord(g, exec);
            const auto activeAfterExit = andWords(g, active, notExec);
            const P noneLeft = g.inv(anyOf(g, activeAfterExit));
            const P becomesIdle = g.lor({syncHere, g.land({g.lor({exitHere, brkHere}), noneLeft})});
            const P fault = g.lor({g.land({inExec, f("DECODE_FAULT")}), controlFault});
            const P complete = g.land({g.inv(fault), anyOf(g, {intDone, fpDone, memHere, slowHere, controlHere})});
            const auto notExited = notWord(g, exited);
            const auto resumed = andWords(g, in.at("TOP_MASK"), notExited);
            const P popFound = g.land({inPop, g.land({g.inv(stackEmpty), anyOf(g, resumed)})});
            // The datapath's next state (an issue in FREE is decided by the scheduler).
            const P collectLast = f("COLLECT_LAST");
            const auto dExec = constantBits(g, D_EXEC, 2);
            const auto dCollect = constantBits(g, D_COLLECT, 2);
            const auto dFree = constantBits(g, D_FREE, 2);
            const auto afterCollect = choose(g, collectLast, dCollect, dExec);
            const auto afterExec = choose(g, complete, dExec, dFree);
            V nextD = choose(g, inCollect, dFree, afterCollect);
            nextD = choose(g, inExec, nextD, afterExec);
            // The current warp's state after this instruction or reconvergence.
            const auto wRun = constantBits(g, W_RUN, 3);
            const auto wPop = constantBits(g, W_POP, 3);
            const auto wBar = constantBits(g, W_BAR, 3);
            const auto wDone = constantBits(g, W_DONE, 3);
            V afterComplete = choose(g, barHere, wRun, wBar);
            afterComplete = choose(g, becomesIdle, afterComplete, wPop);
            V afterPop = choose(g, stackEmpty, wPop, wDone);
            afterPop = choose(g, popFound, afterPop, wRun);
            const auto nextW = choose(g, inPop, afterComplete, afterPop);
            const V causeNow = {g.land({inExec, f("UNKNOWN")}), g.land({inExec, f("REG_BEYOND")}), g.land({inExec, f("WIDE_MEM")}),
                                g.land({inExec, f("CONST_BAD")}), g.land({inExec, f("MUFU_BAD")}), controlFault};
            // PC: on to the next instruction, a taken branch, or the resumed entry.
            const P staysForControl = g.land({controlHere, g.lor({syncHere, g.land({isBra, g.inv(takenNone)})})});
            const P pcToNext = g.land({complete, g.inv(staysForControl)});
            V nextPc = choose(g, pcToNext, in.at("PC"), next);
            const P branches = g.land({g.land({g.land({controlHere, isBra}), g.inv(takenNone)}), g.inv(fault)});
            nextPc = choose(g, branches, nextPc, target);
            nextPc = choose(g, popFound, nextPc, in.at("TOP_PC"));
            V nextActive = active;
            const P splits = g.land({controlHere, diverges});
            nextActive = choose(g, splits, nextActive, exec);
            const P leaves = g.land({controlHere, g.lor({exitHere, brkHere})});
            nextActive = choose(g, leaves, nextActive, activeAfterExit);
            const auto noThreads = constantBits(g, 0, W);
            nextActive = choose(g, syncHere, nextActive, noThreads);
            nextActive = choose(g, popFound, nextActive, resumed);
            const auto exitedOr = orWords(g, exited, exec);
            const auto nextExited = choose(g, exitHere, exited, exitedOr);
            // Step: the collect cycle, then the pass (or FP cycle).
            const auto incremented = increment(g, sub);
            const P collectMore = g.land({inCollect, g.inv(collectLast)});
            const P stepping = g.lor({g.land({inExec, g.lor({isInt, isFp})}), collectMore});
            V nextSub = choose(g, stepping, sub, incremented);
            const P restart = g.lor({complete, g.land({g.inv(inExec), g.inv(collectMore)})});
            const auto firstStep = constantBits(g, 0, 6);
            nextSub = choose(g, restart, nextSub, firstStep);
            // FP results come out four cycles after issue: the pass written is sub − 4.
            const auto highSteps = slice(sub, pw, 6 - pw);
            const P inPassRange = g.inv(anyOf(g, highSteps));
            const P fpIssuing = g.land({g.land({inExec, isFp}), inPassRange});
            const P fpValid = g.land({fpIssuing, matches(g, highSteps, 0)});
            const auto minusFour = constantBits(g, 64 - 4, 6);
            const auto fpOutStep = slice(addWide(g, sub, minusFour, zero), 0, 6);
            const auto four = constantBits(g, 4, 6);
            const P fpOut = subtractWide(g, sub, four).second; // sub >= 4
            return {{"DSTATE_NEXT", nextD}, {"STEP_NEXT", nextSub}, {"COMPLETE", {complete}}, {"FAULT", {fault}}, {"CAUSE_NOW", causeNow},
                    {"PC_NEXT", nextPc}, {"ACTIVE_NEXT", nextActive}, {"EXITED_NEXT", nextExited}, {"WSTATE_NEXT", nextW},
                    {"UPDATE", {g.lor({complete, inPop})}}, {"PUSHING", {pushing}}, {"DIVERGES", {diverges}}, {"EXIT_HERE", {exitHere}},
                    {"BRK_HERE", {brkHere}}, {"FP_VALID", {fpValid}}, {"FP_OUT", {fpOut}}, {"FP_OUT_PASS", slice(fpOutStep, 0, pw)},
                    {"TARGET", target}, {"NEXT", next}, {"TO_LSU", {g.land({memHere, g.inv(fault)})}},
                    {"TO_SLOW", {g.land({slowHere, g.inv(fault)})}}};
        });
    auto C = [&](const char* name) { return ctl.at(name)[0]; };
    for (auto& fpl : fpLanes) wireWord(l, {C("FP_VALID")}, fpl, "VALID_IN");

    // ---- STACK_WRITE: the current warp's stack after this cycle ----
    Signals pushIn{{"SP", cw.at("SP")}, {"PUSHING", {C("PUSHING")}}, {"DIVERGES", {C("DIVERGES")}}, {"SSY", {D("SSY")}},
                   {"PBK", {D("PBK")}}, {"EXIT_HERE", {C("EXIT_HERE")}}, {"BRK_HERE", {C("BRK_HERE")}}, {"POP", {S("D_POP")}},
                   {"EMPTY", top.at("EMPTY")}, {"FULL", top.at("FULL")}, {"ABOVE_BRK", top.at("ABOVE_BRK")}, {"EXEC", exec},
                   {"ACTIVE", cw.at("ACTIVE")}, {"TARGET", ctl.at("TARGET")}, {"NEXT", ctl.at("NEXT")}};
    for (size_t i = 0; i < STACK_DEPTH; ++i) {
        pushIn.push_back({"KIND_" + num(i), cw.at("KIND" + num(i))});
        pushIn.push_back({"PC_" + num(i), cw.at("SPC" + num(i))});
        pushIn.push_back({"MASK_" + num(i), cw.at("MASK" + num(i))});
    }
    Widths pushOut{{"SP_NEXT", 4}};
    for (size_t i = 0; i < STACK_DEPTH; ++i) {
        pushOut.push_back({"KIND_NEXT_" + num(i), 2});
        pushOut.push_back({"PC_NEXT_" + num(i), 32});
        pushOut.push_back({"MASK_NEXT_" + num(i), W});
    }
    const auto stackNext = step(b, l, "STACK_WRITE", "GpuCoreStackWrite", pushIn, pushOut, stackWriteBody());
    for (size_t w = 0; w < N; ++w) {
        const P mine = st.at("CUR_IS")[w];
        for (size_t i = 0; i < STACK_DEPTH; ++i) {
            for (auto* r : {&warp[w].kind[i], &warp[w].spc[i], &warp[w].mask[i]}) setEnable(l, *r, mine);
            setD(l, warp[w].kind[i], stackNext.at("KIND_NEXT_" + num(i)));
            setD(l, warp[w].spc[i], stackNext.at("PC_NEXT_" + num(i)));
            setD(l, warp[w].mask[i], stackNext.at("MASK_NEXT_" + num(i)));
        }
        setEnable(l, warp[w].sp, mine);
        setD(l, warp[w].sp, stackNext.at("SP_NEXT"));
    }

    // ---- DATAPATH_WB_t: each thread's lane result and predicates ----
    V dpMask;
    std::vector<V> dpData;
    for (size_t t = 0; t < W; ++t) {
        const size_t j = t % L, k = t / L;
        const std::string n = num(t);
        const auto wb = step(b, l, "DATAPATH_WB_" + n, "GpuSpWriteback",
            {{"EXEC", {exec[t]}}, {"INT_Y", intY[j]}, {"INT_PD", {intPd[j]}}, {"INT_PD2", {intPd2[j]}}, {"FP_Y", fpY[j]},
             {"FP_PD", {fpPd[j]}}, {"FP_PD2", {fpPd2[j]}}, {"XBAR_Y", xbar.at("Y_" + n)}, {"XBAR_PD", xbar.at("PD_" + n)},
             {"PRED", cw.at("PRED" + n)}, {"IN_EXEC", {S("D_EXEC")}}, {"INT", {D("INT")}}, {"FP", {D("FP")}}, {"XBAR", {D("XBAR")}},
             {"PASS", passBits}, {"FP_OUT", {C("FP_OUT")}}, {"FP_OUT_PASS", ctl.at("FP_OUT_PASS")}, {"WRITES_RD", {D("WRITES_RD")}},
             {"RD_RZ", {D("RD_RZ")}}, {"FAULT", {C("FAULT")}}, {"WRITES_PRED", {D("WRITES_PRED")}}, {"PD_IDX", pdIdx},
             {"PD2_IDX", pd2Idx}, {"MY_PASS", constantBits(l, k, pw)}},
            {{"WRITE", 1}, {"DATA", 32}, {"PRED_NEXT", 7}},
            [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
                constantsFirst(g);
                auto f = [&](const char* name) { return in.at(name)[0]; };
                const P inExec = f("IN_EXEC"), exec = f("EXEC"), isXbar = f("XBAR");
                const P myPass = same(g, in.at("PASS"), in.at("MY_PASS"));
                const P intWrite = g.land({g.land({g.land({inExec, f("INT")}), myPass}), exec});
                const P fpMyPass = same(g, in.at("FP_OUT_PASS"), in.at("MY_PASS"));
                const P fpWrite = g.land({g.land({g.land({inExec, f("FP")}), g.land({f("FP_OUT"), fpMyPass})}), exec});
                const P xbarWrite = g.land({g.land({inExec, isXbar}), exec});
                V data = constantBits(g, 0, 32);
                data = choose(g, intWrite, data, in.at("INT_Y"));
                data = choose(g, fpWrite, data, in.at("FP_Y"));
                data = choose(g, xbarWrite, data, in.at("XBAR_Y"));
                const P anyWrite = anyOf(g, {intWrite, fpWrite, xbarWrite});
                const P fault = f("FAULT");
                const P regWrite = g.land({g.land({anyWrite, f("WRITES_RD")}), g.land({g.inv(f("RD_RZ")), g.inv(fault)})});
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
                return {{"WRITE", {regWrite}}, {"DATA", data}, {"PRED_NEXT", np}};
            },
            "thread");
        dpMask.push_back(wb.at("WRITE")[0]);
        dpData.push_back(wb.at("DATA"));
        for (size_t w = 0; w < N; ++w) {
            setEnable(l, warp[w].pred[t], st.at("CUR_IS")[w]);
            setD(l, warp[w].pred[t], wb.at("PRED_NEXT"));
        }
    }

    // ---- the load/store unit ----
    const auto lsuDec = step(b, l, "LSU_DECODE", "GpuSpDecode", {{"IR", lsuIr.q}}, decodeOutputs(true), decodeBody(aw, true, tensor));
    auto LD = [&](const char* name) { return lsuDec.at(name)[0]; };
    auto serve = [&](const std::string& name, const StateReg& thread, const StateReg& execMask, const std::vector<StateReg>& x,
                     const std::vector<StateReg>& y) {
        Signals in{{"STEP", thread.q}, {"EXEC", execMask.q}};
        for (size_t t = 0; t < W; ++t) {
            in.push_back({"X_" + num(t), x[t].q});
            in.push_back({"Y_" + num(t), y[t].q});
        }
        return step(b, l, name, "GpuSpServe", in, {{"X", 32}, {"Y", 32}, {"EXEC", 1}},
            [W, tw](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
                constantsFirst(g);
                const auto& s = in.at("STEP");
                const auto index = slice(s, 0, tw);
                const P inRange = g.inv(anyOf(g, slice(s, tw, 6 - tw)));
                Signals out;
                for (const char* name : {"X", "Y"}) {
                    std::vector<V> options;
                    for (size_t t = 0; t < W; ++t) options.push_back(in.at(std::string(name) + "_" + std::to_string(t)));
                    out.push_back({name, select(g, options, index)});
                }
                const P execBit = bitAt(g, in.at("EXEC"), index);
                out.push_back({"EXEC", {g.land({execBit, inRange})}});
                return out;
            },
            "serve");
    };
    const auto lsuServed = serve("LSU_SERVE", lsuThread, lsuExec, lsuA, lsuC);
    const auto mem = step(b, l, "LSU_MEMORY", "GpuCoreMemory",
        {{"A", lsuServed.at("X")}, {"B_FIELD", slice(lsuIr.q, 32, 32)}, {"IN_EXEC", {S("LSU_SERVING")}}, {"MEM", {LD("PORT_MEM")}},
         {"LDC", {LD("LDC")}}, {"STORE", {LD("STORE")}}, {"LOCAL_OP", {LD("LOCAL_OP")}}, {"GENERIC_OP", {LD("GENERIC_OP")}},
         {"THREAD_EXEC", lsuServed.at("EXEC")}},
        {{"ADDR", 32}, {"LOCAL", 1}, {"REQUEST", 1}, {"WRITE", 1}, {"FAULT", 1}, {"LDC_INDEX", 7}, {"LDC_FAULT", 1}}, memoryBody());
    const auto ldcValue = readConstant("CONST_LDC", mem.at("LDC_INDEX"));

    // ---- SH_ADDRESS: each thread's shared-window offset (Ra + immediate), all threads at once ----
    Signals shIn{{"B_FIELD", slice(lsuIr.q, 32, 32)}};
    Widths shOut;
    for (size_t t = 0; t < W; ++t) {
        shIn.push_back({"A_" + num(t), lsuA[t].q});
        shOut.push_back({"ADDR_" + num(t), 16});
    }
    const auto shAddr = step(b, l, "SH_ADDRESS", "GpuSpSharedAddress", shIn, shOut,
        [W](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            Signals out;
            for (size_t t = 0; t < W; ++t) {
                const auto sum = add(g, slice(in.at("A_" + std::to_string(t)), 0, 16), slice(in.at("B_FIELD"), 0, 16));
                out.push_back({"ADDR_" + std::to_string(t), sum});
            }
            return out;
        });
    V tagValidBits;
    for (size_t k = 0; k < T; ++k) tagValidBits.push_back(tagValid[k].q[0]);

    // ---- LSU_SEND: the served thread's request enters the request register with the lowest free tag ----
    Widths sendOut = bitWidths({"SEND", "RQ_VALID_NEXT", "WRITES", "WRITE_BIT"});
    sendOut.push_back({"TAG", TAG_BITS});
    sendOut.push_back({"ALLOC", T});
    const auto send = step(b, l, "LSU_SEND", "GpuSpLsuSend",
        {{"REQUEST", mem.at("REQUEST")}, {"FAULT", mem.at("FAULT")}, {"RQ_VALID", rqValid.q}, {"REQ_READY", {reqReady}},
         {"TAG_VALID", tagValidBits}, {"LOAD", {LD("LOAD")}}, {"WRITES_RD", {LD("WRITES_RD")}}, {"RD_RZ", {LD("RD_RZ")}},
         {"WRITE", mem.at("WRITE")}, {"ATOMIC", {LD("ATOMIC")}}},
        sendOut,
        [T](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            const auto& used = in.at("TAG_VALID");
            V tag = constantBits(g, 0, TAG_BITS);
            for (size_t k = T; k-- > 0;) {
                const auto value = constantBits(g, k, TAG_BITS);
                tag = choose(g, g.inv(used[k]), tag, value);
            }
            const P anyFree = g.inv(allOf(g, used));
            const P rqValid = in.at("RQ_VALID")[0], ready = in.at("REQ_READY")[0];
            // The register takes a request when it is empty or its request leaves at this edge.
            const P room = g.lor({g.inv(rqValid), ready});
            const P wanted = g.land({in.at("REQUEST")[0], g.inv(in.at("FAULT")[0])});
            const P send = g.land({wanted, g.land({anyFree, room})});
            V alloc;
            for (size_t k = 0; k < T; ++k) alloc.push_back(g.land({send, matches(g, tag, k)}));
            const P stays = g.land({rqValid, g.inv(ready)});
            const P writes = g.land({in.at("LOAD")[0], g.land({in.at("WRITES_RD")[0], g.inv(in.at("RD_RZ")[0])})});
            const P writeBit = g.land({in.at("WRITE")[0], g.inv(in.at("ATOMIC")[0])});
            return {{"SEND", {send}}, {"RQ_VALID_NEXT", {g.lor({send, stays})}}, {"WRITES", {writes}}, {"WRITE_BIT", {writeBit}}, {"TAG", tag},
                    {"ALLOC", alloc}};
        });
    const P sending = send.at("SEND")[0];
    // ---- WARP_NUMBER: the block's warp and thread numbers (warp g of the block is warp g / P of sub-partition g mod P) ----
    const auto numbers = step(b, l, "WARP_NUMBER", "GpuSpWarpNumber",
        {{"CUR", cur.q}, {"LSU_WARP", lsuWarp.q}, {"LSU_THREAD", slice(lsuThread.q, 0, tw)}, {"SP_INDEX", spIndex}, {"SP_SHIFT", spShift}},
        {{"DISPATCH_WARP", nw + 2}, {"BLOCK_THREAD", 10}},
        [nw](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            const auto& spi = in.at("SP_INDEX");
            const auto& sps = in.at("SP_SHIFT");
            auto global = [&](const V& warp) {
                const auto s0 = widen(g, warp, nw + 2);
                const auto s1 = widen(g, concat(slice(spi, 0, 1), warp), nw + 2);
                const auto s2 = concat(spi, warp);
                V r = choose(g, sps[0], s0, s1);
                r = choose(g, sps[1], r, s2);
                return r;
            };
            const auto thread = concat(in.at("LSU_THREAD"), global(in.at("LSU_WARP")));
            return {{"DISPATCH_WARP", global(in.at("CUR"))}, {"BLOCK_THREAD", widen(g, slice(thread, 0, std::min<size_t>(10, thread.size())), 10)}};
        });
    const auto blockThread = numbers.at("BLOCK_THREAD");
    const V spaceBits{mem.at("LOCAL")[0], l.bit(false)};
    const auto rqD = concat(concat(concat(mem.at("ADDR"), lsuServed.at("Y")), concat(send.at("TAG"), send.at("WRITE_BIT"))),
                            concat(concat(concat(lsuDec.at("SIZE_CODE"), spaceBits), blockThread), lsuDec.at("ATOM")));
    setEnable(l, rq, sending);
    setD(l, rq, rqD);
    setD(l, rqValid, send.at("RQ_VALID_NEXT"));
    const V loadKind{LD("U8"), LD("S8"), LD("U16"), LD("S16"), send.at("WRITES")[0], lsuSlot.q[0]};
    const auto infoD = concat(concat(concat(lsuWarp.q, slice(lsuThread.q, 0, tw)), slice(lsuIr.q, 16, aw)), loadKind);
    for (size_t k = 0; k < T; ++k) {
        setEnable(l, tagInfo[k], send.at("ALLOC")[k]);
        setD(l, tagInfo[k], infoD);
    }

    // ---- TAG_LOOKUP: where the first waiting response goes ----
    const auto rb0Tag = slice(rb0.q, 0, TAG_BITS);
    V info = tagInfo[0].q;
    if (T > 1) {
        Signals lookIn{{"INDEX", rb0Tag}};
        for (size_t k = 0; k < T; ++k) lookIn.push_back({"INFO_" + num(k), tagInfo[k].q});
        info = step(b, l, "TAG_LOOKUP", "GpuSpTagLookup", lookIn, {{"INFO", infoBits}}, selectBody(T, {"INFO"})).at("INFO");
    }
    const P infoWrites = info[infoBase + 4], infoSlot = info[infoBase + 5];
    const auto zero32 = constantBits(l, 0, 32);
    Signals loadIn{{"DATA", slice(rb0.q, TAG_BITS, 32)}, {"U8", {info[infoBase]}}, {"S8", {info[infoBase + 1]}}, {"U16", {info[infoBase + 2]}},
                   {"S16", {info[infoBase + 3]}}, {"LDC", {l.bit(false)}}, {"LDC_VALUE", zero32}};
    const auto loadY = step(b, l, "LOAD", "GpuCoreLoad", loadIn, {{"Y", 32}}, loadBody()).at("Y");

    // ---- LSU_WRITE: the unit's write request: the first response, else a waiting LDC value ----
    // The sender writes an LDC value (one thread) or a shared load (the executing threads).
    Signals lwIn{{"RSP_VALID", rb0Valid.q}, {"WRITES", {infoWrites}}, {"RSP_RD", slice(info, nw + tw, aw)}, {"RSP_WARP", slice(info, 0, nw)},
                 {"RSP_THREAD", slice(info, nw, tw)}, {"RSP_DATA", loadY}, {"LDC_PENDING", {S("LSU_WRITING")}}, {"SH_STATE", shState.q},
                 {"SND_RD", slice(lsuIr.q, 16, aw)}, {"SND_WARP", lsuWarp.q}, {"LDC_THREAD", slice(lsuThread.q, 0, tw)}, {"LDC_DATA", lsuData.q},
                 {"SH_MASK", lsuExec.q}};
    for (size_t t = 0; t < W; ++t) lwIn.push_back({"SH_DATA_" + num(t), shRspData[t]});
    Widths lwOut{{"WREQ", 1}, {"FROM_RESPONSE", 1}, {"RD", aw}, {"WARP", nw}, {"MASK", W}};
    for (size_t t = 0; t < W; ++t) lwOut.push_back({"DATA_" + num(t), 32});
    const auto lsuWrite = step(b, l, "LSU_WRITE", "GpuSpLsuWrite", lwIn, lwOut,
        [W](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            const P resp = g.land({in.at("RSP_VALID")[0], in.at("WRITES")[0]});
            const P shWriting = matches(g, in.at("SH_STATE"), 2);
            const P ldc = in.at("LDC_PENDING")[0];
            const P wreq = anyOf(g, {resp, ldc, shWriting});
            V respOne, ldcOne;
            for (size_t t = 0; t < W; ++t) {
                respOne.push_back(matches(g, in.at("RSP_THREAD"), t));
                ldcOne.push_back(matches(g, in.at("LDC_THREAD"), t));
            }
            const auto senderMask = choose(g, ldc, in.at("SH_MASK"), ldcOne);
            Signals out{{"WREQ", {wreq}}, {"FROM_RESPONSE", {resp}}, {"RD", choose(g, resp, in.at("SND_RD"), in.at("RSP_RD"))},
                        {"WARP", choose(g, resp, in.at("SND_WARP"), in.at("RSP_WARP"))}, {"MASK", choose(g, resp, senderMask, respOne)}};
            for (size_t t = 0; t < W; ++t) {
                const auto sender = choose(g, ldc, in.at("SH_DATA_" + std::to_string(t)), in.at("LDC_DATA"));
                out.push_back({"DATA_" + std::to_string(t), choose(g, resp, sender, in.at("RSP_DATA"))});
            }
            return out;
        });

    // ---- the slow unit, its own copy of the operands ----
    const auto slowDec = step(b, l, "SLOW_DECODE", "GpuSpDecode", {{"IR", slowIr.q}}, decodeOutputs(true), decodeBody(aw, true, tensor));
    const auto slowServed = serve("SLOW_SERVE", slowThread, slowExec, slowA, slowB);
    auto slow = part(b, circuit::families::gpuSlowUnit(), "SLOW_UNIT");
    l.wire(clk, slow->getInputPin("CLK"));
    l.wire(rst, slow->getInputPin("RST"));
    wireWord(l, slice(slowIr.q, 0, 12), slow, "OPCODE");
    wireWord(l, slice(slowIr.q, 86, gpu::MODIFIER_BITS), slow, "MODS");
    wireWord(l, slowServed.at("X"), slow, "A");
    wireWord(l, slowServed.at("Y"), slow, "B");
    // The special-function unit beside it (stage 11): MUFU.EX2, LG2 and RSQ.
    auto sfu = part(b, circuit::families::gpuSfu(), "SFU");
    l.wire(clk, sfu->getInputPin("CLK"));
    l.wire(rst, sfu->getInputPin("RST"));
    wireWord(l, slice(slowIr.q, 0, 12), sfu, "OPCODE");
    wireWord(l, slice(slowIr.q, 86, gpu::MODIFIER_BITS), sfu, "MODS");
    wireWord(l, slowServed.at("X"), sfu, "A");
    wireWord(l, slowServed.at("Y"), sfu, "B");
    // The tensor unit beside them (stage 11, 32 threads): HMMA, on every thread's slow copies at once.
    std::shared_ptr<IOComponent> tensorUnit;
    if (tensor) {
        tensorUnit = part(b, circuit::families::gpuTensorUnit(), "TENSOR_UNIT");
        l.wire(clk, tensorUnit->getInputPin("CLK"));
        l.wire(rst, tensorUnit->getInputPin("RST"));
        wireWord(l, slice(slowIr.q, 86, 3), tensorUnit, "TILE");
        for (size_t t = 0; t < W; ++t) {
            wireWord(l, slowA[t].q, tensorUnit, "A_" + num(t));
            wireWord(l, slowB[t].q, tensorUnit, "B_" + num(t));
            wireWord(l, slowC[t].q, tensorUnit, "C_" + num(t));
        }
    }
    Signals routeIn{{"OPCODE", slice(slowIr.q, 0, 12)}, {"FN", slice(slowIr.q, 86, 4)}, {"SLOW_DONE", partWord(l, slow, "DONE", 1)},
                    {"SLOW_Y", partWord(l, slow, "Y", 32)}, {"SFU_DONE", partWord(l, sfu, "DONE", 1)}, {"SFU_Y", partWord(l, sfu, "Y", 32)}};
    if (tensor) routeIn.push_back({"TENSOR_DONE", partWord(l, tensorUnit, "DONE", 1)});
    const auto special = step(b, l, "SPECIAL_ROUTE", "GpuSpSpecialRoute", routeIn, {{"IS_SFU", 1}, {"IS_TENSOR", 1}, {"DONE", 1}, {"Y", 32}},
        [tensor](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            const auto& fnc = in.at("FN");
            const P mufu = isOp(g, in.at("OPCODE"), Op::MUFU);
            const P table = anyOf(g, {matches(g, fnc, 2), matches(g, fnc, 3), matches(g, fnc, 5)});
            const P isSfu = g.land({mufu, table});
            P done = choose(g, isSfu, in.at("SLOW_DONE"), in.at("SFU_DONE"))[0];
            P isTensor = g.bit(false);
            if (tensor) {
                isTensor = isOp(g, in.at("OPCODE"), Op::HMMA);
                done = choose(g, isTensor, V{done}, in.at("TENSOR_DONE"))[0];
            }
            return {{"IS_SFU", {isSfu}}, {"IS_TENSOR", {isTensor}}, {"DONE", {done}}, {"Y", choose(g, isSfu, in.at("SLOW_Y"), in.at("SFU_Y"))}};
        });
    const P isTensorOp = special.at("IS_TENSOR")[0];
    const P slowDone = special.at("DONE")[0];
    const auto slowY = special.at("Y");

    // ---- WRITE_ARBITER: one write port per bank; the datapath first, then the load/store unit, then the slow unit ----
    Signals arbIn{{"DP_MASK", dpMask}, {"DP_RD", slice(rd, 0, aw)}, {"CUR", cur.q}, {"LSU_WREQ", lsuWrite.at("WREQ")},
                  {"LSU_RD", lsuWrite.at("RD")}, {"LSU_WARP", lsuWrite.at("WARP")}, {"LSU_MASK", lsuWrite.at("MASK")}, {"SLOW_RD", slice(slowIr.q, 16, aw)}, {"SLOW_WARP", slowWarp.q},
                  {"SLOW_THREAD", slice(slowThread.q, 0, tw)}, {"SLOW_DATA", slowY}};
    for (size_t t = 0; t < W; ++t) {
        arbIn.push_back({"DP_DATA_" + num(t), dpData[t]});
        arbIn.push_back({"LSU_DATA_" + num(t), lsuWrite.at("DATA_" + num(t))});
    }
    // An HMMA writes every thread of its warp at once, through the slow unit's grant.
    if (tensor) {
        arbIn.push_back({"IS_TENSOR", {isTensorOp}});
        arbIn.push_back({"SLOW_EXEC", slowExec.q});
        for (size_t t = 0; t < W; ++t) arbIn.push_back({"TENSOR_DATA_" + num(t), partWord(l, tensorUnit, "D_" + num(t), 32)});
    }
    // The slow unit's write request comes from its control, below; it is an input here.
    const auto slowWantsWrite = step(b, l, "SLOW_WANTS", "GpuSpSlowWants",
        {{"BUSY", slowBusy.q}, {"PHASE", slowPhase.q}, {"DONE", {slowDone}}, {"WRITES_RD", {slowDec.at("WRITES_RD")[0]}},
         {"RD_RZ", {slowDec.at("RD_RZ")[0]}}},
        bitWidths({"WREQ", "READY", "NEEDS_WRITE"}),
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            const P ready = g.land({g.land({in.at("BUSY")[0], in.at("PHASE")[0]}), in.at("DONE")[0]});
            const P needsWrite = g.land({in.at("WRITES_RD")[0], g.inv(in.at("RD_RZ")[0])});
            return {{"WREQ", {g.land({ready, needsWrite})}}, {"READY", {ready}}, {"NEEDS_WRITE", {needsWrite}}};
        });
    arbIn.push_back({"SLOW_WREQ", slowWantsWrite.at("WREQ")});
    Widths arbOut = bitWidths({"LSU_GRANT", "SLOW_GRANT"});
    for (size_t bank = 0; bank < 2; ++bank) {
        const std::string s = "_" + num(bank);
        arbOut.push_back({"VALID" + s, 1});
        arbOut.push_back({"WARP" + s, nw});
        arbOut.push_back({"ROW" + s, rw});
        arbOut.push_back({"MASK" + s, W});
        for (size_t t = 0; t < W; ++t) arbOut.push_back({"DATA" + s + "_" + num(t), 32});
    }
    const auto arb = step(b, l, "WRITE_ARBITER", "GpuSpWriteArbiter", arbIn, arbOut,
        [W, rw, tensor](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            const auto& dpMask = in.at("DP_MASK");
            const P dpWrite = anyOf(g, dpMask);
            const auto &dpRd = in.at("DP_RD"), &lsuRd = in.at("LSU_RD"), &slowRd = in.at("SLOW_RD");
            const P lsuWants = in.at("LSU_WREQ")[0], slowWants = in.at("SLOW_WREQ")[0];
            V slowOne;
            for (size_t t = 0; t < W; ++t) slowOne.push_back(matches(g, in.at("SLOW_THREAD"), t));
            if (tensor) slowOne = choose(g, in.at("IS_TENSOR")[0], slowOne, in.at("SLOW_EXEC"));
            const auto& lsuOne = in.at("LSU_MASK");
            Signals out;
            P lsuGrant = g.bit(false), slowGrant = g.bit(false);
            for (size_t bank = 0; bank < 2; ++bank) {
                const std::string s = "_" + std::to_string(bank);
                auto inBank = [&](const V& r) { return bank ? r[0] : g.inv(r[0]); };
                const P dpHere = g.land({dpWrite, inBank(dpRd)});
                const P lsuHere = g.land({g.land({lsuWants, inBank(lsuRd)}), g.inv(dpHere)});
                const P slowHere = g.land({g.land({slowWants, inBank(slowRd)}), g.inv(g.lor({dpHere, lsuHere}))});
                lsuGrant = g.lor({lsuGrant, lsuHere});
                slowGrant = g.lor({slowGrant, slowHere});
                V warp = choose(g, lsuHere, in.at("SLOW_WARP"), in.at("LSU_WARP"));
                warp = choose(g, dpHere, warp, in.at("CUR"));
                V row = choose(g, lsuHere, slice(slowRd, 1, rw), slice(lsuRd, 1, rw));
                row = choose(g, dpHere, row, slice(dpRd, 1, rw));
                V mask = choose(g, lsuHere, slowOne, lsuOne);
                mask = choose(g, dpHere, mask, dpMask);
                out.push_back({"VALID" + s, {anyOf(g, {dpHere, lsuHere, slowHere})}});
                out.push_back({"WARP" + s, warp});
                out.push_back({"ROW" + s, row});
                out.push_back({"MASK" + s, mask});
                for (size_t t = 0; t < W; ++t) {
                    V slowData = in.at("SLOW_DATA");
                    if (tensor) slowData = choose(g, in.at("IS_TENSOR")[0], slowData, in.at("TENSOR_DATA_" + std::to_string(t)));
                    const auto unitData = choose(g, lsuHere, slowData, in.at("LSU_DATA_" + std::to_string(t)));
                    out.push_back({"DATA" + s + "_" + std::to_string(t), choose(g, dpHere, unitData, in.at("DP_DATA_" + std::to_string(t)))});
                }
            }
            out.push_back({"LSU_GRANT", {lsuGrant}});
            out.push_back({"SLOW_GRANT", {slowGrant}});
            return out;
        });

    // ---- WRITE_DECODE_t_b: each register word's write enable ----
    for (size_t t = 0; t < W; ++t)
        for (size_t bank = 0; bank < 2; ++bank) {
            const std::string s = "_" + num(bank);
            Widths weOut;
            for (size_t k = 0; k < N * rows; ++k) weOut.push_back({"WE_" + num(k), 1});
            const auto we = step(b, l, "WRITE_DECODE_" + num(t) + s, "GpuSpWriteDecode",
                {{"VALID", arb.at("VALID" + s)}, {"WARP", arb.at("WARP" + s)}, {"ROW", arb.at("ROW" + s)},
                 {"MASK", {arb.at("MASK" + s)[t]}}},
                weOut,
                [N, rows](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
                    constantsFirst(g);
                    const P here = g.land({in.at("VALID")[0], in.at("MASK")[0]});
                    V warpHit, rowHit;
                    for (size_t w = 0; w < N; ++w) warpHit.push_back(g.land({here, matches(g, in.at("WARP"), w)}));
                    for (size_t r = 0; r < rows; ++r) rowHit.push_back(matches(g, in.at("ROW"), r));
                    Signals out;
                    for (size_t w = 0; w < N; ++w)
                        for (size_t r = 0; r < rows; ++r) out.push_back({"WE_" + std::to_string(w * rows + r), {g.land({warpHit[w], rowHit[r]})}});
                    return out;
                },
                "port");
            for (size_t w = 0; w < N; ++w)
                for (size_t row = 0; row < rows; ++row) {
                    const auto& reg = warp[w].regs[t][2 * row + bank];
                    wireWord(l, we.at("WE_" + num(w * rows + row)), reg, "WE");
                    wireWord(l, arb.at("DATA" + s + "_" + num(t)), reg, "D");
                }
        }

    // ---- LSU_CONTROL and SLOW_CONTROL: thread by thread, then release the barrier ----
    auto unitControl = [&](const std::string& name, const std::string& type, const StateReg& busy, const StateReg& phase,
                           const StateReg& thread, const StateReg& unitWarp, const StateReg& unitExec, const Signals& extra,
                           const Widths& extraOut, std::function<Signals(Logic&, const StepValues&, P serving, P waiting, P& advance)> rule) {
        Signals in{{"BUSY", busy.q}, {"PHASE", phase.q}, {"THREAD", thread.q}, {"WARP", unitWarp.q}, {"EXEC", unitExec.q},
                   {"CUR", cur.q}, {"DP_EXEC", exec}};
        in.insert(in.end(), extra.begin(), extra.end());
        Widths out{{"BUSY_NEXT", 1}, {"PHASE_NEXT", 1}, {"THREAD_NEXT", 6}, {"WARP_NEXT", nw}, {"EXEC_NEXT", W}, {"FINISH", 1}};
        out.insert(out.end(), extraOut.begin(), extraOut.end());
        return step(b, l, name, type, in, out,
            [W, rule](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
                constantsFirst(g);
                const P busy = in.at("BUSY")[0], phase = in.at("PHASE")[0], take = in.at("TAKE")[0];
                const P serving = g.land({busy, g.inv(phase)});
                const P waiting = g.land({busy, phase});
                P advance = g.bit(false);
                Signals out = rule(g, in, serving, waiting, advance);
                // rule() returns PHASE_SET and PHASE_CLEAR first, then FINISH_NOW if it has one.
                const P phaseSet = out[0].second[0], phaseClear = out[1].second[0];
                out.erase(out.begin(), out.begin() + 2);
                P finishNow = nullptr;
                if (!out.empty() && out[0].first == "FINISH_NOW") {
                    finishNow = out[0].second[0];
                    out.erase(out.begin());
                }
                const auto& thread = in.at("THREAD");
                const P last = matches(g, thread, W - 1);
                P finish = g.land({advance, last});
                if (finishNow) finish = g.lor({finish, finishNow});
                const auto incremented = increment(g, thread);
                const auto zero6 = constantBits(g, 0, 6);
                V nextThread = choose(g, advance, thread, incremented);
                nextThread = choose(g, g.lor({finish, take}), nextThread, zero6);
                V nextPhase = choose(g, phaseSet, V{phase}, V{g.bit(true)});
                nextPhase = choose(g, g.lor({phaseClear, take}), nextPhase, V{g.bit(false)});
                V nextBusy = choose(g, finish, V{busy}, V{g.bit(false)});
                nextBusy = choose(g, take, nextBusy, V{g.bit(true)});
                const auto nextWarp = choose(g, take, in.at("WARP"), in.at("CUR"));
                const auto nextExec = choose(g, take, in.at("EXEC"), in.at("DP_EXEC"));
                Signals all{{"BUSY_NEXT", nextBusy}, {"PHASE_NEXT", nextPhase}, {"THREAD_NEXT", nextThread}, {"WARP_NEXT", nextWarp},
                            {"EXEC_NEXT", nextExec}, {"FINISH", {finish}}};
                all.insert(all.end(), out.begin(), out.end());
                return all;
            });
    };
    // ---- LSU_RESPONSE: the two response registers, and which write the grant serves ----
    const auto rsp = step(b, l, "LSU_RESPONSE", "GpuSpLsuResponse",
        {{"RB0_VALID", rb0Valid.q}, {"RB1_VALID", rb1Valid.q}, {"RSP_VALID", {rspValid}}, {"WRITES", {infoWrites}},
         {"GRANT", arb.at("LSU_GRANT")}, {"FROM_RESPONSE", lsuWrite.at("FROM_RESPONSE")}, {"RB1", rb1.q}, {"INCOMING", concat(rspTag, rspData)}},
        {{"CONSUME", 1}, {"LDC_GRANT", 1}, {"RB0_LOAD", 1}, {"RB0_VALID_NEXT", 1}, {"RB0_D", TAG_BITS + 32}, {"RB1_LOAD", 1},
         {"RB1_VALID_NEXT", 1}},
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            auto f = [&](const char* name) { return in.at(name)[0]; };
            const P rb0 = f("RB0_VALID"), rb1 = f("RB1_VALID");
            const P ready = g.inv(rb1);
            const P arrive = g.land({f("RSP_VALID"), ready});
            const P respGrant = g.land({f("GRANT"), f("FROM_RESPONSE")});
            const P consume = g.land({rb0, g.lor({g.inv(f("WRITES")), respGrant})});
            const P ldcGrant = g.land({f("GRANT"), g.inv(f("FROM_RESPONSE"))});
            const P fill = g.land({g.inv(rb0), arrive});
            const P rb0Load = g.lor({fill, consume});
            const P stays = g.land({rb0, g.inv(consume)});
            const P refilled = g.land({consume, g.lor({rb1, arrive})});
            const P rb0Next = anyOf(g, {stays, refilled, fill});
            const P rb1Load = g.land({arrive, stays});
            const P rb1Next = g.lor({g.land({rb1, g.inv(consume)}), rb1Load});
            const auto rb0D = choose(g, rb1, in.at("INCOMING"), in.at("RB1"));
            return {{"CONSUME", {consume}}, {"LDC_GRANT", {ldcGrant}}, {"RB0_LOAD", {rb0Load}}, {"RB0_VALID_NEXT", {rb0Next}},
                    {"RB0_D", rb0D}, {"RB1_LOAD", {rb1Load}}, {"RB1_VALID_NEXT", {rb1Next}}};
        });
    const P consume = rsp.at("CONSUME")[0];
    setEnable(l, rb0, rsp.at("RB0_LOAD")[0]);
    setD(l, rb0, rsp.at("RB0_D"));
    setEnable(l, rb1, rsp.at("RB1_LOAD")[0]);
    setD(l, rb1, concat(rspTag, rspData));
    setD(l, rb0Valid, rsp.at("RB0_VALID_NEXT"));
    setD(l, rb1Valid, rsp.at("RB1_VALID_NEXT"));

    // ---- TAGS: a tag is taken by a send and given back by its consumed response ----
    Widths tagsOut;
    for (size_t k = 0; k < T; ++k) tagsOut.push_back({"VALID_NEXT_" + num(k), 1});
    const auto tags = step(b, l, "TAGS", "GpuSpTags",
        {{"VALID", tagValidBits}, {"ALLOC", send.at("ALLOC")}, {"CONSUME", {consume}}, {"TAG", rb0Tag}}, tagsOut,
        [T](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            Signals out;
            for (size_t k = 0; k < T; ++k) {
                const P back = g.land({in.at("CONSUME")[0], matches(g, in.at("TAG"), k)});
                const P kept = g.land({in.at("VALID")[k], g.inv(back)});
                out.push_back({"VALID_NEXT_" + std::to_string(k), {g.lor({kept, in.at("ALLOC")[k]})}});
            }
            return out;
        });
    for (size_t k = 0; k < T; ++k) setD(l, tagValid[k], tags.at("VALID_NEXT_" + num(k)));

    // ---- LSU_CONTROL: the sender, thread by thread ----
    const auto lsuCtl = unitControl("LSU_CONTROL", "GpuSpLsu", lsuBusy, lsuPhase, lsuThread, lsuWarp, lsuExec,
        {{"TAKE", {C("TO_LSU")}}, {"SERVED_EXEC", lsuServed.at("EXEC")}, {"LDC", {LD("LDC")}}, {"SEND", {sending}},
         {"LDC_GRANT", rsp.at("LDC_GRANT")}, {"WRITES_RD", {LD("WRITES_RD")}}, {"RD_RZ", {LD("RD_RZ")}}, {"SHARED", {LD("SHARED_OP")}},
         {"LOAD", {LD("LOAD")}}, {"SH_STATE", shState.q}, {"SH_RSP_VALID", {shRspValid}}},
        {{"CAPTURE", 1}, {"SH_SEND", 1}, {"SH_STATE_NEXT", 2}},
        [](Logic& g, const StepValues& in, P serving, P waiting, P& advance) -> Signals {
            auto f = [&](const char* name) { return in.at(name)[0]; };
            const P threadExec = f("SERVED_EXEC");
            const P shared = f("SHARED");
            const P walking = g.land({serving, g.inv(shared)});
            const P skip = g.land({walking, g.inv(threadExec)});
            const P ldcHere = g.land({g.land({walking, threadExec}), f("LDC")});
            const P needsWrite = g.land({f("WRITES_RD"), g.inv(f("RD_RZ"))});
            const P capture = g.land({ldcHere, needsWrite});
            const P ldcDone = g.land({ldcHere, g.inv(needsWrite)});
            const P written = g.land({waiting, f("LDC_GRANT")});
            advance = anyOf(g, {skip, f("SEND"), ldcDone, written});
            // The shared path: send the warp's request, wait for the answer, write a load back.
            const auto& st = in.at("SH_STATE");
            const P shSend = g.land({g.land({serving, shared}), matches(g, st, 0)});
            const P waitingSh = matches(g, st, 1);
            const P answered = g.land({waitingSh, f("SH_RSP_VALID")});
            const P loadBack = g.land({f("LOAD"), needsWrite});
            const P toWrite = g.land({answered, loadBack});
            const P writingSh = matches(g, st, 2);
            const P shWritten = g.land({writingSh, f("LDC_GRANT")});
            const P shDone = g.lor({g.land({answered, g.inv(loadBack)}), shWritten});
            V next = st;
            const auto one = constantBits(g, 1, 2), two = constantBits(g, 2, 2), zero = constantBits(g, 0, 2);
            next = choose(g, shSend, next, one);
            next = choose(g, toWrite, next, two);
            next = choose(g, shDone, next, zero);
            return {{"PHASE_SET", {capture}}, {"PHASE_CLEAR", {written}}, {"FINISH_NOW", {shDone}}, {"CAPTURE", {capture}},
                    {"SH_SEND", {shSend}}, {"SH_STATE_NEXT", next}};
        });
    setD(l, shState, lsuCtl.at("SH_STATE_NEXT"));
    // The shared request register: the port's outputs come from it alone.
    V shqD{LD("STORE")};
    const auto& atomField = lsuDec.at("ATOM");
    shqD.insert(shqD.end(), atomField.begin(), atomField.end());
    shqD.insert(shqD.end(), lsuExec.q.begin(), lsuExec.q.end());
    for (size_t t = 0; t < W; ++t) {
        const auto& a = shAddr.at("ADDR_" + num(t));
        shqD.insert(shqD.end(), a.begin(), a.end());
        shqD.insert(shqD.end(), lsuC[t].q.begin(), lsuC[t].q.end());
    }
    setEnable(l, shq, lsuCtl.at("SH_SEND")[0]);
    setD(l, shq, shqD);
    const auto shqNext = step(b, l, "SH_REQUEST", "GpuSpSharedRequest",
        {{"SEND", lsuCtl.at("SH_SEND")}, {"VALID", shqValid.q}, {"READY", {shReqReady}}}, {{"VALID_NEXT", 1}},
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            const P stays = g.land({in.at("VALID")[0], g.inv(in.at("READY")[0])});
            return {{"VALID_NEXT", {g.lor({in.at("SEND")[0], stays})}}};
        });
    setD(l, shqValid, shqNext.at("VALID_NEXT"));

    // ---- LSU_SLOTS: each instruction's unanswered requests; its barrier is released at zero ----
    Signals slotIn{{"TAKE", {C("TO_LSU")}}, {"CUR", cur.q}, {"IR_BAR", slice(I, HI + 46, 3)}, {"LSU_SLOT", lsuSlot.q}, {"SEND", {sending}},
                   {"FINISH", lsuCtl.at("FINISH")}, {"CONSUME", {consume}}, {"CONSUME_SLOT", {infoSlot}}};
    Widths slotOut{{"SLOT_NEXT", 1}};
    for (size_t sl = 0; sl < SLOTS; ++sl) {
        const std::string n = "_" + num(sl);
        slotIn.push_back({"BUSY" + n, slotBusy[sl].q});
        slotIn.push_back({"SENDING" + n, slotSending[sl].q});
        slotIn.push_back({"COUNT" + n, slotCount[sl].q});
        slotIn.push_back({"WARP" + n, slotWarp[sl].q});
        slotIn.push_back({"BAR" + n, slotBar[sl].q});
        for (auto [o, w] : std::initializer_list<std::pair<const char*, size_t>>{
                 {"BUSY_NEXT", 1}, {"SENDING_NEXT", 1}, {"COUNT_NEXT", 6}, {"WARP_NEXT", nw}, {"BAR_NEXT", 3}, {"DONE", 1}})
            slotOut.push_back({std::string(o) + n, w});
    }
    const auto slots = step(b, l, "LSU_SLOTS", "GpuSpLsuSlots", slotIn, slotOut,
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            auto f = [&](const std::string& name) { return in.at(name)[0]; };
            const P freeSlot = f("BUSY_0"); // slot 0 when it is free, else slot 1
            const P lsuSlot = f("LSU_SLOT"), take = f("TAKE");
            Signals out;
            for (size_t sl = 0; sl < SLOTS; ++sl) {
                const std::string n = "_" + std::to_string(sl);
                const P mine = sl ? lsuSlot : g.inv(lsuSlot);
                const P chosen = sl ? freeSlot : g.inv(freeSlot);
                const P taking = g.land({take, chosen});
                const auto& count = in.at("COUNT" + n);
                const P busy = f("BUSY" + n), sendingNow = f("SENDING" + n);
                const P done = g.land({g.land({busy, g.inv(sendingNow)}), g.inv(anyOf(g, count))});
                const P up = g.land({f("SEND"), mine});
                const P consumedHere = sl ? f("CONSUME_SLOT") : g.inv(f("CONSUME_SLOT"));
                const P down = g.land({f("CONSUME"), consumedHere});
                V c = count;
                const auto c1 = increment(g, c);
                c = choose(g, up, c, c1);
                const auto c2 = decrementOrZero(g, c);
                c = choose(g, down, c, c2);
                const auto zero6 = constantBits(g, 0, 6);
                c = choose(g, taking, c, zero6);
                const P finishes = g.land({f("FINISH"), mine});
                V sendingNext = choose(g, finishes, V{sendingNow}, V{g.bit(false)});
                sendingNext = choose(g, taking, sendingNext, V{g.bit(true)});
                V busyNext = choose(g, done, V{busy}, V{g.bit(false)});
                busyNext = choose(g, taking, busyNext, V{g.bit(true)});
                const auto warpNext = choose(g, taking, in.at("WARP" + n), in.at("CUR"));
                const auto barNext = choose(g, taking, in.at("BAR" + n), in.at("IR_BAR"));
                out.push_back({"BUSY_NEXT" + n, busyNext});
                out.push_back({"SENDING_NEXT" + n, sendingNext});
                out.push_back({"COUNT_NEXT" + n, c});
                out.push_back({"WARP_NEXT" + n, warpNext});
                out.push_back({"BAR_NEXT" + n, barNext});
                out.push_back({"DONE" + n, {done}});
            }
            out.insert(out.begin(), std::make_pair(std::string("SLOT_NEXT"), choose(g, take, V{lsuSlot}, V{freeSlot})));
            return out;
        });
    setD(l, lsuSlot, slots.at("SLOT_NEXT"));
    for (size_t sl = 0; sl < SLOTS; ++sl) {
        const std::string n = "_" + num(sl);
        setD(l, slotBusy[sl], slots.at("BUSY_NEXT" + n));
        setD(l, slotSending[sl], slots.at("SENDING_NEXT" + n));
        setD(l, slotCount[sl], slots.at("COUNT_NEXT" + n));
        setD(l, slotWarp[sl], slots.at("WARP_NEXT" + n));
        setD(l, slotBar[sl], slots.at("BAR_NEXT" + n));
    }
    // An HMMA (stage 11) starts the tensor unit once, at thread 0, and
    // finishes with its one write of the whole warp.
    Signals slowCtlIn{{"TAKE", {C("TO_SLOW")}}, {"SERVED_EXEC", slowServed.at("EXEC")}, {"READY", slowWantsWrite.at("READY")},
                      {"NEEDS_WRITE", slowWantsWrite.at("NEEDS_WRITE")}, {"GRANT", arb.at("SLOW_GRANT")}};
    if (tensor) slowCtlIn.push_back({"IS_TENSOR", {isTensorOp}});
    const auto slowCtl = unitControl("SLOW_CONTROL", "GpuSpSlow", slowBusy, slowPhase, slowThread, slowWarp, slowExec, slowCtlIn,
        bitWidths({"START", "UNIT_TAKE"}),
        [tensor](Logic& g, const StepValues& in, P serving, P waiting, P& advance) -> Signals {
            auto f = [&](const char* name) { return in.at(name)[0]; };
            (void)waiting;
            P threadExec = f("SERVED_EXEC");
            const P isTensor = tensor ? f("IS_TENSOR") : g.bit(false);
            if (tensor) threadExec = g.lor({threadExec, isTensor});
            const P skip = g.land({serving, g.inv(threadExec)});
            const P start = g.land({serving, threadExec});
            const P unitTake = g.land({f("READY"), g.lor({f("GRANT"), g.inv(f("NEEDS_WRITE"))})});
            advance = g.lor({skip, unitTake});
            if (tensor)
                return {{"PHASE_SET", {start}}, {"PHASE_CLEAR", {unitTake}}, {"FINISH_NOW", {g.land({isTensor, unitTake})}}, {"START", {start}},
                        {"UNIT_TAKE", {unitTake}}};
            return {{"PHASE_SET", {start}}, {"PHASE_CLEAR", {unitTake}}, {"START", {start}}, {"UNIT_TAKE", {unitTake}}};
        });
    const auto startRoute = step(b, l, "SPECIAL_START", "GpuSpSpecialStart",
        {{"START", slowCtl.at("START")}, {"IS_SFU", special.at("IS_SFU")}, {"IS_TENSOR", special.at("IS_TENSOR")}},
        {{"SLOW", 1}, {"SFU", 1}, {"TENSOR", 1}},
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            const P start = in.at("START")[0], isSfu = in.at("IS_SFU")[0], isTensor = in.at("IS_TENSOR")[0];
            const P other = g.inv(g.lor({isSfu, isTensor}));
            return {{"SLOW", {g.land({start, other})}}, {"SFU", {g.land({start, isSfu})}}, {"TENSOR", {g.land({start, isTensor})}}};
        });
    wireWord(l, startRoute.at("SLOW"), slow, "START");
    wireWord(l, startRoute.at("SFU"), sfu, "START");
    wireWord(l, slowCtl.at("UNIT_TAKE"), slow, "TAKE");
    wireWord(l, slowCtl.at("UNIT_TAKE"), sfu, "TAKE");
    if (tensor) {
        wireWord(l, startRoute.at("TENSOR"), tensorUnit, "START");
        wireWord(l, slowCtl.at("UNIT_TAKE"), tensorUnit, "TAKE");
    }
    for (auto [r, name] : std::initializer_list<std::pair<const StateReg*, const char*>>{
             {&lsuBusy, "BUSY_NEXT"}, {&lsuPhase, "PHASE_NEXT"}, {&lsuThread, "THREAD_NEXT"}, {&lsuWarp, "WARP_NEXT"}, {&lsuExec, "EXEC_NEXT"}})
        setD(l, *r, lsuCtl.at(name));
    for (auto [r, name] : std::initializer_list<std::pair<const StateReg*, const char*>>{
             {&slowBusy, "BUSY_NEXT"}, {&slowPhase, "PHASE_NEXT"}, {&slowThread, "THREAD_NEXT"}, {&slowWarp, "WARP_NEXT"}, {&slowExec, "EXEC_NEXT"}})
        setD(l, *r, slowCtl.at(name));
    setEnable(l, lsuIr, C("TO_LSU"));
    setD(l, lsuIr, I);
    setEnable(l, lsuData, lsuCtl.at("CAPTURE")[0]);
    setD(l, lsuData, ldcValue);
    setEnable(l, slowIr, C("TO_SLOW"));
    setD(l, slowIr, I);
    for (size_t t = 0; t < W; ++t) {
        setEnable(l, lsuA[t], C("TO_LSU"));
        setD(l, lsuA[t], aVal[t]);
        setEnable(l, lsuC[t], C("TO_LSU"));
        setD(l, lsuC[t], cVal[t]);
        setEnable(l, slowA[t], C("TO_SLOW"));
        setD(l, slowA[t], aVal[t]);
        setEnable(l, slowB[t], C("TO_SLOW"));
        setD(l, slowB[t], bVal[t]);
        if (tensor) {
            setEnable(l, slowC[t], C("TO_SLOW"));
            setD(l, slowC[t], cVal[t]);
        }
    }

    // ---- GLOBAL: launch, the unit's state, faults, the datapath's next state ----
    const auto global = step(b, l, "GLOBAL", "GpuSpGlobal",
        {{"G_IDLE", {S("G_IDLE")}}, {"G_LAUNCH", {S("G_LAUNCH")}}, {"G_RUN", {S("G_RUN")}}, {"G_FAULT", {S("G_FAULT")}},
         {"GSTATE", gstate.q}, {"LAUNCH", {launchPin}}, {"INDEX", launchIdx.q}, {"TID", launchTid.q}, {"END", launchEnd.q},
         {"BX", constWords[0]}, {"BY", constWords[1]}, {"BZ", constWords[2]}, {"ALL_DONE", {K("ALL_DONE")}}, {"SP_INDEX", spIndex},
         {"SP_SHIFT", spShift},
         {"CTL_FAULT", {C("FAULT")}}, {"MEM_FAULT", mem.at("FAULT")}, {"LDC_FAULT", mem.at("LDC_FAULT")}, {"SH_FAULT", {shFault}},
         {"CAUSE", cause.q},
         {"CAUSE_NOW", ctl.at("CAUSE_NOW")}, {"D_NEXT", ctl.at("DSTATE_NEXT")}, {"ISSUE", {K("ISSUE")}},
         {"PICK", sched.at("PICK")}, {"PICK_POP", {K("PICK_POP")}}, {"PICK_YIELD", {picked[HI + 45]}}, {"CUR", cur.q},
         {"LAST", lastWarp.q}, {"LAST_YIELD", lastYield.q}, {"FETCH", {K("FETCH")}}, {"FETCH_WARP", sched.at("FETCH_WARP")},
         {"FETCH_PTR", fetchPtr.q}},
        {{"GSTATE_NEXT", 3}, {"INDEX_NEXT", 11}, {"TID_NEXT", TID_BITS}, {"END_NEXT", 1}, {"LAUNCH_WRITE", 1}, {"LAUNCH_DONE", 1}, {"LOCAL_INDEX", 11},
         {"CAUSE_NEXT", 10}, {"DSTATE_NEXT", 2}, {"CUR_NEXT", nw}, {"LAST_NEXT", nw}, {"YIELD_NEXT", 1},
         {"FETCH_PTR_NEXT", nw}},
        [N, W, tw](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            auto f = [&](const char* name) { return in.at(name)[0]; };
            const P idle = f("G_IDLE"), launching = f("G_LAUNCH"), run = f("G_RUN"), inFault = f("G_FAULT");
            const auto& spi = in.at("SP_INDEX");
            const auto& sps = in.at("SP_SHIFT");
            const auto& index = in.at("INDEX");
            const auto& tid = in.at("TID");
            const P end = f("END");
            // Launch: one thread per cycle, tid.x fastest.
            const P begin = g.land({idle, f("LAUNCH")});
            // The block's threads are walked in order; thread i is lane i mod W of the block's warp
            // g = i / W, which runs on sub-partition g mod P as its warp g / P (P = 2^SP_SHIFT).
            const P full0 = matches(g, index, N * W), full1 = matches(g, index, 2 * N * W), full2 = matches(g, index, 4 * N * W);
            V fullV = choose(g, sps[0], V{full0}, V{full1});
            fullV = choose(g, sps[1], fullV, V{full2});
            const P full = fullV[0];
            const P walking = g.land({launching, g.land({g.inv(end), g.inv(full)})});
            const P mine1 = same(g, slice(index, tw, 1), slice(spi, 0, 1));
            const P mine2 = same(g, slice(index, tw, 2), spi);
            V mineV = choose(g, sps[0], V{g.bit(true)}, V{mine1});
            mineV = choose(g, sps[1], mineV, V{mine2});
            const P write = g.land({walking, mineV[0]});
            auto local = [&](size_t shift) {
                const auto lane = slice(index, 0, tw);
                const auto warp = slice(index, tw + shift, 11 - tw - shift);
                return widen(g, concat(lane, warp), 11);
            };
            const auto local0 = local(0), local1 = local(1), local2 = local(2);
            V localIndex = choose(g, sps[0], local0, local1);
            localIndex = choose(g, sps[1], localIndex, local2);
            const auto x = slice(tid, 0, TID_X_BITS), y = slice(tid, TID_X_BITS, TID_Y_BITS);
            const auto z = slice(tid, TID_X_BITS + TID_Y_BITS, TID_Z_BITS);
            auto wraps = [&](const V& v, const V& bound) {
                const auto wide = widen(g, v, 32);
                return same(g, wide, bound);
            };
            const auto x1 = increment(g, x), y1 = increment(g, y), z1 = increment(g, z);
            const P xWrap = wraps(x1, in.at("BX"));
            const P yWrap = wraps(y1, in.at("BY"));
            const P zWrap = wraps(z1, in.at("BZ"));
            const auto zeroX = constantBits(g, 0, TID_X_BITS);
            const auto zeroY = constantBits(g, 0, TID_Y_BITS);
            const auto nx = choose(g, xWrap, x1, zeroX);
            const auto yAfter = choose(g, yWrap, y1, zeroY);
            const auto ny = choose(g, xWrap, y, yAfter);
            const P xyWrap = g.land({xWrap, yWrap});
            const auto nz = choose(g, xyWrap, z, z1);
            const P endNow = g.land({xyWrap, zWrap});
            const auto advanced = concat(concat(nx, ny), nz);
            const auto zeroTid = constantBits(g, 0, TID_BITS);
            V nextTid = choose(g, walking, tid, advanced);
            nextTid = choose(g, begin, nextTid, zeroTid);
            const auto indexUp = increment(g, index);
            const auto zeroIndex = constantBits(g, 0, 11);
            V nextIndex = choose(g, walking, index, indexUp);
            nextIndex = choose(g, begin, nextIndex, zeroIndex);
            V nextEnd = choose(g, walking, V{end}, V{endNow});
            nextEnd = choose(g, begin, nextEnd, V{g.bit(false)});
            const P tooBig = g.land({g.land({launching, full}), g.inv(end)});
            const P launchDone = g.land({g.land({launching, g.lor({end, full})}), g.inv(tooBig)});
            // Faults.
            const P runFault = g.land({run, anyOf(g, {f("CTL_FAULT"), f("MEM_FAULT"), f("LDC_FAULT"), f("SH_FAULT")})});
            const P anyFault = g.lor({runFault, tooBig});
            const auto& now6 = in.at("CAUSE_NOW");
            V causeNow = now6;
            for (P p : {f("MEM_FAULT"), f("LDC_FAULT"), tooBig, f("SH_FAULT")}) causeNow.push_back(p);
            const P newFault = g.land({anyFault, g.inv(inFault)});
            const auto nextCause = choose(g, newFault, in.at("CAUSE"), causeNow);
            V nextG = in.at("GSTATE");
            auto setG = [&](P when, uint64_t s) {
                const auto value = constantBits(g, s, 3);
                nextG = choose(g, when, nextG, value);
            };
            setG(begin, G_LAUNCH);
            setG(launchDone, G_RUN);
            setG(g.land({run, f("ALL_DONE")}), G_DONE);
            setG(anyFault, G_FAULT);
            // The datapath: an issue starts collecting or reconverging.
            const P issue = f("ISSUE"), pickPop = f("PICK_POP");
            const auto dPop = constantBits(g, D_POP, 2);
            const auto dCollect = constantBits(g, D_COLLECT, 2);
            const auto started = choose(g, pickPop, dCollect, dPop);
            const auto nextD = choose(g, issue, in.at("D_NEXT"), started);
            const auto nextCur = choose(g, issue, in.at("CUR"), in.at("PICK"));
            const auto nextLast = choose(g, issue, in.at("LAST"), in.at("PICK"));
            const P keptYield = g.land({f("PICK_YIELD"), g.inv(pickPop)});
            const auto nextYield = choose(g, issue, in.at("LAST_YIELD"), V{keptYield});
            const auto fetchNext = increment(g, in.at("FETCH_WARP"));
            const auto nextPtr = choose(g, f("FETCH"), in.at("FETCH_PTR"), fetchNext);
            return {{"GSTATE_NEXT", nextG}, {"INDEX_NEXT", nextIndex}, {"TID_NEXT", nextTid}, {"END_NEXT", nextEnd},
                    {"LAUNCH_WRITE", {write}}, {"LAUNCH_DONE", {launchDone}}, {"LOCAL_INDEX", localIndex}, {"CAUSE_NEXT", nextCause},
                    {"DSTATE_NEXT", nextD}, {"CUR_NEXT", nextCur}, {"LAST_NEXT", nextLast}, {"YIELD_NEXT", nextYield},
                    {"FETCH_PTR_NEXT", nextPtr}};
        });
    auto G = [&](const char* name) { return global.at(name)[0]; };
    for (auto [r, name] : std::initializer_list<std::pair<const StateReg*, const char*>>{
             {&gstate, "GSTATE_NEXT"}, {&launchIdx, "INDEX_NEXT"}, {&launchTid, "TID_NEXT"}, {&launchEnd, "END_NEXT"},
             {&cause, "CAUSE_NEXT"}, {&dstate, "DSTATE_NEXT"}, {&cur, "CUR_NEXT"}, {&lastWarp, "LAST_NEXT"},
             {&lastYield, "YIELD_NEXT"}, {&fetchPtr, "FETCH_PTR_NEXT"}})
        setD(l, *r, global.at(name));
    setD(l, sub, ctl.at("STEP_NEXT"));
    // The cycle counter, a step of its own: it changes every cycle.
    setD(l, clock, step(b, l, "CLOCK_COUNT", "GpuSpClockCount", {{"CLOCK", clock.q}}, {{"NEXT", 32}},
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            return {{"NEXT", increment(g, in.at("CLOCK"))}};
        }).at("NEXT"));

    // ---- LAUNCH_DECODE: the thread written this cycle ----
    Widths hitOut;
    for (size_t k = 0; k < N * W; ++k) hitOut.push_back({"HIT_" + num(k), 1});
    const auto hits = step(b, l, "LAUNCH_DECODE", "GpuSpLaunchDecode", {{"WRITE", {G("LAUNCH_WRITE")}}, {"INDEX", global.at("LOCAL_INDEX")}}, hitOut,
        [N, W](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            Signals out;
            for (size_t k = 0; k < N * W; ++k) out.push_back({"HIT_" + std::to_string(k), {g.land({in.at("WRITE")[0], matches(g, in.at("INDEX"), k)})}});
            return out;
        });
    for (size_t w = 0; w < N; ++w)
        for (size_t t = 0; t < W; ++t) {
            setEnable(l, warp[w].tid[t], hits.at("HIT_" + num(w * W + t))[0]);
            setD(l, warp[w].tid[t], launchTid.q);
        }

    // ---- WARP_UPDATE_w: each warp's state, buffer flag, stall count and barrier counters ----
    for (size_t w = 0; w < N; ++w) {
        auto& x = warp[w];
        V hitsHere;
        for (size_t t = 0; t < W; ++t) hitsHere.push_back(hits.at("HIT_" + num(w * W + t))[0]);
        const auto upd = step(b, l, "WARP_UPDATE_" + num(w), "GpuSpWarpUpdate",
            {{"ME", constantBits(l, w, nw)}, {"CUR_IS", {st.at("CUR_IS")[w]}}, {"UPDATE", {C("UPDATE")}},
             {"WSTATE_IN", ctl.at("WSTATE_NEXT")}, {"PC_IN", ctl.at("PC_NEXT")}, {"ACTIVE_IN", ctl.at("ACTIVE_NEXT")},
             {"EXITED_IN", ctl.at("EXITED_NEXT")}, {"ISSUE_HERE", {sched.at("ISSUE_HERE")[w]}}, {"PICK_POP", {K("PICK_POP")}},
             {"FETCH_HERE", {sched.at("FETCH_HERE")[w]}}, {"STALL", slice(x.ibuf.q, HI + 41, 4)}, {"WSTATE", x.wstate.q},
             {"PC", x.pc.q}, {"ACTIVE", x.active.q}, {"EXITED", x.exited.q}, {"VALID", x.valid.q}, {"WAIT", x.wait.q},
             {"IBUF_VALID", x.ibv.q}, {"SB", x.sb.q}, {"BAR_RELEASE", {K("BAR_RELEASE")}}, {"LAUNCH_HITS", hitsHere},
             {"LAUNCH_DONE", {G("LAUNCH_DONE")}}, {"TO_LSU", {C("TO_LSU")}}, {"TO_SLOW", {C("TO_SLOW")}},
             {"INC_BAR", slice(I, HI + 46, 3)}, {"SLOT0_DONE", slots.at("DONE_0")}, {"SLOT0_WARP", slotWarp[0].q},
             {"SLOT0_BAR", slotBar[0].q}, {"SLOT1_DONE", slots.at("DONE_1")}, {"SLOT1_WARP", slotWarp[1].q}, {"SLOT1_BAR", slotBar[1].q},
             {"SLOW_FINISH", slowCtl.at("FINISH")}, {"SLOW_WARP", slowWarp.q},
             {"SLOW_BAR", slice(slowIr.q, HI + 46, 3)}},
            {{"WSTATE_NEXT", 3}, {"PC_NEXT", 32}, {"ACTIVE_NEXT", W}, {"EXITED_NEXT", W}, {"VALID_NEXT", W}, {"WAIT_NEXT", 4},
             {"IBUF_VALID_NEXT", 1}, {"SB_NEXT", 3 * BARRIERS}},
            [W](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
                constantsFirst(g);
                auto f = [&](const char* name) { return in.at(name)[0]; };
                const P mine = f("CUR_IS");
                const P upd = g.land({mine, f("UPDATE")});
                const P launched = g.land({f("LAUNCH_DONE"), anyOf(g, in.at("VALID"))});
                const P atBar = matches(g, in.at("WSTATE"), W_BAR);
                const auto wRun = constantBits(g, W_RUN, 3);
                V ws = choose(g, upd, in.at("WSTATE"), in.at("WSTATE_IN"));
                ws = choose(g, g.land({atBar, f("BAR_RELEASE")}), ws, wRun);
                ws = choose(g, launched, ws, wRun);
                const auto zeroPc = constantBits(g, 0, 32);
                V pc = choose(g, upd, in.at("PC"), in.at("PC_IN"));
                pc = choose(g, f("LAUNCH_DONE"), pc, zeroPc);
                V active = choose(g, upd, in.at("ACTIVE"), in.at("ACTIVE_IN"));
                active = choose(g, f("LAUNCH_DONE"), active, in.at("VALID"));
                const auto exited = choose(g, upd, in.at("EXITED"), in.at("EXITED_IN"));
                const auto valid = orWords(g, in.at("VALID"), in.at("LAUNCH_HITS"));
                const P issued = g.land({f("ISSUE_HERE"), g.inv(f("PICK_POP"))});
                const auto waitDown = decrementOrZero(g, in.at("WAIT"));
                const auto wait = choose(g, issued, waitDown, in.at("STALL"));
                V ibv = choose(g, f("FETCH_HERE"), V{f("IBUF_VALID")}, V{g.bit(true)});
                ibv = choose(g, issued, ibv, V{g.bit(false)});
                // Barrier counters: +1 when this warp's instruction goes to a unit, −1 when the unit finishes it.
                const P inc = g.land({mine, g.lor({f("TO_LSU"), f("TO_SLOW")})});
                const P slot0Mine = g.land({f("SLOT0_DONE"), same(g, in.at("SLOT0_WARP"), in.at("ME"))});
                const P slot1Mine = g.land({f("SLOT1_DONE"), same(g, in.at("SLOT1_WARP"), in.at("ME"))});
                const P slowMine = g.land({f("SLOW_FINISH"), same(g, in.at("SLOW_WARP"), in.at("ME"))});
                V sb;
                for (size_t k = 0; k < BARRIERS; ++k) {
                    V c = slice(in.at("SB"), 3 * k, 3);
                    const P up = g.land({inc, matches(g, in.at("INC_BAR"), k)});
                    const P down0 = g.land({slot0Mine, matches(g, in.at("SLOT0_BAR"), k)});
                    const P down1 = g.land({slot1Mine, matches(g, in.at("SLOT1_BAR"), k)});
                    const P downS = g.land({slowMine, matches(g, in.at("SLOW_BAR"), k)});
                    const auto c1 = increment(g, c);
                    c = choose(g, up, c, c1);
                    const auto c2 = decrementOrZero(g, c);
                    c = choose(g, down0, c, c2);
                    const auto c3 = decrementOrZero(g, c);
                    c = choose(g, down1, c, c3);
                    const auto c4 = decrementOrZero(g, c);
                    c = choose(g, downS, c, c4);
                    sb.insert(sb.end(), c.begin(), c.end());
                }
                (void)W;
                return {{"WSTATE_NEXT", ws}, {"PC_NEXT", pc}, {"ACTIVE_NEXT", active}, {"EXITED_NEXT", exited}, {"VALID_NEXT", valid},
                        {"WAIT_NEXT", wait}, {"IBUF_VALID_NEXT", ibv}, {"SB_NEXT", sb}};
            },
            "warp");
        setD(l, x.wstate, upd.at("WSTATE_NEXT"));
        setD(l, x.pc, upd.at("PC_NEXT"));
        setD(l, x.active, upd.at("ACTIVE_NEXT"));
        setD(l, x.exited, upd.at("EXITED_NEXT"));
        setD(l, x.valid, upd.at("VALID_NEXT"));
        setD(l, x.wait, upd.at("WAIT_NEXT"));
        setD(l, x.ibv, upd.at("IBUF_VALID_NEXT"));
        setD(l, x.sb, upd.at("SB_NEXT"));
    }

    // ---- outputs ----
    driveWord(l, fetchAddr, *this, "INST_ADDR");
    driveWord(l, {K("FETCH")}, *this, "FETCH");
    // The data port's outputs: registers only (the register rule).
    driveWord(l, rqValid.q, *this, "REQ_VALID");
    driveWord(l, slice(rq.q, 0, 32), *this, "REQ_ADDR");
    driveWord(l, slice(rq.q, 32, 32), *this, "REQ_DATA");
    driveWord(l, slice(rq.q, 64, TAG_BITS), *this, "REQ_TAG");
    driveWord(l, slice(rq.q, 68, 1), *this, "REQ_WRITE");
    driveWord(l, slice(rq.q, 69, 3), *this, "REQ_SIZE");
    driveWord(l, slice(rq.q, 72, 2), *this, "REQ_SPACE");
    driveWord(l, slice(rq.q, 74, 10), *this, "REQ_THREAD");
    driveWord(l, slice(rq.q, 84, 6), *this, "REQ_ATOM");
    // RSP_READY: the second response register is empty (one inverter of a register).
    const P rspReady = l.inv(rb1Valid.q[0]);
    driveWord(l, {rspReady}, *this, "RSP_READY");
    driveWord(l, shqValid.q, *this, "SH_REQ_VALID");
    driveWord(l, slice(shq.q, 0, 1), *this, "SH_REQ_WRITE");
    driveWord(l, slice(shq.q, 1, 6), *this, "SH_REQ_ATOM");
    driveWord(l, slice(shq.q, 7, W), *this, "SH_REQ_MASK");
    for (size_t t = 0; t < W; ++t) {
        driveWord(l, slice(shq.q, 7 + W + 48 * t, 16), *this, "SH_REQ_ADDR_" + num(t));
        driveWord(l, slice(shq.q, 7 + W + 48 * t + 16, 32), *this, "SH_REQ_DATA_" + num(t));
    }
    driveWord(l, ctl.at("COMPLETE"), *this, "DISPATCH");
    driveWord(l, numbers.at("DISPATCH_WARP"), *this, "DISPATCH_WARP");
    driveWord(l, sched.at("BAR_QUIET"), *this, "BAR_QUIET");
    driveWord(l, sched.at("BAR_ANY"), *this, "BAR_ANY");
    driveWord(l, cw.at("PC"), *this, "DISPATCH_PC");
    driveWord(l, exec, *this, "DISPATCH_EXEC");
    driveWord(l, {S("G_DONE")}, *this, "DONE");
    driveWord(l, {S("G_FAULT")}, *this, "ERROR");
    driveWord(l, cause.q, *this, "FAULT_CAUSE");
    l.finish();
}

uint64_t GpuSubPartition::read(const std::string& name) const {
    const auto it = state_.find(name);
    if (it == state_.end()) throw std::logic_error("GpuSubPartition is not built (" + name + ")");
    uint64_t value = 0;
    size_t first = 0;
    for (const auto& [weak, bits] : it->second.parts) {
        const auto part = weak.lock();
        if (!part) throw std::logic_error("GpuSubPartition: a state register is gone");
        const uint64_t word = part->getOutputPinDynamic("Q")->getValueAsUInt64();
        value |= (word & ((uint64_t(1) << bits) - 1)) << first;
        first += bits;
    }
    return value;
}

WarpState GpuSubPartition::snapshotWarpState(size_t w) const {
    if (w >= warps_) throw std::out_of_range("GpuSubPartition: no such warp");
    const std::string s = "_" + std::to_string(w);
    WarpState x;
    x.pc = uint32_t(read("PC" + s));
    x.active = read("ACTIVE" + s);
    x.exited = read("EXITED" + s);
    x.stallLeft = unsigned(read("WAIT" + s));
    const uint64_t ws = read("WSTATE" + s);
    const uint64_t g = read("GSTATE");
    x.done = ws == W_DONE;
    x.atBarrier = ws == W_BAR;
    x.fault = g == G_FAULT;
    x.faultCause = uint8_t(read("FAULT_CAUSE"));
    const uint64_t sb = read("SB" + s);
    for (size_t k = 0; k < BARRIERS; ++k) x.barriers.push_back(unsigned(sb >> (3 * k) & 7));
    const uint64_t depth = std::min<uint64_t>(read("SP" + s), STACK_DEPTH);
    for (uint64_t i = 0; i < depth; ++i) {
        const std::string k = s + "_" + std::to_string(i);
        x.stack.push_back({WarpStackKind(read("STACK_KIND" + k)), uint32_t(read("STACK_PC" + k)), read("STACK_MASK" + k)});
    }
    for (size_t t = 0; t < threads_; ++t) {
        x.predicates.push_back(uint8_t(read("PRED" + s + "_" + std::to_string(t))));
        std::vector<uint32_t> words;
        for (size_t r = 0; r < registers_; ++r) words.push_back(uint32_t(read("R" + s + "_" + std::to_string(t) + "_" + std::to_string(r))));
        x.registers.push_back(std::move(words));
    }
    return x;
}

} // namespace circuit::gpu_hw

namespace circuit::families {
namespace {
template <size_t N, size_t W, size_t L, size_t R, size_t T> const ComponentFamily& subPartitionFamily() {
    static const std::string id = "gpu.sub-partition.n" + std::to_string(N) + ".w" + std::to_string(W) + ".l" + std::to_string(L) + ".r" +
                                  std::to_string(R) + ".t" + std::to_string(T);
    static const std::string type = "GpuSubPartition<" + std::to_string(N) + "," + std::to_string(W) + "," + std::to_string(L) + "," +
                                    std::to_string(R) + "," + std::to_string(T) + ">";
    static const ComponentFamily family{id, type, [](IOComponent* p) { circuit::gpu_hw::subPartitionPins(p, N, W); },
        [](const std::string& n, const std::shared_ptr<BuildContext>& c) {
            return Component::createWithContext<circuit::gpu_hw::GpuSubPartition>(c, n, N, W, L, R, T);
        },
        nullptr};
    return family;
}
} // namespace
const ComponentFamily& gpuSubPartition(size_t warps, size_t threads, size_t lanes, size_t registers, size_t tags) {
    if (warps == 4 && threads == 4 && lanes == 2 && registers == 16 && tags == 4) return subPartitionFamily<4, 4, 2, 16, 4>();
    // Stage 11's tensor unit: 32-thread warps.
    if (warps == 2 && threads == 32 && lanes == 16 && registers == 32 && tags == 4) return subPartitionFamily<2, 32, 16, 32, 4>();
    if (warps == 8 && threads == 8 && lanes == 4 && registers == 32) {
        if (tags == 1) return subPartitionFamily<8, 8, 4, 32, 1>();
        if (tags == 4) return subPartitionFamily<8, 8, 4, 32, 4>();
        if (tags == 16) return subPartitionFamily<8, 8, 4, 32, 16>();
    }
    throw std::invalid_argument("GpuSubPartition: instances are (4, 4, 2, 16) and (2, 32, 16, 32) with 4 tags, and (8, 8, 4, 32) with 1, 4 or 16");
}
} // namespace circuit::families
