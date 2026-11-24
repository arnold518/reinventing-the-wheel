#pragma once
// A streaming multiprocessor (Part III stages 10 and 11): sub-partitions,
// the shared memory and the L1 data cache, joined by the tagged protocol
// of § 8.5. Stage 10 builds it with one sub-partition.
//
// Pins (one sub-partition of N warps of W threads):
//   in:  CLK, RST, LAUNCH, CTAID_X / CTAID_Y / CTAID_Z[32], CONST_WE,
//        CONST_ADDR[7], CONST_DATA[32], INST_LO[64], INST_HI[64]
//        memory side (the L1's downstream port): MREQ_READY, MRSP_VALID,
//        MRSP_TAG[4], MRSP_DATA[32], MRSP_BEAT[3], MRSP_LAST
//   out: INST_ADDR[32], FETCH, DISPATCH, DISPATCH_WARP, DISPATCH_PC[32],
//        DISPATCH_EXEC[W], DONE, ERROR, FAULT_CAUSE[10]
//        memory side: MREQ_VALID, MREQ_TAG[4], MREQ_WRITE, MREQ_LINE,
//        MREQ_ADDR[32], MREQ_DATA[32], MREQ_SIZE[3], MREQ_SPACE[2],
//        MREQ_THREAD[10], MRSP_READY
//        L1_HITS[16], L1_MISSES[16], L1_FILLS[16], SH_CONFLICT_CYCLES[6]
// Capability: GpuWarpStateView (the sub-partition's warps).
#include "components/IOComponent.hpp"
#include "components/capabilities/GpuWarpStateView.hpp"
#include "components/selection/ComponentFamily.hpp"
#include <memory>
#include <string>

namespace circuit::gpu_hw {

class GpuSm : public IOComponent, public GpuWarpStateView {
public:
    GpuSm(std::string name, size_t warps, size_t threads, size_t lanes, size_t registers, size_t tags);
    const char* getTypeName() const override { return type_.c_str(); }
    void buildInternals(ComponentBuilder&) override;
    WarpState snapshotWarpState() const override { return snapshotWarpState(0); }
    size_t warpCount() const override { return warps_; }
    WarpState snapshotWarpState(size_t warp) const override;
private:
    size_t warps_, threads_, lanes_, registers_, tags_;
    std::string type_;
    std::weak_ptr<IOComponent> sub_;
};

void smPins(IOComponent* p, size_t warps, size_t threads);

} // namespace circuit::gpu_hw

namespace circuit::families {
// Instances: (4, 4, 2, 16, 4 tags) and (8, 8, 4, 32, 16 tags).
const ComponentFamily& gpuSm(size_t warps, size_t threads, size_t lanes, size_t registers, size_t tags);
}
