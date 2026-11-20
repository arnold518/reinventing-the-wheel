#include "gpu/PtxInterpreter.hpp"

#include "fp/FloatReference.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

namespace circuit::gpu {

uint32_t divideUnsigned(uint32_t n, uint32_t d) { return d == 0 ? 0xffffffffu : n / d; }
uint32_t remainderUnsigned(uint32_t n, uint32_t d) { return d == 0 ? n : n % d; }
int32_t divideSigned(int32_t n, int32_t d) {
    const uint32_t na = n < 0 ? 0u - uint32_t(n) : uint32_t(n), da = d < 0 ? 0u - uint32_t(d) : uint32_t(d);
    const uint32_t q = divideUnsigned(na, da);
    return int32_t(((n < 0) != (d < 0)) ? 0u - q : q);
}
int32_t remainderSigned(int32_t n, int32_t d) {
    const uint32_t na = n < 0 ? 0u - uint32_t(n) : uint32_t(n), da = d < 0 ? 0u - uint32_t(d) : uint32_t(d);
    const uint32_t r = remainderUnsigned(na, da);
    return int32_t(n < 0 ? 0u - r : r);
}

namespace {

namespace fp = circuit::fp;
using ptx::Operand;
using ptx::Type;

uint32_t canonical(uint64_t bits) { return fp::isNaN(fp::FP32, bits) ? CANONICAL_NAN : uint32_t(bits); }
uint32_t flush(uint32_t b) { return fp::isSubnormal(fp::FP32, b) ? (b & 0x80000000u) : b; }
float asFloat(uint32_t b) { return std::bit_cast<float>(b); }

fp::Rounding roundingOf(const ptx::Instruction &in, fp::Rounding deflt = fp::Rounding::NearestEven) {
    if (in.has("rn") || in.has("rni")) return fp::Rounding::NearestEven;
    if (in.has("rz") || in.has("rzi")) return fp::Rounding::TowardZero;
    if (in.has("rm") || in.has("rmi")) return fp::Rounding::Down;
    if (in.has("rp") || in.has("rpi")) return fp::Rounding::Up;
    return deflt;
}

struct ThreadState {
    std::vector<uint32_t> r;
    std::vector<uint8_t> local;
    size_t pc = 0;
    enum State : uint8_t { Running, AtBar, AtCollective, Exited } state = Running;
    uint32_t tid[3] = {0, 0, 0};
    unsigned lane = 0, warp = 0;
};

struct Interp {
    const ptx::Kernel &k;
    const KernelLaunch &launch;
    GlobalMemory &memory;
    const InterpreterOptions &opt;
    InterpreterStats stats;
    std::vector<uint8_t> shared;
    uint32_t ctaid[3] = {0, 0, 0};

    [[noreturn]] void fail(const ptx::Instruction &in, const std::string &what) const {
        throw SimulationError("PTX interpreter, kernel " + k.name + " line " + std::to_string(in.line) + " (" + in.text + "): " + what);
    }

    uint32_t special(const ptx::Instruction &in, const ThreadState &t, const std::string &s) const {
        auto dim = [&](const Dim3 &d, char c) { return c == 'x' ? d.x : c == 'y' ? d.y : d.z; };
        const char c = s.back();
        if (s.rfind("tid.", 0) == 0) return t.tid[c - 'x'];
        if (s.rfind("ntid.", 0) == 0) return dim(launch.block, c);
        if (s.rfind("ctaid.", 0) == 0) return ctaid[c - 'x'];
        if (s.rfind("nctaid.", 0) == 0) return dim(launch.grid, c);
        if (s == "laneid") return t.lane;
        if (s == "warpid") return t.warp;
        fail(in, "unsupported special register %" + s);
    }

    uint32_t symbolAddress(const ptx::Instruction &in, const std::string &name) const {
        if (auto v = k.sharedVariable(name)) return v->offset;
        if (auto v = k.localVariable(name)) return v->offset;
        fail(in, "unknown symbol " + name);
    }

    uint32_t value(const ptx::Instruction &in, const ThreadState &t, const Operand &o) const {
        uint32_t v = 0;
        switch (o.kind) {
        case Operand::Kind::Register: v = t.r[o.reg]; break;
        case Operand::Kind::Immediate: v = uint32_t(o.value); break;
        case Operand::Kind::Special: v = special(in, t, o.special); break;
        case Operand::Kind::Symbol: v = symbolAddress(in, o.symbol); break;
        case Operand::Kind::Address: fail(in, "an address where a value is expected");
        }
        if (o.negated) v = !v;
        return v;
    }

