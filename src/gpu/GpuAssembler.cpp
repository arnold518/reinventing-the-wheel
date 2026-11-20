#include "gpu/GpuAssembler.hpp"

#include <bit>
#include <cctype>
#include <cmath>
#include <cstring>
#include <optional>
#include <sstream>

namespace circuit::gpu {

AssemblyError::AssemblyError(int line_, const std::string &message)
    : std::runtime_error("line " + std::to_string(line_) + ": " + message), line(line_) {}

std::vector<Word128> Program::words() const {
    std::vector<Word128> out;
    out.reserve(instructions.size());
    for (const auto &i : instructions) out.push_back(encode(i));
    return out;
}

namespace {

std::string trim(const std::string &s) {
    size_t b = 0, e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

std::vector<std::string> split(const std::string &s, char sep) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : s) {
        if (c == sep) {
            out.push_back(trim(cur));
            cur.clear();
        } else {
            cur += c;
        }
    }
    out.push_back(trim(cur));
    return out;
}

bool startsWith(const std::string &s, const char *p) { return s.rfind(p, 0) == 0; }

std::string hex(uint64_t v) {
    std::ostringstream s;
    s << "0x" << std::hex << v;
    return s.str();
}

std::string signedHex(int64_t v) { return v < 0 ? "-" + hex(uint64_t(-v)) : hex(uint64_t(v)); }

std::optional<int64_t> parseInt(const std::string &text) {
    std::string s = trim(text);
    bool neg = false;
    if (!s.empty() && (s[0] == '-' || s[0] == '+')) {
        neg = s[0] == '-';
        s = trim(s.substr(1));
    }
    if (s.empty()) return std::nullopt;
    int base = 10;
    size_t start = 0;
    if (s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        base = 16;
        start = 2;
    }
    uint64_t v = 0;
    for (size_t i = start; i < s.size(); ++i) {
        const char c = char(std::tolower(static_cast<unsigned char>(s[i])));
        int d;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (base == 16 && c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else return std::nullopt;
        v = v * base + d;
        if (v > 0x1'0000'0000ull) return std::nullopt;
    }
    return neg ? -int64_t(v) : int64_t(v);
}

std::optional<uint32_t> parseFloatBits(const std::string &text) {
    const std::string s = trim(text);
    if (s.empty() || s.find("0x") != std::string::npos || s.find("0X") != std::string::npos) return std::nullopt;
    const bool looksFloat = s.find('.') != std::string::npos || s.find('e') != std::string::npos ||
                            s.find('E') != std::string::npos || s == "INF" || s == "-INF" || s == "NAN";
    if (!looksFloat) return std::nullopt;
    float f;
    if (s == "INF") f = INFINITY;
    else if (s == "-INF") f = -INFINITY;
    else if (s == "NAN") f = NAN;
    else {
        char *end = nullptr;
        f = std::strtof(s.c_str(), &end);
        if (end != s.c_str() + s.size()) return std::nullopt;
    }
    return std::bit_cast<uint32_t>(f);
}

std::optional<uint8_t> parseRegisterName(const std::string &s) {
    if (s == "RZ") return RZ;
    if (s.size() < 2 || s[0] != 'R') return std::nullopt;
    for (size_t i = 1; i < s.size(); ++i)
        if (!std::isdigit(static_cast<unsigned char>(s[i]))) return std::nullopt;
    auto v = parseInt(s.substr(1));
    if (!v || *v > 254) return std::nullopt;
    return uint8_t(*v);
}

struct RegOperand {
    uint8_t index;
    bool neg = false, abs = false, reuse = false;
};

std::optional<RegOperand> parseRegisterOperand(std::string s) {
    RegOperand r{RZ};
    s = trim(s);
    if (!s.empty() && s[0] == '-') {
        r.neg = true;
        s = trim(s.substr(1));
    }
    if (s.size() >= 2 && s.front() == '|' && s.back() == '|') {
        r.abs = true;
        s = trim(s.substr(1, s.size() - 2));
    }
    const size_t dot = s.find(".reuse");
    if (dot != std::string::npos && dot + 6 == s.size()) {
        r.reuse = true;
        s = s.substr(0, dot);
    }
    auto idx = parseRegisterName(s);
    if (!idx) return std::nullopt;
    r.index = *idx;
    return r;
}

struct PredOperand {
    uint8_t index;
    bool neg;
};

std::optional<PredOperand> parsePredicate(std::string s) {
    s = trim(s);
    bool neg = false;
    if (!s.empty() && s[0] == '!') {
        neg = true;
        s = trim(s.substr(1));
    }
    if (s == "PT") return PredOperand{PT, neg};
    if (s.size() == 2 && s[0] == 'P' && s[1] >= '0' && s[1] <= '6') return PredOperand{uint8_t(s[1] - '0'), neg};
    return std::nullopt;
}

std::string predName(uint8_t index, bool neg) {
    return std::string(neg ? "!" : "") + (index == PT ? std::string("PT") : "P" + std::to_string(index));
}

std::string regName(uint8_t index) { return index == RZ ? "RZ" : "R" + std::to_string(index); }

// "Rn", "Rn+off", "Rn-off" or "off" inside brackets.
struct AddressOperand {
    uint8_t reg = RZ;
    int64_t offset = 0;
};

std::optional<AddressOperand> parseAddressInside(const std::string &inner) {
    std::string s = trim(inner);
    AddressOperand a;
    if (s.empty()) return std::nullopt;
    if (s[0] == 'R') {
        size_t pos = s.find_first_of("+-");
        auto reg = parseRegisterName(trim(s.substr(0, pos)));
        if (!reg) return std::nullopt;
        a.reg = *reg;
        if (pos == std::string::npos) return a;
        auto off = parseInt(s.substr(pos));
        if (!off) return std::nullopt;
        a.offset = *off;
        return a;
    }
    auto off = parseInt(s);
    if (!off) return std::nullopt;
    a.offset = *off;
    return a;
}

std::optional<AddressOperand> parseMemory(const std::string &text) {
    const std::string s = trim(text);
    if (s.size() < 2 || s.front() != '[' || s.back() != ']') return std::nullopt;
    return parseAddressInside(s.substr(1, s.size() - 2));
}

// c[bank][offset]; with allowRegister also c[bank][Rn+offset].
struct ConstOperand {
    uint32_t bank = 0;
    AddressOperand address;
};

std::optional<ConstOperand> parseConstant(const std::string &text, bool allowRegister) {
    const std::string s = trim(text);
    if (!startsWith(s, "c[")) return std::nullopt;
    const size_t close1 = s.find(']');
    if (close1 == std::string::npos || close1 + 1 >= s.size() || s[close1 + 1] != '[' || s.back() != ']')
        return std::nullopt;
    auto bank = parseInt(s.substr(2, close1 - 2));
    auto addr = parseAddressInside(s.substr(close1 + 2, s.size() - close1 - 3));
    if (!bank || *bank < 0 || *bank > 31 || !addr) return std::nullopt;
    if (addr->reg != RZ && !allowRegister) return std::nullopt;
    if (addr->offset < 0 || addr->offset > 0xFFFF) return std::nullopt;
    return ConstOperand{uint32_t(*bank), *addr};
}

std::string constantText(uint32_t b, uint8_t reg) {
    const uint32_t bank = b >> 16, offset = b & 0xFFFF;
    std::string inner = reg == RZ ? hex(offset) : regName(reg) + (offset ? "+" + hex(offset) : "");
    return "c[" + hex(bank) + "][" + inner + "]";
}

std::string memoryText(uint8_t reg, uint32_t b) {
    const int64_t off = int32_t(b);
    if (reg == RZ) return "[" + signedHex(off) + "]";
    if (off == 0) return "[" + regName(reg) + "]";
    return "[" + regName(reg) + (off < 0 ? "-" + hex(uint64_t(-off)) : "+" + hex(uint64_t(off))) + "]";
}

void setBit(uint32_t &m, int8_t bit) {
    if (bit >= 0) m |= 1u << bit;
}

uint8_t reuseSlots(const OpInfo &info, const Instruction &in) {
    uint8_t s = 0;
    switch (info.format) {
    case Format::RdRaBRc: s = 1 | 4; break;
    case Format::RdRaB:
    case Format::RdRaBPs:
    case Format::SetP:
    case Format::Shfl: s = 1; break;
    case Format::RdB:
    case Format::BOnly: s = 0; break;
    default: return 0;
    }
    if (in.bForm == BForm::Register) s |= 2;
    return s;
}

struct LineParser {
    const OpInfo *info = nullptr;
    Instruction in;
    std::string target; // label or address still to resolve
    int line;

    [[noreturn]] void error(const std::string &m) const { throw AssemblyError(line, m); }

    uint8_t reg(const std::string &s, int slot, int negIndex) {
        auto r = parseRegisterOperand(s);
        if (!r) error("expected a register, got '" + s + "'");
        applyRegisterFlags(*r, slot, negIndex, s);
        return r->index;
    }

    void applyRegisterFlags(const RegOperand &r, int slot, int negIndex, const std::string &s) {
        if (r.neg) {
            if (negIndex < 0 || info->negBits[negIndex] < 0) error("'-' not allowed on '" + s + "'");
            setBit(in.modifiers, info->negBits[negIndex]);
        }
        if (r.abs) {
            if (negIndex < 0 || negIndex > 1 || info->absBits[negIndex] < 0) error("'|..|' not allowed on '" + s + "'");
            setBit(in.modifiers, info->absBits[negIndex]);
        }
        if (r.reuse) {
            if (slot < 0) error("'.reuse' not allowed on '" + s + "'");
            in.control.reuse |= uint8_t(1u << slot);
        }
    }

    void operandB(const std::string &s) {
        if (auto r = parseRegisterOperand(s)) {
            in.bForm = BForm::Register;
            in.b = r->index;
            applyRegisterFlags(*r, 1, 1, s);
            return;
        }
        std::string t = trim(s);
        bool neg = false, abs = false;
        if (startsWith(t, "-c[") || startsWith(t, "-|c[")) {
            neg = true;
            t = t.substr(1);
        }
        if (startsWith(t, "|c[") && t.back() == '|') {
            abs = true;
            t = t.substr(1, t.size() - 2);
        }
        if (auto c = parseConstant(t, false)) {
            in.bForm = BForm::Constant;
            in.b = c->bank << 16 | uint32_t(c->address.offset);
            applyRegisterFlags(RegOperand{RZ, neg, abs, false}, -1, 1, s);
            return;
        }
        if (neg || abs) error("bad operand '" + s + "'");
        if (info->floatImmediate)
            if (auto f = parseFloatBits(t)) {
                in.bForm = BForm::Immediate;
                in.b = *f;
                return;
            }
        auto v = parseInt(t);
        if (!v || *v < -0x8000'0000ll || *v > 0xFFFF'FFFFll) error("expected an operand, got '" + s + "'");
        in.bForm = BForm::Immediate;
        in.b = uint32_t(*v);
    }

    PredOperand pred(const std::string &s) {
        auto p = parsePredicate(s);
        if (!p) error("expected a predicate, got '" + s + "'");
        return *p;
    }

    uint8_t destPred(const std::string &s) {
        auto p = pred(s);
        if (p.neg) error("a destination predicate cannot be negated");
        return p.index;
    }

    void sourcePred(const std::string &s) {
        auto p = pred(s);
        in.ps = p.index;
        in.psNegated = p.neg;
    }

    void memory(const std::string &s) {
        auto m = parseMemory(s);
        if (!m) error("expected [Rn+offset], got '" + s + "'");
        if (m->offset < -0x8000'0000ll || m->offset > 0x7FFF'FFFFll) error("offset out of range");
        in.ra = m->reg;
        in.bForm = BForm::Immediate;
        in.b = uint32_t(int32_t(m->offset));
    }

    void trailing(const std::string &s) {
        auto v = parseInt(s);
        if (!v || *v < 0 || uint64_t(*v) >= (uint64_t(1) << info->trailWidth)) error("bad immediate '" + s + "'");
        in.modifiers |= uint32_t(*v) << info->trailOffset;
    }

    uint8_t convergenceBarrier(const std::string &s) {
        const std::string t = trim(s);
        auto v = t.size() >= 2 && t[0] == 'B' ? parseInt(t.substr(1)) : std::nullopt;
        if (!v || *v < 0 || *v >= int64_t(NUM_CONVERGENCE_BARRIERS)) error("expected B0-B15, got '" + s + "'");
        return uint8_t(*v);
    }

    void operands(const std::vector<std::string> &ops) {
        auto need = [&](size_t n) {
            if (ops.size() != n)
                error(std::string(info->name) + " takes " + std::to_string(n) + " operands, got " + std::to_string(ops.size()));
        };
        switch (info->format) {
        case Format::RdRaBRc:
            need(info->trailOffset >= 0 ? 5 : 4);
            in.rd = reg(ops[0], -1, -1);
            in.ra = reg(ops[1], 0, 0);
            operandB(ops[2]);
            in.rc = reg(ops[3], 2, 2);
            if (info->trailOffset >= 0) trailing(ops[4]);
            break;
        case Format::RdRaB:
            need(info->trailOffset >= 0 ? 4 : 3);
            in.rd = reg(ops[0], -1, -1);
            in.ra = reg(ops[1], 0, 0);
            operandB(ops[2]);
            if (info->trailOffset >= 0) trailing(ops[3]);
            break;
        case Format::RdRaBPs:
            need(4);
            in.rd = reg(ops[0], -1, -1);
            in.ra = reg(ops[1], 0, 0);
            operandB(ops[2]);
            sourcePred(ops[3]);
            break;
        case Format::RdB:
            need(2);
            in.rd = reg(ops[0], -1, -1);
            operandB(ops[1]);
            break;
        case Format::SetP:
            need(5);
            in.pd = destPred(ops[0]);
            in.pd2 = destPred(ops[1]);
            in.ra = reg(ops[2], 0, 0);
            operandB(ops[3]);
            sourcePred(ops[4]);
            break;
        case Format::PLop3: {
            need(6);
            in.pd = destPred(ops[0]);
            in.pd2 = destPred(ops[1]);
            sourcePred(ops[2]);
            auto q = pred(ops[3]), r = pred(ops[4]);
            in.modifiers |= uint32_t(q.index | q.neg << 3) | uint32_t(r.index | r.neg << 3) << 4;
            trailing(ops[5]);
            break;
        }
        case Format::Load:
            need(2);
            in.rd = reg(ops[0], -1, -1);
            memory(ops[1]);
            break;
        case Format::LoadConst: {
            need(2);
            in.rd = reg(ops[0], -1, -1);
            auto c = parseConstant(ops[1], true);
            if (!c) error("expected c[bank][Rn+offset], got '" + ops[1] + "'");
            in.ra = c->address.reg;
            in.bForm = BForm::Constant;
            in.b = c->bank << 16 | uint32_t(c->address.offset);
            break;
        }
        case Format::Store:
            need(2);
            memory(ops[0]);
            in.rc = reg(ops[1], -1, -1);
            break;
        case Format::Atom:
            need(3);
            in.rd = reg(ops[0], -1, -1);
            memory(ops[1]);
            in.rc = reg(ops[2], -1, -1);
            break;
        case Format::Red:
            need(2);
            memory(ops[0]);
            in.rc = reg(ops[1], -1, -1);
            break;
        case Format::Shfl:
            need(5);
            in.pd = destPred(ops[0]);
            in.rd = reg(ops[1], -1, -1);
            in.ra = reg(ops[2], 0, -1);
            operandB(ops[3]);
            trailing(ops[4]);
            break;
        case Format::Vote:
            need(3);
            in.rd = reg(ops[0], -1, -1);
            in.pd = destPred(ops[1]);
            sourcePred(ops[2]);
            break;
        case Format::S2R: {
            need(2);
            in.rd = reg(ops[0], -1, -1);
            auto sr = specialRegisterIndex(trim(ops[1]));
            if (!sr) error("unknown special register '" + ops[1] + "'");
            in.modifiers |= *sr;
            break;
        }
        case Format::Target:
            need(1);
            in.bForm = BForm::Immediate;
            target = trim(ops[0]);
            break;
        case Format::Bssy:
            need(2);
            in.modifiers |= convergenceBarrier(ops[0]);
            in.bForm = BForm::Immediate;
            target = trim(ops[1]);
            break;
        case Format::Barrier:
            need(1);
            in.modifiers |= convergenceBarrier(ops[0]);
            break;
        case Format::BOnly:
            need(1);
            operandB(ops[0]);
            break;
        case Format::None:
            if (!(ops.size() == 1 && ops[0].empty())) error(std::string(info->name) + " takes no operands");
            break;
        }
        if (in.bForm != BForm::None && !(info->allowedBForms & (1u << unsigned(in.bForm))))
            error(std::string(info->name) + ": this kind of operand B is not allowed");
    }

    void mnemonic(const std::string &text) {
        auto parts = split(text, '.');
        info = findOp(parts[0]);
        if (!info) error("unknown opcode '" + parts[0] + "'");
        in.op = info->op;
        std::vector<int> value(info->groups.size(), -2);
        for (size_t i = 1; i < parts.size(); ++i) {
            bool found = false;
            for (size_t g = 0; g < info->groups.size() && !found; ++g) {
                const auto &names = info->groups[g].names;
                for (size_t v = 0; v < names.size(); ++v)
                    if (!names[v].empty() && names[v] == parts[i]) {
                        if (value[g] != -2) error("modifier group given twice: ." + parts[i]);
                        value[g] = int(v);
                        found = true;
                        break;
                    }
            }
            if (!found) error(std::string(info->name) + ": unknown modifier ." + parts[i]);
        }
        for (size_t g = 0; g < info->groups.size(); ++g) {
            const auto &grp = info->groups[g];
            int v = value[g] == -2 ? grp.defaultValue : value[g];
            if (v < 0) error(std::string(info->name) + ": missing a ." + grp.names[0] + "-style modifier");
            in.modifiers |= uint32_t(v) << grp.offset;
        }
    }

    void control(const std::string &text) {
        // [B012345:R-:W-:Y:S04]
        auto parts = split(text.substr(1, text.size() - 2), ':');
        if (parts.size() != 5 || parts[0].size() != 7 || parts[0][0] != 'B' || parts[1].size() != 2 || parts[1][0] != 'R' ||
            parts[2].size() != 2 || parts[2][0] != 'W' || parts[3].size() != 1 || parts[4].size() != 3 || parts[4][0] != 'S')
            error("bad control '" + text + "' (expected [B------:R-:W-:-:S01])");
        Control c;
        c.waitMask = 0;
        for (int i = 0; i < 6; ++i) {
            const char ch = parts[0][1 + i];
            if (ch == '-') continue;
            if (ch != char('0' + i)) error("wait barrier " + std::to_string(i) + " must be written at its position");
            c.waitMask |= uint8_t(1u << i);
        }
        auto barrier = [&](char ch) -> uint8_t {
            if (ch == '-') return NO_BARRIER;
            if (ch < '0' || ch > '5') error("dependency barrier must be 0-5");
            return uint8_t(ch - '0');
        };
        c.readBarrier = barrier(parts[1][1]);
        c.writeBarrier = barrier(parts[2][1]);
        if (parts[3] != "Y" && parts[3] != "-") error("yield must be Y or -");
        c.yieldBit = parts[3] == "-";
        auto stall = parseInt(parts[4].substr(1));
        if (!stall || *stall < 0 || *stall > 15) error("stall must be 00-15");
        c.stall = uint8_t(*stall);
        in.control = c;
    }
};

bool isIdentifierStart(char c) { return std::isalpha(static_cast<unsigned char>(c)) || c == '_' || c == '.' || c == '$'; }
bool isIdentifierChar(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '.' || c == '$'; }

} // namespace

uint8_t reuseSlotsWithRegisters(const Instruction &instruction) {
    const OpInfo *info = findOp(instruction.op);
    return info ? reuseSlots(*info, instruction) : 0;
}

Program assemble(const std::string &text) {
    Program program;
    struct Pending {
        size_t index;
        std::string target;
        int line;
    };
    std::vector<Pending> pending;
    std::istringstream input(text);
    std::string raw;
    int lineNo = 0;
    while (std::getline(input, raw)) {
        ++lineNo;
        std::string s = raw;
        for (const char *marker : {"//", "#"}) {
            const size_t c = s.find(marker);
            if (c != std::string::npos) s = s.substr(0, c);
        }
        s = trim(s);
        // Labels at the start of the line.
        while (!s.empty() && isIdentifierStart(s[0])) {
            size_t i = 0;
            while (i < s.size() && isIdentifierChar(s[i])) ++i;
            if (i < s.size() && s[i] == ':') {
                const std::string name = s.substr(0, i);
                if (findOp(split(name, '.')[0])) throw AssemblyError(lineNo, "label '" + name + "' is an opcode name");
                if (!program.labels.emplace(name, uint32_t(program.instructions.size() * INSTRUCTION_BYTES)).second)
                    throw AssemblyError(lineNo, "label '" + name + "' defined twice");
                s = trim(s.substr(i + 1));
            } else {
                break;
            }
        }
        if (!s.empty() && s.back() == ';') s = trim(s.substr(0, s.size() - 1));
        if (s.empty()) continue;

        LineParser p;
        p.line = lineNo;
        if (s[0] == '[') {
            const size_t close = s.find(']');
            if (close == std::string::npos) throw AssemblyError(lineNo, "unclosed control prefix");
            p.control(s.substr(0, close + 1));
            s = trim(s.substr(close + 1));
        }
        if (!s.empty() && s[0] == '@') {
            size_t sp = s.find_first_of(" \t");
            if (sp == std::string::npos) throw AssemblyError(lineNo, "guard without instruction");
            auto g = parsePredicate(s.substr(1, sp - 1));
            if (!g) throw AssemblyError(lineNo, "bad guard '" + s.substr(0, sp) + "'");
            p.in.guard = g->index;
            p.in.guardNegated = g->neg;
            s = trim(s.substr(sp));
        }
        const size_t sp = s.find_first_of(" \t");
        p.mnemonic(sp == std::string::npos ? s : s.substr(0, sp));
        p.operands(split(sp == std::string::npos ? std::string() : s.substr(sp), ','));
        const uint8_t allowedReuse = reuseSlots(*p.info, p.in);
        if (p.in.control.reuse & ~allowedReuse) throw AssemblyError(lineNo, "'.reuse' on an operand slot without a register");
        if (!p.target.empty()) pending.push_back({program.instructions.size(), p.target, lineNo});
        try {
            encode(p.in);
        } catch (const EncodingError &e) {
            if (p.target.empty()) throw AssemblyError(lineNo, e.what());
        }
        program.instructions.push_back(p.in);
    }
    for (const auto &pd : pending) {
        int64_t address;
        if (auto it = program.labels.find(pd.target); it != program.labels.end()) {
            address = it->second;
        } else if (auto v = parseInt(pd.target); v && *v >= 0) {
            address = *v;
            if (address % INSTRUCTION_BYTES) throw AssemblyError(pd.line, "branch target not a multiple of 16");
        } else {
            throw AssemblyError(pd.line, "unknown label '" + pd.target + "'");
        }
        const int64_t next = int64_t(pd.index + 1) * INSTRUCTION_BYTES;
        program.instructions[pd.index].b = uint32_t(int32_t(address - next));
        try {
            encode(program.instructions[pd.index]);
        } catch (const EncodingError &e) {
            throw AssemblyError(pd.line, e.what());
        }
    }
    return program;
}

namespace {

std::string controlText(const Control &c) {
    std::string s = "[B";
    for (int i = 0; i < 6; ++i) s += (c.waitMask >> i & 1) ? char('0' + i) : '-';
    s += ":R";
    s += c.readBarrier == NO_BARRIER ? '-' : char('0' + c.readBarrier);
    s += ":W";
    s += c.writeBarrier == NO_BARRIER ? '-' : char('0' + c.writeBarrier);
    s += c.yieldBit ? ":-" : ":Y";
    s += ":S";
    s += char('0' + c.stall / 10);
    s += char('0' + c.stall % 10);
    return s + "]";
}

} // namespace

std::string disassemble(const Instruction &in, uint32_t address, const std::map<uint32_t, std::string> &labels) {
    const OpInfo *info = findOp(in.op);
    if (!info) throw EncodingError("unknown opcode");
    encode(in); // throws for an invalid instruction
    const uint8_t reuseOk = reuseSlots(*info, in);
    if (in.control.reuse & ~reuseOk) throw EncodingError(std::string(info->name) + ": reuse flag on a slot without a register");

    std::string s = controlText(in.control) + " ";
    if (!(in.guard == PT && !in.guardNegated)) s += "@" + predName(in.guard, in.guardNegated) + " ";
    s += info->name;
    for (const auto &g : info->groups) {
        const uint32_t v = modifierBits(in.modifiers, g.offset, g.width);
        if ((int(v) != g.defaultValue || g.printDefault) && !g.names[v].empty()) s += "." + g.names[v];
    }
    auto bit = [&](int8_t b) { return b >= 0 && (in.modifiers >> b & 1); };
    auto regOp = [&](uint8_t r, int slot, int negIndex) {
        std::string t = regName(r);
        if (slot >= 0 && (in.control.reuse >> slot & 1)) t += ".reuse";
        if (negIndex >= 0 && negIndex <= 1 && bit(info->absBits[negIndex])) t = "|" + t + "|";
        if (negIndex >= 0 && bit(info->negBits[negIndex])) t = "-" + t;
        return t;
    };
    auto bOp = [&]() -> std::string {
        switch (in.bForm) {
        case BForm::Register: return regOp(uint8_t(in.b), 1, 1);
        case BForm::Constant: {
            std::string t = constantText(in.b, RZ);
            if (bit(info->absBits[1])) t = "|" + t + "|";
            if (bit(info->negBits[1])) t = "-" + t;
            return t;
        }
        case BForm::Immediate: return info->floatImmediate ? hex(in.b) : signedHex(int32_t(in.b));
        case BForm::None: return "";
        }
        return "";
    };
    auto trail = [&]() { return hex(modifierBits(in.modifiers, uint8_t(info->trailOffset), info->trailWidth)); };
    auto targetText = [&]() {
        const uint32_t t = uint32_t(int64_t(address) + INSTRUCTION_BYTES + int32_t(in.b));
        auto it = labels.find(t);
        return it != labels.end() ? it->second : hex(t);
    };
    auto pq = [&](unsigned shift) {
        const uint32_t v = modifierBits(in.modifiers, shift, 4);
        return predName(uint8_t(v & 7), v >> 3);
    };

    std::vector<std::string> ops;
    switch (info->format) {
    case Format::RdRaBRc:
        ops = {regOp(in.rd, -1, -1), regOp(in.ra, 0, 0), bOp(), regOp(in.rc, 2, 2)};
        if (info->trailOffset >= 0) ops.push_back(trail());
        break;
    case Format::RdRaB:
        ops = {regOp(in.rd, -1, -1), regOp(in.ra, 0, 0), bOp()};
        if (info->trailOffset >= 0) ops.push_back(trail());
        break;
    case Format::RdRaBPs: ops = {regOp(in.rd, -1, -1), regOp(in.ra, 0, 0), bOp(), predName(in.ps, in.psNegated)}; break;
    case Format::RdB: ops = {regOp(in.rd, -1, -1), bOp()}; break;
    case Format::SetP:
        ops = {predName(in.pd, false), predName(in.pd2, false), regOp(in.ra, 0, 0), bOp(), predName(in.ps, in.psNegated)};
        break;
    case Format::PLop3:
        ops = {predName(in.pd, false), predName(in.pd2, false), predName(in.ps, in.psNegated), pq(0), pq(4), trail()};
        break;
    case Format::Load: ops = {regOp(in.rd, -1, -1), memoryText(in.ra, in.b)}; break;
    case Format::LoadConst: ops = {regOp(in.rd, -1, -1), constantText(in.b, in.ra)}; break;
    case Format::Store: ops = {memoryText(in.ra, in.b), regOp(in.rc, -1, -1)}; break;
    case Format::Atom: ops = {regOp(in.rd, -1, -1), memoryText(in.ra, in.b), regOp(in.rc, -1, -1)}; break;
    case Format::Red: ops = {memoryText(in.ra, in.b), regOp(in.rc, -1, -1)}; break;
    case Format::Shfl: ops = {predName(in.pd, false), regOp(in.rd, -1, -1), regOp(in.ra, 0, -1), bOp(), trail()}; break;
    case Format::Vote: ops = {regOp(in.rd, -1, -1), predName(in.pd, false), predName(in.ps, in.psNegated)}; break;
    case Format::S2R: ops = {regOp(in.rd, -1, -1), specialRegisterName(modifierBits(in.modifiers, 0, 8))}; break;
    case Format::Target: ops = {targetText()}; break;
    case Format::Bssy: ops = {"B" + std::to_string(modifierBits(in.modifiers, 0, 4)), targetText()}; break;
    case Format::Barrier: ops = {"B" + std::to_string(modifierBits(in.modifiers, 0, 4))}; break;
    case Format::BOnly: ops = {bOp()}; break;
    case Format::None: break;
    }
    for (size_t i = 0; i < ops.size(); ++i) s += (i ? ", " : " ") + ops[i];
    return s + " ;";
}

std::string disassemble(const Program &program) {
    std::map<uint32_t, std::string> byAddress;
    for (const auto &[name, address] : program.labels) byAddress.emplace(address, name);
    std::multimap<uint32_t, std::string> all;
    for (const auto &[name, address] : program.labels) all.emplace(address, name);
    std::string out;
    for (size_t i = 0; i < program.instructions.size(); ++i) {
        const uint32_t address = uint32_t(i * INSTRUCTION_BYTES);
        auto [b, e] = all.equal_range(address);
        for (auto it = b; it != e; ++it) out += it->second + ":\n";
        out += "        " + disassemble(program.instructions[i], address, byAddress) + "\n";
    }
    for (const auto &[address, name] : all)
        if (address >= program.instructions.size() * INSTRUCTION_BYTES) out += name + ":\n";
    return out;
}

Program decodeProgram(const std::vector<Word128> &words) {
    Program program;
    for (const auto &w : words) program.instructions.push_back(decode(w));
    for (size_t i = 0; i < program.instructions.size(); ++i) {
        const auto &in = program.instructions[i];
        const Format f = findOp(in.op)->format;
        if (f != Format::Target && f != Format::Bssy) continue;
        const int64_t t = int64_t(i + 1) * INSTRUCTION_BYTES + int32_t(in.b);
        if (t < 0 || t > int64_t(program.instructions.size() * INSTRUCTION_BYTES) || t % INSTRUCTION_BYTES) continue;
        std::ostringstream name;
        name << "L_" << std::hex << t;
        program.labels.emplace(name.str(), uint32_t(t));
    }
    return program;
}

} // namespace circuit::gpu
