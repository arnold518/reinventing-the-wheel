#pragma once
// A streaming multiprocessor (Part III stages 10 and 11): P sub-partitions,
// the shared memory and the L1 data cache, joined by the tagged protocol
// of § 8.5 (through a port multiplexer and a shared multiplexer when P is
// 4). Warp g of a block runs on sub-partition g mod P as its warp g / P;
// the block barrier spans all sub-partitions.
//
// Pins (P sub-partitions p of N warps of W threads):
//   in:  CLK, RST, LAUNCH, CTAID_X / CTAID_Y / CTAID_Z[32], CONST_WE,
//        CONST_ADDR[7], CONST_DATA[32], INST_LO_p[64], INST_HI_p[64]
//        memory side (the L1's downstream port): MREQ_READY, MRSP_VALID,
//        MRSP_TAG[4], MRSP_DATA[32], MRSP_BEAT[3], MRSP_LAST
//   out: INST_ADDR_p[32], FETCH_p, DISPATCH_p, DISPATCH_WARP_p (the block's
//        warp number), DISPATCH_PC_p[32], DISPATCH_EXEC_p[W], DONE, ERROR,
//        FAULT_CAUSE[10] (every sub-partition's causes)
//        memory side: MREQ_VALID, MREQ_TAG[4], MREQ_WRITE, MREQ_LINE,
//        MREQ_ADDR[32], MREQ_DATA[32], MREQ_SIZE[3], MREQ_SPACE[2],
//        MREQ_THREAD[10], MREQ_ATOM[6], MRSP_READY
//        L1_HITS[16], L1_MISSES[16], L1_FILLS[16], SH_CONFLICT_CYCLES[6]
// Capability: GpuWarpStateView (the block's warps).
#include "components/IOComponent.hpp"
#include "components/capabilities/GpuWarpStateView.hpp"
#include "components/selection/ComponentFamily.hpp"
#include <memory>
#include <string>
#include <vector>

namespace circuit::gpu_hw {

class GpuSm : public IOComponent, public GpuWarpStateView {
public:
    GpuSm(std::string name, size_t subPartitions, size_t warps, size_t threads, size_t lanes, size_t registers, size_t tags, size_t sharedKb);
    const char* getTypeName() const override { return type_.c_str(); }
    void buildInternals(ComponentBuilder&) override;
    WarpState snapshotWarpState() const override { return snapshotWarpState(0); }
    size_t warpCount() const override { return subPartitions_ * warps_; }
    WarpState snapshotWarpState(size_t warp) const override;
private:
    size_t subPartitions_, warps_, threads_, lanes_, registers_, tags_, sharedKb_;
    std::string type_;
    std::vector<std::weak_ptr<IOComponent>> subs_;
};

void smPins(IOComponent* p, size_t subPartitions, size_t warps, size_t threads);

} // namespace circuit::gpu_hw

namespace circuit::families {
// Instances: (1, 4, 4, 2, 16, 4 tags, 1 KB), (1, 8, 8, 4, 32, 16 tags, 1 KB)
// and the full SM (4, 8, 8, 4, 32, 16 tags, 2 KB).
const ComponentFamily& gpuSm(size_t subPartitions, size_t warps, size_t threads, size_t lanes, size_t registers, size_t tags, size_t sharedKb);
}
