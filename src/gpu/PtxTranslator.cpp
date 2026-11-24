#include "gpu/PtxTranslator.hpp"

#include "gpu/GpuReferenceSimulator.hpp"

#include <algorithm>
#include <climits>
#include <functional>
#include <map>
#include <set>
#include <sstream>

namespace circuit::gpu {
namespace {

using ptx::Operand;
using ptx::Type;

constexpr int VRZ = -1;  // RZ (or "no register")
constexpr int VR1 = -2;  // the stack pointer R1
constexpr int VPT = -1;  // PT (or "no predicate")

// One machine instruction with virtual registers and predicates.
struct VI {
    Op op = Op::NOP;
    uint32_t mods = 0;
    int rd = VRZ, ra = VRZ, rb = VRZ, rc = VRZ;
    BForm bForm = BForm::None;
    uint32_t b = 0; // Immediate value, or Constant bank << 16 | offset
    int guard = VPT;
    bool guardNeg = false;
    int pd = VPT, pd2 = VPT, ps = VPT, pq = VPT, pr = VPT;
    bool psNeg = false, pqNeg = false, prNeg = false;
    std::string target;   // label of a BRA/SSY/PBK/BSSY target; for SYNC/BRK the reconvergence label (analysis only)
    std::string comment;  // the PTX line
};

[[noreturn]] void fail(const ptx::Instruction &in, const std::string &what) {
    throw TranslationError("PTX line " + std::to_string(in.line) + " (" + in.text + "): " + what);
}

const OpInfo &info(Op op) { return *findOp(op); }

// Modifier bits for the named suffixes ("RZ", "FTZ", "GE", "U32", "AND").
uint32_t mods(Op op, std::initializer_list<const char *> names) {
    const OpInfo &oi = info(op);
    uint32_t m = 0;
    for (const char *n : names) {
        bool found = false;
        for (const auto &g : oi.groups)
            for (size_t v = 0; v < g.names.size() && !found; ++v)
                if (g.names[v] == n) {
                    m |= uint32_t(v) << g.offset;
                    found = true;
                }
        if (!found) throw TranslationError(std::string("internal: ") + oi.name + " has no modifier " + n);
    }
    return m;
}

uint32_t trail(Op op, uint32_t value) { return value << info(op).trailOffset; }

// ---------------------------------------------------------------- the CFG

struct Block {
    size_t begin = 0, end = 0; // PTX instructions [begin, end)
    std::string label;
    int branchTarget = -1;     // block of the terminating bra
    bool conditional = false;  // the bra is guarded
    int fallthrough = -1;      // next block when control falls through (or -1)
    bool returns = false;      // ends with an unguarded ret
    bool exitBlock = false;    // only an unguarded ret
};

struct Loop {
    int header = -1, preheader = -1, exit = -1; // exit: the single block outside the loop that its exit edges reach (-1: none)
    std::vector<bool> body;
    int parent = -1;
    unsigned barrier = 0;
    std::string stubLabel;
    std::string exitStub; // Pascal-style: where BRK leads when the exit also reconverges a branch
};

struct Region {
    int head, join;
    unsigned barrier = 0;
};

struct Translator {
    const ptx::Kernel &k;
    TranslateOptions opt;
    std::vector<Block> blocks;
    std::vector<std::vector<int>> succ, pred; // analysis edges; EXIT (a node index nb) for edges to exit blocks
    int nb = 0;
    std::vector<std::vector<bool>> dom; // dom[a][b]: a dominates b
    std::vector<Loop> loops;
    std::vector<int> innermost; // block -> innermost loop (-1)
    std::vector<Region> regions;
    std::vector<int> regionAt; // block -> region it heads (-1)

    // virtual registers
    int nextReg = 0, nextPred = 0;
    std::vector<int> ptxToVirtual; // PTX register -> virtual register or predicate
    std::vector<bool> ptxIsPred;

    Translator(const ptx::Kernel &kernel, TranslateOptions o) : k(kernel), opt(o) {}
    bool volta() const { return opt.binary == Binary::Volta; }

    // ---- CFG ----
    void buildBlocks() {
        if (k.body.empty()) throw TranslationError("kernel " + k.name + " is empty");
        std::set<size_t> leaders = {0};
        for (const auto &[name, at] : k.labels) leaders.insert(at);
        for (size_t i = 0; i < k.body.size(); ++i) {
            const auto &in = k.body[i];
            if (in.op == "bra" || (in.op == "ret" && in.guard < 0) || (in.op == "exit" && in.guard < 0)) leaders.insert(i + 1);
        }
        std::vector<size_t> starts(leaders.begin(), leaders.end());
        while (!starts.empty() && starts.back() >= k.body.size()) starts.pop_back();
        std::map<size_t, int> blockAt;
        for (size_t i = 0; i < starts.size(); ++i) {
            Block b;
            b.begin = starts[i];
            b.end = i + 1 < starts.size() ? starts[i + 1] : k.body.size();
            b.label = "BB" + std::to_string(i);
            blockAt[b.begin] = int(i);
            blocks.push_back(b);
        }
        // A label pointing at the end of the body would have no block.
        for (const auto &[name, at] : k.labels)
            if (at >= k.body.size()) throw TranslationError("label " + name + " at the end of the kernel");
        nb = int(blocks.size());
        for (int i = 0; i < nb; ++i) {
            Block &b = blocks[i];
            const auto &last = k.body[b.end - 1];
            if (last.op == "bra") {
                const auto &target = last.operands.at(0).symbol;
                b.branchTarget = blockAt.at(k.labels.at(target));
                b.conditional = last.guard >= 0;
                if (b.conditional) b.fallthrough = i + 1 < nb ? i + 1 : -1;
                if (b.conditional && b.fallthrough < 0) fail(last, "a conditional branch at the end of the kernel");
            } else if ((last.op == "ret" || last.op == "exit") && last.guard < 0) {
                b.returns = true;
            } else {
                if (i + 1 >= nb) fail(last, "the kernel ends without ret");
                b.fallthrough = i + 1;
            }
            b.exitBlock = b.returns && b.end - b.begin == 1;
        }
        succ.assign(nb + 1, {});
        pred.assign(nb + 1, {});
        auto edge = [&](int a, int t) {
            const int to = blocks[t].exitBlock ? nb : t;
            if (std::find(succ[a].begin(), succ[a].end(), to) == succ[a].end()) {
                succ[a].push_back(to);
                pred[to].push_back(a);
            }
        };
        for (int i = 0; i < nb; ++i) {
            if (blocks[i].branchTarget >= 0) edge(i, blocks[i].branchTarget);
            if (blocks[i].fallthrough >= 0) edge(i, blocks[i].fallthrough);
            if (blocks[i].returns) {
                succ[i].push_back(nb);
                pred[nb].push_back(i);
            }
        }
    }

    void dominators() {
        const int n = nb + 1;
        dom.assign(n, std::vector<bool>(n, true));
        for (int a = 0; a < n; ++a) dom[a][0] = a == 0;
        bool changed = true;
        while (changed) {
            changed = false;
            for (int b = 1; b < n; ++b) {
                std::vector<bool> d(n, true);
                bool any = false;
                for (int p : pred[b]) {
                    any = true;
                    for (int a = 0; a < n; ++a) d[a] = d[a] && dom[a][b == b ? p : p];
                }
                if (!any) std::fill(d.begin(), d.end(), false);
                d[b] = true;
                for (int a = 0; a < n; ++a)
                    if (dom[a][b] != d[a]) {
                        dom[a][b] = d[a];
                        changed = true;
                    }
            }
        }
    }
    bool dominates(int a, int b) const { return dom[a][b]; }

    void findLoops() {
        std::map<int, Loop> byHeader;
        for (int u = 0; u < nb; ++u)
            for (int h : succ[u])
                if (h < nb && dominates(h, u)) {
                    Loop &L = byHeader[h];
                    L.header = h;
                    if (L.body.empty()) L.body.assign(nb, false);
                    L.body[h] = true;
                    std::vector<int> stack = {u};
                    while (!stack.empty()) {
                        int x = stack.back();
                        stack.pop_back();
                        if (L.body[x]) continue;
                        L.body[x] = true;
                        for (int p : pred[x]) stack.push_back(p);
                    }
                }
        for (auto &[h, L] : byHeader) loops.push_back(L);
        // Irreducible flow: a retreating edge of a depth-first search whose
        // target does not dominate its source.
        {
            std::vector<int> state(nb, 0); // 0 new, 1 on the stack, 2 done
            std::function<void(int)> dfs = [&](int u) {
                state[u] = 1;
                for (int v : succ[u]) {
                    if (v >= nb) continue;
                    if (state[v] == 1 && !dominates(v, u)) fail(k.body[blocks[u].end - 1], "irreducible control flow");
                    if (state[v] == 0) dfs(v);
                }
                state[u] = 2;
            };
            dfs(0);
        }
        auto size = [](const Loop &L) { return std::count(L.body.begin(), L.body.end(), true); };
        std::sort(loops.begin(), loops.end(), [&](const Loop &a, const Loop &b) { return size(a) > size(b); });
        innermost.assign(nb, -1);
        for (size_t li = 0; li < loops.size(); ++li)
            for (int x = 0; x < nb; ++x)
                if (loops[li].body[x]) innermost[x] = int(li); // later (smaller) loops override
        for (size_t li = 0; li < loops.size(); ++li) {
            Loop &L = loops[li];
            for (size_t pj = 0; pj < li; ++pj)
                if (loops[pj].body[L.header]) L.parent = int(pj);
            for (int p : pred[L.header])
                if (!L.body[p]) {
                    if (L.preheader >= 0) fail(k.body[blocks[L.header].begin], "a loop entered from several places");
                    L.preheader = p;
                }
            if (L.preheader < 0) fail(k.body[blocks[L.header].begin], "a loop with no entry");
            for (int u = 0; u < nb; ++u)
                if (L.body[u])
                    for (int v : succ[u])
                        if (v < nb && !L.body[v]) {
                            if (L.exit >= 0 && L.exit != v) fail(k.body[blocks[u].end - 1], "a loop with several exit targets");
                            L.exit = v;
                        }
            if (L.exit >= 0 && L.parent >= 0 && !loops[L.parent].body[L.exit])
                fail(k.body[blocks[L.header].begin], "breaking out of two loops at once");
            L.stubLabel = "LOOP" + std::to_string(li);
        }
    }

