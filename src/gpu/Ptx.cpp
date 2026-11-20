#include "gpu/Ptx.hpp"

#include <cctype>
#include <sstream>

namespace circuit::gpu::ptx {

ParseError::ParseError(int line, const std::string &message)
    : std::runtime_error("PTX line " + std::to_string(line) + ": " + message) {}

std::optional<Type> typeFromName(const std::string &n) {
    static const std::map<std::string, Type> types = {
        {"pred", Type::Pred}, {"b8", Type::B8},   {"u8", Type::U8},   {"s8", Type::S8},   {"b16", Type::B16},
        {"u16", Type::U16},   {"s16", Type::S16}, {"b32", Type::B32}, {"u32", Type::U32}, {"s32", Type::S32},
        {"f32", Type::F32},   {"b64", Type::B64}, {"u64", Type::U64}, {"s64", Type::S64}, {"f64", Type::F64}};
    auto it = types.find(n);
    if (it == types.end()) return std::nullopt;
    return it->second;
}

unsigned typeBytes(Type t) {
    switch (t) {
    case Type::B8: case Type::U8: case Type::S8: return 1;
    case Type::B16: case Type::U16: case Type::S16: return 2;
    case Type::B32: case Type::U32: case Type::S32: case Type::F32: return 4;
    case Type::B64: case Type::U64: case Type::S64: case Type::F64: return 8;
    default: return 0;
    }
}

bool isSigned(Type t) { return t == Type::S8 || t == Type::S16 || t == Type::S32 || t == Type::S64; }
bool isFloat(Type t) { return t == Type::F32 || t == Type::F64; }

bool Instruction::has(const std::string &m) const {
    for (const auto &x : mods)
        if (x == m) return true;
    return false;
}

Type Instruction::type() const {
    for (auto it = mods.rbegin(); it != mods.rend(); ++it)
        if (auto t = typeFromName(*it)) return *t;
    return Type::None;
}

const Param *Kernel::param(const std::string &n) const {
    for (const auto &p : params)
        if (p.name == n) return &p;
    return nullptr;
}
const Variable *Kernel::sharedVariable(const std::string &n) const {
    for (const auto &v : shared)
        if (v.name == n) return &v;
    return nullptr;
}
const Variable *Kernel::localVariable(const std::string &n) const {
    for (const auto &v : local)
        if (v.name == n) return &v;
    return nullptr;
}

const Kernel &Module::kernel(const std::string &n) const {
    for (const auto &k : kernels)
        if (k.name == n) return k;
    throw std::runtime_error("no kernel named " + n);
}

namespace {

std::string trim(const std::string &s) {
    size_t b = 0, e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

std::vector<std::string> splitTop(const std::string &s, char sep) {
    std::vector<std::string> out;
    std::string cur;
    int depth = 0;
    for (char c : s) {
        if (c == '[' || c == '{' || c == '(') ++depth;
        if (c == ']' || c == '}' || c == ')') --depth;
        if (c == sep && depth == 0) {
            out.push_back(trim(cur));
            cur.clear();
        } else {
            cur += c;
        }
    }
    if (!trim(cur).empty() || !out.empty()) out.push_back(trim(cur));
    return out;
}

std::vector<std::string> words(const std::string &s) {
    std::istringstream in(s);
    std::vector<std::string> w;
    std::string x;
    while (in >> x) w.push_back(x);
    return w;
}

std::optional<int64_t> parseInteger(const std::string &t) {
    std::string s = trim(t);
    bool neg = false;
    if (!s.empty() && (s[0] == '-' || s[0] == '+')) {
        neg = s[0] == '-';
        s = s.substr(1);
    }
    if (s.empty()) return std::nullopt;
    int base = 10;
    size_t i = 0;
    if (s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        base = 16;
        i = 2;
    }
    if (!s.empty() && (s.back() == 'U' || s.back() == 'u')) s.pop_back();
    uint64_t v = 0;
    if (i >= s.size()) return std::nullopt;
    for (; i < s.size(); ++i) {
        const int c = std::tolower(static_cast<unsigned char>(s[i]));
        int d;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (base == 16 && c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else return std::nullopt;
        v = v * base + d;
    }
    return neg ? -int64_t(v) : int64_t(v);
}

struct Parser {
    Module module;
    Kernel *kernel = nullptr;
    int line = 0;
    bool inParams = false, inBody = false;
    std::string pending; // an instruction continuing on the next line

    [[noreturn]] void error(const std::string &m) const { throw ParseError(line, m); }

    static uint32_t alignUp(uint32_t v, uint32_t a) { return (v + a - 1) / a * a; }

    void declareRegisters(const std::string &decl) {
        // .reg .b32 %r<50>;   .reg .b32 %SP;
        auto w = words(decl);
        if (w.size() < 3) error("bad .reg");
        auto type = typeFromName(w[1].substr(1));
        if (!type) error("unknown register type " + w[1]);
        for (size_t i = 2; i < w.size(); ++i) {
            std::string name = w[i];
            if (!name.empty() && name.back() == ',') name.pop_back();
            const size_t lt = name.find('<');
            if (lt != std::string::npos) {
                auto count = parseInteger(name.substr(lt + 1, name.size() - lt - 2));
                if (!count) error("bad register range " + name);
                for (int64_t k = 0; k < *count; ++k) addRegister(name.substr(0, lt) + std::to_string(k), *type);
            } else {
                addRegister(name, *type);
            }
        }
    }
    void addRegister(const std::string &name, Type type) {
        if (kernel->registerIndex.count(name)) return;
        kernel->registerIndex[name] = int(kernel->registers.size());
        kernel->registers.push_back({name, type});
    }

    void declareVariable(const std::string &decl, bool shared) {
        // .shared .align 4 .b8 name[1024];   .local .align 4 .b8 __local_depot0[20];
        auto w = words(decl);
        uint32_t align = 1, elem = 1;
        std::string name;
        for (size_t i = 1; i < w.size(); ++i) {
            if (w[i] == ".align") {
                align = uint32_t(parseInteger(w[++i]).value_or(1));
            } else if (w[i][0] == '.') {
                auto t = typeFromName(w[i].substr(1));
                if (!t) error("unknown type " + w[i]);
                elem = typeBytes(*t);
            } else {
                name = w[i];
            }
        }
        uint32_t count = 1;
        const size_t lb = name.find('[');
        if (lb != std::string::npos) {
            auto n = parseInteger(name.substr(lb + 1, name.find(']') - lb - 1));
            if (!n) error("bad array size in " + name);
            count = uint32_t(*n);
            name = name.substr(0, lb);
        }
        auto &vars = shared ? kernel->shared : kernel->local;
        uint32_t &bytes = shared ? kernel->sharedBytes : kernel->localBytes;
        const uint32_t offset = alignUp(bytes, std::max(align, elem));
        vars.push_back({name, elem * count, std::max(align, elem), offset});
        bytes = offset + elem * count;
    }

    void declareParam(std::string text) {
        // .param .u32 name   (with an optional trailing comma)
        if (!text.empty() && text.back() == ',') text.pop_back();
        auto w = words(text);
        if (w.size() != 3 || w[0] != ".param") error("unsupported parameter: " + text);
        auto t = typeFromName(w[1].substr(1));
        if (!t || typeBytes(*t) == 0) error("unsupported parameter type " + w[1]);
        const uint32_t size = typeBytes(*t);
        const uint32_t offset = alignUp(kernel->paramBytes, size);
        kernel->params.push_back({w[2], *t, size, offset});
        kernel->paramBytes = offset + size;
    }

    Operand operand(const std::string &text) {
        Operand o;
        std::string s = trim(text);
        if (s.empty()) error("empty operand");
        if (s.front() == '[') {
            if (s.back() != ']') error("bad address " + s);
            o.kind = Operand::Kind::Address;
            std::string inner = trim(s.substr(1, s.size() - 2));
            size_t pos = inner.find_first_of("+-", 1);
            std::string base = trim(inner.substr(0, pos));
            if (pos != std::string::npos) {
                std::string offText = inner.substr(pos);
                if (offText.size() > 1 && offText[0] == '+' && (offText[1] == '-' || offText[1] == '+')) offText = offText.substr(1);
                auto off = parseInteger(offText);
                if (!off) error("bad offset in " + s);
                o.value = *off;
            }
            if (base.empty()) error("bad address " + s);
            if (base[0] == '%') {
                auto it = kernel->registerIndex.find(base);
                if (it == kernel->registerIndex.end()) error("unknown register " + base);
                o.reg = it->second;
            } else if (auto v = parseInteger(base)) {
                o.value += *v;
            } else {
                o.symbol = base;
            }
            return o;
        }
        if (s.front() == '!') {
            o = operand(s.substr(1));
            o.negated = true;
            return o;
        }
        if (s.front() == '%') {
            auto it = kernel->registerIndex.find(s);
            if (it != kernel->registerIndex.end()) {
                o.kind = Operand::Kind::Register;
                o.reg = it->second;
                return o;
            }
            o.kind = Operand::Kind::Special;
            o.special = s.substr(1);
            return o;
        }
        if (s.size() == 10 && (s.rfind("0f", 0) == 0 || s.rfind("0F", 0) == 0)) {
            auto v = parseInteger("0x" + s.substr(2));
            if (!v) error("bad float literal " + s);
            o.kind = Operand::Kind::Immediate;
            o.value = *v;
            o.isFloatLiteral = true;
            return o;
        }
        if (s.rfind("0d", 0) == 0 || s.rfind("0D", 0) == 0) error("64-bit float literals are not supported: " + s);
        if (auto v = parseInteger(s)) {
            o.kind = Operand::Kind::Immediate;
            o.value = *v;
            return o;
        }
        if (s.find('|') != std::string::npos) error("unsupported operand form " + s);
        // A vector operand {%f1, %f2, ...} (wmma fragments) is kept as its text.
        o.kind = Operand::Kind::Symbol;
        o.symbol = s;
        return o;
    }

    void instruction(std::string s) {
        Instruction in;
        in.line = line;
        in.text = s;
        if (s[0] == '@') {
            const size_t sp = s.find_first_of(" \t");
            std::string g = s.substr(1, sp - 1);
            if (!g.empty() && g[0] == '!') {
                in.guardNegated = true;
                g = g.substr(1);
            }
            auto it = kernel->registerIndex.find(g);
            if (it == kernel->registerIndex.end()) error("unknown guard " + g);
            in.guard = it->second;
            s = trim(s.substr(sp));
        }
        const size_t sp = s.find_first_of(" \t");
        const std::string opcode = sp == std::string::npos ? s : s.substr(0, sp);
        size_t dot = opcode.find('.');
        in.op = opcode.substr(0, dot);
        while (dot != std::string::npos) {
            const size_t nextDot = opcode.find('.', dot + 1);
            in.mods.push_back(opcode.substr(dot + 1, nextDot == std::string::npos ? std::string::npos : nextDot - dot - 1));
            dot = nextDot;
        }
        if (sp != std::string::npos)
            for (const auto &o : splitTop(s.substr(sp), ',')) in.operands.push_back(operand(o));
        kernel->body.push_back(std::move(in));
    }

    void feed(const std::string &raw) {
        ++line;
        std::string s = raw;
        const size_t c = s.find("//");
        if (c != std::string::npos) s = s.substr(0, c);
        s = trim(s);
        if (s.empty()) return;
        if (!kernel || (!inParams && !inBody)) {
            if (s.rfind(".version", 0) == 0 || s.rfind(".target", 0) == 0) return;
            if (s.rfind(".address_size", 0) == 0) {
                if (trim(s.substr(13)) != "32") error("only .address_size 32 is supported");
                return;
            }
            const size_t entry = s.find(".entry ");
            if (entry != std::string::npos) {
                module.kernels.emplace_back();
                kernel = &module.kernels.back();
                std::string rest = trim(s.substr(entry + 7));
                const size_t paren = rest.find('(');
                kernel->name = trim(rest.substr(0, paren));
                inParams = paren != std::string::npos;
                if (inParams) {
                    std::string after = trim(rest.substr(paren + 1));
                    if (!after.empty() && after[0] == ')') inParams = false;
                    else if (!after.empty()) declareParam(after);
                }
                return;
            }
            if (kernel && s == "{") {
                inBody = true;
                return;
            }
            if (s[0] == '.') return; // .maxntid and other performance directives
            if (s.rfind(".func", 0) == 0 || s.find(".func ") != std::string::npos) error("device functions (.func) are not supported");
            error("unexpected line: " + s);
        }
        if (inParams) {
            if (s[0] == ')') {
                inParams = false;
                return;
            }
            const size_t close = s.find(')');
            if (close != std::string::npos) {
                declareParam(trim(s.substr(0, close)));
                inParams = false;
                return;
            }
            declareParam(s);
            return;
        }
        // In the body.
        if (!pending.empty() && s != "}") {
            pending += " " + s;
            if (pending.back() != ';') return;
            std::string whole = pending;
            pending.clear();
            instruction(trim(whole.substr(0, whole.size() - 1)));
            return;
        }
        if (s == "}") {
            if (!pending.empty()) error("instruction without ';': " + pending);
            inBody = false;
            return;
        }
        if (s == "{") error("nested blocks are not supported");
        if (s.rfind(".reg", 0) == 0) return declareRegisters(s.substr(0, s.size() - (s.back() == ';')));
        if (s.rfind(".shared", 0) == 0) return declareVariable(s.substr(0, s.size() - (s.back() == ';')), true);
        if (s.rfind(".local", 0) == 0) return declareVariable(s.substr(0, s.size() - (s.back() == ';')), false);
        if (s.rfind(".pragma", 0) == 0) return;
        if (s[0] == '.') error("unsupported directive " + s);
        if (s.back() == ':') {
            kernel->labels[s.substr(0, s.size() - 1)] = kernel->body.size();
            return;
        }
        // An instruction may continue over several lines (wmma's operand lists).
        pending += (pending.empty() ? "" : " ") + s;
        if (pending.back() != ';') return;
        std::string whole = pending;
        pending.clear();
        instruction(trim(whole.substr(0, whole.size() - 1)));
    }
};

} // namespace

Module parse(const std::string &text) {
    Parser p;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) p.feed(line);
    if (p.inBody || p.inParams) throw ParseError(p.line, "unterminated kernel");
    for (const auto &k : p.module.kernels)
        for (const auto &in : k.body)
            for (const auto &o : in.operands)
                if (o.kind == Operand::Kind::Symbol && in.op == "bra" && !k.labels.count(o.symbol))
                    throw ParseError(in.line, "unknown label " + o.symbol);
    return p.module;
}

} // namespace circuit::gpu::ptx
