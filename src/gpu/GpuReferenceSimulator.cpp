#include "gpu/GpuReferenceSimulator.hpp"

#include "fp/FloatReference.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <sstream>

namespace circuit::gpu {

uint32_t GlobalMemory::allocate(uint32_t bytes, uint32_t alignment) {
    if (alignment == 0 || (alignment & (alignment - 1))) throw SimulationError("allocate: alignment must be a power of two");
    const uint64_t start = (uint64_t(next_) + alignment - 1) & ~uint64_t(alignment - 1);
    if (start + bytes > bytes_.size()) throw SimulationError("allocate: GPU memory full");
    next_ = uint32_t(start + bytes);
    return uint32_t(start);
}

void GlobalMemory::write(uint32_t address, const void *data, size_t size) {
    if (uint64_t(address) + size > bytes_.size()) throw SimulationError("write outside GPU memory");
    std::memcpy(bytes_.data() + address, data, size);
}

void GlobalMemory::read(uint32_t address, void *data, size_t size) const {
    if (uint64_t(address) + size > bytes_.size()) throw SimulationError("read outside GPU memory");
    std::memcpy(data, bytes_.data() + address, size);
}

namespace {

namespace fp = circuit::fp;

constexpr int8_t NONE = -1;

uint64_t laneBit(unsigned lane) { return uint64_t(1) << lane; }

struct Thread {
    std::array<uint32_t, 255> r{};
    uint8_t p = 0; // P0-P6
    std::vector<uint8_t> local;
    uint32_t tid[3] = {0, 0, 0};
};

struct StackEntry {
    enum Kind : uint8_t { Sync, Div, Brk } kind;
    uint32_t pc;
    uint64_t mask;
};

struct Warp {
    unsigned index = 0;
    std::vector<Thread *> lanes; // nullptr: no thread in this lane
    uint32_t pc = 0;
    uint64_t active = 0, exited = 0, valid = 0;
    std::vector<StackEntry> stack;
    bool done = false, atBarrier = false;
    // Timing and the dependency check (one record per warp: all lanes issue together).
    uint64_t nextIssue = 0, lastIssue = 0;
    std::array<uint64_t, 256> regReady{};
    std::array<int8_t, 256> regPending; // barrier of an outstanding variable-latency write
    std::array<uint32_t, 256> regWriterPc{};
    std::array<int8_t, 256> regReadBarrier; // barrier protecting an outstanding read
    std::array<uint64_t, 8> predReady{};
    std::array<int8_t, 8> predPending;
    std::array<uint64_t, NUM_DEPENDENCY_BARRIERS> barrierRelease{};
    // Volta-style binary: a program counter and a state per lane, and the
    // convergence barriers B0-B15 (the lanes each one waits for).
    enum LaneState : uint8_t { Ready, Exited, AtBsync, AtWarpsync, AtBar };
    std::vector<uint32_t> lanePc;
    std::vector<uint8_t> laneState, laneBarrier;
    std::vector<uint64_t> laneSyncMask;
    std::array<uint64_t, NUM_CONVERGENCE_BARRIERS> convergence{};
    Warp() {
        regPending.fill(NONE);
        regReadBarrier.fill(NONE);
        predPending.fill(NONE);
    }
};

fp::Rounding rounding(uint32_t code) {
    switch (code & 3) {
    case 0: return fp::Rounding::NearestEven;
    case 1: return fp::Rounding::Down;
    case 2: return fp::Rounding::Up;
    default: return fp::Rounding::TowardZero;
    }
}

uint32_t flushSubnormal(uint32_t bits) { return fp::isSubnormal(fp::FP32, bits) ? (bits & 0x80000000u) : bits; }
uint32_t canonical(uint32_t bits) { return fp::isNaN(fp::FP32, bits) ? CANONICAL_NAN : bits; }
float asFloat(uint32_t b) { return std::bit_cast<float>(b); }
uint32_t asBits(float f) { return std::bit_cast<uint32_t>(f); }
uint32_t roundDouble(double d) { return canonical(asBits(float(d))); }

unsigned sizeBytes(uint32_t code) {
    static const unsigned b[] = {1, 1, 2, 2, 4, 8, 16};
    return b[code];
}

struct Runner {
    const Program &program;
    const KernelLaunch &launch;
    GlobalMemory &memory;
    const ReferenceOptions &opt;
    RunStats stats;
    std::vector<uint8_t> constBank0;
    uint32_t blockId[3] = {0, 0, 0};
    std::vector<uint8_t> shared;

    Runner(const Program &p, const KernelLaunch &l, GlobalMemory &m, const ReferenceOptions &o)
        : program(p), launch(l), memory(m), opt(o), constBank0(CONST_BANK_BYTES, 0) {
        auto put = [&](uint32_t at, uint32_t v) { std::memcpy(constBank0.data() + at, &v, 4); };
        put(CONST_BLOCK_DIM, l.block.x);
        put(CONST_BLOCK_DIM + 4, l.block.y);
        put(CONST_BLOCK_DIM + 8, l.block.z);
        put(CONST_GRID_DIM, l.grid.x);
        put(CONST_GRID_DIM + 4, l.grid.y);
        put(CONST_GRID_DIM + 8, l.grid.z);
        put(CONST_STACK_POINTER, l.localBytesPerThread);
        if (CONST_PARAMS + l.params.size() > CONST_BANK_BYTES) throw SimulationError("kernel parameters do not fit constant bank 0");
        std::memcpy(constBank0.data() + CONST_PARAMS, l.params.data(), l.params.size());
    }

    // ---- errors ----
    std::string where(const Warp &w) const {
        std::ostringstream s;
        s << "block (" << blockId[0] << "," << blockId[1] << "," << blockId[2] << ") warp " << w.index << " at 0x" << std::hex
          << w.pc;
        const size_t i = w.pc / INSTRUCTION_BYTES;
        if (w.pc % INSTRUCTION_BYTES == 0 && i < program.instructions.size())
            s << " (" << disassemble(program.instructions[i], w.pc, {}) << ")";
        return s.str();
    }
    [[noreturn]] void fail(const Warp &w, const std::string &what) const { throw SimulationError(where(w) + ": " + what); }