    // The immediate post-dominator of block b within the graph of its
    // innermost loop (exit edges to SINK, edges back to the header to CONT),
    // or of the whole kernel (edges to exit blocks to SINK). Returns -1 when
    // it is not a block (the paths meet only by leaving or repeating).
    int reconvergence(int b) {
        const int L = innermost[b];
        const int n = nb + 2; // nb: SINK, nb + 1: CONT
        const int SINK = nb, CONT = nb + 1;
        auto in = [&](int x) { return L < 0 || loops[L].body[x]; };
        auto out = [&](int x) {
            std::vector<int> r;
            for (int v : succ[x]) {
                if (v == nb || !in(v)) r.push_back(SINK);
                else if (L >= 0 && v == loops[L].header) r.push_back(CONT);
                else r.push_back(v);
            }
            return r;
        };
        // Post-dominator sets: pdom[x] = {x} ∪ ∩ pdom[s] over successors.
        std::vector<std::vector<bool>> pdom(n, std::vector<bool>(n, true));
        for (int x : {SINK, CONT}) {
            std::fill(pdom[x].begin(), pdom[x].end(), false);
            pdom[x][x] = true;
        }
        bool changed = true;
        while (changed) {
            changed = false;
            for (int x = 0; x < nb; ++x) {
                if (!in(x)) continue;
                std::vector<bool> d(n, true);
                const auto s = out(x);
                for (int y : s)
                    for (int a = 0; a < n; ++a) d[a] = d[a] && pdom[y][a];
                if (s.empty()) std::fill(d.begin(), d.end(), false);
                d[x] = true;
                if (d != pdom[x]) {
                    pdom[x] = d;
                    changed = true;
                }
            }
        }
        // The immediate post-dominator: the strict post-dominator that all others post-dominate.
        int best = -1;
        for (int a = 0; a < nb; ++a) {
            if (a == b || !pdom[b][a]) continue;
            bool immediate = true;
            for (int c = 0; c < nb; ++c)
                if (c != b && c != a && pdom[b][c] && !pdom[a][c]) immediate = false;
            if (immediate) best = a;
        }
        return best;
    }

    bool inRegion(const Region &r, int x) const { return x != r.head && dominates(r.head, x) && !dominates(r.join, x); }

    void findRegions() {
        regionAt.assign(nb, -1);
        for (int b = 0; b < nb; ++b) {
            const Block &B = blocks[b];
            if (!B.conditional) continue;
            const int t = B.branchTarget, f = B.fallthrough;
            if (blocks[t].exitBlock || blocks[f].exitBlock) continue; // becomes a guarded EXIT
            const int L = innermost[b];
            if (L >= 0 && (!loops[L].body[t] || !loops[L].body[f])) continue; // a loop exit
            const int join = reconvergence(b);
            if (join < 0) continue;
            bool nested = false;
            for (const auto &r : regions)
                if (r.join == join && inRegion(r, b)) nested = true;
            if (nested) continue;
            regionAt[b] = int(regions.size());
            regions.push_back({b, join, 0});
        }
        // Convergence barriers (Volta-style) by nesting depth.
        auto depth = [&](int x, int exceptLoop, int exceptRegion) {
            unsigned d = 0;
            for (size_t li = 0; li < loops.size(); ++li)
                if (int(li) != exceptLoop && loops[li].exit >= 0 && loops[li].body[x]) ++d;
            for (size_t ri = 0; ri < regions.size(); ++ri)
                if (int(ri) != exceptRegion && inRegion(regions[ri], x)) ++d;
            return d;
        };
        for (size_t li = 0; li < loops.size(); ++li) loops[li].barrier = depth(loops[li].header, int(li), -1);
        for (size_t ri = 0; ri < regions.size(); ++ri) regions[ri].barrier = depth(regions[ri].head, -1, int(ri));
        for (const auto &L : loops)
            if (L.barrier >= NUM_CONVERGENCE_BARRIERS) throw TranslationError("control flow nested deeper than 16");
        for (const auto &r : regions)
            if (r.barrier >= NUM_CONVERGENCE_BARRIERS) throw TranslationError("control flow nested deeper than 16");
    }

    // The label control reaches block v by from u (a loop's header is reached
    // from outside the loop through its stub).
    std::string labelOf(int u, int v) const {
        for (const auto &L : loops)
            if (L.header == v && !(u >= 0 && L.body[u])) return L.stubLabel;
        return blocks[v].label;
    }

    // ---- instruction selection ----
    std::vector<VI> *out = nullptr;
    const ptx::Instruction *cur = nullptr;

    int newReg() { return nextReg++; }
    int newPred() { return nextPred++; }
    VI &emit(Op op) {
        out->push_back(VI{});
        VI &v = out->back();
        v.op = op;
        return v;
    }

    int vreg(const Operand &o) {
        if (ptxIsPred[o.reg]) fail(*cur, "a predicate where a value is expected");
        return ptxToVirtual[o.reg];
    }
    int vpred(const Operand &o) {
        if (o.kind != Operand::Kind::Register || !ptxIsPred[o.reg]) fail(*cur, "expected a predicate");
        return ptxToVirtual[o.reg];
    }

    uint32_t specialConstant(const std::string &s) const {
        const unsigned c = unsigned(s.back() - 'x');
        if (s.rfind("ntid.", 0) == 0) return CONST_BLOCK_DIM + 4 * c;
        if (s.rfind("nctaid.", 0) == 0) return CONST_GRID_DIM + 4 * c;
        return UINT32_MAX;
    }
    int specialRegister(const std::string &s) const {
        if (s == "laneid") return int(SpecialRegister::LaneId);
        if (s == "tid.x") return int(SpecialRegister::TidX);
        if (s == "tid.y") return int(SpecialRegister::TidY);
        if (s == "tid.z") return int(SpecialRegister::TidZ);
        if (s == "ctaid.x") return int(SpecialRegister::CtaIdX);
        if (s == "ctaid.y") return int(SpecialRegister::CtaIdY);
        if (s == "ctaid.z") return int(SpecialRegister::CtaIdZ);
        return -1;
    }

    // Puts an operand into VI's B slot (register, immediate or constant).
    void setB(VI &v, const Operand &o, bool negate = false) {
        switch (o.kind) {
        case Operand::Kind::Register:
            v.bForm = BForm::Register;
            v.rb = vreg(o);
            return;
        case Operand::Kind::Immediate:
            v.bForm = BForm::Immediate;
            v.b = negate ? (o.isFloatLiteral ? uint32_t(o.value) ^ 0x80000000u : 0u - uint32_t(o.value)) : uint32_t(o.value);
            return;
        case Operand::Kind::Special:
            if (uint32_t c = specialConstant(o.special); c != UINT32_MAX) {
                v.bForm = BForm::Constant;
                v.b = c;
                return;
            }
            v.bForm = BForm::Register;
            v.rb = reg(o);
            return;
        case Operand::Kind::Symbol:
            if (auto s = k.sharedVariable(o.symbol)) {
                v.bForm = BForm::Immediate;
                v.b = s->offset;
                return;
            }
            v.bForm = BForm::Register;
            v.rb = reg(o);
            return;
        default: fail(*cur, "bad operand");
        }
    }

    // A register holding the operand's value (materialized if needed).
    int reg(const Operand &o) {
        if (o.kind == Operand::Kind::Register) return vreg(o);
        const int r = newReg();
        if (o.kind == Operand::Kind::Special) {
            const int sr = specialRegister(o.special);
            if (sr >= 0) {
                VI &v = emit(Op::S2R);
                v.rd = r;
                v.mods = uint32_t(sr);
                return r;
            }
            if (specialConstant(o.special) == UINT32_MAX) fail(*cur, "unsupported special register %" + o.special);
        }
        if (o.kind == Operand::Kind::Symbol) {
            if (auto l = k.localVariable(o.symbol)) {
                VI &v = emit(Op::IADD3);
                v.rd = r;
                v.ra = VR1;
                v.bForm = BForm::Immediate;
                v.b = l->offset;
                return r;
            }
            if (!k.sharedVariable(o.symbol)) fail(*cur, "unknown symbol " + o.symbol);
        }
        VI &v = emit(Op::MOV);
        v.rd = r;
        setB(v, o);
        return r;
    }
    bool isImm(const Operand &o) const { return o.kind == Operand::Kind::Immediate; }

    // Memory address: base register (or RZ/R1) and offset.
    void address(VI &v, const Operand &o, const std::string &space) {
        if (o.kind != Operand::Kind::Address) fail(*cur, "expected an address");
        v.bForm = BForm::Immediate;
        int64_t off = o.value;
        if (o.reg >= 0) v.ra = vreg(Operand{Operand::Kind::Register, o.reg});
        else if (!o.symbol.empty()) {
            if (auto s = k.sharedVariable(o.symbol)) {
                if (space != "shared") fail(*cur, "a shared variable in another state space");
                off += s->offset;
            } else if (auto l = k.localVariable(o.symbol)) {
                if (space != "local") fail(*cur, "a local variable in another state space");
                off += l->offset;
                v.ra = VR1;
            } else {
                fail(*cur, "unknown symbol " + o.symbol);
            }
        }
        v.b = uint32_t(int32_t(off));
    }

    static const char *sizeName(Type t) {
        switch (t) {
        case Type::U8: case Type::B8: return "U8";
        case Type::S8: return "S8";
        case Type::U16: case Type::B16: return "U16";
        case Type::S16: return "S16";
        default: return "32";
        }
    }
    static const char *intTypeName(Type t) {
        switch (t) {
        case Type::S8: return "S8";
        case Type::U8: case Type::B8: return "U8";
        case Type::S16: return "S16";
        case Type::U16: case Type::B16: return "U16";
        case Type::S32: return "S32";
        default: return "U32";
        }
    }
    const char *roundingName(const ptx::Instruction &in, const char *deflt) const {
        if (in.has("rn") || in.has("rni")) return "RN";
        if (in.has("rz")) return "RZ";
        if (in.has("rzi")) return "TRUNC";
        if (in.has("rm") || in.has("rmi")) return "RM";
        if (in.has("rp") || in.has("rpi")) return "RP";
        return deflt;
    }

