// A parser for the PTX that clang emits for the kernel list
// (tools/gpu/kernels): one module with .entry kernels, 32-bit addresses.
// Shared by the PTX interpreter (the reference for the translator, D5) and
// the PTX translator (stage 7b).
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace circuit::gpu::ptx {

enum class Type : uint8_t { None, Pred, B8, U8, S8, B16, U16, S16, B32, U32, S32, F32, B64, U64, S64, F64 };
std::optional<Type> typeFromName(const std::string &name); // "f32" -> F32
unsigned typeBytes(Type type);                              // Pred: 0
bool isSigned(Type type);
bool isFloat(Type type);

struct Operand {
    enum class Kind : uint8_t { Register, Immediate, Symbol, Address, Special };
    Kind kind = Kind::Immediate;
    int reg = -1;          // Register; Address base (-1: none)
    int64_t value = 0;     // Immediate (a float literal 0fXXXXXXXX as its bits); Address offset
    bool isFloatLiteral = false;
    std::string symbol;    // Symbol (variable, parameter, label); Address base symbol
    std::string special;   // Special: "tid.x", "ntid.x", "ctaid.x", "nctaid.x", "laneid", "warpid"
    bool negated = false;  // !%p
};

struct Instruction {
    int guard = -1; // predicate register, -1: none
    bool guardNegated = false;
    std::string op;                 // "ld"
    std::vector<std::string> mods;  // {"global", "f32"}
    std::vector<Operand> operands;
    int line = 0;
    std::string text;
    bool has(const std::string &mod) const;
    // The last modifier naming a type ("f32" in "setp.lt.f32"); Type::None if none.
    Type type() const;
};

struct Register {
    std::string name;
    Type type;
};

struct Variable {
    std::string name;
    uint32_t size, align, offset;
};

struct Param {
    std::string name;
    Type type;
    uint32_t size, offset;
};

struct Kernel {
    std::string name;
    std::vector<Param> params;
    uint32_t paramBytes = 0;
    std::vector<Register> registers;
    std::map<std::string, int> registerIndex;
    std::vector<Variable> shared, local; // laid out from offset 0, each aligned
    uint32_t sharedBytes = 0, localBytes = 0;
    std::vector<Instruction> body;
    std::map<std::string, size_t> labels; // label -> index of the instruction it precedes
    const Param *param(const std::string &name) const;
    const Variable *sharedVariable(const std::string &name) const;
    const Variable *localVariable(const std::string &name) const;
};

struct Module {
    std::vector<Kernel> kernels;
    const Kernel &kernel(const std::string &name) const;
};

struct ParseError : std::runtime_error {
    ParseError(int line, const std::string &message);
};

Module parse(const std::string &text);

} // namespace circuit::gpu::ptx
