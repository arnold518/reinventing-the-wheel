#include "modules/gpu/GpuSm.hpp"

#include "GpuCoreParts.hpp"
#include "components/selection/FamilyRegistration.hpp"
#include "modules/gpu/GpuL1.hpp"
#include "modules/gpu/GpuSharedMemory.hpp"
#include "modules/gpu/GpuSubPartition.hpp"

namespace circuit::gpu_hw {

using namespace circuit::floating::detail;
using namespace circuit::gpu_hw::core_parts;

void smPins(IOComponent* p, size_t warps, size_t threads) {
    const size_t nw = std::max<size_t>(1, log2Exact(warps));
    for (auto n : {"CLK", "RST", "LAUNCH"}) p->addPin(n, PinType::INPUT);
    for (auto n : {"CTAID_X", "CTAID_Y", "CTAID_Z"}) wordPins(p, n, PinType::INPUT, 32);
    p->addPin("CONST_WE", PinType::INPUT);
    wordPins(p, "CONST_ADDR", PinType::INPUT, 7);
    wordPins(p, "CONST_DATA", PinType::INPUT, 32);
    wordPins(p, "INST_LO", PinType::INPUT, 64);
    wordPins(p, "INST_HI", PinType::INPUT, 64);
    for (auto n : {"MREQ_READY", "MRSP_VALID", "MRSP_LAST"}) p->addPin(n, PinType::INPUT);
    wordPins(p, "MRSP_TAG", PinType::INPUT, 4);
    wordPins(p, "MRSP_DATA", PinType::INPUT, 32);
    wordPins(p, "MRSP_BEAT", PinType::INPUT, 3);
    wordPins(p, "INST_ADDR", PinType::OUTPUT, 32);
    p->addPin("FETCH", PinType::OUTPUT);
    p->addPin("DISPATCH", PinType::OUTPUT);
    wordPins(p, "DISPATCH_WARP", PinType::OUTPUT, nw);
    wordPins(p, "DISPATCH_PC", PinType::OUTPUT, 32);
    wordPins(p, "DISPATCH_EXEC", PinType::OUTPUT, threads);
    for (auto n : {"DONE", "ERROR"}) p->addPin(n, PinType::OUTPUT);
    wordPins(p, "FAULT_CAUSE", PinType::OUTPUT, 10);
    for (auto n : {"MREQ_VALID", "MREQ_WRITE", "MREQ_LINE", "MRSP_READY"}) p->addPin(n, PinType::OUTPUT);
    wordPins(p, "MREQ_TAG", PinType::OUTPUT, 4);
    wordPins(p, "MREQ_ADDR", PinType::OUTPUT, 32);
    wordPins(p, "MREQ_DATA", PinType::OUTPUT, 32);
    wordPins(p, "MREQ_SIZE", PinType::OUTPUT, 3);
    wordPins(p, "MREQ_SPACE", PinType::OUTPUT, 2);
    wordPins(p, "MREQ_THREAD", PinType::OUTPUT, 10);
    for (auto n : {"L1_HITS", "L1_MISSES", "L1_FILLS"}) wordPins(p, n, PinType::OUTPUT, 16);
    wordPins(p, "SH_CONFLICT_CYCLES", PinType::OUTPUT, 6);
}

GpuSm::GpuSm(std::string name, size_t warps, size_t threads, size_t lanes, size_t registers, size_t tags)
    : IOComponent(std::move(name), [warps, threads](IOComponent* p) { smPins(p, warps, threads); }), warps_(warps), threads_(threads),
      lanes_(lanes), registers_(registers), tags_(tags),
      type_("GpuSm<" + std::to_string(warps) + "," + std::to_string(threads) + "," + std::to_string(lanes) + "," + std::to_string(registers) + "," +
            std::to_string(tags) + ">") {}

void GpuSm::buildInternals(ComponentBuilder& b) {
    Logic l(b);
    constantsFirst(l);
    const size_t W = threads_;
    auto sub = part(b, families::gpuSubPartition(warps_, threads_, lanes_, registers_, tags_), "SUB_PARTITION_0");
    auto shared = part(b, families::gpuSharedMemory(W), "SHARED_MEMORY");
    auto l1 = part(b, families::gpuL1(4), "L1");
    sub_ = sub;
    auto in = [&](const std::string& n) { return getInputPinDynamic(n); };
    auto out = [&](const std::string& n) { return getOutputPinDynamic(n); };
    auto link = [&](const std::shared_ptr<IOComponent>& from, const std::string& a, const std::shared_ptr<IOComponent>& to, const std::string& c) {
        l.wire(from->getOutputPinDynamic(a), to->getInputPinDynamic(c));
    };
    // The SM's own inputs and outputs.
    for (const auto& part : {sub, shared, l1})
        for (const char* n : {"CLK", "RST"}) l.wire(in(n), part->getInputPinDynamic(n));
    for (const char* n : {"LAUNCH", "CTAID_X", "CTAID_Y", "CTAID_Z", "CONST_WE", "CONST_ADDR", "CONST_DATA", "INST_LO", "INST_HI"})
        l.wire(in(n), sub->getInputPinDynamic(n));
    for (const char* n : {"INST_ADDR", "FETCH", "DISPATCH", "DISPATCH_WARP", "DISPATCH_PC", "DISPATCH_EXEC", "DONE", "ERROR", "FAULT_CAUSE"})
        l.wire(sub->getOutputPinDynamic(n), out(n));
    // The sub-partition's data port to the L1's upstream port.
    for (const char* n : {"REQ_VALID", "REQ_TAG", "REQ_WRITE", "REQ_ADDR", "REQ_DATA", "REQ_SIZE", "REQ_SPACE", "REQ_THREAD", "RSP_READY"})
        link(sub, n, l1, n);
    for (const char* n : {"REQ_READY", "RSP_VALID", "RSP_TAG", "RSP_DATA"}) link(l1, n, sub, n);
    // The sub-partition's shared port to the shared memory.
    link(sub, "SH_REQ_VALID", shared, "REQ_VALID");
    link(sub, "SH_REQ_WRITE", shared, "REQ_WRITE");
    link(sub, "SH_REQ_MASK", shared, "REQ_MASK");
    for (size_t t = 0; t < W; ++t) {
        link(sub, "SH_REQ_ADDR_" + std::to_string(t), shared, "REQ_ADDR_" + std::to_string(t));
        link(sub, "SH_REQ_DATA_" + std::to_string(t), shared, "REQ_DATA_" + std::to_string(t));
        link(shared, "RSP_DATA_" + std::to_string(t), sub, "SH_RSP_DATA_" + std::to_string(t));
    }
    link(shared, "REQ_READY", sub, "SH_REQ_READY");
    link(shared, "RSP_VALID", sub, "SH_RSP_VALID");
    link(shared, "FAULT", sub, "SH_FAULT");
    // The L1's downstream port is the SM's memory side.
    for (const char* n : {"MREQ_READY", "MRSP_VALID", "MRSP_TAG", "MRSP_DATA", "MRSP_BEAT", "MRSP_LAST"}) l.wire(in(n), l1->getInputPinDynamic(n));
    for (const char* n : {"MREQ_VALID", "MREQ_TAG", "MREQ_WRITE", "MREQ_LINE", "MREQ_ADDR", "MREQ_DATA", "MREQ_SIZE", "MREQ_SPACE", "MREQ_THREAD",
                          "MRSP_READY"})
        l.wire(l1->getOutputPinDynamic(n), out(n));
    l.wire(l1->getOutputPinDynamic("HITS"), out("L1_HITS"));
    l.wire(l1->getOutputPinDynamic("MISSES"), out("L1_MISSES"));
    l.wire(l1->getOutputPinDynamic("FILLS"), out("L1_FILLS"));
    l.wire(shared->getOutputPinDynamic("CONFLICT_CYCLES"), out("SH_CONFLICT_CYCLES"));
    l.finish();
}

WarpState GpuSm::snapshotWarpState(size_t warp) const {
    const auto sub = std::dynamic_pointer_cast<GpuWarpStateView>(sub_.lock());
    if (!sub) throw std::logic_error("GpuSm is not built");
    return sub->snapshotWarpState(warp);
}

} // namespace circuit::gpu_hw