    void lop3(int rd, int ra, const Operand *b, uint32_t bImm, int rc, uint32_t lut) {
        VI &v = emit(Op::LOP3);
        v.rd = rd;
        v.ra = ra;
        if (b) setB(v, *b);
        else {
            v.bForm = BForm::Immediate;
            v.b = bImm;
        }
        v.rc = rc;
        v.mods = trail(Op::LOP3, lut);
    }

    // Unsigned 32-bit division: q = n / d, r = n % d (d == 0: q = 0xffffffff, r = n).
    void divideUnsigned(int n, int d, int q, int r) {
        const int f = newReg(), inv = newReg(), nd = newReg(), e = newReg(), rem = r >= 0 ? r : newReg();
        const int p = newPred();
        auto alu = [&](Op op, int rd, int ra, BForm bf, uint32_t b, int rb, int rc, uint32_t m) -> VI & {
            VI &v = emit(op);
            v.rd = rd;
            v.ra = ra;
            v.bForm = bf;
            v.b = b;
            v.rb = rb;
            v.rc = rc;
            v.mods = m;
            return v;
        };
        alu(Op::I2F, f, VRZ, BForm::Register, 0, d, VRZ, mods(Op::I2F, {"U32", "RP"}));
        alu(Op::MUFU, f, VRZ, BForm::Register, 0, f, VRZ, mods(Op::MUFU, {"RCP"}));
        alu(Op::IADD3, f, f, BForm::Immediate, 0x0ffffffe, VRZ, VRZ, 0);
        alu(Op::F2I, inv, VRZ, BForm::Register, 0, f, VRZ, mods(Op::F2I, {"U32", "TRUNC"}));
        alu(Op::IADD3, nd, d, BForm::Register, 0, VRZ, VRZ, 1); // -d
        alu(Op::IMAD, e, nd, BForm::Register, 0, inv, VRZ, 0);
        alu(Op::IMAD, inv, inv, BForm::Register, 0, e, inv, mods(Op::IMAD, {"HI", "U32"}));
        alu(Op::IMAD, q, inv, BForm::Register, 0, n, VRZ, mods(Op::IMAD, {"HI", "U32"}));
        alu(Op::IMAD, rem, q, BForm::Register, 0, nd, n, 0);
        for (int i = 0; i < 2; ++i) {
            VI &c = emit(Op::ISETP);
            c.pd = p;
            c.ra = rem;
            c.bForm = BForm::Register;
            c.rb = d;
            c.mods = mods(Op::ISETP, {"GE", "U32", "AND"});
            alu(Op::IADD3, rem, rem, BForm::Register, 0, nd, VRZ, 0).guard = p;
            alu(Op::IADD3, q, q, BForm::Immediate, 1, VRZ, VRZ, 0).guard = p;
        }
        VI &z = emit(Op::ISETP);
        z.pd = p;
        z.ra = d;
        z.bForm = BForm::Register;
        z.rb = VRZ;
        z.mods = mods(Op::ISETP, {"EQ", "U32", "AND"});
        alu(Op::MOV, q, VRZ, BForm::Immediate, 0xffffffffu, VRZ, VRZ, 0).guard = p;
        if (r >= 0) alu(Op::MOV, r, VRZ, BForm::Register, 0, n, VRZ, 0).guard = p;
    }

    void divide(const ptx::Instruction &in, bool remainder) {
        const Type ty = in.type();
        if (ptx::typeBytes(ty) != 4) fail(in, "only 32-bit integer division is supported");
        const int d = vregOrNew(in.operands.at(0));
        const int n = reg(in.operands.at(1)), dv = reg(in.operands.at(2));
        if (!ptx::isSigned(ty)) {
            if (remainder) {
                const int q = newReg();
                divideUnsigned(n, dv, q, d);
            } else {
                divideUnsigned(n, dv, d, -1);
            }
            return;
        }
        // Signed: divide the magnitudes, then apply the signs.
        const int pn = newPred(), pdv = newPred(), na = newReg(), da = newReg(), t = newReg();
        auto absval = [&](int src, int p, int dst) {
            VI &c = emit(Op::ISETP);
            c.pd = p;
            c.ra = src;
            c.bForm = BForm::Register;
            c.rb = VRZ;
            c.mods = mods(Op::ISETP, {"LT", "AND"});
            VI &neg = emit(Op::IADD3);
            neg.rd = t;
            neg.ra = src;
            neg.mods = 1;
            neg.bForm = BForm::Register;
            neg.rb = VRZ;
            VI &s = emit(Op::SEL);
            s.rd = dst;
            s.ra = t;
            s.bForm = BForm::Register;
            s.rb = src;
            s.ps = p;
        };
        absval(n, pn, na);
        absval(dv, pdv, da);
        const int uq = newReg(), ur = newReg();
        divideUnsigned(na, da, uq, ur);
        const int sign = remainder ? pn : newPred();
        if (!remainder) {
            VI &x = emit(Op::PLOP3);
            x.pd = sign;
            x.ps = pn;
            x.pq = pdv;
            x.mods = trail(Op::PLOP3, 0x28); // a != b (third input PT)
        }
        const int mag = remainder ? ur : uq;
        VI &neg = emit(Op::IADD3);
        neg.rd = t;
        neg.ra = mag;
        neg.mods = 1;
        neg.bForm = BForm::Register;
        neg.rb = VRZ;
        VI &s = emit(Op::SEL);
        s.rd = d;
        s.ra = t;
        s.bForm = BForm::Register;
        s.rb = mag;
        s.ps = sign;
    }

    int vregOrNew(const Operand &o) {
        if (o.kind != Operand::Kind::Register) fail(*cur, "expected a destination register");
        return vreg(o);
    }

    void select(const ptx::Instruction &in) {
        cur = &in;
        const size_t before = out->size();
        const auto &o = in.operands;
        const std::string &op = in.op;
        const Type ty = in.type();
        auto dst = [&]() { return vregOrNew(o.at(0)); };
        auto need = [&](size_t n) {
            if (o.size() != n) fail(in, "expected " + std::to_string(n) + " operands");
        };

        if (op == "ret" || op == "exit") {
            emit(Op::EXIT);
        } else if (op == "mov") {
            need(2);
            if (ty == Type::Pred) {
                VI &v = emit(Op::PLOP3);
                v.pd = vpred(o[0]);
                v.ps = vpred(o[1]);
                v.psNeg = o[1].negated;
                v.mods = trail(Op::PLOP3, 0xf0);
            } else if (o[1].kind == Operand::Kind::Special && specialRegister(o[1].special) >= 0) {
                VI &v = emit(Op::S2R);
                v.rd = dst();
                v.mods = uint32_t(specialRegister(o[1].special));
            } else if (o[1].kind == Operand::Kind::Symbol && k.localVariable(o[1].symbol)) {
                VI &v = emit(Op::IADD3);
                v.rd = dst();
                v.ra = VR1;
                v.bForm = BForm::Immediate;
                v.b = k.localVariable(o[1].symbol)->offset;
            } else {
                VI &v = emit(Op::MOV);
                v.rd = dst();
                setB(v, o[1]);
            }
        } else if (op == "ld" && in.has("param")) {
            need(2);
            const auto &a = o[1];
            const auto *p = k.param(a.symbol);
            if (!p || a.reg >= 0) fail(in, "unsupported parameter address");
            if (ptx::typeBytes(ty) != 4) fail(in, "only 32-bit parameters are supported");
            VI &v = emit(Op::MOV);
            v.rd = dst();
            v.bForm = BForm::Constant;
            v.b = CONST_PARAMS + p->offset + uint32_t(a.value);
        } else if (op == "cvta") {
            need(2);
            VI &v = emit(Op::IADD3);
            v.rd = dst();
            v.ra = reg(o[1]);
            v.bForm = BForm::Immediate;
            const bool to = in.has("to");
            uint32_t window = 0;
            if (in.has("shared")) window = SHARED_WINDOW;
            else if (in.has("local")) window = LOCAL_WINDOW;
            v.b = to ? 0u - window : window;
        } else if (op == "ld" || op == "st") {
            std::string space;
            for (const char *s : {"global", "shared", "local"})
                if (in.has(s)) space = s;
            if (in.has("v2") || in.has("v4") || ptx::typeBytes(ty) > 4 || ptx::typeBytes(ty) == 0) fail(in, "unsupported load/store width");
            const Op mop = op == "ld" ? (space == "global" ? Op::LDG : space == "shared" ? Op::LDS : space == "local" ? Op::LDL : Op::LD)
                                      : (space == "global" ? Op::STG : space == "shared" ? Op::STS : space == "local" ? Op::STL : Op::ST);
            if (op == "ld") {
                need(2);
                const int rd = dst();
                VI &v = emit(mop);
                v.rd = rd;
                address(v, o[1], space);
                v.mods = mods(mop, {sizeName(ty)});
            } else {
                need(2);
                const int data = reg(o[1]);
                VI &v = emit(mop);
                address(v, o[0], space);
                v.rc = data;
                v.mods = mods(mop, {sizeName(ty)});
            }
        } else if (op == "atom" || op == "red") {
            const bool isAtom = op == "atom";
            std::string space = in.has("shared") ? "shared" : "global";
            if (!in.has("global") && !in.has("shared")) fail(in, "generic atomics are not supported");
            const char *aop = nullptr;
            for (const char *n : {"add", "min", "max", "inc", "dec", "and", "or", "xor", "exch"})
                if (in.has(n)) aop = n;
            if (!aop) fail(in, "unsupported atomic operation");
            std::string upper(aop);
            for (auto &c : upper) c = char(std::toupper(static_cast<unsigned char>(c)));
            const char *type = ty == Type::F32 ? "F32" : ptx::isSigned(ty) ? "S32" : "U32";
            if (ptx::typeBytes(ty) != 4) fail(in, "only 32-bit atomics are supported");
            const int value = reg(o.at(isAtom ? 2 : 1));
            const Op mop = !isAtom ? Op::RED : space == "shared" ? Op::ATOMS : Op::ATOMG;
            if (!isAtom && space == "shared") fail(in, "red.shared is not supported");
            VI &v = emit(mop);
            if (isAtom) v.rd = dst();
            address(v, o.at(isAtom ? 1 : 0), space);
            v.rc = value;
            v.mods = mods(mop, {upper.c_str(), type});
        } else if (op == "bar" || op == "barrier") {
            if (!in.has("sync") || o.size() != 1 || !isImm(o[0]) || o[0].value != 0) fail(in, "only bar.sync 0 is supported");
            VI &v = emit(Op::BAR);
            v.mods = mods(Op::BAR, {"SYNC"});
            v.bForm = BForm::Immediate;
            v.b = 0;
        } else if (op == "shfl") {
            need(5);
            if (!isImm(o[4]) || uint32_t(o[4].value) != 0xffffffffu) fail(in, "only the full member mask is supported");
            if (!isImm(o[3]) || o[3].value < 0 || o[3].value > 0x1fff) fail(in, "the clamp operand must be an immediate");
            if (volta()) warpsync();
            const char *mode = in.has("up") ? "UP" : in.has("down") ? "DOWN" : in.has("bfly") ? "BFLY" : "IDX";
            const int a = reg(o[1]);
            VI &v = emit(Op::SHFL);
            v.rd = dst();
            v.ra = a;
            setB(v, o[2]);
            v.mods = mods(Op::SHFL, {mode}) | trail(Op::SHFL, uint32_t(o[3].value));
        } else if (op == "vote") {
            need(3);
            if (!isImm(o[2]) || uint32_t(o[2].value) != 0xffffffffu) fail(in, "only the full member mask is supported");
            if (volta()) warpsync();
            VI &v = emit(Op::VOTE);
            v.ps = vpred(o[1]);
            v.psNeg = o[1].negated;
            if (in.has("ballot")) {
                v.rd = dst();
                v.mods = mods(Op::VOTE, {"ANY"});
            } else {
                v.pd = vpred(o[0]);
                v.mods = mods(Op::VOTE, {in.has("all") ? "ALL" : in.has("any") ? "ANY" : "EQ"});
            }
        } else if (op == "membar" || op == "fence") {
            VI &v = emit(Op::MEMBAR);
            v.mods = mods(Op::MEMBAR, {in.has("cta") ? "CTA" : "GPU"});
        } else if (op == "wmma") {
            wmma(in);
        } else if (op == "setp") {
            setp(in);
        } else if (op == "selp") {
            need(4);
            int a = reg(o[1]);
            VI &v = emit(Op::SEL);
            v.rd = dst();
            v.ra = a;
            setB(v, o[2]);
            v.ps = vpred(o[3]);
            v.psNeg = o[3].negated;
        } else if (ty == Type::Pred && (op == "and" || op == "or" || op == "xor" || op == "not")) {
            VI &v = emit(Op::PLOP3);
            v.pd = vpred(o.at(0));
            v.ps = vpred(o.at(1));
            v.psNeg = o[1].negated;
            if (op != "not") {
                v.pq = vpred(o.at(2));
                v.pqNeg = o[2].negated;
            }
            const uint32_t lut = op == "and" ? 0x80 : op == "or" ? 0xa8 : op == "xor" ? 0x28 : 0x08; // inputs (a, b, PT); unused b is PT
            v.mods = trail(Op::PLOP3, lut);
        } else if (ty == Type::F32) {
            floatOp(in);
        } else if (op == "cvt") {
            convert(in);
        } else if (op == "div" || op == "rem") {
            divide(in, op == "rem");
        } else {
            integerOp(in);
        }
        // The PTX guard applies to every instruction emitted for it.
        if (in.guard >= 0) {
            for (size_t i = before; i < out->size(); ++i) {
                VI &v = (*out)[i];
                if (v.guard != VPT) fail(in, "a guarded instruction that needs guarded steps of its own");
                v.guard = ptxToVirtual[in.guard];
                v.guardNeg = in.guardNegated;
            }
        }
        if (out->size() > before) (*out)[before].comment = in.text;
    }

