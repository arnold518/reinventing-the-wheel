#include "modules/gpu/GpuSm.hpp"

#include "GpuCoreParts.hpp"
#include "components/selection/FamilyRegistration.hpp"
#include "modules/gpu/GpuL1.hpp"
#include "modules/gpu/GpuPortMux.hpp"
#include "modules/gpu/GpuSharedMemory.hpp"
#include "modules/gpu/GpuSharedMux.hpp"
#include "modules/gpu/GpuSubPartition.hpp"

namespace circuit::gpu_hw {

using namespace circuit::floating::detail;
using namespace circuit::gpu_hw::core_parts;

void smPins(IOComponent* p, size_t subPartitions, size_t warps, size_t threads) {
    const size_t nw = std::max<size_t>(1, log2Exact(warps)) + 2;
    for (auto n : {"CLK", "RST", "LAUNCH"}) p->addPin(n, PinType::INPUT);
    for (auto n : {"CTAID_X", "CTAID_Y", "CTAID_Z"}) wordPins(p, n, PinType::INPUT, 32);
    p->addPin("CONST_WE", PinType::INPUT);
    wordPins(p, "CONST_ADDR", PinType::INPUT, 7);
    wordPins(p, "CONST_DATA", PinType::INPUT, 32);
    for (size_t k = 0; k < subPartitions; ++k) {
        const std::string s = "_" + std::to_string(k);
        wordPins(p, "INST_LO" + s, PinType::INPUT, 64);
        wordPins(p, "INST_HI" + s, PinType::INPUT, 64);
        wordPins(p, "INST_ADDR" + s, PinType::OUTPUT, 32);
        for (auto n : {"FETCH", "DISPATCH"}) p->addPin(n + s, PinType::OUTPUT);
        wordPins(p, "DISPATCH_WARP" + s, PinType::OUTPUT, nw);
        wordPins(p, "DISPATCH_PC" + s, PinType::OUTPUT, 32);
        wordPins(p, "DISPATCH_EXEC" + s, PinType::OUTPUT, threads);
    }
    for (auto n : {"MREQ_READY", "MRSP_VALID", "MRSP_LAST"}) p->addPin(n, PinType::INPUT);
    wordPins(p, "MRSP_TAG", PinType::INPUT, 4);
    wordPins(p, "MRSP_DATA", PinType::INPUT, 32);
    wordPins(p, "MRSP_BEAT", PinType::INPUT, 3);
    for (auto n : {"DONE", "ERROR"}) p->addPin(n, PinType::OUTPUT);
    wordPins(p, "FAULT_CAUSE", PinType::OUTPUT, 10);
    for (auto n : {"MREQ_VALID", "MREQ_WRITE", "MREQ_LINE", "MRSP_READY"}) p->addPin(n, PinType::OUTPUT);
    wordPins(p, "MREQ_TAG", PinType::OUTPUT, 4);
    wordPins(p, "MREQ_ADDR", PinType::OUTPUT, 32);
    wordPins(p, "MREQ_DATA", PinType::OUTPUT, 32);
    wordPins(p, "MREQ_SIZE", PinType::OUTPUT, 3);
    wordPins(p, "MREQ_SPACE", PinType::OUTPUT, 2);
    wordPins(p, "MREQ_THREAD", PinType::OUTPUT, 10);
    wordPins(p, "MREQ_ATOM", PinType::OUTPUT, 6);
    for (auto n : {"L1_HITS", "L1_MISSES", "L1_FILLS"}) wordPins(p, n, PinType::OUTPUT, 16);
    wordPins(p, "SH_CONFLICT_CYCLES", PinType::OUTPUT, 6);
}

GpuSm::GpuSm(std::string name, size_t subPartitions, size_t warps, size_t threads, size_t lanes, size_t registers, size_t tags, size_t sharedKb)
    : IOComponent(std::move(name), [subPartitions, warps, threads](IOComponent* p) { smPins(p, subPartitions, warps, threads); }),
      subPartitions_(subPartitions), warps_(warps), threads_(threads), lanes_(lanes), registers_(registers), tags_(tags), sharedKb_(sharedKb),
      type_("GpuSm<" + std::to_string(subPartitions) + "," + std::to_string(warps) + "," + std::to_string(threads) + "," + std::to_string(lanes) + "," +
            std::to_string(registers) + "," + std::to_string(tags) + "," + std::to_string(sharedKb) + ">") {
    if (subPartitions != 1 && subPartitions != 4) throw std::invalid_argument("GpuSm: 1 or 4 sub-partitions");
}

void GpuSm::buildInternals(ComponentBuilder& b) {
    Logic l(b);
    constantsFirst(l);
    const size_t SP = subPartitions_, W = threads_, sb = log2Exact(SP);
    auto num = [](size_t k) { return std::to_string(k); };
    auto in = [&](const std::string& n) { return getInputPinDynamic(n); };
    auto out = [&](const std::string& n) { return getOutputPinDynamic(n); };
    auto link = [&](const std::shared_ptr<IOComponent>& from, const std::string& a, const std::shared_ptr<IOComponent>& to, const std::string& c) {
        l.wire(from->getOutputPinDynamic(a), to->getInputPinDynamic(c));
    };
    subs_.clear();
    std::vector<std::shared_ptr<IOComponent>> sub;
    for (size_t k = 0; k < SP; ++k) {
        sub.push_back(part(b, families::gpuSubPartition(warps_, threads_, lanes_, registers_, tags_), "SUB_PARTITION_" + num(k)));
        subs_.push_back(sub.back());
    }
    auto shared = part(b, families::gpuSharedMemory(W, sharedKb_), "SHARED_MEMORY");
    auto l1 = part(b, families::gpuL1(4 + sb), "L1");
    std::shared_ptr<IOComponent> portMux, sharedMux;
    if (SP > 1) {
        portMux = part(b, families::gpuPortMux(SP, 4), "PORT_MUX");
        sharedMux = part(b, families::gpuSharedMux(SP, W), "SHARED_MUX");
    }
    std::vector<std::shared_ptr<IOComponent>> clocked{shared, l1};
    clocked.insert(clocked.end(), sub.begin(), sub.end());
    if (portMux) {
        clocked.push_back(portMux);
        clocked.push_back(sharedMux);
    }
    for (const auto& c : clocked)
        for (const char* n : {"CLK", "RST"}) l.wire(in(n), c->getInputPinDynamic(n));

    // ---- each sub-partition: launch, constants, its instruction port, its number ----
    const P barLocal = l.bit(false);
    for (size_t k = 0; k < SP; ++k) {
        const std::string s = "_" + num(k);
        for (const char* n : {"LAUNCH", "CTAID_X", "CTAID_Y", "CTAID_Z", "CONST_WE", "CONST_ADDR", "CONST_DATA"}) l.wire(in(n), sub[k]->getInputPinDynamic(n));
        l.wire(in("INST_LO" + s), sub[k]->getInputPinDynamic("INST_LO"));
        l.wire(in("INST_HI" + s), sub[k]->getInputPinDynamic("INST_HI"));
        for (const char* n : {"INST_ADDR", "FETCH", "DISPATCH", "DISPATCH_WARP", "DISPATCH_PC", "DISPATCH_EXEC"})
            l.wire(sub[k]->getOutputPinDynamic(n), out(n + s));
        wireWord(l, constantBits(l, k, 2), sub[k], "SP_INDEX");
        wireWord(l, constantBits(l, sb, 2), sub[k], "SP_SHIFT");
        wireWord(l, {barLocal}, sub[k], "BAR_LOCAL");
    }

    // ---- SM_CONTROL: the block barrier across sub-partitions, completion, faults ----
    Signals ctlIn;
    for (size_t k = 0; k < SP; ++k) {
        const std::string s = "_" + num(k);
        ctlIn.push_back({"QUIET" + s, partWord(l, sub[k], "BAR_QUIET", 1)});
        ctlIn.push_back({"ANY" + s, partWord(l, sub[k], "BAR_ANY", 1)});
        ctlIn.push_back({"DONE" + s, partWord(l, sub[k], "DONE", 1)});
        ctlIn.push_back({"ERROR" + s, partWord(l, sub[k], "ERROR", 1)});
        ctlIn.push_back({"CAUSE" + s, partWord(l, sub[k], "FAULT_CAUSE", 10)});
    }
    const auto ctl = step(b, l, "SM_CONTROL", "GpuSmControl", ctlIn, {{"BAR_GO", 1}, {"DONE", 1}, {"ERROR", 1}, {"CAUSE", 10}},
        [SP](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            V quiet, any, done, error;
            V cause = constantBits(g, 0, 10);
            for (size_t k = 0; k < SP; ++k) {
                const std::string s = "_" + std::to_string(k);
                quiet.push_back(in.at("QUIET" + s)[0]);
                any.push_back(in.at("ANY" + s)[0]);
                done.push_back(in.at("DONE" + s)[0]);
                error.push_back(in.at("ERROR" + s)[0]);
                cause = orWords(g, cause, in.at("CAUSE" + s));
            }
            // Every sub-partition quiet and a warp parked somewhere: all parked warps go on.
            const P go = g.land({allOf(g, quiet), anyOf(g, any)});
            return {{"BAR_GO", {go}}, {"DONE", {allOf(g, done)}}, {"ERROR", {anyOf(g, error)}}, {"CAUSE", cause}};
        });
    for (size_t k = 0; k < SP; ++k) wireWord(l, ctl.at("BAR_GO"), sub[k], "BAR_GO");
    driveWord(l, ctl.at("DONE"), *this, "DONE");
    driveWord(l, ctl.at("ERROR"), *this, "ERROR");
    driveWord(l, ctl.at("CAUSE"), *this, "FAULT_CAUSE");

    // ---- data ports: to the L1, through the port multiplexer when there are several ----
    const std::vector<std::string> reqOut{"REQ_VALID", "REQ_TAG", "REQ_WRITE", "REQ_ATOM", "REQ_ADDR", "REQ_DATA", "REQ_SIZE", "REQ_SPACE", "REQ_THREAD",
                                          "RSP_READY"};
    const std::vector<std::string> rspIn{"REQ_READY", "RSP_VALID", "RSP_TAG", "RSP_DATA"};
    if (SP == 1) {
        for (const auto& n : reqOut) link(sub[0], n, l1, n);
        for (const auto& n : rspIn) link(l1, n, sub[0], n);
    } else {
        for (size_t k = 0; k < SP; ++k) {
            const std::string s = "_" + num(k);
            for (const auto& n : reqOut) link(sub[k], n, portMux, n + s);
            for (const auto& n : rspIn) link(portMux, n + s, sub[k], n);
        }
        for (const char* n : {"VALID", "TAG", "WRITE", "ATOM", "ADDR", "DATA", "SIZE", "SPACE", "THREAD"})
            link(portMux, std::string("DREQ_") + n, l1, std::string("REQ_") + n);
        link(portMux, "DRSP_READY", l1, "RSP_READY");
        link(l1, "REQ_READY", portMux, "DREQ_READY");
        for (const char* n : {"VALID", "TAG", "DATA"}) link(l1, std::string("RSP_") + n, portMux, std::string("DRSP_") + n);
    }

    // ---- shared ports: to the shared memory, through the shared multiplexer when there are several ----
    if (SP == 1) {
        for (const char* n : {"VALID", "WRITE", "ATOM", "MASK"}) link(sub[0], std::string("SH_REQ_") + n, shared, std::string("REQ_") + n);
        for (size_t t = 0; t < W; ++t) {
            link(sub[0], "SH_REQ_ADDR_" + num(t), shared, "REQ_ADDR_" + num(t));
            link(sub[0], "SH_REQ_DATA_" + num(t), shared, "REQ_DATA_" + num(t));
            link(shared, "RSP_DATA_" + num(t), sub[0], "SH_RSP_DATA_" + num(t));
        }
        link(shared, "REQ_READY", sub[0], "SH_REQ_READY");
        link(shared, "RSP_VALID", sub[0], "SH_RSP_VALID");
        link(shared, "FAULT", sub[0], "SH_FAULT");
    } else {
        for (size_t k = 0; k < SP; ++k) {
            const std::string s = "_" + num(k);
            for (const char* n : {"VALID", "WRITE", "ATOM", "MASK"}) link(sub[k], std::string("SH_REQ_") + n, sharedMux, std::string("SH_REQ_") + n + s);
            for (size_t t = 0; t < W; ++t) {
                link(sub[k], "SH_REQ_ADDR_" + num(t), sharedMux, "SH_REQ_ADDR" + s + "_" + num(t));
                link(sub[k], "SH_REQ_DATA_" + num(t), sharedMux, "SH_REQ_DATA" + s + "_" + num(t));
                link(sharedMux, "SH_RSP_DATA" + s + "_" + num(t), sub[k], "SH_RSP_DATA_" + num(t));
            }
            for (const char* n : {"SH_REQ_READY", "SH_RSP_VALID", "SH_FAULT"}) link(sharedMux, n + s, sub[k], n);
        }
        for (const char* n : {"REQ_VALID", "REQ_WRITE", "REQ_ATOM", "REQ_MASK"}) link(sharedMux, n, shared, n);
        for (size_t t = 0; t < W; ++t) {
            link(sharedMux, "REQ_ADDR_" + num(t), shared, "REQ_ADDR_" + num(t));
            link(sharedMux, "REQ_DATA_" + num(t), shared, "REQ_DATA_" + num(t));
            link(shared, "RSP_DATA_" + num(t), sharedMux, "RSP_DATA_" + num(t));
        }
        for (const char* n : {"REQ_READY", "RSP_VALID", "FAULT"}) link(shared, n, sharedMux, n);
    }

    // ---- the L1's downstream port is the SM's memory side ----
    for (const char* n : {"MREQ_READY", "MRSP_VALID", "MRSP_TAG", "MRSP_DATA", "MRSP_BEAT", "MRSP_LAST"}) l.wire(in(n), l1->getInputPinDynamic(n));
    for (const char* n : {"MREQ_VALID", "MREQ_TAG", "MREQ_WRITE", "MREQ_LINE", "MREQ_ADDR", "MREQ_DATA", "MREQ_SIZE", "MREQ_SPACE", "MREQ_THREAD",
                          "MREQ_ATOM", "MRSP_READY"})
        l.wire(l1->getOutputPinDynamic(n), out(n));
    l.wire(l1->getOutputPinDynamic("HITS"), out("L1_HITS"));
    l.wire(l1->getOutputPinDynamic("MISSES"), out("L1_MISSES"));
    l.wire(l1->getOutputPinDynamic("FILLS"), out("L1_FILLS"));
    l.wire(shared->getOutputPinDynamic("CONFLICT_CYCLES"), out("SH_CONFLICT_CYCLES"));
    l.finish();
}

// Warp g of the block is warp g / P of sub-partition g mod P.
WarpState GpuSm::snapshotWarpState(size_t warp) const {
    const size_t SP = subPartitions_;
    if (warp >= SP * warps_) throw std::out_of_range("GpuSm: no such warp");
    const auto sub = std::dynamic_pointer_cast<GpuWarpStateView>(subs_.at(warp % SP).lock());
    if (!sub) throw std::logic_error("GpuSm is not built");
    return sub->snapshotWarpState(warp / SP);
}

} // namespace circuit::gpu_hw