    // ---- operand access ----
    uint32_t constant(const Warp &w, uint32_t bank, uint64_t offset, unsigned bytes = 4) const {
        if (bank != 0) fail(w, "constant bank " + std::to_string(bank) + " is empty (only bank 0 is filled)");
        if (offset % bytes || offset + bytes > CONST_BANK_BYTES) fail(w, "constant address out of range or misaligned");
        uint32_t v = 0;
        std::memcpy(&v, constBank0.data() + offset, std::min(bytes, 4u));
        return v;
    }
    uint32_t reg(const Thread &t, uint8_t r) const { return r == RZ ? 0 : t.r[r]; }
    void setReg(Thread &t, uint8_t r, uint32_t v) const {
        if (r != RZ) t.r[r] = v;
    }
    bool pred(const Thread &t, uint8_t p, bool negated) const {
        const bool v = p == PT ? true : (t.p >> p & 1);
        return v != negated;
    }
    void setPred(Thread &t, uint8_t p, bool v) const {
        if (p != PT) t.p = uint8_t(v ? (t.p | 1u << p) : (t.p & ~(1u << p)));
    }
    uint32_t operandB(const Warp &w, const Thread &t, const Instruction &in) const {
        switch (in.bForm) {
        case BForm::Register: return reg(t, uint8_t(in.b));
        case BForm::Immediate: return in.b;
        case BForm::Constant: return constant(w, in.b >> 16, in.b & 0xFFFF);
        case BForm::None: return 0;
        }
        return 0;
    }

    // ---- memory spaces ----
    enum class Space { Global, Shared, Local };
    uint8_t *byteAt(const Warp &w, Thread &t, Space space, uint64_t address, unsigned bytes) {
        if (address % bytes) fail(w, "misaligned " + std::to_string(bytes) + "-byte access at 0x" + hexText(address));
        switch (space) {
        case Space::Global:
            if (address + bytes > memory.size()) fail(w, "global access outside GPU memory at 0x" + hexText(address));
            return memory.bytes().data() + address;
        case Space::Shared:
            if (address + bytes > shared.size()) fail(w, "shared access outside the block's shared memory at 0x" + hexText(address));
            return shared.data() + address;
        case Space::Local:
            if (address + bytes > t.local.size()) fail(w, "local access outside the thread's local memory at 0x" + hexText(address));
            return t.local.data() + address;
        }
        return nullptr;
    }
    static std::string hexText(uint64_t v) {
        std::ostringstream s;
        s << std::hex << v;
        return s.str();
    }
    Space generic(uint32_t &address) const {
        if (address >= SHARED_WINDOW && address - SHARED_WINDOW < WINDOW_BYTES) {
            address -= SHARED_WINDOW;
            return Space::Shared;
        }
        if (address >= LOCAL_WINDOW && address - LOCAL_WINDOW < WINDOW_BYTES) {
            address -= LOCAL_WINDOW;
            return Space::Local;
        }
        return Space::Global;
    }

    // Registers an instruction reads and writes (for the dependency check).
    struct Uses {
        std::vector<uint8_t> readRegs, writeRegs, readPreds, writePreds;
    };
    void regRange(const Warp &w, std::vector<uint8_t> &out, uint8_t base, unsigned n) const {
        if (base == RZ) return;
        if (n > 1 && base % n) fail(w, "register R" + std::to_string(base) + " not aligned for a " + std::to_string(n) + "-register value");
        if (base + n - 1 > 254) fail(w, "register range past R254");
        for (unsigned i = 0; i < n; ++i) out.push_back(uint8_t(base + i));
    }
    unsigned memRegs(const Instruction &in) const {
        const unsigned b = sizeBytes(modifierBits(in.modifiers, 0, 3));
        return b <= 4 ? 1 : b / 4;
    }
    unsigned atomRegs(const Instruction &in) const { return modifierBits(in.modifiers, 4, 3) == 2 ? 2 : 1; } // U64

    Uses uses(const Warp &w, const Instruction &in, const OpInfo &info) const {
        Uses u;
        auto rd = [&](uint8_t r) { if (r != RZ) u.readRegs.push_back(r); };
        auto wr = [&](uint8_t r) { if (r != RZ) u.writeRegs.push_back(r); };
        auto rp = [&](uint8_t p) { if (p != PT) u.readPreds.push_back(p); };
        auto wp = [&](uint8_t p) { if (p != PT) u.writePreds.push_back(p); };
        rp(in.guard);
        if (in.bForm == BForm::Register) rd(uint8_t(in.b));
        switch (info.format) {
        case Format::RdRaBRc: rd(in.ra); rd(in.rc); wr(in.rd); break;
        case Format::RdRaB: rd(in.ra); wr(in.rd); break;
        case Format::RdRaBPs: rd(in.ra); rp(in.ps); wr(in.rd); break;
        case Format::RdB: wr(in.rd); break;
        case Format::SetP: rd(in.ra); rp(in.ps); wp(in.pd); wp(in.pd2); break;
        case Format::PLop3:
            rp(in.ps);
            rp(uint8_t(modifierBits(in.modifiers, 0, 3)));
            rp(uint8_t(modifierBits(in.modifiers, 4, 3)));
            wp(in.pd);
            wp(in.pd2);
            break;
        case Format::Load: rd(in.ra); regRange(w, u.writeRegs, in.rd, memRegs(in)); break;
        case Format::LoadConst: rd(in.ra); regRange(w, u.writeRegs, in.rd, memRegs(in)); break;
        case Format::Store: rd(in.ra); regRange(w, u.readRegs, in.rc, memRegs(in)); break;
        case Format::Atom: {
            rd(in.ra);
            const bool cas = modifierBits(in.modifiers, 0, 4) == 9;
            regRange(w, u.readRegs, in.rc, atomRegs(in) * (cas ? 2 : 1));
            regRange(w, u.writeRegs, in.rd, atomRegs(in));
            break;
        }
        case Format::Red: rd(in.ra); regRange(w, u.readRegs, in.rc, atomRegs(in)); break;
        case Format::Shfl: rd(in.ra); wr(in.rd); wp(in.pd); break;
        case Format::Vote: rp(in.ps); wr(in.rd); wp(in.pd); break;
        case Format::S2R: wr(in.rd); break;
        default: break;
        }
        return u;
    }

    unsigned variableLatency(const Instruction &in) const {
        const auto &L = opt.latencies;
        switch (in.op) {
        case Op::LDG: case Op::STG: case Op::LD: case Op::ST: return L.global;
        case Op::LDS: case Op::STS: return L.shared;
        case Op::LDL: case Op::STL: return L.local;
        case Op::LDC: return L.constant;
        case Op::ATOMG: case Op::RED: return L.atomicGlobal;
        case Op::ATOMS: return L.atomicShared;
        case Op::MUFU: case Op::FLO: return L.sfu;
        case Op::POPC: return L.popc;
        case Op::FDIV: case Op::FSQRT: return L.divSqrt;
        default: return L.other;
        }
    }