    // ---- wmma (stage 11): the fragment layout of GpuTensorStep.hpp ----
    // A fragment {%r1, %r2, ...}: its virtual registers.
    std::vector<int> fragment(const Operand &o, size_t n) {
        if (o.kind != Operand::Kind::Symbol || o.symbol.size() < 2 || o.symbol.front() != '{' || o.symbol.back() != '}')
            fail(*cur, "expected a fragment {...}");
        std::vector<int> regs;
        std::stringstream s(o.symbol.substr(1, o.symbol.size() - 2));
        std::string name;
        while (std::getline(s, name, ',')) {
            const size_t a = name.find_first_not_of(" \t"), b = name.find_last_not_of(" \t");
            if (a == std::string::npos) fail(*cur, "an empty fragment element");
            name = name.substr(a, b - a + 1);
            const auto it = k.registerIndex.find(name);
            if (it == k.registerIndex.end() || ptxIsPred[it->second]) fail(*cur, "unknown fragment register " + name);
            regs.push_back(ptxToVirtual[it->second]);
        }
        if (regs.size() != n) fail(*cur, "expected a fragment of " + std::to_string(n) + " registers");
        return regs;
    }
    int shiftBy(int a, unsigned n, bool left) {
        const int r = newReg();
        VI &v = emit(Op::SHF);
        v.rd = r;
        v.ra = a;
        v.bForm = BForm::Immediate;
        v.b = n;
        v.mods = mods(Op::SHF, {left ? "L" : "R", "U32"});
        return r;
    }
    int andWith(int a, uint32_t m) {
        const int r = newReg();
        lop3(r, a, nullptr, m, VRZ, 0xc0);
        return r;
    }
    // a * b + c, b a register or (bReg < 0) the immediate bImm.
    int multiplyAdd(int a, int bReg, uint32_t bImm, int c) {
        const int r = newReg();
        VI &v = emit(Op::IMAD);
        v.rd = r;
        v.ra = a;
        if (bReg >= 0) {
            v.bForm = BForm::Register;
            v.rb = bReg;
        } else {
            v.bForm = BForm::Immediate;
            v.b = bImm;
        }
        v.rc = c;
        return r;
    }
    int add(int a, int b) {
        const int r = newReg();
        VI &v = emit(Op::IADD3);
        v.rd = r;
        v.ra = a;
        v.bForm = BForm::Register;
        v.rb = b;
        return r;
    }
    // wmma.load.{a,b,c} and wmma.store.d (row-major, m16n16k16; A and B
    // FP16, C and D FP32) as one 32-bit load or store per fragment
    // register, and wmma.mma as 32 HMMA steps. 32-thread warps only (the
    // layout names lanes 0-31).
    void wmma(const ptx::Instruction &in) {
        const auto &o = in.operands;
        if (!in.has("m16n16k16")) fail(in, "only wmma m16n16k16 is supported");
        if (in.has("col")) fail(in, "only row-major wmma fragments are supported");
        if (in.has("mma")) {
            if (o.size() != 4) fail(in, "expected 4 operands");
            if (in.has("satfinite") || in.has("f16")) fail(in, "only wmma.mma ... .f32.f32 without satfinite is supported");
            const auto d = fragment(o[0], 8), a = fragment(o[1], 8), b = fragment(o[2], 8), c = fragment(o[3], 8);
            for (size_t q = 0; q < 8; ++q)
                for (size_t p = 0; p < 8; ++p)
                    if (p != q && d[q] == c[p]) fail(in, "a D register that is another C register");
            static const char *tiles[] = {"T0", "T1", "T2", "T3", "T4", "T5", "T6", "T7"};
            for (size_t q = 0; q < 8; ++q)
                for (size_t r = 0; r < 4; ++r) {
                    VI &v = emit(Op::HMMA);
                    v.rd = d[q];
                    v.ra = a[r];
                    v.bForm = BForm::Register;
                    v.rb = b[r];
                    v.rc = r == 0 ? c[q] : d[q];
                    v.mods = mods(Op::HMMA, {tiles[q]});
                }
            return;
        }
        const bool load = in.has("load"), store = in.has("store");
        if (!load && !store) fail(in, "unsupported wmma instruction");
        if (o.size() != 3) fail(in, "expected 3 operands");
        const char which = in.has("a") ? 'a' : in.has("b") ? 'b' : 'c';
        if (store && !in.has("d")) fail(in, "unsupported wmma store");
        if (which != 'c' && !in.has("f16")) fail(in, "A and B fragments must be FP16");
        if ((which == 'c' || store) && !in.has("f32")) fail(in, "C and D fragments must be FP32");
        std::string space;
        for (const char *s : {"global", "shared"})
            if (in.has(s)) space = s;
        const Op mop = load ? (space == "global" ? Op::LDG : space == "shared" ? Op::LDS : Op::LD)
                            : (space == "global" ? Op::STG : space == "shared" ? Op::STS : Op::ST);
        const Operand &where = load ? o[1] : o[0];
        if (where.kind != Operand::Kind::Address || where.reg < 0 || !where.symbol.empty()) fail(in, "expected a [register + offset] address");
        const int base = vreg(Operand{Operand::Kind::Register, where.reg});
        const int ld = reg(o[2]);
        const auto frag = fragment(load ? o[0] : o[1], 8);
        const int lane = newReg();
        {
            VI &v = emit(Op::S2R);
            v.rd = lane;
            v.mods = uint32_t(SpecialRegister::LaneId);
        }
        // Thread t's first word: A (t/2, 2(t%2)) in halves; B (t/8, 2(t%8)); C/D (t/8, t%8) in floats.
        const bool isA = which == 'a' && load;
        const int rowOfLane = shiftBy(lane, isA ? 1 : 3, false), colOfLane = andWith(lane, isA ? 1 : 7);
        const bool floats = which == 'c' || store;
        const int rowBytes = shiftBy(ld, floats ? 2 : 1, true);
        const int first = multiplyAdd(colOfLane, -1, 4, multiplyAdd(rowOfLane, rowBytes, 0, base));
        auto access = [&](int reg, int address, uint32_t offset) {
            VI &v = emit(mop);
            if (load) v.rd = reg;
            else v.rc = reg;
            v.ra = address;
            v.bForm = BForm::Immediate;
            v.b = uint32_t(int32_t(where.value) + int32_t(offset));
            v.mods = mods(mop, {"32"});
        };
        if (isA) {
            for (unsigned r = 0; r < 4; ++r) access(frag[r], first, 8 * r); // the next 4 columns
        } else if (which == 'b' && load) {
            const int step = shiftBy(ld, 3, true); // 4 rows of halves
            int address = first;
            for (unsigned r = 0; r < 4; ++r) {
                if (r) address = add(address, step);
                access(frag[r], address, 0);
            }
        } else {
            const int step = shiftBy(ld, 4, true); // 4 rows of floats
            int address = first;
            for (unsigned q = 0; q < 8; ++q) {
                if (q && q % 2 == 0) address = add(address, step);
                access(frag[q], address, 32 * (q % 2));
            }
        }
    }

