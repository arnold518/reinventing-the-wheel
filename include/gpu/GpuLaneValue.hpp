// The per-lane meaning of the GPU's arithmetic, logic, comparison,
// conversion and move instructions (docs/reference/gpu-instruction-set.md
// §10): the single owner of these rules. The reference simulator and the
// hardware's compact lane units both call it (stage 8a).
#pragma once

#include "gpu/GpuIsa.hpp"

#include <cstdint>

namespace circuit::gpu {

inline constexpr uint32_t CANONICAL_LANE_NAN = 0x7fffffffu;

struct LaneResult {
    uint32_t value = 0;    // Rd
    bool pd = false, pd2 = false;
};

// FADD FMUL FFMA FDIV FSQRT FMNMX FSETP FSEL SEL MUFU IADD3 IMAD LEA LOP3 SHF
// ISETP IMNMX POPC FLO I2F F2I MOV PLOP3.
bool laneValueHandles(Op op);

// One lane: a = Ra, b = operand B, c = Rc (as read, before the instruction's
// own negation and absolute value), ps = the source predicate with its
// negation applied; pq and pr are PLOP3's second and third inputs.
LaneResult laneValue(const Instruction &instruction, uint32_t a, uint32_t b, uint32_t c, bool ps, bool pq = true, bool pr = true);

} // namespace circuit::gpu
