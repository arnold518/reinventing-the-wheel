#pragma once
// The minimal SIMT core (Part III stage 8; the stage 8 record): one
// sub-partition running one warp of the Pascal-style binary
// (docs/reference/gpu-instruction-set.md), one instruction at a time.
//
// Pins (W threads, L lanes, R registers per thread):
//   in:  CLK, RST, VALID_THREADS[W] (the threads of the warp; the warp runs
//        from address 0 when RST falls), TID_X_t / TID_Y_t / TID_Z_t[32] per
//        thread t, CTAID_X / CTAID_Y / CTAID_Z[32]
//        constant bank 0 (filled before the launch): CONST_WE, CONST_ADDR[7]
//        (word index; bytes 0-511), CONST_DATA[32]
//        instruction port: INST_LO[64], INST_HI[64] (the word at INST_ADDR,
//        in the same cycle)
//        data port: MEM_READY, MEM_DATA_IN[32]
//   out: INST_ADDR[32]
//        data port: MEM_REQ, MEM_WRITE, MEM_ADDR[32], MEM_DATA_OUT[32],
//        MEM_SIZE[3] (U8 S8 U16 S16 32), MEM_SPACE[2] (0 global, 1 local),
//        MEM_THREAD[6]; a request holds until MEM_READY (read data with it)
//        RETIRE (one cycle per completed instruction), RETIRE_PC[32],
//        RETIRE_EXEC[W], DONE, ERROR, FAULT_CAUSE[8]
// Capability: GpuWarpStateView (pc, masks, stack, predicates, registers).
#include "components/IOComponent.hpp"
#include "components/capabilities/GpuWarpStateView.hpp"
#include "components/selection/ComponentFamily.hpp"
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace circuit::gpu_hw {

class GpuSimtCore : public IOComponent, public GpuWarpStateView {
public:
    GpuSimtCore(std::string name, size_t threads, size_t lanes, size_t registers);
    const char* getTypeName() const override { return type_.c_str(); }
    void buildInternals(ComponentBuilder&) override;
    WarpState snapshotWarpState() const override;
private:
    // A state register as built: its parts (low bits first) and the bits
    // each one holds.
    struct Held { std::vector<std::pair<std::weak_ptr<IOComponent>, size_t>> parts; };
    uint64_t read(const std::string& name) const;
    size_t threads_, lanes_, registers_;
    std::string type_;
    std::map<std::string, Held> state_; // state registers, the threads' registers, the constant bank
};

void simtCorePins(IOComponent* p, size_t threads);

} // namespace circuit::gpu_hw

namespace circuit::families {
// Instances: (4, 2, 16), (8, 4, 32) and (32, 16, 32) (Volta's warp on its 16 lanes).
const ComponentFamily& gpuSimtCore(size_t threads, size_t lanes, size_t registers);
}