    void warpsync() {
        VI &w = emit(Op::WARPSYNC);
        w.bForm = BForm::Immediate;
        w.b = 0xffffffffu;
    }

    void setp(const ptx::Instruction &in) {
        const auto &o = in.operands;
        const Type ty = in.type();
        std::string cmp = in.mods.at(0);
        Operand a = o.at(1), b = o.at(2);
        if (a.kind != Operand::Kind::Register && b.kind == Operand::Kind::Register) {
            std::swap(a, b);
            static const std::map<std::string, std::string> mirror = {
                {"lt", "gt"}, {"gt", "lt"}, {"le", "ge"}, {"ge", "le"}, {"lo", "hi"}, {"hi", "lo"}, {"ls", "hs"}, {"hs", "ls"},
                {"ltu", "gtu"}, {"gtu", "ltu"}, {"leu", "geu"}, {"geu", "leu"}};
            if (auto it = mirror.find(cmp); it != mirror.end()) cmp = it->second;
        }
        const bool isF = ptx::isFloat(ty);
        const Op mop = isF ? Op::FSETP : Op::ISETP;
        std::string upper = cmp;
        bool u32 = !isF && !ptx::isSigned(ty);
        if (!isF) {
            static const std::map<std::string, std::string> unsignedNames = {{"lo", "LT"}, {"ls", "LE"}, {"hi", "GT"}, {"hs", "GE"}};
            if (auto it = unsignedNames.find(cmp); it != unsignedNames.end()) {
                upper = it->second;
                u32 = true;
            }
        }
        for (auto &c : upper) c = char(std::toupper(static_cast<unsigned char>(c)));
        std::string boolop = "AND";
        int ps = VPT;
        bool psNeg = false;
        if (in.mods.size() >= 2 && (in.mods[1] == "and" || in.mods[1] == "or" || in.mods[1] == "xor")) {
            boolop = in.mods[1];
            for (auto &c : boolop) c = char(std::toupper(static_cast<unsigned char>(c)));
            ps = vpred(o.at(3));
            psNeg = o[3].negated;
        }
        const int ra = reg(a);
        VI &v = emit(mop);
        v.pd = vpred(o.at(0));
        v.ra = ra;
        setB(v, b);
        v.ps = ps;
        v.psNeg = psNeg;
        std::vector<const char *> names = {upper.c_str(), boolop.c_str()};
        if (u32) names.push_back("U32");
        if (isF && in.has("ftz")) names.push_back("FTZ");
        uint32_t m = 0;
        for (const char *n : names) m |= mods(mop, {n});
        v.mods = m;
    }

    void floatOp(const ptx::Instruction &in) {
        const auto &o = in.operands;
        const std::string &op = in.op;
        std::vector<const char *> flags;
        if (in.has("ftz")) flags.push_back("FTZ");
        if (in.has("sat")) flags.push_back("SAT");
        auto withRounding = [&](Op mop) {
            uint32_t m = mods(mop, {roundingName(in, "RN")});
            for (const char *f : flags) m |= mods(mop, {f});
            return m;
        };
        const int rd = vregOrNew(o.at(0));
        if (op == "add" || op == "sub" || op == "mul") {
            Operand a = o.at(1), b = o.at(2);
            bool negA = false;
            if (a.kind != Operand::Kind::Register && b.kind == Operand::Kind::Register) {
                std::swap(a, b);
                if (op == "sub") negA = true; // a - b with the operands swapped: -b + a
            }
            const Op mop = op == "mul" ? Op::FMUL : Op::FADD;
            const int ra = reg(a);
            VI &v = emit(mop);
            v.rd = rd;
            v.ra = ra;
            const bool negB = op == "sub" && !negA;
            setB(v, b, negB && b.kind == Operand::Kind::Immediate);
            v.mods = withRounding(mop);
            if (negA) v.mods |= 1u << info(mop).negBits[0];
            if (negB && b.kind != Operand::Kind::Immediate) v.mods |= 1u << info(mop).negBits[1];
        } else if (op == "fma" || op == "mad") {
            Operand a = o.at(1), b = o.at(2);
            if (a.kind != Operand::Kind::Register && b.kind == Operand::Kind::Register) std::swap(a, b);
            const int ra = reg(a), rc = reg(o.at(3));
            VI &v = emit(Op::FFMA);
            v.rd = rd;
            v.ra = ra;
            setB(v, b);
            v.rc = rc;
            v.mods = withRounding(Op::FFMA);
        } else if (op == "div" || op == "sqrt") {
            if (!in.has("rn") && !in.has("rz") && !in.has("rm") && !in.has("rp")) fail(in, "only IEEE-rounded division and square root are supported");
            if (in.has("ftz")) fail(in, ".ftz division is not supported");
            if (op == "div") {
                const int ra = reg(o.at(1));
                VI &v = emit(Op::FDIV);
                v.rd = rd;
                v.ra = ra;
                setB(v, o.at(2));
                v.mods = mods(Op::FDIV, {roundingName(in, "RN")});
            } else {
                VI &v = emit(Op::FSQRT);
                v.rd = rd;
                setB(v, o.at(1));
                v.mods = mods(Op::FSQRT, {roundingName(in, "RN")});
            }
        } else if (op == "max" || op == "min") {
            Operand a = o.at(1), b = o.at(2);
            if (a.kind != Operand::Kind::Register && b.kind == Operand::Kind::Register) std::swap(a, b);
            const int ra = reg(a);
            VI &v = emit(Op::FMNMX);
            v.rd = rd;
            v.ra = ra;
            setB(v, b);
            v.ps = VPT;
            v.psNeg = op == "max";
            if (in.has("ftz")) v.mods |= mods(Op::FMNMX, {"FTZ"});
        } else if (op == "neg" || op == "abs") {
            lop3(rd, reg(o.at(1)), nullptr, op == "neg" ? 0x80000000u : 0x7fffffffu, VRZ, op == "neg" ? 0x3c : 0xc0);
        } else {
            fail(in, "unsupported FP32 instruction");
        }
    }

    void convert(const ptx::Instruction &in) {
        const auto &o = in.operands;
        const Type to = ptx::typeFromName(in.mods.at(in.mods.size() - 2)).value_or(Type::None);
        const Type from = in.type();
        const int rd = vregOrNew(o.at(0));
        if (ptx::isFloat(to) && !ptx::isFloat(from)) {
            if (to != Type::F32) fail(in, "only FP32 conversions are supported");
            VI &v = emit(Op::I2F);
            v.rd = rd;
            setB(v, o.at(1));
            v.mods = mods(Op::I2F, {intTypeName(from), roundingName(in, "RN")});
        } else if (!ptx::isFloat(to) && ptx::isFloat(from)) {
            if (from != Type::F32) fail(in, "only FP32 conversions are supported");
            VI &v = emit(Op::F2I);
            v.rd = rd;
            setB(v, o.at(1));
            v.mods = mods(Op::F2I, {intTypeName(to), roundingName(in, "TRUNC")});
            if (in.has("ftz")) v.mods |= mods(Op::F2I, {"FTZ"});
        } else if (!ptx::isFloat(to)) {
            const unsigned fb = ptx::typeBytes(from), tb = ptx::typeBytes(to);
            const unsigned bits = 8 * std::min(fb, tb);
            const int src = reg(o.at(1));
            if (bits >= 32) {
                VI &v = emit(Op::MOV);
                v.rd = rd;
                v.bForm = BForm::Register;
                v.rb = src;
            } else if (ptx::isSigned(fb <= tb ? from : to)) {
                const int t = newReg();
                VI &l = emit(Op::SHF);
                l.rd = t;
                l.ra = src;
                l.bForm = BForm::Immediate;
                l.b = 32 - bits;
                l.mods = mods(Op::SHF, {"L", "U32"});
                VI &r = emit(Op::SHF);
                r.rd = rd;
                r.ra = VRZ;
                r.bForm = BForm::Immediate;
                r.b = 32 - bits;
                r.rc = t;
                r.mods = mods(Op::SHF, {"R", "S32", "HI"});
            } else {
                lop3(rd, src, nullptr, (1u << bits) - 1, VRZ, 0xc0);
            }
        } else {
            fail(in, "unsupported conversion");
        }
    }