namespace circuit::families {
namespace {
template <size_t P, size_t N, size_t W, size_t L, size_t R, size_t T, size_t K> const ComponentFamily& smFamily() {
    static const std::string id = "gpu.sm.p" + std::to_string(P) + ".n" + std::to_string(N) + ".w" + std::to_string(W) + ".l" + std::to_string(L) +
                                  ".r" + std::to_string(R) + ".t" + std::to_string(T) + ".k" + std::to_string(K);
    static const std::string type = "GpuSm<" + std::to_string(P) + "," + std::to_string(N) + "," + std::to_string(W) + "," + std::to_string(L) + "," +
                                    std::to_string(R) + "," + std::to_string(T) + "," + std::to_string(K) + ">";
    static const ComponentFamily family{id, type, [](IOComponent* p) { circuit::gpu_hw::smPins(p, P, N, W); },
        [](const std::string& n, const std::shared_ptr<BuildContext>& c) {
            return Component::createWithContext<circuit::gpu_hw::GpuSm>(c, n, P, N, W, L, R, T, K);
        },
        nullptr};
    return family;
}
} // namespace
const ComponentFamily& gpuSm(size_t subPartitions, size_t warps, size_t threads, size_t lanes, size_t registers, size_t tags, size_t sharedKb) {
    if (subPartitions == 1 && warps == 4 && threads == 4 && lanes == 2 && registers == 16 && tags == 4 && sharedKb == 1)
        return smFamily<1, 4, 4, 2, 16, 4, 1>();
    if (subPartitions == 1 && warps == 8 && threads == 8 && lanes == 4 && registers == 32 && tags == 16 && sharedKb == 1)
        return smFamily<1, 8, 8, 4, 32, 16, 1>();
    if (subPartitions == 4 && warps == 8 && threads == 8 && lanes == 4 && registers == 32 && tags == 16 && sharedKb == 2)
        return smFamily<4, 8, 8, 4, 32, 16, 2>();
    // Stage 11's tensor unit: one sub-partition of 32-thread warps.
    if (subPartitions == 1 && warps == 2 && threads == 32 && lanes == 16 && registers == 32 && tags == 4 && sharedKb == 1)
        return smFamily<1, 2, 32, 16, 32, 4, 1>();
    throw std::invalid_argument("GpuSm: instances are (1, 4, 4, 2, 16, 4, 1 KB), (1, 8, 8, 4, 32, 16, 1 KB), (4, 8, 8, 4, 32, 16, 2 KB) and "
                                "(1, 2, 32, 16, 32, 4, 1 KB)");
}
} // namespace circuit::families
