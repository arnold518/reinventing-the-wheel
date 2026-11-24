#pragma once
// One sub-partition running N warps of one block (Part III stage 9; the
// stage 9 record): a warp scheduler, the dependency barriers as a
// scoreboard, a banked register file, and load/store and slow units that
// work while other warps issue.
//
// Pins (N warps, W threads per warp, L lanes, R registers per thread):
//   in:  CLK, RST, LAUNCH (start the block: its shape is read from constant
//        bank 0, c[0x0][0x0..0x8]), CTAID_X / CTAID_Y / CTAID_Z[32]
//        constant bank 0 (filled before LAUNCH): CONST_WE, CONST_ADDR[7], CONST_DATA[32]
//        instruction port: INST_LO[64], INST_HI[64] (the word at INST_ADDR, in the same cycle)
//        data port (the tagged protocol of the memory-protocol record):
//        REQ_READY, RSP_VALID, RSP_TAG[4], RSP_DATA[32]
//   out: INST_ADDR[32], FETCH (an instruction is taken this cycle)
//        data port: REQ_VALID, REQ_TAG[4], REQ_WRITE, REQ_ADDR[32], REQ_DATA[32],
//        REQ_SIZE[3], REQ_SPACE[2] (0 global, 1 local), REQ_THREAD[10] (the
//        thread's index in the block), RSP_READY; every one of them comes
//        from a register (the register rule). T tags: up to T requests in flight.
//        DISPATCH (an instruction leaves the datapath this cycle; a load's
//        value may arrive later), DISPATCH_WARP[log2 N], DISPATCH_PC[32],
//        DISPATCH_EXEC[W], DONE, ERROR, FAULT_CAUSE[9]
// Capability: GpuWarpStateView, one view per warp.
#include "components/IOComponent.hpp"
#include "components/capabilities/GpuWarpStateView.hpp"
#include "components/selection/ComponentFamily.hpp"
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace circuit::gpu_hw {

class GpuSubPartition : public IOComponent, public GpuWarpStateView {
public:
    GpuSubPartition(std::string name, size_t warps, size_t threads, size_t lanes, size_t registers, size_t tags);
    const char* getTypeName() const override { return type_.c_str(); }
    void buildInternals(ComponentBuilder&) override;
    WarpState snapshotWarpState() const override { return snapshotWarpState(0); }
    size_t warpCount() const override { return warps_; }
    WarpState snapshotWarpState(size_t warp) const override;
private:
    struct Held { std::vector<std::pair<std::weak_ptr<IOComponent>, size_t>> parts; };
    uint64_t read(const std::string& name) const;
    size_t warps_, threads_, lanes_, registers_, tags_;
    std::string type_;
    std::map<std::string, Held> state_;
};

void subPartitionPins(IOComponent* p, size_t warps, size_t threads);

} // namespace circuit::gpu_hw

namespace circuit::families {
// Instances: (4, 4, 2, 16) with 4 tags; (8, 8, 4, 32) with 1, 4 or 16 tags;
// (2, 32, 16, 32) with 4 tags, with the tensor unit (HMMA; stage 11).
const ComponentFamily& gpuSubPartition(size_t warps, size_t threads, size_t lanes, size_t registers, size_t tags);
}