    void integerOp(const ptx::Instruction &in) {
        const auto &o = in.operands;
        const std::string &op = in.op;
        const Type ty = in.type();
        if (ptx::typeBytes(ty) > 4) fail(in, "64-bit integer instructions are not supported");
        const bool s = ptx::isSigned(ty);
        const int rd = vregOrNew(o.at(0));
        auto binary = [&](Op mop, bool commutative) -> VI & {
            Operand a = o.at(1), b = o.at(2);
            if (commutative && a.kind != Operand::Kind::Register && b.kind == Operand::Kind::Register) std::swap(a, b);
            const int ra = reg(a);
            VI &v = emit(mop);
            v.rd = rd;
            v.ra = ra;
            setB(v, b);
            return v;
        };
        if (op == "add") {
            binary(Op::IADD3, true);
        } else if (op == "sub") {
            Operand a = o.at(1), b = o.at(2);
            if (a.kind != Operand::Kind::Register && b.kind == Operand::Kind::Register) {
                VI &v = emit(Op::IADD3); // -b + a
                v.rd = rd;
                v.ra = vreg(b);
                v.mods = 1;
                setB(v, a);
            } else {
                const int ra = reg(a);
                VI &v = emit(Op::IADD3);
                v.rd = rd;
                v.ra = ra;
                if (b.kind == Operand::Kind::Register) {
                    setB(v, b);
                    v.mods = 2;
                } else {
                    setB(v, b, true);
                }
            }
        } else if (op == "mul" || op == "mad") {
            const bool hi = in.has("hi");
            if (in.has("wide") && ptx::typeBytes(ty) != 2) fail(in, "only 16-bit mul.wide is supported");
            if (in.has("wide") && s) fail(in, "signed 16-bit mul.wide is not supported");
            if (op == "mad" && !in.has("lo")) fail(in, "only mad.lo is supported");
            int rc = VRZ;
            if (op == "mad") rc = reg(o.at(3));
            VI &v = binary(Op::IMAD, true);
            v.rc = rc;
            if (hi) v.mods = s ? mods(Op::IMAD, {"HI"}) : mods(Op::IMAD, {"HI", "U32"});
        } else if (op == "neg") {
            VI &v = emit(Op::IADD3);
            v.rd = rd;
            v.ra = reg(o.at(1));
            v.mods = 1;
            v.bForm = BForm::Register;
            v.rb = VRZ;
        } else if (op == "abs") {
            const int a = reg(o.at(1)), sgn = newReg(), x = newReg();
            VI &sh = emit(Op::SHF);
            sh.rd = sgn;
            sh.ra = VRZ;
            sh.bForm = BForm::Immediate;
            sh.b = 31;
            sh.rc = a;
            sh.mods = mods(Op::SHF, {"R", "S32", "HI"});
            lop3(x, a, nullptr, 0, VRZ, 0x3c); // a ^ sign
            out->back().bForm = BForm::Register;
            out->back().rb = sgn;
            VI &sub = emit(Op::IADD3);
            sub.rd = rd;
            sub.ra = x;
            sub.bForm = BForm::Register;
            sub.rb = sgn;
            sub.mods = 2;
        } else if (op == "min" || op == "max") {
            VI &v = binary(Op::IMNMX, true);
            v.ps = VPT;
            v.psNeg = op == "max";
            if (!s) v.mods = mods(Op::IMNMX, {"U32"});
        } else if (op == "and" || op == "or" || op == "xor") {
            Operand a = o.at(1), b = o.at(2);
            if (a.kind != Operand::Kind::Register && b.kind == Operand::Kind::Register) std::swap(a, b);
            lop3(rd, reg(a), &b, 0, VRZ, op == "and" ? 0xc0 : op == "or" ? 0xfc : 0x3c);
        } else if (op == "not") {
            lop3(rd, reg(o.at(1)), nullptr, 0, VRZ, 0x0f);
        } else if (op == "shl" || op == "shr") {
            const int a = reg(o.at(1));
            VI &v = emit(Op::SHF);
            v.rd = rd;
            setB(v, o.at(2));
            if (op == "shl") {
                v.ra = a;
                v.mods = mods(Op::SHF, {"L", "U32"});
            } else if (s) {
                v.ra = VRZ;
                v.rc = a;
                v.mods = mods(Op::SHF, {"R", "S32", "HI"});
            } else {
                v.ra = a;
                v.mods = mods(Op::SHF, {"R", "U32"});
            }
        } else if (op == "popc") {
            VI &v = emit(Op::POPC);
            v.rd = rd;
            setB(v, o.at(1));
        } else {
            fail(in, "unsupported instruction");
        }
    }

    // ---- emission: blocks with reconvergence and loop instructions ----
    struct MBlock {
        std::vector<std::string> labels;
        std::vector<VI> code;
    };
    std::vector<MBlock> program;
    std::vector<MBlock> stubs; // edge stubs, emitted after the kernel

    VI makeBranch(const std::string &label) {
        VI v;
        v.op = Op::BRA;
        v.bForm = BForm::Immediate;
        v.target = label;
        return v;
    }

    // Instructions to execute on the edge u -> v (block indices).
    std::string pascalBreakTarget(const Loop &L) const { return L.exitStub.empty() ? labelOf(L.header, L.exit) : L.exitStub; }

    std::vector<VI> edgeActions(int u, int v) {
        std::vector<VI> acts;
        bool leaves = false;
        // Leaving a loop.
        if (volta()) return acts; // Volta-style: one BSYNC at the reconvergence point (joinPrefix)
        for (const auto &L : loops)
            if (L.exit == v && L.body[u]) {
                VI a;
                {
                    a.op = Op::BRK;
                    a.target = pascalBreakTarget(L);
                    leaves = true; // the loop's exit stub does the region's SYNC
                }
                acts.push_back(a);
            }
        // Reaching a region's reconvergence point from inside it.
        for (const auto &r : regions)
            if (!leaves && r.join == v && (u == r.head || inRegion(r, u))) {
                VI a;
                {
                    a.op = Op::SYNC;
                    a.target = labelOf(r.head, v);
                }
                acts.push_back(a);
            }
        if (acts.size() > 1 && !volta()) fail(k.body[blocks[u].end - 1], "an edge that both leaves a loop and reconverges a branch");
        return acts;
    }
    static bool fallsThrough(const std::vector<VI> &code) {
        if (code.empty()) return true;
        const Op op = code.back().op;
        const bool guarded = code.back().guard != VPT;
        if (op == Op::SYNC || (op == Op::BRK && !guarded)) return false;
        if ((op == Op::BRA || op == Op::EXIT) && !guarded) return false;
        return true;
    }

    void emitBlocks() {
        // Selection, block by block.
        std::vector<std::vector<VI>> bodies(nb);
        for (int i = 0; i < nb; ++i) {
            out = &bodies[i];
            const Block &B = blocks[i];
            if (i == 0) {
                VI sp;
                sp.op = Op::MOV;
                sp.rd = VR1;
                sp.bForm = BForm::Constant;
                sp.b = CONST_STACK_POINTER;
                sp.comment = "stack pointer";
                out->push_back(sp);
                if (k.localBytes) {
                    VI f;
                    f.op = Op::IADD3;
                    f.rd = VR1;
                    f.ra = VR1;
                    f.bForm = BForm::Immediate;
                    f.b = 0u - ((k.localBytes + 15) / 16 * 16);
                    f.comment = "local frame";
                    out->push_back(f);
                }
            }
            const size_t last = B.end - 1;
            for (size_t j = B.begin; j < B.end; ++j) {
                const auto &in = k.body[j];
                if (j == last && (in.op == "bra" || ((in.op == "ret" || in.op == "exit") && in.guard < 0))) break;
                select(in);
            }
        }
        // Pascal-style: a loop whose exit is also the reconvergence point of a
        // branch around it breaks to a stub that reconverges that branch.
        if (!volta())
            for (size_t li = 0; li < loops.size(); ++li) {
                Loop &L = loops[li];
                if (L.exit < 0) continue;
                for (const auto &r : regions)
                    if (r.join == L.exit && inRegion(r, L.header)) {
                        L.exitStub = "LEXIT" + std::to_string(li);
                        MBlock stub;
                        stub.labels.push_back(L.exitStub);
                        VI sync;
                        sync.op = Op::SYNC;
                        sync.target = labelOf(r.head, r.join);
                        sync.comment = "loop exit reconverges the branch around the loop";
                        stub.code.push_back(sync);
                        stubs.push_back(stub);
                    }
            }
        // Volta-style: each reconvergence point starts with the BSYNCs of the
        // loops and branches that reconverge there, innermost first (a loop's
        // header is entered through its stub, so a BSYNC for it goes there).
        std::map<std::string, std::vector<std::pair<unsigned, unsigned>>> joins; // label -> (barrier, barrier)
        if (volta()) {
            for (const auto &L : loops)
                if (L.exit >= 0) joins[labelOf(L.header, L.exit)].push_back({L.barrier, L.barrier});
            for (const auto &r : regions) joins[labelOf(r.head, r.join)].push_back({r.barrier, r.barrier});
        }
        auto joinPrefix = [&](const std::string &label) {
            std::vector<VI> code;
            auto it = joins.find(label);
            if (it == joins.end()) return code;
            auto list = it->second;
            std::sort(list.begin(), list.end(), [](auto a, auto b) { return a.first > b.first; });
            for (auto [bar, unused] : list) {
                VI v;
                v.op = Op::BSYNC;
                v.mods = bar;
                v.comment = "reconverge";
                code.push_back(v);
            }
            return code;
        };
        // Layout with control instructions.
        auto nextEmitted = [&](int i) -> std::string {
            // The label physically following block i's code (a loop stub, else the next block).
            if (i + 1 >= nb) return "";
            for (const auto &L : loops)
                if (L.header == i + 1) return L.stubLabel;
            return blocks[i + 1].label;
        };
        for (int i = 0; i < nb; ++i) {
            for (const auto &L : loops)
                if (L.header == i) {
                    MBlock stub;
                    stub.labels.push_back(L.stubLabel);
                    stub.code = joinPrefix(L.stubLabel);
                    if (L.exit >= 0) {
                        VI a;
                        a.op = volta() ? Op::BSSY : Op::PBK;
                        if (volta()) a.mods = L.barrier;
                        a.bForm = BForm::Immediate;
                        a.target = volta() ? labelOf(L.header, L.exit) : pascalBreakTarget(L);
                        a.comment = "loop";
                        stub.code.push_back(a);
                    }
                    program.push_back(stub);
                }
            const Block &B = blocks[i];
            MBlock mb;
            mb.labels.push_back(B.label);
            mb.code = joinPrefix(B.label);
            mb.code.insert(mb.code.end(), bodies[i].begin(), bodies[i].end());
            const ptx::Instruction &term = k.body[B.end - 1];
            auto go = [&](int to, bool mayFallThrough) {
                // Actions on the edge, then a branch unless the next block is `to`.
                auto acts = edgeActions(i, to);
                for (auto &a : acts) mb.code.push_back(a);
                if (!fallsThrough(mb.code)) return;
                if (blocks[to].exitBlock) {
                    VI e;
                    e.op = Op::EXIT;
                    mb.code.push_back(e);
                    return;
                }
                const std::string label = labelOf(i, to);
                if (!(mayFallThrough && nextEmitted(i) == label)) mb.code.push_back(makeBranch(label));
            };
            if (B.returns) {
                VI e;
                e.op = Op::EXIT;
                e.comment = term.text;
                mb.code.push_back(e);
            } else if (B.branchTarget >= 0 && !B.conditional) {
                go(B.branchTarget, true);
            } else if (B.branchTarget >= 0) {
                const int t = B.branchTarget, f = B.fallthrough;
                const int g = ptxToVirtual[term.guard];
                // Region head: set the reconvergence point first.
                if (regionAt[i] >= 0) {
                    const Region &r = regions[regionAt[i]];
                    VI a;
                    a.op = volta() ? Op::BSSY : Op::SSY;
                    if (volta()) a.mods = r.barrier;
                    a.bForm = BForm::Immediate;
                    a.target = labelOf(i, r.join);
                    a.comment = "reconvergence";
                    mb.code.push_back(a);
                }
                if (blocks[t].exitBlock) {
                    VI e;
                    e.op = Op::EXIT;
                    e.guard = g;
                    e.guardNeg = term.guardNegated;
                    e.comment = term.text;
                    mb.code.push_back(e);
                    go(f, true);
                } else if (blocks[f].exitBlock) {
                    VI e;
                    e.op = Op::EXIT;
                    e.guard = g;
                    e.guardNeg = !term.guardNegated;
                    e.comment = term.text;
                    mb.code.push_back(e);
                    go(t, true);
                } else if (const auto tActs = edgeActions(i, t), fActs = edgeActions(i, f);
                           !volta() && ((tActs.size() == 1 && tActs[0].op == Op::BRK && fActs.empty()) ||
                                        (fActs.size() == 1 && fActs[0].op == Op::BRK && tActs.empty()))) {
                    // A loop exit on one side: the leaving threads BRK under the guard
                    // (no stack entry for a divergent branch), the others go on.
                    const bool targetLeaves = !tActs.empty();
                    VI brk = targetLeaves ? tActs[0] : fActs[0];
                    brk.guard = g;
                    brk.guardNeg = targetLeaves ? term.guardNegated : !term.guardNegated;
                    brk.comment = term.text;
                    mb.code.push_back(brk);
                    go(targetLeaves ? f : t, true);
                } else {
                    auto acts = edgeActions(i, t);
                    std::string label = labelOf(i, t);
                    if (!acts.empty()) {
                        MBlock stub;
                        stub.labels.push_back("EDGE" + std::to_string(i) + "_" + std::to_string(t));
                        stub.code = acts;
                        if (fallsThrough(stub.code)) stub.code.push_back(makeBranch(label));
                        label = stub.labels[0];
                        stubs.push_back(stub);
                    }
                    VI br = makeBranch(label);
                    br.guard = g;
                    br.guardNeg = term.guardNegated;
                    br.comment = term.text;
                    mb.code.push_back(br);
                    go(f, true);
                }
            } else {
                go(B.fallthrough, true);
            }
            program.push_back(mb);
        }
        for (auto &s : stubs) program.push_back(s);
    }

