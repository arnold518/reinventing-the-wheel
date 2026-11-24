#pragma once
// Joins P requesters' data ports into one (Part III stage 11; the stage 11
// record): the SM's four sub-partitions into its L1. Every port speaks the
// tagged protocol of § 8.5 with the atomic field of stage 11. A request
// keeps its tag with the requester's number above it (two more bits for
// four), and the answer goes back to the requester its tag names. Each
// requester has a two-entry queue; one request moves on per cycle, round
// robin. Every output comes from a register (the register rule).
//
// Pins (P requesters p, U-bit tags):
//   from requester p, in:  REQ_VALID_p, REQ_TAG_p[U], REQ_WRITE_p, REQ_ATOM_p[6],
//        REQ_ADDR_p[32], REQ_DATA_p[32], REQ_SIZE_p[3], REQ_SPACE_p[2],
//        REQ_THREAD_p[10], RSP_READY_p
//   to requester p, out: REQ_READY_p, RSP_VALID_p, RSP_TAG_p[U], RSP_DATA_p[32]
//   towards memory, out: DREQ_VALID, DREQ_TAG[U + log2 P], DREQ_WRITE,
//        DREQ_ATOM[6], DREQ_ADDR[32], DREQ_DATA[32], DREQ_SIZE[3],
//        DREQ_SPACE[2], DREQ_THREAD[10], DRSP_READY
//   from memory, in: DREQ_READY, DRSP_VALID, DRSP_TAG[U + log2 P], DRSP_DATA[32]
#include "components/IOComponent.hpp"
#include "components/selection/ComponentFamily.hpp"
#include <string>

namespace circuit::gpu_hw {

class GpuPortMux : public IOComponent {
public:
    GpuPortMux(std::string name, size_t ports, size_t tagBits);
    const char* getTypeName() const override { return type_.c_str(); }
    void buildInternals(ComponentBuilder&) override;
private:
    size_t ports_, tagBits_;
    std::string type_;
};

void portMuxPins(IOComponent* p, size_t ports, size_t tagBits);

} // namespace circuit::gpu_hw

namespace circuit::families {
// Instance: 4 ports of 4-bit tags.
const ComponentFamily& gpuPortMux(size_t ports, size_t tagBits);
}