namespace circuit::families {
namespace {
template <size_t N, size_t W, size_t L, size_t R, size_t T> const ComponentFamily& smFamily() {
    static const std::string id = "gpu.sm.p1.n" + std::to_string(N) + ".w" + std::to_string(W) + ".l" + std::to_string(L) + ".r" + std::to_string(R) +
                                  ".t" + std::to_string(T);
    static const std::string type =
        "GpuSm<" + std::to_string(N) + "," + std::to_string(W) + "," + std::to_string(L) + "," + std::to_string(R) + "," + std::to_string(T) + ">";
    static const ComponentFamily family{id, type, [](IOComponent* p) { circuit::gpu_hw::smPins(p, N, W); },
        [](const std::string& n, const std::shared_ptr<BuildContext>& c) {
            return Component::createWithContext<circuit::gpu_hw::GpuSm>(c, n, N, W, L, R, T);
        },
        nullptr};
    return family;
}
} // namespace
const ComponentFamily& gpuSm(size_t warps, size_t threads, size_t lanes, size_t registers, size_t tags) {
    if (warps == 4 && threads == 4 && lanes == 2 && registers == 16 && tags == 4) return smFamily<4, 4, 2, 16, 4>();
    if (warps == 8 && threads == 8 && lanes == 4 && registers == 32 && tags == 16) return smFamily<8, 8, 4, 32, 16>();
    throw std::invalid_argument("GpuSm: instances are (4, 4, 2, 16, 4) and (8, 8, 4, 32, 16)");
}
} // namespace circuit::families
