#pragma once
// An L2 slice (Part III stage 12; the stage 12 record): the L1's design
// (GpuL1.hpp) for the lines of one slice (line L is in slice L mod 2), with
// 16 sets of 2 ways (1 KB), answering line fills from the SMs' L1s with
// their 8 words. A line request that hits streams its words, one per
// answer; a miss's waiters that want lines are answered word by word when
// the fill arrives. Stores are written through, atomics passed on to the
// memory controller (which applies them), local accesses passed through.
//
// Pins (upstream tags of U bits: an L1's tag and the SM's number):
//   upstream, in:  CLK, RST, REQ_VALID, REQ_TAG[U], REQ_WRITE, REQ_LINE, REQ_ADDR[32],
//                  REQ_DATA[32], REQ_SIZE[3], REQ_SPACE[2], REQ_THREAD[10], REQ_ATOM[6], RSP_READY
//   upstream, out: REQ_READY, RSP_VALID, RSP_TAG[U], RSP_DATA[32], RSP_BEAT[3], RSP_LAST
//   downstream: as GpuL1's (MREQ_*, MRSP_*), towards the memory controller
//   out: HITS[16], MISSES[16], FILLS[16]
#include "components/IOComponent.hpp"
#include "components/selection/ComponentFamily.hpp"
#include <string>

namespace circuit::gpu_hw {

class GpuL2 : public IOComponent {
public:
    GpuL2(std::string name, size_t upstreamTagBits);
    const char* getTypeName() const override { return type_.c_str(); }
    void buildInternals(ComponentBuilder&) override;
private:
    size_t utb_;
    std::string type_;
};

void l2Pins(IOComponent* p, size_t upstreamTagBits);

} // namespace circuit::gpu_hw

namespace circuit::families {
// Instance: 5 upstream tag bits (two SMs).
const ComponentFamily& gpuL2(size_t upstreamTagBits);
}