    // ---- register allocation ----
    struct Flat {
        std::vector<VI> code;
        std::map<std::string, size_t> labels;
    };
    Flat flat;

    void flatten() {
        for (auto &mb : program) {
            for (auto &l : mb.labels) flat.labels[l] = flat.code.size();
            for (auto &v : mb.code) flat.code.push_back(v);
        }
        if (flat.code.empty() || fallsThrough(flat.code)) {
            VI e;
            e.op = Op::EXIT;
            flat.code.push_back(e);
        }
    }

    static void uses(const VI &v, std::vector<int> &rr, std::vector<int> &rw, std::vector<int> &pr, std::vector<int> &pw) {
        auto R = [&](int x) { if (x >= 0) rr.push_back(x); };
        auto W = [&](int x) { if (x >= 0) rw.push_back(x); };
        auto P = [&](int x) { if (x >= 0) pr.push_back(x); };
        auto Q = [&](int x) { if (x >= 0) pw.push_back(x); };
        P(v.guard);
        if (v.bForm == BForm::Register) R(v.rb);
        R(v.ra);
        R(v.rc);
        W(v.rd);
        P(v.ps);
        P(v.pq);
        P(v.pr);
        Q(v.pd);
        Q(v.pd2);
        // A guarded write keeps the old value where the guard is false.
        if (v.guard != VPT) {
            R(v.rd);
            P(v.pd);
            P(v.pd2);
        }
    }

    std::vector<size_t> successors(size_t i) const {
        const VI &v = flat.code[i];
        std::vector<size_t> s;
        auto label = [&](const std::string &l) {
            auto it = flat.labels.find(l);
            if (it == flat.labels.end()) throw TranslationError("internal: unknown label " + l);
            return it->second;
        };
        const bool guarded = v.guard != VPT;
        switch (v.op) {
        case Op::BRA:
            s.push_back(label(v.target));
            if (guarded) s.push_back(i + 1);
            break;
        case Op::EXIT:
            if (guarded) s.push_back(i + 1);
            break;
        case Op::SYNC:
            s.push_back(label(v.target));
            break;
        case Op::BRK:
            s.push_back(label(v.target));
            if (guarded) s.push_back(i + 1);
            break;
        case Op::SSY:
        case Op::PBK:
        case Op::BSSY:
            s.push_back(i + 1);
            s.push_back(label(v.target));
            break;
        default:
            s.push_back(i + 1);
        }
        for (auto x : s)
            if (x >= flat.code.size()) throw TranslationError("internal: control runs past the end");
        return s;
    }

    unsigned regCount = 0, predCount = 0;

    void allocate() {
        const size_t n = flat.code.size();
        // Liveness (sets of virtual registers and predicates), iterated to a fixed point.
        std::vector<std::set<int>> liveR(n + 1), liveP(n + 1);
        std::vector<std::vector<size_t>> succs(n);
        for (size_t i = 0; i < n; ++i) succs[i] = successors(i);
        bool changed = true;
        while (changed) {
            changed = false;
            for (size_t ii = n; ii-- > 0;) {
                std::set<int> outR, outP;
                for (size_t s : succs[ii]) {
                    outR.insert(liveR[s].begin(), liveR[s].end());
                    outP.insert(liveP[s].begin(), liveP[s].end());
                }
                std::vector<int> rr, rw, pr, pw;
                uses(flat.code[ii], rr, rw, pr, pw);
                std::set<int> inR = outR, inP = outP;
                for (int x : rw) inR.erase(x);
                for (int x : pw) inP.erase(x);
                inR.insert(rr.begin(), rr.end());
                inP.insert(pr.begin(), pr.end());
                if (inR != liveR[ii] || inP != liveP[ii]) {
                    liveR[ii] = std::move(inR);
                    liveP[ii] = std::move(inP);
                    changed = true;
                }
            }
        }
        // Interference: what an instruction writes against what lives after it.
        std::map<int, std::set<int>> igR, igP;
        for (size_t i = 0; i < n; ++i) {
            std::set<int> outR, outP;
            for (size_t s : succs[i]) {
                outR.insert(liveR[s].begin(), liveR[s].end());
                outP.insert(liveP[s].begin(), liveP[s].end());
            }
            std::vector<int> rr, rw, pr, pw;
            uses(flat.code[i], rr, rw, pr, pw);
            for (int w : rw) {
                igR[w];
                for (int x : outR)
                    if (x != w) {
                        igR[w].insert(x);
                        igR[x].insert(w);
                    }
            }
            for (int w : pw) {
                igP[w];
                for (int x : outP)
                    if (x != w) {
                        igP[w].insert(x);
                        igP[x].insert(w);
                    }
            }
            for (int x : rr) igR[x];
            for (int x : pr) igP[x];
        }
        // A value live at the start is read before any write (registers start at 0).
        auto colour = [&](std::map<int, std::set<int>> &g, const std::vector<int> &palette, const char *what) {
            std::map<int, int> c;
            for (auto &[v, ns] : g) {
                std::set<int> taken;
                for (int x : ns)
                    if (c.count(x)) taken.insert(c[x]);
                int chosen = -1;
                for (int p : palette)
                    if (!taken.count(p)) {
                        chosen = p;
                        break;
                    }
                if (chosen < 0)
                    throw TranslationError(std::string("the kernel needs more ") + what + " than the machine has (spilling is not implemented)");
                c[v] = chosen;
            }
            return c;
        };
        std::vector<int> regs = {0};
        for (int r = 2; r <= 254; ++r) regs.push_back(r);
        std::vector<int> preds = {0, 1, 2, 3, 4, 5, 6};
        physR = colour(igR, regs, "registers");
        physP = colour(igP, preds, "predicates");
        for (auto &[v, p] : physR) regCount = std::max(regCount, unsigned(p) + 1);
        for (auto &[v, p] : physP) predCount = std::max(predCount, unsigned(p) + 1);
    }
    std::map<int, int> physR, physP;

    uint8_t pr(int v) const { return v == VRZ ? RZ : v == VR1 ? 1 : uint8_t(physR.at(v)); }
    uint8_t pp(int v) const { return v == VPT ? PT : uint8_t(physP.at(v)); }