    // ---- the dependency check and timing; returns the issue cycle ----
    uint64_t issueAndCheck(Warp &w, const Instruction &in, const OpInfo &info) {
        uint64_t t = w.nextIssue;
        for (unsigned b = 0; b < NUM_DEPENDENCY_BARRIERS; ++b)
            if (in.control.waitMask >> b & 1) t = std::max(t, w.barrierRelease[b]);
        // Waiting on a barrier makes the results and reads it tracks safe.
        for (unsigned b = 0; b < NUM_DEPENDENCY_BARRIERS; ++b) {
            if (!(in.control.waitMask >> b & 1)) continue;
            for (auto &p : w.regPending) if (p == int8_t(b)) p = NONE;
            for (auto &p : w.regReadBarrier) if (p == int8_t(b)) p = NONE;
            for (auto &p : w.predPending) if (p == int8_t(b)) p = NONE;
        }
        const Uses u = uses(w, in, info);
        const bool check = opt.checkDependencies;
        auto pcText = [](uint32_t pc) { return "0x" + hexText(pc); };
        if (check) {
            for (uint8_t r : u.readRegs) {
                if (w.regPending[r] != NONE)
                    fail(w, "reads R" + std::to_string(r) + ", written by the variable-latency instruction at " + pcText(w.regWriterPc[r]) +
                                ", without waiting on its barrier SB" + std::to_string(w.regPending[r]));
                if (w.regReady[r] > t)
                    fail(w, "reads R" + std::to_string(r) + " at cycle " + std::to_string(t) + ", ready at cycle " +
                                std::to_string(w.regReady[r]) + " (written at " + pcText(w.regWriterPc[r]) + "): too few stall cycles");
            }
            for (uint8_t p : u.readPreds) {
                if (w.predPending[p] != NONE)
                    fail(w, "reads P" + std::to_string(p) + " written by a variable-latency instruction without waiting on its barrier");
                if (w.predReady[p] > t)
                    fail(w, "reads P" + std::to_string(p) + " at cycle " + std::to_string(t) + ", ready at cycle " + std::to_string(w.predReady[p]));
            }
            for (uint8_t r : u.writeRegs) {
                if (w.regPending[r] != NONE)
                    fail(w, "writes R" + std::to_string(r) + " while a variable-latency write to it (SB" + std::to_string(w.regPending[r]) +
                                ") is outstanding");
                if (w.regReadBarrier[r] != NONE)
                    fail(w, "writes R" + std::to_string(r) + " while an instruction still reading it (read barrier SB" +
                                std::to_string(w.regReadBarrier[r]) + ") is outstanding");
            }
            for (uint8_t p : u.writePreds)
                if (w.predPending[p] != NONE) fail(w, "writes P" + std::to_string(p) + " while a variable-latency write to it is outstanding");
        }
        const bool fixed = info.fixedLatency != 0;
        const uint64_t ready = t + (fixed ? info.fixedLatency : variableLatency(in));
        const bool writes = !u.writeRegs.empty() || !u.writePreds.empty();
        const uint8_t wb = in.control.writeBarrier;
        if (check && !fixed && writes && wb == NO_BARRIER)
            fail(w, "a variable-latency result needs a write barrier");
        for (uint8_t r : u.writeRegs) {
            w.regReady[r] = fixed ? ready : t;
            w.regWriterPc[r] = w.pc;
            if (!fixed && wb != NO_BARRIER) w.regPending[r] = int8_t(wb);
        }
        for (uint8_t p : u.writePreds) {
            w.predReady[p] = fixed ? ready : t;
            if (!fixed && wb != NO_BARRIER) w.predPending[p] = int8_t(wb);
        }
        if (wb != NO_BARRIER) w.barrierRelease[wb] = std::max(w.barrierRelease[wb], ready);
        const uint8_t rb = in.control.readBarrier;
        if (rb != NO_BARRIER) {
            for (uint8_t r : u.readRegs) w.regReadBarrier[r] = int8_t(rb);
            w.barrierRelease[rb] = std::max(w.barrierRelease[rb], t + 1);
        }
        w.lastIssue = t;
        w.nextIssue = t + std::max<unsigned>(in.control.stall, 1);
        return t;
    }

    // ---- reconvergence (Pascal-style) ----
    void removeFromStack(Warp &w, uint64_t lanes, bool downToBreak) {
        for (auto it = w.stack.rbegin(); it != w.stack.rend(); ++it) {
            if (downToBreak && it->kind == StackEntry::Brk) return;
            it->mask &= ~lanes;
        }
    }
    void popUntilActive(Warp &w) {
        while (w.active == 0) {
            if (w.stack.empty()) {
                w.done = true;
                return;
            }
            const StackEntry e = w.stack.back();
            w.stack.pop_back();
            const uint64_t m = e.mask & ~w.exited;
            if (m) {
                w.active = m;
                w.pc = e.pc;
            }
        }
    }

    // ---- one instruction ----
    bool volta() const { return opt.binary == Binary::Volta; }