    void set(ThreadState &t, const Operand &o, uint32_t v) const {
        const Type type = k.registers[o.reg].type;
        if (type == Type::Pred) v = v != 0;
        else if (ptx::typeBytes(type) == 2) v &= 0xffff;
        else if (ptx::typeBytes(type) == 1) v &= 0xff;
        t.r[o.reg] = v;
    }

    // ---- memory ----
    uint8_t *at(const ptx::Instruction &in, ThreadState &t, const std::string &space, const Operand &addr, unsigned bytes) {
        uint64_t a = uint64_t(int64_t(addr.value));
        if (addr.reg >= 0) a = uint32_t(t.r[addr.reg] + uint32_t(addr.value));
        else if (!addr.symbol.empty()) {
            if (space == "param") {
                const auto *p = k.param(addr.symbol);
                if (!p) fail(in, "unknown parameter " + addr.symbol);
                a = p->offset + uint32_t(addr.value);
            } else {
                a = symbolAddress(in, addr.symbol) + uint32_t(addr.value);
            }
        }
        a &= 0xffffffffu;
        std::string sp = space;
        if (sp.empty()) { // generic
            if (a >= SHARED_WINDOW && a - SHARED_WINDOW < WINDOW_BYTES) { sp = "shared"; a -= SHARED_WINDOW; }
            else if (a >= LOCAL_WINDOW && a - LOCAL_WINDOW < WINDOW_BYTES) { sp = "local"; a -= LOCAL_WINDOW; }
            else sp = "global";
        }
        if (a % bytes) fail(in, "misaligned access");
        if (sp == "global") {
            if (a + bytes > memory.size()) fail(in, "global access outside GPU memory");
            return memory.bytes().data() + a;
        }
        if (sp == "shared") {
            if (a + bytes > shared.size()) fail(in, "shared access outside the block's shared memory");
            return shared.data() + a;
        }
        if (sp == "local") {
            if (a + bytes > t.local.size()) fail(in, "local access outside the thread's local memory");
            return t.local.data() + a;
        }
        if (sp == "param") {
            if (a + bytes > launch.params.size()) fail(in, "parameter read past the parameters");
            return const_cast<uint8_t *>(launch.params.data()) + a;
        }
        fail(in, "unsupported state space ." + sp);
    }

    static std::string spaceOf(const ptx::Instruction &in) {
        for (const char *s : {"global", "shared", "local", "param"})
            if (in.has(s)) return s;
        return "";
    }

