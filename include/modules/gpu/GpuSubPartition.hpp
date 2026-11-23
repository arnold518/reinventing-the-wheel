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
//        data port: MEM_READY, MEM_DATA_IN[32]
//   out: INST_ADDR[32], FETCH (an instruction is taken this cycle)
//        data port: MEM_REQ, MEM_WRITE, MEM_ADDR[32], MEM_DATA_OUT[32],
//        MEM_SIZE[3], MEM_SPACE[2] (0 global, 1 local), MEM_THREAD[10] (the
//        thread's index in the block); a request holds until MEM_READY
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
    GpuSubPartition(std::string name, size_t warps, size_t threads, size_t lanes, size_t registers);
    const char* getTypeName() const override { return type_.c_str(); }
    void buildInternals(ComponentBuilder&) override;
    WarpState snapshotWarpState() const override { return snapshotWarpState(0); }
    size_t warpCount() const override { return warps_; }
    WarpState snapshotWarpState(size_t warp) const override;
private:
    struct Held { std::vector<std::pair<std::weak_ptr<IOComponent>, size_t>> parts; };
    uint64_t read(const std::string& name) const;
    size_t warps_, threads_, lanes_, registers_;
    std::string type_;
    std::map<std::string, Held> state_;
};

void subPartitionPins(IOComponent* p, size_t warps, size_t threads);

} // namespace circuit::gpu_hw

namespace circuit::families {
// Instances: (4, 4, 2, 16) and (8, 8, 4, 32).
const ComponentFamily& gpuSubPartition(size_t warps, size_t threads, size_t lanes, size_t registers);
}