    // Volta-style: the lanes that are ready and share the lowest program
    // counter run next (a deterministic choice; the hardware's is not published).
    void selectGroup(Warp &w) {
        uint32_t pc = UINT32_MAX;
        for (unsigned l = 0; l < opt.warpSize; ++l)
            if (w.lanes[l] && w.laneState[l] == Warp::Ready) pc = std::min(pc, w.lanePc[l]);
        w.pc = pc;
        w.active = 0;
        for (unsigned l = 0; l < opt.warpSize; ++l)
            if (w.lanes[l] && w.laneState[l] == Warp::Ready && w.lanePc[l] == pc) w.active |= laneBit(l);
    }
    bool hasReady(const Warp &w) const {
        for (unsigned l = 0; l < opt.warpSize; ++l)
            if (w.lanes[l] && w.laneState[l] == Warp::Ready) return true;
        return false;
    }
    void setPcs(Warp &w, uint64_t lanes, uint32_t pc) {
        for (unsigned l = 0; l < opt.warpSize; ++l)
            if (lanes >> l & 1) w.lanePc[l] = pc;
    }
    uint64_t lanesIn(const Warp &w, uint8_t state) const {
        uint64_t m = 0;
        for (unsigned l = 0; l < opt.warpSize; ++l)
            if (w.lanes[l] && w.laneState[l] == state) m |= laneBit(l);
        return m;
    }
    // Release the lanes waiting at BSYNC Bn once every lane Bn waits for has
    // arrived (or exited or left it with BREAK); the same for WARPSYNC masks.
    void releaseWaiting(Warp &w) {
        const uint64_t exited = lanesIn(w, Warp::Exited);
        for (unsigned n = 0; n < NUM_CONVERGENCE_BARRIERS; ++n) {
            uint64_t waiting = 0;
            for (unsigned l = 0; l < opt.warpSize; ++l)
                if (w.lanes[l] && w.laneState[l] == Warp::AtBsync && w.laneBarrier[l] == n) waiting |= laneBit(l);
            if (!waiting) continue;
            if ((w.convergence[n] & ~exited & ~waiting) == 0)
                for (unsigned l = 0; l < opt.warpSize; ++l)
                    if (waiting >> l & 1) {
                        w.laneState[l] = Warp::Ready;
                        w.lanePc[l] += INSTRUCTION_BYTES;
                    }
        }
        const uint64_t atSync = lanesIn(w, Warp::AtWarpsync);
        for (unsigned l = 0; l < opt.warpSize; ++l) {
            if (!(atSync >> l & 1)) continue;
            const uint64_t need = w.laneSyncMask[l] & ~exited;
            if ((need & ~atSync) == 0)
                for (unsigned k = 0; k < opt.warpSize; ++k)
                    if ((need >> k & 1) && w.laneState[k] == Warp::AtWarpsync) {
                        w.laneState[k] = Warp::Ready;
                        w.lanePc[k] += INSTRUCTION_BYTES;
                    }
        }
        if (lanesIn(w, Warp::Exited) == w.valid) w.done = true;
    }
    void stepVolta(Warp &w, const Instruction &in, const OpInfo &info, uint64_t exec, uint64_t cycle) {
        const uint64_t group = w.active;
        const uint32_t next = w.pc + INSTRUCTION_BYTES;
        const uint32_t target = uint32_t(int64_t(next) + int32_t(in.b));
        auto unguarded = [&](const char *what) {
            if (in.guard != PT || in.guardNegated) fail(w, std::string(what) + " cannot be guarded");
        };
        switch (in.op) {
        case Op::BRA:
            setPcs(w, exec, target);
            setPcs(w, group & ~exec, next);
            return;
        case Op::EXIT:
            for (unsigned l = 0; l < opt.warpSize; ++l)
                if (exec >> l & 1) w.laneState[l] = Warp::Exited;
            for (auto &m : w.convergence) m &= ~exec;
            setPcs(w, group & ~exec, next);
            releaseWaiting(w);
            return;
        case Op::BSSY:
            unguarded("BSSY");
            w.convergence[modifierBits(in.modifiers, 0, 4)] = group;
            setPcs(w, group, next);
            return;
        case Op::BREAK: {
            const unsigned n = modifierBits(in.modifiers, 0, 4);
            w.convergence[n] &= ~exec;
            setPcs(w, group, next);
            releaseWaiting(w);
            return;
        }
        case Op::BSYNC:
            unguarded("BSYNC");
            for (unsigned l = 0; l < opt.warpSize; ++l)
                if (group >> l & 1) {
                    w.laneState[l] = Warp::AtBsync;
                    w.laneBarrier[l] = uint8_t(modifierBits(in.modifiers, 0, 4));
                }
            releaseWaiting(w);
            return;
        case Op::WARPSYNC: {
            for (unsigned l = 0; l < opt.warpSize; ++l)
                if (exec >> l & 1) {
                    uint64_t mask = operandB(w, *w.lanes[l], in);
                    if (opt.warpSize > 32 && mask == 0xffffffffu) mask = ~uint64_t(0); // the full mask
                    w.laneState[l] = Warp::AtWarpsync;
                    w.laneSyncMask[l] = mask & w.valid;
                }
            setPcs(w, group & ~exec, next);
            releaseWaiting(w);
            return;
        }
        case Op::BAR:
            if (modifierBits(in.modifiers, 0, 2) != 0) fail(w, "only BAR.SYNC is supported");
            for (unsigned l = 0; l < opt.warpSize; ++l)
                if (exec >> l & 1) w.laneState[l] = Warp::AtBar;
            setPcs(w, group & ~exec, next);
            return;
        default:
            if (exec) execute(w, in, info, exec, cycle);
            setPcs(w, group, next);
            return;
        }
    }

    void step(Warp &w) {
        if (volta()) selectGroup(w);
        if (w.pc % INSTRUCTION_BYTES || w.pc / INSTRUCTION_BYTES >= program.instructions.size())
            fail(w, "ran outside the program (a missing EXIT?)");
        if (++stats.warpInstructions > opt.maxWarpInstructions) fail(w, "instruction limit reached");
        const Instruction &in = program.instructions[w.pc / INSTRUCTION_BYTES];
        const OpInfo &info = *findOp(in.op);
        if (info.binary != Binary::Both && info.binary != opt.binary)
            fail(w, std::string(info.name) + " belongs to the " + (info.binary == Binary::Pascal ? "Pascal" : "Volta") +
                        "-style binary, not this run's");
        const uint64_t cycle = issueAndCheck(w, in, info);

        uint64_t exec = 0; // lanes that execute: active and guard true
        for (unsigned l = 0; l < opt.warpSize; ++l)
            if ((w.active >> l & 1) && pred(*w.lanes[l], in.guard, in.guardNegated)) exec |= laneBit(l);
        stats.threadInstructions += std::popcount(exec);
        if (volta()) {
            stepVolta(w, in, info, exec, cycle);
            return;
        }
        const uint32_t next = w.pc + INSTRUCTION_BYTES;
        const uint32_t target = uint32_t(int64_t(next) + int32_t(in.b));

        switch (in.op) {
        case Op::BRA: {
            if (exec == w.active) w.pc = target;
            else if (exec == 0) w.pc = next;
            else {
                w.stack.push_back({StackEntry::Div, next, w.active & ~exec});
                w.active = exec;
                w.pc = target;
            }
            return;
        }
        case Op::EXIT:
            w.exited |= exec;
            w.active &= ~exec;
            removeFromStack(w, exec, false);
            w.pc = next;
            popUntilActive(w);
            return;
        case Op::SSY:
        case Op::PBK:
            if (in.guard != PT || in.guardNegated) fail(w, "SSY and PBK cannot be guarded");
            w.stack.push_back({in.op == Op::SSY ? StackEntry::Sync : StackEntry::Brk, target, w.active});
            w.pc = next;
            return;
        case Op::SYNC: {
            if (in.guard != PT || in.guardNegated) fail(w, "SYNC cannot be guarded");
            if (w.stack.empty() || w.stack.back().kind == StackEntry::Brk) fail(w, "SYNC without a matching SSY on the stack");
            w.active = 0;
            popUntilActive(w);
            return;
        }
        case Op::BRK: {
            if (w.stack.empty() || std::none_of(w.stack.begin(), w.stack.end(), [](const StackEntry &e) { return e.kind == StackEntry::Brk; }))
                fail(w, "BRK without a PBK on the stack");
            w.active &= ~exec;
            removeFromStack(w, exec, true);
            w.pc = next;
            popUntilActive(w);
            return;
        }
        case Op::BAR:
            if (modifierBits(in.modifiers, 0, 2) != 0) fail(w, "only BAR.SYNC is supported");
            if (exec != w.active) fail(w, "BAR.SYNC reached by only some of the warp's active threads");
            w.atBarrier = true;
            w.pc = next;
            return;
        default: break;
        }

        if (exec) execute(w, in, info, exec, cycle);
        w.pc = next;
    }