    // ---- one instruction; returns false when the thread blocks or exits ----
    bool exec(ThreadState &t) {
        if (t.pc >= k.body.size()) throw SimulationError("PTX interpreter, kernel " + k.name + ": ran past the end");
        const ptx::Instruction &in = k.body[t.pc];
        if (++stats.threadInstructions > opt.maxThreadInstructions) fail(in, "instruction limit reached");
        if (in.guard >= 0 && (t.r[in.guard] != 0) == in.guardNegated) {
            ++t.pc;
            return true;
        }
        const auto &ops = in.operands;
        const Type ty = in.type();
        auto v = [&](size_t i) { return value(in, t, ops.at(i)); };
        auto d = [&](uint32_t x) { set(t, ops.at(0), x); };
        auto need = [&](size_t n) {
            if (ops.size() != n) fail(in, "expected " + std::to_string(n) + " operands");
        };
        const std::string &op = in.op;
        const bool ftz = in.has("ftz");
        auto fin = [&](uint32_t x) { return ftz ? flush(x) : x; };
        auto fout = [&](uint64_t x) {
            uint32_t r = canonical(x);
            if (ftz) r = flush(r);
            if (in.has("sat")) {
                if (fp::isNaN(fp::FP32, r) || (r & 0x80000000u)) r = 0;
                else if (asFloat(r) > 1.0f) r = 0x3f800000u;
            }
            return r;
        };

        if (op == "bra") {
            auto it = k.labels.find(ops.at(0).symbol);
            if (it == k.labels.end()) fail(in, "unknown label");
            t.pc = it->second;
            return true;
        }
        if (op == "ret" || op == "exit") {
            t.state = ThreadState::Exited;
            return false;
        }
        if (op == "bar" || op == "barrier") {
            if (!in.has("sync") || ops.size() != 1 || v(0) != 0) fail(in, "only bar.sync 0 is supported");
            t.state = ThreadState::AtBar;
            ++t.pc;
            return false;
        }
        if (op == "shfl" || op == "vote") {
            t.state = ThreadState::AtCollective;
            return false; // resolved for the whole warp by collective()
        }

        ++t.pc;
        if (op == "mov") {
            need(2);
            d(v(1));
        } else if (op == "cvta") {
            need(2);
            uint32_t x = v(1);
            const bool to = in.has("to");
            if (in.has("shared")) x = to ? x - SHARED_WINDOW : x + SHARED_WINDOW;
            else if (in.has("local")) x = to ? x - LOCAL_WINDOW : x + LOCAL_WINDOW;
            d(x);
        } else if (op == "ld" || op == "st") {
            const std::string space = spaceOf(in);
            const unsigned bytes = ptx::typeBytes(ty);
            if (in.has("v2") || in.has("v4") || bytes == 0 || bytes > 4) fail(in, "unsupported load/store width");
            if (op == "ld") {
                need(2);
                uint8_t *p = at(in, t, space, ops[1], bytes);
                uint32_t x = 0;
                std::memcpy(&x, p, bytes);
                if (ptx::isSigned(ty) && bytes < 4) x = bytes == 1 ? uint32_t(int32_t(int8_t(x))) : uint32_t(int32_t(int16_t(x)));
                d(x);
            } else {
                need(2);
                if (space == "param") fail(in, "store to parameters");
                uint8_t *p = at(in, t, space, ops[0], bytes);
                const uint32_t x = v(1);
                std::memcpy(p, &x, bytes);
            }
        } else if (op == "atom" || op == "red") {
            const std::string space = spaceOf(in);
            const bool isAtom = op == "atom";
            const Operand &addr = ops.at(isAtom ? 1 : 0);
            if (ptx::typeBytes(ty) != 4) fail(in, "only 32-bit atomics are supported");
            uint8_t *p = at(in, t, space, addr, 4);
            uint32_t old;
            std::memcpy(&old, p, 4);
            const uint32_t x = v(isAtom ? 2 : 1);
            uint32_t r = old;
            if (in.has("add")) r = ty == Type::F32 ? uint32_t(fp::add(fp::FP32, old, x).bits) : old + x;
            else if (in.has("min")) r = ptx::isSigned(ty) ? uint32_t(std::min(int32_t(old), int32_t(x))) : std::min(old, x);
            else if (in.has("max")) r = ptx::isSigned(ty) ? uint32_t(std::max(int32_t(old), int32_t(x))) : std::max(old, x);
            else if (in.has("inc")) r = old >= x ? 0 : old + 1;
            else if (in.has("dec")) r = (old == 0 || old > x) ? x : old - 1;
            else if (in.has("and")) r = old & x;
            else if (in.has("or")) r = old | x;
            else if (in.has("xor")) r = old ^ x;
            else if (in.has("exch")) r = x;
            else if (in.has("cas")) r = old == x ? v(3) : old;
            else fail(in, "unsupported atomic operation");
            std::memcpy(p, &r, 4);
            if (isAtom) d(old);
        } else if (op == "setp") {
            const uint32_t a = v(1), b = v(2);
            bool r = false;
            const std::string &c = in.mods.at(0);
            if (ptx::isFloat(ty)) {
                const float fa = asFloat(fin(a)), fb = asFloat(fin(b));
                const bool un = std::isnan(fa) || std::isnan(fb);
                if (c == "eq") r = !un && fa == fb;
                else if (c == "ne") r = !un && fa != fb;
                else if (c == "lt") r = !un && fa < fb;
                else if (c == "le") r = !un && fa <= fb;
                else if (c == "gt") r = !un && fa > fb;
                else if (c == "ge") r = !un && fa >= fb;
                else if (c == "equ") r = un || fa == fb;
                else if (c == "neu") r = un || fa != fb;
                else if (c == "ltu") r = un || fa < fb;
                else if (c == "leu") r = un || fa <= fb;
                else if (c == "gtu") r = un || fa > fb;
                else if (c == "geu") r = un || fa >= fb;
                else if (c == "num") r = !un;
                else if (c == "nan") r = un;
                else fail(in, "unknown comparison " + c);
            } else {
                const bool s = ptx::isSigned(ty);
                const int64_t ia = s ? int64_t(int32_t(a)) : int64_t(a), ib = s ? int64_t(int32_t(b)) : int64_t(b);
                if (c == "eq") r = a == b;
                else if (c == "ne") r = a != b;
                else if (c == "lt") r = ia < ib;
                else if (c == "le") r = ia <= ib;
                else if (c == "gt") r = ia > ib;
                else if (c == "ge") r = ia >= ib;
                else if (c == "lo") r = a < b;
                else if (c == "ls") r = a <= b;
                else if (c == "hi") r = a > b;
                else if (c == "hs") r = a >= b;
                else fail(in, "unknown comparison " + c);
            }
            if (in.mods.size() >= 2 && (in.mods[1] == "and" || in.mods[1] == "or" || in.mods[1] == "xor")) {
                const bool q = v(3) != 0;
                r = in.mods[1] == "and" ? (r && q) : in.mods[1] == "or" ? (r || q) : (r != q);
            }
            d(r);
        } else if (op == "selp") {
            need(4);
            d(v(3) ? v(1) : v(2));
        } else if (ty == Type::Pred && (op == "and" || op == "or" || op == "xor" || op == "not")) {
            const bool a = v(1) != 0, b = op == "not" ? false : v(2) != 0;
            d(op == "and" ? (a && b) : op == "or" ? (a || b) : op == "xor" ? (a != b) : !a);
        } else if (ty == Type::F32) {
            const auto rm = roundingOf(in);
            if (op == "add") d(fout(fp::add(fp::FP32, fin(v(1)), fin(v(2)), rm).bits));
            else if (op == "sub") d(fout(fp::subtract(fp::FP32, fin(v(1)), fin(v(2)), rm).bits));
            else if (op == "mul") d(fout(fp::multiply(fp::FP32, fin(v(1)), fin(v(2)), rm).bits));
            else if (op == "fma" || op == "mad") d(fout(fp::fusedMultiplyAdd(fp::FP32, fin(v(1)), fin(v(2)), fin(v(3)), rm).bits));
            else if (op == "div") {
                if (!in.has("rn") && !in.has("rz") && !in.has("rm") && !in.has("rp")) fail(in, "only IEEE-rounded division is supported");
                d(fout(fp::divide(fp::FP32, fin(v(1)), fin(v(2)), rm).bits));
            } else if (op == "sqrt") {
                if (!in.has("rn") && !in.has("rz") && !in.has("rm") && !in.has("rp")) fail(in, "only IEEE-rounded square root is supported");
                d(fout(fp::squareRoot(fp::FP32, fin(v(1)), rm).bits));
            } else if (op == "max") d(fout(fp::maximum(fp::FP32, fin(v(1)), fin(v(2))).bits));
            else if (op == "min") d(fout(fp::minimum(fp::FP32, fin(v(1)), fin(v(2))).bits));
            else if (op == "neg") d(v(1) ^ 0x80000000u);
            else if (op == "abs") d(v(1) & 0x7fffffffu);
            else fail(in, "unsupported FP32 instruction");
        } else if (op == "cvt") {
            const Type to = ptx::typeFromName(in.mods.at(in.mods.size() - 2)).value_or(Type::None);
            const Type from = ty;
            const uint32_t x = v(1);
            if (ptx::isFloat(to) && !ptx::isFloat(from)) {
                const auto rm = roundingOf(in);
                const uint32_t ext = ptx::typeBytes(from) == 4 ? x
                                     : ptx::isSigned(from) ? (ptx::typeBytes(from) == 1 ? uint32_t(int32_t(int8_t(x))) : uint32_t(int32_t(int16_t(x))))
                                                           : x;
                d(uint32_t((ptx::isSigned(from) ? fp::fromInt32(fp::FP32, int32_t(ext), rm) : fp::fromUint32(fp::FP32, ext, rm)).bits));
            } else if (!ptx::isFloat(to) && ptx::isFloat(from)) {
                const auto rm = roundingOf(in, fp::Rounding::TowardZero);
                const uint32_t f = in.has("ftz") ? flush(x) : x;
                uint32_t r = 0;
                if (!fp::isNaN(fp::FP32, f)) {
                    const unsigned bytes = ptx::typeBytes(to);
                    if (ptx::isSigned(to)) {
                        const int64_t lo = bytes == 1 ? -128 : bytes == 2 ? -32768 : INT32_MIN;
                        const int64_t hi = bytes == 1 ? 127 : bytes == 2 ? 32767 : INT32_MAX;
                        r = uint32_t(int32_t(std::clamp<int64_t>(int32_t(fp::toInt32(fp::FP32, f, rm).bits), lo, hi)));
                    } else {
                        const uint64_t hi = bytes == 1 ? 255 : bytes == 2 ? 65535 : UINT32_MAX;
                        r = uint32_t(std::min<uint64_t>(uint32_t(fp::toUint32(fp::FP32, f, rm).bits), hi));
                    }
                }
                d(r);
            } else if (!ptx::isFloat(to) && !ptx::isFloat(from)) {
                const unsigned fb = ptx::typeBytes(from);
                uint32_t r = fb == 1 ? (ptx::isSigned(from) ? uint32_t(int32_t(int8_t(x))) : (x & 0xff))
                             : fb == 2 ? (ptx::isSigned(from) ? uint32_t(int32_t(int16_t(x))) : (x & 0xffff))
                                       : x;
                d(r);
            } else {
                fail(in, "unsupported float-to-float conversion");
            }
        } else {
            // 32-bit (and 16-bit) integer instructions.
            const bool s = ptx::isSigned(ty);
            const uint32_t a = ops.size() > 1 ? v(1) : 0;
            const uint32_t b = ops.size() > 2 ? v(2) : 0;
            if (op == "add") d(a + b);
            else if (op == "sub") d(a - b);
            else if (op == "mul") {
                if (in.has("wide")) {
                    if (ptx::typeBytes(ty) != 2) fail(in, "only 16-bit mul.wide is supported");
                    d(s ? uint32_t(int32_t(int16_t(a)) * int32_t(int16_t(b))) : (a & 0xffff) * (b & 0xffff));
                } else if (in.has("hi")) {
                    d(s ? uint32_t(uint64_t(int64_t(int32_t(a)) * int32_t(b)) >> 32) : uint32_t((uint64_t(a) * b) >> 32));
                } else {
                    d(a * b);
                }
            } else if (op == "mad") {
                if (!in.has("lo")) fail(in, "only mad.lo is supported");
                d(a * b + v(3));
            } else if (op == "div") d(s ? uint32_t(divideSigned(int32_t(a), int32_t(b))) : divideUnsigned(a, b));
            else if (op == "rem") d(s ? uint32_t(remainderSigned(int32_t(a), int32_t(b))) : remainderUnsigned(a, b));
            else if (op == "neg") d(0u - a);
            else if (op == "abs") d(int32_t(a) < 0 ? 0u - a : a);
            else if (op == "min") d(s ? uint32_t(std::min(int32_t(a), int32_t(b))) : std::min(a, b));
            else if (op == "max") d(s ? uint32_t(std::max(int32_t(a), int32_t(b))) : std::max(a, b));
            else if (op == "and") d(a & b);
            else if (op == "or") d(a | b);
            else if (op == "xor") d(a ^ b);
            else if (op == "not") d(~a);
            else if (op == "shl") d(b >= 32 ? 0u : a << b);
            else if (op == "shr") {
                if (s) d(uint32_t(int32_t(a) >> std::min(b, 31u)));
                else d(b >= 32 ? 0u : a >> b);
            } else if (op == "popc") d(uint32_t(std::popcount(a)));
            else if (op == "clz") d(uint32_t(std::countl_zero(a)));
            else if (op == "membar" || op == "fence") {
            } else fail(in, "unsupported instruction");
        }
        return true;
    }

