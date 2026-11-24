#pragma once
// The SM's L1 data cache (Part III stage 10; the stage 10 record): 8 sets
// of 2 ways of 32-byte lines (512 bytes), non-blocking.
//
// - Upstream (from the sub-partitions) and downstream (towards L2 and
//   memory) both speak the tagged protocol of § 8.5; every output comes
//   from a register.
// - A global load that hits is answered from the line. A miss takes one of
//   4 miss entries, which sends one line fill downstream; later misses to
//   the same line wait in that entry (up to 8), so one fill answers them
//   all (this is where a warp's accesses to one line are merged).
// - Global stores are written through: each is sent downstream, and the
//   line is updated if present; the store is answered when memory answers
//   it. A store to a line whose fill is under way waits for the fill.
// - Local accesses pass through uncached (8 pass entries for stores, local
//   accesses and atomics).
// - A global atomic (stage 11, REQ_ATOM bit 4) is passed on to memory like a
//   store, waits for a fill under way, and drops the line if the L1 holds
//   it; it is answered with memory's answer (the word before the update).
//
// Pins (upstream tags of U bits):
//   upstream, in:  CLK, RST, REQ_VALID, REQ_TAG[U], REQ_WRITE, REQ_ADDR[32],
//                  REQ_DATA[32], REQ_SIZE[3], REQ_SPACE[2], REQ_THREAD[10], REQ_ATOM[6], RSP_READY
//   upstream, out: REQ_READY, RSP_VALID, RSP_TAG[U], RSP_DATA[32] (a load's
//                  addressed bytes in the low bits)
//   downstream, out: MREQ_VALID, MREQ_TAG[4], MREQ_WRITE, MREQ_LINE (a
//                  line fill: 8 answers, one per word), MREQ_ADDR[32],
//                  MREQ_DATA[32], MREQ_SIZE[3], MREQ_SPACE[2], MREQ_THREAD[10], MREQ_ATOM[6], MRSP_READY
//   downstream, in: MREQ_READY, MRSP_VALID, MRSP_TAG[4], MRSP_DATA[32],
//                  MRSP_BEAT[3] (the word of a fill), MRSP_LAST
//   out: HITS[16], MISSES[16], FILLS[16] (counters since reset)
#include "components/IOComponent.hpp"
#include "components/selection/ComponentFamily.hpp"
#include <string>

namespace circuit::gpu_hw {

class GpuL1 : public IOComponent {
public:
    GpuL1(std::string name, size_t upstreamTagBits);
    const char* getTypeName() const override { return type_.c_str(); }
    void buildInternals(ComponentBuilder&) override;
private:
    size_t utb_;
    std::string type_;
};

void l1Pins(IOComponent* p, size_t upstreamTagBits);

} // namespace circuit::gpu_hw

namespace circuit::families {
// Instances: 4 upstream tag bits (one sub-partition) and 6 (four).
const ComponentFamily& gpuL1(size_t upstreamTagBits);
}