    void execute(Warp &w, const Instruction &in, const OpInfo &info, uint64_t exec, uint64_t cycle) {
        const uint32_t m = in.modifiers;
        auto bit = [&](int8_t b) { return b >= 0 && (m >> b & 1); };
        auto fpIn = [&](uint32_t v, int k) {
            if (k <= 1 && bit(info.absBits[k])) v &= 0x7fffffffu;
            if (bit(info.negBits[k])) v ^= 0x80000000u;
            return v;
        };
        const bool ftz = [&] {
            for (const auto &g : info.groups)
                if (g.width == 1 && g.names.size() == 2 && g.names[1] == "FTZ") return bool(modifierBits(m, g.offset, 1));
            return false;
        }();
        auto flushIn = [&](uint32_t v) { return ftz ? flushSubnormal(v) : v; };
        auto fpOut = [&](uint32_t v) {
            if (ftz) v = flushSubnormal(v);
            v = canonical(v);
            if (info.groups.size() > 2 && info.groups[2].names[1] == "SAT" && modifierBits(m, 3, 1)) {
                if (fp::isNaN(fp::FP32, v) || (v & 0x80000000u)) v = 0;
                else if (asFloat(v) > 1.0f) v = asBits(1.0f);
            }
            return v;
        };
        auto lanes = [&](auto &&fn) {
            for (unsigned l = 0; l < opt.warpSize; ++l)
                if (exec >> l & 1) fn(*w.lanes[l], l);
        };
        auto combine = [&](bool r, bool p) {
            switch (modifierBits(m, 4, 2)) {
            case 0: return r && p;
            case 1: return r || p;
            default: return r != p;
            }
        };

        switch (in.op) {
        // ---- FP32 ----
        case Op::FADD:
        case Op::FMUL:
        case Op::FFMA:
        case Op::FDIV:
            lanes([&](Thread &t, unsigned) {
                const uint32_t a = flushIn(fpIn(reg(t, in.ra), 0));
                const uint32_t b = flushIn(fpIn(operandB(w, t, in), 1));
                const auto rm = rounding(modifierBits(m, 0, 2));
                uint64_t r = 0;
                if (in.op == Op::FADD) r = fp::add(fp::FP32, a, b, rm).bits;
                else if (in.op == Op::FMUL) r = fp::multiply(fp::FP32, a, b, rm).bits;
                else if (in.op == Op::FDIV) r = fp::divide(fp::FP32, a, b, rm).bits;
                else r = fp::fusedMultiplyAdd(fp::FP32, a, b, flushIn(fpIn(reg(t, in.rc), 2)), rm).bits;
                setReg(t, in.rd, fpOut(uint32_t(r)));
            });
            return;
        case Op::FSQRT:
            lanes([&](Thread &t, unsigned) {
                setReg(t, in.rd, fpOut(uint32_t(fp::squareRoot(fp::FP32, operandB(w, t, in), rounding(modifierBits(m, 0, 2))).bits)));
            });
            return;
        case Op::FMNMX:
            lanes([&](Thread &t, unsigned) {
                const uint32_t a = flushIn(fpIn(reg(t, in.ra), 0)), b = flushIn(fpIn(operandB(w, t, in), 1));
                const bool min = pred(t, in.ps, in.psNegated);
                const auto r = min ? fp::minimum(fp::FP32, a, b) : fp::maximum(fp::FP32, a, b);
                setReg(t, in.rd, fpOut(uint32_t(r.bits)));
            });
            return;
        case Op::FSETP:
            lanes([&](Thread &t, unsigned) {
                const float a = asFloat(flushIn(fpIn(reg(t, in.ra), 0))), b = asFloat(flushIn(fpIn(operandB(w, t, in), 1)));
                const bool un = std::isnan(a) || std::isnan(b);
                bool r = false;
                switch (modifierBits(m, 0, 4)) {
                case 0: r = false; break;
                case 1: r = !un && a < b; break;
                case 2: r = !un && a == b; break;
                case 3: r = !un && a <= b; break;
                case 4: r = !un && a > b; break;
                case 5: r = !un && a != b; break;
                case 6: r = !un && a >= b; break;
                case 7: r = !un; break;
                case 8: r = un; break;
                case 9: r = un || a < b; break;
                case 10: r = un || a == b; break;
                case 11: r = un || a <= b; break;
                case 12: r = un || a > b; break;
                case 13: r = un || a != b; break;
                case 14: r = un || a >= b; break;
                default: r = true; break;
                }
                const bool p = pred(t, in.ps, in.psNegated);
                setPred(t, in.pd, combine(r, p));
                setPred(t, in.pd2, combine(!r, p));
            });
            return;
        case Op::FSEL:
        case Op::SEL:
            lanes([&](Thread &t, unsigned) { setReg(t, in.rd, pred(t, in.ps, in.psNegated) ? reg(t, in.ra) : operandB(w, t, in)); });
            return;
        case Op::MUFU:
            // The special-function unit's precision is decided when it is
            // designed; until then RCP and SQRT are correctly rounded and the
            // others are the host's double result rounded to FP32.
            lanes([&](Thread &t, unsigned) {
                const uint32_t x = fpIn(operandB(w, t, in), 1);
                const double d = asFloat(x);
                uint32_t r = 0;
                switch (modifierBits(m, 0, 4)) {
                case 0: r = roundDouble(std::cos(d)); break;
                case 1: r = roundDouble(std::sin(d)); break;
                case 2: r = roundDouble(std::exp2(d)); break;
                case 3: r = roundDouble(std::log2(d)); break;
                case 4: r = canonical(uint32_t(fp::divide(fp::FP32, asBits(1.0f), x).bits)); break;
                case 5: r = roundDouble(1.0 / std::sqrt(d)); break;
                case 8: r = canonical(uint32_t(fp::squareRoot(fp::FP32, x).bits)); break;
                }
                setReg(t, in.rd, r);
            });
            return;

        // ---- integer ----
        case Op::IADD3:
            lanes([&](Thread &t, unsigned) {
                uint32_t a = reg(t, in.ra), b = operandB(w, t, in), c = reg(t, in.rc);
                if (m & 1) a = 0u - a;
                if (m & 2) b = 0u - b;
                if (m & 4) c = 0u - c;
                setReg(t, in.rd, a + b + c);
            });
            return;
        case Op::IMAD:
            lanes([&](Thread &t, unsigned) {
                const uint32_t a = reg(t, in.ra), b = operandB(w, t, in), c = reg(t, in.rc);
                uint32_t r;
                if (!(m & 1)) r = a * b + c;
                else if (m & 2) r = uint32_t((uint64_t(a) * b) >> 32) + c;
                else r = uint32_t(uint64_t(int64_t(int32_t(a)) * int32_t(b)) >> 32) + c;
                setReg(t, in.rd, r);
            });
            return;
        case Op::LEA:
            lanes([&](Thread &t, unsigned) { setReg(t, in.rd, (reg(t, in.ra) << modifierBits(m, 0, 5)) + operandB(w, t, in)); });
            return;
        case Op::LOP3:
            lanes([&](Thread &t, unsigned) {
                const uint32_t a = reg(t, in.ra), b = operandB(w, t, in), c = reg(t, in.rc), lut = modifierBits(m, 0, 8);
                uint32_t r = 0;
                for (unsigned i = 0; i < 32; ++i) {
                    const unsigned idx = (a >> i & 1) << 2 | (b >> i & 1) << 1 | (c >> i & 1);
                    r |= (lut >> idx & 1) << i;
                }
                setReg(t, in.rd, r);
            });
            return;
        case Op::SHF:
            lanes([&](Thread &t, unsigned) {
                const bool right = m & 1, hi = m >> 3 & 1;
                const unsigned type = modifierBits(m, 1, 2); // U32, S32, U64, S64
                const unsigned limit = type >= 2 ? 64 : 32;
                const unsigned s = std::min<uint32_t>(operandB(w, t, in), limit);
                const uint64_t v = uint64_t(reg(t, in.rc)) << 32 | reg(t, in.ra);
                uint64_t r;
                if (!right) r = s >= 64 ? 0 : v << s;
                else if (type == 1 || type == 3) r = uint64_t(int64_t(v) >> std::min(s, 63u));
                else r = s >= 64 ? 0 : v >> s;
                setReg(t, in.rd, uint32_t(hi ? r >> 32 : r));
            });
            return;
        case Op::ISETP:
            lanes([&](Thread &t, unsigned) {
                const uint32_t ua = reg(t, in.ra), ub = operandB(w, t, in);
                const bool u = m >> 3 & 1;
                const int64_t a = u ? int64_t(ua) : int64_t(int32_t(ua)), b = u ? int64_t(ub) : int64_t(int32_t(ub));
                bool r = false;
                switch (modifierBits(m, 0, 3)) {
                case 0: r = false; break;
                case 1: r = a < b; break;
                case 2: r = a == b; break;
                case 3: r = a <= b; break;
                case 4: r = a > b; break;
                case 5: r = a != b; break;
                case 6: r = a >= b; break;
                default: r = true; break;
                }
                const bool p = pred(t, in.ps, in.psNegated);
                setPred(t, in.pd, combine(r, p));
                setPred(t, in.pd2, combine(!r, p));
            });
            return;
        case Op::IMNMX:
            lanes([&](Thread &t, unsigned) {
                const uint32_t a = reg(t, in.ra), b = operandB(w, t, in);
                const bool min = pred(t, in.ps, in.psNegated), u = m & 1;
                const bool aLess = u ? a < b : int32_t(a) < int32_t(b);
                setReg(t, in.rd, (aLess == min) ? a : b);
            });
            return;
        case Op::POPC:
            lanes([&](Thread &t, unsigned) { setReg(t, in.rd, uint32_t(std::popcount(operandB(w, t, in)))); });
            return;
        case Op::FLO:
            lanes([&](Thread &t, unsigned) {
                uint32_t x = operandB(w, t, in);
                if ((m & 1) && int32_t(x) < 0) x = ~x; // S32: the highest bit unlike the sign
                uint32_t r = x ? uint32_t(31 - std::countl_zero(x)) : 0xffffffffu;
                if ((m >> 1 & 1) && x) r = 31 - r; // SH: as a shift amount
                setReg(t, in.rd, r);
            });
            return;

        // ---- conversion ----
        case Op::I2F:
            lanes([&](Thread &t, unsigned) {
                const uint32_t x = operandB(w, t, in);
                const auto rm = rounding(modifierBits(m, 3, 2));
                uint64_t r;
                switch (modifierBits(m, 0, 3)) {
                case 0: r = fp::fromInt32(fp::FP32, int8_t(x), rm).bits; break;
                case 1: r = fp::fromUint32(fp::FP32, uint8_t(x), rm).bits; break;
                case 2: r = fp::fromInt32(fp::FP32, int16_t(x), rm).bits; break;
                case 3: r = fp::fromUint32(fp::FP32, uint16_t(x), rm).bits; break;
                case 4: r = fp::fromInt32(fp::FP32, int32_t(x), rm).bits; break;
                default: r = fp::fromUint32(fp::FP32, x, rm).bits; break;
                }
                setReg(t, in.rd, uint32_t(r));
            });
            return;
        case Op::F2I:
            // PTX's cvt rules: NaN gives 0, out-of-range values saturate.
            lanes([&](Thread &t, unsigned) {
                uint32_t x = operandB(w, t, in);
                if (modifierBits(m, 5, 1)) x = flushSubnormal(x);
                const auto rm = rounding(modifierBits(m, 3, 2));
                const unsigned type = modifierBits(m, 0, 3);
                const bool isSigned = type % 2 == 0;
                uint32_t r = 0;
                if (!fp::isNaN(fp::FP32, x)) {
                    if (isSigned) {
                        int64_t v = int32_t(fp::toInt32(fp::FP32, x, rm).bits);
                        const int64_t lo = type == 0 ? -128 : type == 2 ? -32768 : INT32_MIN;
                        const int64_t hi = type == 0 ? 127 : type == 2 ? 32767 : INT32_MAX;
                        r = uint32_t(int32_t(std::clamp(v, lo, hi)));
                    } else {
                        uint64_t v = uint32_t(fp::toUint32(fp::FP32, x, rm).bits);
                        const uint64_t hi = type == 1 ? 255 : type == 3 ? 65535 : UINT32_MAX;
                        r = uint32_t(std::min(v, hi));
                    }
                }
                setReg(t, in.rd, r);
            });
            return;

        // ---- movement ----
        case Op::MOV:
            lanes([&](Thread &t, unsigned) { setReg(t, in.rd, operandB(w, t, in)); });
            return;
        case Op::SHFL: {
            // PTX shfl.sync: c = clamp | segment mask << 8.
            std::vector<uint32_t> value(opt.warpSize);
            for (unsigned l = 0; l < opt.warpSize; ++l)
                if (w.lanes[l]) value[l] = reg(*w.lanes[l], in.ra);
            const uint32_t c = modifierBits(m, 2, 13), cval = c & 0x1f, segmask = (c >> 8) & 0x1f;
            const unsigned mode = modifierBits(m, 0, 2);
            lanes([&](Thread &t, unsigned lane) {
                const uint32_t bval = operandB(w, t, in) & 0x1f;
                const uint32_t maxLane = (lane & segmask) | (cval & ~segmask), minLane = lane & segmask;
                int64_t j;
                bool p;
                switch (mode) {
                case 0: j = minLane | (bval & ~segmask); p = j <= maxLane; break;
                case 1: j = int64_t(lane) - bval; p = j >= maxLane; break;
                case 2: j = int64_t(lane) + bval; p = j <= maxLane; break;
                default: j = lane ^ bval; p = j <= maxLane; break;
                }
                if (!p || j < 0 || j >= int64_t(opt.warpSize) || !w.lanes[j]) j = lane;
                setReg(t, in.rd, value[j]);
                setPred(t, in.pd, p);
            });
            return;
        }

        // ---- predicate ----
        case Op::PLOP3:
            lanes([&](Thread &t, unsigned) {
                const uint32_t q = modifierBits(m, 0, 4), r4 = modifierBits(m, 4, 4), lut = modifierBits(m, 8, 8);
                const bool a = pred(t, in.ps, in.psNegated), b = pred(t, uint8_t(q & 7), q >> 3), c = pred(t, uint8_t(r4 & 7), r4 >> 3);
                const bool v = lut >> (a << 2 | b << 1 | c) & 1;
                setPred(t, in.pd, v);
                setPred(t, in.pd2, !v);
            });
            return;

        // ---- memory ----
        case Op::LDG: case Op::LDS: case Op::LDL: case Op::LD:
        case Op::STG: case Op::STS: case Op::STL: case Op::ST: {
            const bool load = info.format == Format::Load;
            const uint32_t sizeCode = modifierBits(m, 0, 3);
            const unsigned bytes = sizeBytes(sizeCode);
            lanes([&](Thread &t, unsigned) {
                uint32_t address = uint32_t(reg(t, in.ra) + in.b);
                Space space = in.op == Op::LDS || in.op == Op::STS ? Space::Shared
                              : in.op == Op::LDL || in.op == Op::STL ? Space::Local
                              : Space::Global;
                if (in.op == Op::LD || in.op == Op::ST) space = generic(address);
                uint8_t *p = byteAt(w, t, space, address, bytes);
                const uint8_t base = load ? in.rd : in.rc;
                if (load) {
                    if (bytes <= 4) {
                        uint32_t v = 0;
                        std::memcpy(&v, p, bytes);
                        if (sizeCode == 1) v = uint32_t(int32_t(int8_t(v)));
                        if (sizeCode == 3) v = uint32_t(int32_t(int16_t(v)));
                        setReg(t, base, v);
                    } else {
                        for (unsigned i = 0; i < bytes / 4; ++i) {
                            uint32_t v;
                            std::memcpy(&v, p + 4 * i, 4);
                            if (base != RZ) setReg(t, uint8_t(base + i), v);
                        }
                    }
                } else {
                    for (unsigned i = 0; i < std::max(1u, bytes / 4); ++i) {
                        const uint32_t v = base == RZ ? 0 : reg(t, uint8_t(base + i));
                        std::memcpy(p + 4 * i, &v, std::min(bytes, 4u));
                    }
                }
            });
            return;
        }
        case Op::LDC: {
            const unsigned bytes = sizeBytes(modifierBits(m, 0, 3));
            lanes([&](Thread &t, unsigned) {
                const uint64_t address = uint64_t(reg(t, in.ra)) + (in.b & 0xFFFF);
                if (bytes > 4) {
                    for (unsigned i = 0; i < bytes / 4; ++i)
                        if (in.rd != RZ) setReg(t, uint8_t(in.rd + i), constant(w, in.b >> 16, address + 4 * i));
                } else {
                    uint32_t v = constant(w, in.b >> 16, address & ~uint64_t(3)) >> (8 * (address & 3));
                    const uint32_t sc = modifierBits(m, 0, 3);
                    if (address % bytes) fail(w, "misaligned constant load");
                    if (sc == 0) v &= 0xff;                                  // U8
                    else if (sc == 1) v = uint32_t(int32_t(int8_t(v)));       // S8
                    else if (sc == 2) v &= 0xffff;                            // U16
                    else if (sc == 3) v = uint32_t(int32_t(int16_t(v)));      // S16
                    setReg(t, in.rd, v);
                }
            });
            return;
        }
        case Op::ATOMG: case Op::ATOMS: case Op::RED: {
            const unsigned op = modifierBits(m, 0, 4), type = modifierBits(m, 4, 3);
            const bool wide = type == 2;
            const unsigned bytes = wide ? 8 : 4;
            if (type == 3 && op != 0) fail(w, "F32 atomics support only ADD");
            if (wide && (op == 3 || op == 4)) fail(w, "INC and DEC are 32-bit only");
            lanes([&](Thread &t, unsigned) {
                const uint32_t address = uint32_t(reg(t, in.ra) + in.b);
                uint8_t *p = byteAt(w, t, in.op == Op::ATOMS ? Space::Shared : Space::Global, address, bytes);
                auto rv = [&](uint8_t base, unsigned i) { return base == RZ ? 0u : reg(t, uint8_t(base + i)); };
                uint64_t old = 0;
                std::memcpy(&old, p, bytes);
                const uint64_t v = wide ? (uint64_t(rv(in.rc, 1)) << 32 | rv(in.rc, 0)) : rv(in.rc, 0);
                const uint64_t mask = wide ? ~uint64_t(0) : 0xffffffffu;
                auto signedOf = [&](uint64_t x) { return wide ? int64_t(x) : int64_t(int32_t(uint32_t(x))); };
                uint64_t r = old;
                switch (op) {
                case 0: r = type == 3 ? fp::add(fp::FP32, uint32_t(old), uint32_t(v)).bits : old + v; break;
                case 1: r = type == 1 ? (signedOf(v) < signedOf(old) ? v : old) : std::min(old, v); break;
                case 2: r = type == 1 ? (signedOf(v) > signedOf(old) ? v : old) : std::max(old, v); break;
                case 3: r = old >= v ? 0 : old + 1; break;
                case 4: r = (old == 0 || old > v) ? v : old - 1; break;
                case 5: r = old & v; break;
                case 6: r = old | v; break;
                case 7: r = old ^ v; break;
                case 8: r = v; break;
                case 9: {
                    const unsigned n = wide ? 2 : 1;
                    const uint64_t cmp = v;
                    const uint64_t nv = wide ? (uint64_t(rv(in.rc, n + 1)) << 32 | rv(in.rc, n)) : rv(in.rc, 1);
                    r = old == cmp ? nv : old;
                    break;
                }
                }
                r &= mask;
                std::memcpy(p, &r, bytes);
                if (in.op != Op::RED) {
                    setReg(t, in.rd, uint32_t(old));
                    if (wide && in.rd != RZ) setReg(t, uint8_t(in.rd + 1), uint32_t(old >> 32));
                }
            });
            return;
        }
        case Op::MEMBAR:
        case Op::NOP:
            return;

        // ---- other ----
        case Op::S2R:
            lanes([&](Thread &t, unsigned lane) {
                uint32_t v = 0;
                switch (SpecialRegister(modifierBits(m, 0, 8))) {
                case SpecialRegister::LaneId: v = lane; break;
                case SpecialRegister::TidX: v = t.tid[0]; break;
                case SpecialRegister::TidY: v = t.tid[1]; break;
                case SpecialRegister::TidZ: v = t.tid[2]; break;
                case SpecialRegister::CtaIdX: v = blockId[0]; break;
                case SpecialRegister::CtaIdY: v = blockId[1]; break;
                case SpecialRegister::CtaIdZ: v = blockId[2]; break;
                case SpecialRegister::ClockLo: v = uint32_t(cycle); break;
                }
                setReg(t, in.rd, v);
            });
            return;
        case Op::VOTE: {
            uint32_t ballot = 0;
            bool all = true, any = false;
            for (unsigned l = 0; l < opt.warpSize; ++l)
                if (exec >> l & 1) {
                    const bool v = pred(*w.lanes[l], in.ps, in.psNegated);
                    if (v && l < 32) ballot |= 1u << l;
                    all = all && v;
                    any = any || v;
                }
            const unsigned mode = modifierBits(m, 0, 2);
            const bool result = mode == 0 ? all : mode == 1 ? any : (all || !any);
            lanes([&](Thread &t, unsigned) {
                setReg(t, in.rd, ballot);
                setPred(t, in.pd, result);
            });
            return;
        }
        default:
            fail(w, std::string("no meaning defined for ") + info.name);
        }
    }