    // Warp-wide shfl.sync / vote.sync for the threads of one warp waiting at one instruction.
    bool collective(std::vector<ThreadState> &threads, std::vector<ThreadState *> &warp) {
        std::vector<ThreadState *> waiting;
        size_t pc = SIZE_MAX;
        for (auto *t : warp)
            if (t->state == ThreadState::AtCollective) {
                if (pc == SIZE_MAX) pc = t->pc;
                if (t->pc == pc) waiting.push_back(t);
            }
        if (waiting.empty()) return false;
        const ptx::Instruction &in = k.body[pc];
        const uint32_t mask = value(in, *waiting[0], in.operands.back());
        for (auto *t : warp)
            if ((mask >> t->lane & 1) && t->state != ThreadState::Exited && !(t->state == ThreadState::AtCollective && t->pc == pc))
                return false; // a member has not arrived yet
        for (auto *t : waiting)
            if (!(mask >> t->lane & 1)) fail(in, "a thread not in the member mask executes a warp-wide instruction");
        (void)threads;
        std::vector<uint32_t> laneValue(opt.warpSize, 0);
        std::vector<bool> present(opt.warpSize, false);
        if (in.op == "shfl") {
            for (auto *t : waiting) {
                laneValue[t->lane] = value(in, *t, in.operands[1]);
                present[t->lane] = true;
            }
            for (auto *t : waiting) {
                const uint32_t b = value(in, *t, in.operands[2]) & 0x1f, c = value(in, *t, in.operands[3]);
                const uint32_t cval = c & 0x1f, segmask = (c >> 8) & 0x1f, lane = t->lane;
                const uint32_t maxLane = (lane & segmask) | (cval & ~segmask), minLane = lane & segmask;
                int64_t j;
                bool p;
                if (in.has("idx")) { j = minLane | (b & ~segmask); p = j <= maxLane; }
                else if (in.has("up")) { j = int64_t(lane) - b; p = j >= maxLane; }
                else if (in.has("down")) { j = int64_t(lane) + b; p = j <= maxLane; }
                else { j = lane ^ b; p = j <= maxLane; }
                if (!p || j < 0 || j >= int64_t(opt.warpSize) || !present[j]) j = lane;
                set(*t, in.operands[0], laneValue[j]);
            }
        } else { // vote.sync
            uint32_t ballot = 0;
            bool all = true, any = false;
            for (auto *t : waiting) {
                const bool pv = value(in, *t, in.operands[1]) != 0;
                if (pv) ballot |= 1u << t->lane;
                all = all && pv;
                any = any || pv;
            }
            for (auto *t : waiting) {
                if (in.has("ballot")) set(*t, in.operands[0], ballot);
                else if (in.has("all")) set(*t, in.operands[0], all);
                else if (in.has("any")) set(*t, in.operands[0], any);
                else if (in.has("uni")) set(*t, in.operands[0], all || !any);
                else fail(in, "unsupported vote mode");
            }
        }
        for (auto *t : waiting) {
            t->state = ThreadState::Running;
            ++t->pc;
        }
        stats.threadInstructions += waiting.size();
        return true;
    }

