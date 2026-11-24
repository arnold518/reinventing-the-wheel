#pragma once
// The SM's shared memory (Part III stages 10 and 11): K KB in
// 32 banks of 4-byte words (word w in bank w mod 32, as Volta's), with one
// warp-wide port. Each cycle every bank serves one word: all pending threads
// that want that word (a read is broadcast, of a write the highest thread
// wins, as lanes run in order); threads that want other words of a bank wait
// for later cycles (a bank conflict).
//
// Pins (W threads):
// An atomic request (stage 11, REQ_ATOM bit 4) goes through the one atomic
// unit: one thread per cycle, in thread order, each answered with the word
// before its update.
//
//   in:  CLK, RST, REQ_VALID, REQ_WRITE, REQ_ATOM[6], REQ_MASK[W] (the threads that
//        access), REQ_ADDR_t[16] (thread t's byte address in the shared
//        window), REQ_DATA_t[32] (its store data)
//   out: REQ_READY, RSP_VALID (one cycle: every thread served; the loaded
//        words in RSP_DATA_t[32]), FAULT (an address beyond 1 KB or not
//        4-byte aligned; held until reset), CONFLICT_CYCLES[6] (cycles the
//        last request took, 1 with no conflict)
// The outputs come from registers alone (the register rule of § 8.5).
#include "components/IOComponent.hpp"
#include "components/selection/ComponentFamily.hpp"
#include <string>

namespace circuit { class ComponentCatalog; }

namespace circuit::gpu_hw {

class GpuSharedMemory : public IOComponent {
public:
    GpuSharedMemory(std::string name, size_t threads, size_t kilobytes);
    const char* getTypeName() const override { return type_.c_str(); }
    void buildInternals(ComponentBuilder&) override;
private:
    size_t threads_, kilobytes_;
    std::string type_;
};

void sharedMemoryPins(IOComponent* p, size_t threads);
inline constexpr size_t SHARED_BANKS = 32;
// The SM's memory units (shared memory, L1) in the catalog.
void registerGpuMemoryParts(ComponentCatalog& catalog);

} // namespace circuit::gpu_hw

namespace circuit::families {
// Instances: 4 threads 1 KB, 8 threads 1 KB and 2 KB.
const ComponentFamily& gpuSharedMemory(size_t threads, size_t kilobytes = 1);
}
