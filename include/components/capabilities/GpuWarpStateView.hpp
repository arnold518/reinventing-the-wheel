#pragma once
// Fidelity-independent observation of one warp's architectural state on a
// GPU core (Part III stage 8; the stage 8 record). Read between clock edges:
// the values are those the core's state registers and register files hold
// now. Tests and, later, the visualizer depend on this view, not on the
// core's internal part names.
#include <cstdint>
#include <vector>

namespace circuit::gpu_hw {

// One entry of the Pascal-style reconvergence stack.
enum class WarpStackKind : unsigned { Sync = 0, Divergence = 1, Break = 2 };
struct WarpStackEntry {
    WarpStackKind kind = WarpStackKind::Sync;
    uint32_t pc = 0;
    uint64_t mask = 0;
    bool operator==(const WarpStackEntry&) const = default;
};

struct WarpState {
    uint32_t pc = 0;                               // the next instruction's address
    uint64_t active = 0;                           // threads issuing at pc
    uint64_t exited = 0;                           // threads that ran EXIT
    std::vector<WarpStackEntry> stack;             // bottom first
    std::vector<uint8_t> predicates;               // per thread: P0-P6 in bits 0-6
    std::vector<std::vector<uint32_t>> registers;  // per thread: R0 .. R(R-1)
    unsigned stallLeft = 0;                        // stall cycles before the next fetch
    bool done = false;
    bool fault = false;
    uint8_t faultCause = 0;                        // the FAULT_CAUSE output's bits
};

class GpuWarpStateView {
public:
    virtual ~GpuWarpStateView() = default;
    virtual WarpState snapshotWarpState() const = 0;
};

} // namespace circuit::gpu_hw