    void runBlock() {
        const uint64_t n = launch.block.count();
        std::vector<ThreadState> threads(n);
        shared.assign(k.sharedBytes, 0);
        for (uint64_t i = 0; i < n; ++i) {
            auto &t = threads[i];
            t.r.assign(k.registers.size(), 0);
            t.local.assign(k.localBytes, 0);
            t.tid[0] = uint32_t(i % launch.block.x);
            t.tid[1] = uint32_t((i / launch.block.x) % launch.block.y);
            t.tid[2] = uint32_t(i / (uint64_t(launch.block.x) * launch.block.y));
            t.lane = unsigned(i % opt.warpSize);
            t.warp = unsigned(i / opt.warpSize);
        }
        std::vector<std::vector<ThreadState *>> warps((n + opt.warpSize - 1) / opt.warpSize);
        for (auto &t : threads) warps[t.warp].push_back(&t);
        for (;;) {
            bool progressed = false;
            for (auto &t : threads)
                while (t.state == ThreadState::Running) {
                    progressed = true;
                    if (!exec(t)) break;
                }
            for (auto &w : warps)
                while (collective(threads, w)) progressed = true;
            if (progressed) continue;
            bool anyLeft = false, allAtBar = true;
            for (auto &t : threads) {
                if (t.state == ThreadState::Exited) continue;
                anyLeft = true;
                if (t.state != ThreadState::AtBar) allAtBar = false;
            }
            if (!anyLeft) return;
            if (!allAtBar) throw SimulationError("PTX interpreter, kernel " + k.name + ": threads wait for each other forever");
            for (auto &t : threads)
                if (t.state == ThreadState::AtBar) t.state = ThreadState::Running;
        }
    }
};

} // namespace

InterpreterStats interpret(const ptx::Kernel &kernel, const KernelLaunch &launch, GlobalMemory &memory, const InterpreterOptions &options) {
    if (launch.block.count() == 0 || launch.grid.count() == 0) throw SimulationError("empty grid or block");
    Interp ip{kernel, launch, memory, options, {}, {}, {}};
    for (uint32_t z = 0; z < launch.grid.z; ++z)
        for (uint32_t y = 0; y < launch.grid.y; ++y)
            for (uint32_t x = 0; x < launch.grid.x; ++x) {
                ip.ctaid[0] = x;
                ip.ctaid[1] = y;
                ip.ctaid[2] = z;
                ip.runBlock();
            }
    return ip.stats;
}

} // namespace circuit::gpu