    // ---- control bits and the final program ----
    TranslatedKernel finish() {
        const size_t n = flat.code.size();
        std::vector<Instruction> ins(n);
        std::vector<bool> boundaryAfter(n, false), labelAt(n + 1, false);
        for (auto &[l, at] : flat.labels) labelAt[at] = true;
        for (size_t i = 0; i < n; ++i) {
            const VI &v = flat.code[i];
            Instruction &x = ins[i];
            x.op = v.op;
            x.rd = pr(v.rd);
            x.ra = pr(v.ra);
            x.rc = pr(v.rc);
            x.bForm = v.bForm;
            x.b = v.bForm == BForm::Register ? pr(v.rb) : v.b;
            x.guard = pp(v.guard);
            x.guardNegated = v.guardNeg;
            x.pd = pp(v.pd);
            x.pd2 = pp(v.pd2);
            x.ps = pp(v.ps);
            x.psNegated = v.psNeg;
            x.modifiers = v.mods;
            if (v.op == Op::PLOP3) x.modifiers |= uint32_t(pp(v.pq) | (v.pqNeg ? 8 : 0)) | uint32_t(pp(v.pr) | (v.prNeg ? 8 : 0)) << 4;
            if (v.op == Op::BRA || v.op == Op::SSY || v.op == Op::PBK || v.op == Op::BSSY) x.bForm = BForm::Immediate;
            const Op op = v.op;
            const bool control = op == Op::BRA || op == Op::EXIT || op == Op::SYNC || op == Op::BRK || op == Op::BSYNC ||
                                 op == Op::BAR || op == Op::WARPSYNC || op == Op::SSY || op == Op::PBK || op == Op::BSSY ||
                                 op == Op::BREAK;
            boundaryAfter[i] = control || labelAt[i + 1];
        }
        // Scheduling, block by block, in program order.
        std::vector<Instruction> sched;
        std::vector<size_t> newIndex(n + 1);
        std::array<int8_t, 256> pendR;
        std::array<int8_t, 8> pendP;
        std::array<int64_t, 256> readyR;
        std::array<int64_t, 8> readyP;
        auto reset = [&] {
            pendR.fill(-1);
            pendP.fill(-1);
            readyR.fill(0);
            readyP.fill(0);
        };
        reset();
        int64_t t = 0;
        unsigned nextBarrier = 0;
        Instruction *prev = nullptr;
        auto regsOf = [&](const Instruction &x, std::vector<uint8_t> &rr, std::vector<uint8_t> &rw, std::vector<uint8_t> &prr,
                          std::vector<uint8_t> &pw) {
            const OpInfo &oi = info(x.op);
            auto R = [&](uint8_t r) { if (r != RZ) rr.push_back(r); };
            auto W = [&](uint8_t r) { if (r != RZ) rw.push_back(r); };
            auto P = [&](uint8_t p) { if (p != PT) prr.push_back(p); };
            auto Q = [&](uint8_t p) { if (p != PT) pw.push_back(p); };
            P(x.guard);
            if (x.bForm == BForm::Register) R(uint8_t(x.b));
            switch (oi.format) {
            case Format::RdRaBRc: R(x.ra); R(x.rc); W(x.rd); break;
            case Format::RdRaB: R(x.ra); W(x.rd); break;
            case Format::RdRaBPs: R(x.ra); P(x.ps); W(x.rd); break;
            case Format::RdB: W(x.rd); break;
            case Format::SetP: R(x.ra); P(x.ps); Q(x.pd); Q(x.pd2); break;
            case Format::PLop3: P(x.ps); P(uint8_t(x.modifiers & 7)); P(uint8_t(x.modifiers >> 4 & 7)); Q(x.pd); Q(x.pd2); break;
            case Format::Load: case Format::LoadConst: R(x.ra); W(x.rd); break;
            case Format::Store: R(x.ra); R(x.rc); break;
            case Format::Atom: R(x.ra); R(x.rc); W(x.rd); break;
            case Format::Red: R(x.ra); R(x.rc); break;
            case Format::Shfl: R(x.ra); W(x.rd); Q(x.pd); break;
            case Format::Vote: P(x.ps); W(x.rd); Q(x.pd); break;
            case Format::S2R: W(x.rd); break;
            default: break;
            }
        };
        auto pushNop = [&](unsigned stall) {
            Instruction nop;
            nop.op = Op::NOP;
            nop.control.stall = uint8_t(stall);
            sched.push_back(nop);
            t += stall;
        };
        // Raise the previous instruction's stall so the next issues at `want`.
        auto delayTo = [&](int64_t want) {
            if (want <= t) return;
            int64_t extra = want - t;
            if (!sched.empty()) {
                Instruction &p = sched.back();
                const int64_t room = 15 - p.control.stall;
                const int64_t add = std::min(room, extra);
                p.control.stall = uint8_t(p.control.stall + add);
                t += add;
                extra -= add;
            }
            while (extra > 0) {
                const unsigned s = unsigned(std::min<int64_t>(extra, 15));
                pushNop(s);
                extra -= s;
            }
        };
        (void)prev;
        for (size_t i = 0; i < n; ++i) {
            newIndex[i] = sched.size();
            Instruction x = ins[i];
            x.control = Control{};
            x.control.stall = 1;
            std::vector<uint8_t> rr, rw, prr, pw;
            regsOf(x, rr, rw, prr, pw);
            uint8_t wait = 0;
            for (uint8_t r : rr) if (pendR[r] >= 0) wait |= uint8_t(1u << pendR[r]);
            for (uint8_t r : rw) if (pendR[r] >= 0) wait |= uint8_t(1u << pendR[r]);
            for (uint8_t p : prr) if (pendP[p] >= 0) wait |= uint8_t(1u << pendP[p]);
            for (uint8_t p : pw) if (pendP[p] >= 0) wait |= uint8_t(1u << pendP[p]);
            if (boundaryAfter[i]) // a block ends here: wait for everything outstanding
                for (auto b : pendR) if (b >= 0) wait |= uint8_t(1u << b);
            if (boundaryAfter[i])
                for (auto b : pendP) if (b >= 0) wait |= uint8_t(1u << b);
            for (unsigned b = 0; b < NUM_DEPENDENCY_BARRIERS; ++b)
                if (wait >> b & 1) {
                    for (auto &p : pendR) if (p == int8_t(b)) p = -1;
                    for (auto &p : pendP) if (p == int8_t(b)) p = -1;
                }
            x.control.waitMask = wait;
            int64_t want = t;
            for (uint8_t r : rr) want = std::max(want, readyR[r]);
            for (uint8_t p : prr) want = std::max(want, readyP[p]);
            delayTo(want);
            const OpInfo &oi = info(x.op);
            if (oi.fixedLatency) {
                for (uint8_t r : rw) readyR[r] = t + oi.fixedLatency;
                for (uint8_t p : pw) readyP[p] = t + oi.fixedLatency;
            } else if (!rw.empty() || !pw.empty()) {
                const unsigned b = nextBarrier;
                nextBarrier = (nextBarrier + 1) % NUM_DEPENDENCY_BARRIERS;
                x.control.writeBarrier = uint8_t(b);
                for (uint8_t r : rw) {
                    pendR[r] = int8_t(b);
                    readyR[r] = 0;
                }
                for (uint8_t p : pw) {
                    pendP[p] = int8_t(b);
                    readyP[p] = 0;
                }
            }
            sched.push_back(x);
            t += 1;
            if (boundaryAfter[i] || i + 1 == n) {
                // Fixed-latency results complete before the next block's first instruction.
                int64_t latest = t;
                for (auto r : readyR) latest = std::max(latest, r);
                for (auto p : readyP) latest = std::max(latest, p);
                // A variable-latency result of this last instruction: wait for it with a NOP.
                bool outstanding = false;
                for (auto b : pendR) if (b >= 0) outstanding = true;
                for (auto b : pendP) if (b >= 0) outstanding = true;
                if (outstanding) {
                    Instruction nop;
                    nop.op = Op::NOP;
                    for (auto b : pendR) if (b >= 0) nop.control.waitMask |= uint8_t(1u << b);
                    for (auto b : pendP) if (b >= 0) nop.control.waitMask |= uint8_t(1u << b);
                    sched.push_back(nop);
                    t += 1;
                }
                delayTo(latest);
                reset();
                t = 0;
            }
        }
        newIndex[n] = sched.size();
        // Labels and branch targets.
        Program prog;
        prog.instructions = sched;
        for (auto &[l, at] : flat.labels) prog.labels[l] = uint32_t(newIndex[at] * INSTRUCTION_BYTES);
        for (size_t i = 0; i < n; ++i) {
            const VI &v = flat.code[i];
            if (v.op != Op::BRA && v.op != Op::SSY && v.op != Op::PBK && v.op != Op::BSSY) continue;
            const size_t at = newIndex[i];
            const int64_t target = int64_t(prog.labels.at(v.target));
            prog.instructions[at].b = uint32_t(int32_t(target - int64_t(at + 1) * INSTRUCTION_BYTES));
        }
        for (const auto &x : prog.instructions) encode(x);
        TranslatedKernel tk;
        tk.name = k.name;
        tk.binary = opt.binary;
        tk.program = prog;
        // Assembly text with the PTX lines as comments.
        std::map<uint32_t, std::string> byAddress;
        for (auto &[l, a] : prog.labels) byAddress.emplace(a, l);
        std::multimap<size_t, std::string> labelsAt;
        for (auto &[l, a] : prog.labels) labelsAt.emplace(a / INSTRUCTION_BYTES, l);
        std::map<size_t, std::string> comments;
        for (size_t i = 0; i < n; ++i)
            if (!flat.code[i].comment.empty()) comments[newIndex[i]] = flat.code[i].comment;
        std::ostringstream text;
        text << "// " << k.name << " (" << (volta() ? "Volta" : "Pascal") << "-style binary), translated from PTX\n";
        for (size_t i = 0; i < prog.instructions.size(); ++i) {
            auto [b, e] = labelsAt.equal_range(i);
            for (auto it = b; it != e; ++it) text << it->second << ":\n";
            text << "        " << disassemble(prog.instructions[i], uint32_t(i * INSTRUCTION_BYTES), byAddress);
            if (comments.count(i)) text << "  // " << comments[i];
            text << "\n";
        }
        tk.assembly = text.str();
        tk.sharedBytes = k.sharedBytes;
        tk.localBytesPerThread = (k.localBytes + 15) / 16 * 16;
        tk.registers = std::max(regCount, 2u);
        tk.predicates = predCount;
        return tk;
    }

    TranslatedKernel run() {
        ptxToVirtual.resize(k.registers.size());
        ptxIsPred.resize(k.registers.size());
        for (size_t i = 0; i < k.registers.size(); ++i) {
            ptxIsPred[i] = k.registers[i].type == Type::Pred;
            ptxToVirtual[i] = ptxIsPred[i] ? newPred() : newReg();
        }
        buildBlocks();
        dominators();
        findLoops();
        findRegions();
        emitBlocks();
        flatten();
        allocate();
        return finish();
    }
};

} // namespace

TranslatedKernel translate(const ptx::Kernel &kernel, const TranslateOptions &options) {
    if (options.binary == Binary::Both) throw TranslationError("choose the Pascal-style or the Volta-style binary");
    Translator t(kernel, options);
    return t.run();
}

} // namespace circuit::gpu