    void runBlock(uint32_t bx, uint32_t by, uint32_t bz) {
        blockId[0] = bx;
        blockId[1] = by;
        blockId[2] = bz;
        shared.assign(launch.sharedBytes, 0);
        const uint64_t threadCount = launch.block.count();
        std::vector<Thread> threads(threadCount);
        for (uint64_t i = 0; i < threadCount; ++i) {
            Thread &t = threads[i];
            t.tid[0] = uint32_t(i % launch.block.x);
            t.tid[1] = uint32_t((i / launch.block.x) % launch.block.y);
            t.tid[2] = uint32_t(i / (uint64_t(launch.block.x) * launch.block.y));
            t.local.assign(launch.localBytesPerThread, 0);
        }
        const unsigned ws = opt.warpSize;
        std::vector<Warp> warps((threadCount + ws - 1) / ws);
        for (size_t wi = 0; wi < warps.size(); ++wi) {
            Warp &w = warps[wi];
            w.index = unsigned(wi);
            w.lanes.assign(ws, nullptr);
            for (unsigned l = 0; l < ws; ++l) {
                const uint64_t i = wi * ws + l;
                if (i < threadCount) {
                    w.lanes[l] = &threads[i];
                    w.active |= laneBit(l);
                }
            }
            w.valid = w.active;
            w.lanePc.assign(ws, 0);
            w.laneState.assign(ws, Warp::Ready);
            w.laneBarrier.assign(ws, 0);
            w.laneSyncMask.assign(ws, 0);
            for (unsigned l = 0; l < ws; ++l)
                if (!w.lanes[l]) w.laneState[l] = Warp::Exited;
        }
        stats.warps += warps.size();
        // A warp can step if it has threads ready (Volta-style: some lane
        // ready; Pascal-style: not done and not at BAR.SYNC).
        auto canStep = [&](const Warp &w) { return !w.done && (volta() ? hasReady(w) : !w.atBarrier); };
        auto atBar = [&](const Warp &w) {
            return !w.done && (volta() ? (!hasReady(w) && lanesIn(w, Warp::AtBar) != 0) : w.atBarrier);
        };
        for (;;) {
            bool stepped = false;
            for (auto &w : warps)
                if (canStep(w)) {
                    step(w);
                    stepped = true;
                }
            if (stepped) continue;
            bool waiting = false, stuck = false;
            uint64_t arrival = 0;
            for (auto &w : warps) {
                if (w.done) continue;
                if (atBar(w)) {
                    waiting = true;
                    arrival = std::max(arrival, w.lastIssue);
                } else {
                    stuck = true;
                }
            }
            if (stuck) {
                for (auto &w : warps)
                    if (!w.done && !atBar(w)) fail(w, "deadlock: threads wait at BSYNC or WARPSYNC for threads that never arrive");
            }
            if (!waiting) break;
            if (volta()) {
                // Every thread of the block that has not exited is at BAR.SYNC.
                for (auto &w : warps)
                    for (unsigned l = 0; l < ws; ++l)
                        if (w.laneState[l] == Warp::AtBar) {
                            w.laneState[l] = Warp::Ready;
                            w.lanePc[l] += INSTRUCTION_BYTES;
                        }
            }
            for (auto &w : warps)
                if (!w.done) {
                    w.atBarrier = false;
                    w.nextIssue = std::max(w.nextIssue, arrival + 1);
                }
        }
        for (auto &w : warps) stats.maxWarpCycles = std::max(stats.maxWarpCycles, w.lastIssue);
        ++stats.blocks;
    }
};

} // namespace

RunStats runKernel(const Program &program, const KernelLaunch &launch, GlobalMemory &memory, const ReferenceOptions &options) {
    const unsigned ws = options.warpSize;
    if (ws != 4 && ws != 8 && ws != 16 && ws != 32 && ws != 64) throw SimulationError("warp size must be 4, 8, 16, 32 or 64");
    if (launch.block.count() == 0 || launch.grid.count() == 0) throw SimulationError("empty grid or block");
    if (launch.block.count() > 1024) throw SimulationError("more than 1,024 threads per block");
    if (options.binary == Binary::Both) throw SimulationError("choose the Pascal-style or the Volta-style binary");
    for (const auto &in : program.instructions) encode(in); // throws for an invalid instruction
    Runner runner(program, launch, memory, options);
    for (uint32_t z = 0; z < launch.grid.z; ++z)
        for (uint32_t y = 0; y < launch.grid.y; ++y)
            for (uint32_t x = 0; x < launch.grid.x; ++x) runner.runBlock(x, y, z);
    return runner.stats;
}

} // namespace circuit::gpu
