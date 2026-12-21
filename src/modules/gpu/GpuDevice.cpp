// The GPU (Part III stage 12; the stage 12 record): the command processor,
// S = 1, 2 or 4 SMs, the crossbar, two L2 slices and their memory
// controllers. With one SM the crossbar is the two-SM one, its second port
// tied off (the campaign 3 record).
//
// Pins (SMs s < S; memory partitions k = 0, 1):
//   in:  CLK, RST, REG_WE, REG_ADDR[5], REG_DATA[32] (the host's registers,
//        GpuCommandProcessor.cpp), INST_LO_s[64], INST_HI_s[64],
//        DRAM_DATA_IN_k[32], HMEM_DATA_IN[32], GMEM_DATA_IN[32]
//   out: BUSY, COMMANDS_DONE[16], ERROR, INST_ADDR_s[32], FETCH_s,
//        DISPATCH_s, DISPATCH_WARP_s, DISPATCH_PC_s[32], DISPATCH_EXEC_s[W],
//        FAULT_CAUSE_s[10], DRAM_EN_k, DRAM_WRITE_k, DRAM_ADDR_k[32],
//        DRAM_DATA_k[32], DRAM_SIZE_k[3], DRAM_SPACE_k[2], DRAM_THREAD_k[10],
//        HMEM_EN, HMEM_WRITE, HMEM_ADDR[32], HMEM_DATA[32], GMEM_EN,
//        GMEM_WRITE, GMEM_ADDR[32], GMEM_DATA[32], L2_HITS_k[16],
//        L2_MISSES_k[16], ROW_HITS_k[16], ROW_MISSES_k[16]
// The DRAM's data, host memory and instruction memory are outside: each
// access shown is answered in the same cycle.
#include "modules/gpu/GpuDevice.hpp"

#include "GpuCoreParts.hpp"
#include "components/selection/FamilyRegistration.hpp"
#include "modules/gpu/GpuCommandProcessor.hpp"
#include "modules/gpu/GpuCrossbar.hpp"
#include "modules/gpu/GpuL2.hpp"
#include "modules/gpu/GpuMemoryController.hpp"
#include "modules/gpu/GpuSm.hpp"

namespace circuit::gpu_hw {

using namespace circuit::floating::detail;
using namespace circuit::gpu_hw::core_parts;

namespace {
constexpr size_t SLICES = 2, WARPS = 4, THREADS = 4;
}

void devicePins(IOComponent* p, size_t sms) {
    for (auto n : {"CLK", "RST", "REG_WE"}) p->addPin(n, PinType::INPUT);
    wordPins(p, "REG_ADDR", PinType::INPUT, 5);
    wordPins(p, "REG_DATA", PinType::INPUT, 32);
    for (auto n : {"HMEM_DATA_IN", "GMEM_DATA_IN"}) wordPins(p, n, PinType::INPUT, 32);
    for (auto n : {"BUSY", "ERROR", "HMEM_EN", "HMEM_WRITE", "GMEM_EN", "GMEM_WRITE"}) p->addPin(n, PinType::OUTPUT);
    wordPins(p, "COMMANDS_DONE", PinType::OUTPUT, 16);
    for (auto n : {"HMEM_ADDR", "HMEM_DATA", "GMEM_ADDR", "GMEM_DATA"}) wordPins(p, n, PinType::OUTPUT, 32);
    for (size_t s = 0; s < sms; ++s) {
        const std::string n = "_" + std::to_string(s);
        wordPins(p, "INST_LO" + n, PinType::INPUT, 64);
        wordPins(p, "INST_HI" + n, PinType::INPUT, 64);
        wordPins(p, "INST_ADDR" + n, PinType::OUTPUT, 32);
        for (auto o : {"FETCH", "DISPATCH"}) p->addPin(o + n, PinType::OUTPUT);
        wordPins(p, "DISPATCH_WARP" + n, PinType::OUTPUT, log2Exact(WARPS) + 2);
        wordPins(p, "DISPATCH_PC" + n, PinType::OUTPUT, 32);
        wordPins(p, "DISPATCH_EXEC" + n, PinType::OUTPUT, THREADS);
        wordPins(p, "FAULT_CAUSE" + n, PinType::OUTPUT, 10);
    }
    for (size_t k = 0; k < SLICES; ++k) {
        const std::string n = "_" + std::to_string(k);
        wordPins(p, "DRAM_DATA_IN" + n, PinType::INPUT, 32);
        for (auto o : {"DRAM_EN", "DRAM_WRITE"}) p->addPin(o + n, PinType::OUTPUT);
        for (auto o : {"DRAM_ADDR", "DRAM_DATA"}) wordPins(p, o + n, PinType::OUTPUT, 32);
        wordPins(p, "DRAM_SIZE" + n, PinType::OUTPUT, 3);
        wordPins(p, "DRAM_SPACE" + n, PinType::OUTPUT, 2);
        wordPins(p, "DRAM_THREAD" + n, PinType::OUTPUT, 10);
        for (auto o : {"L2_HITS", "L2_MISSES", "ROW_HITS", "ROW_MISSES"}) wordPins(p, o + n, PinType::OUTPUT, 16);
    }
}

GpuDevice::GpuDevice(std::string name, size_t sms)
    : IOComponent(std::move(name), [sms](IOComponent* p) { devicePins(p, sms); }), sms_(sms),
      type_(sms == 2 ? std::string("GpuDevice") : "GpuDevice<" + std::to_string(sms) + ">") {
    if (sms != 1 && sms != 2 && sms != 4) throw std::invalid_argument("GpuDevice: 1, 2 or 4 SMs");
}

void GpuDevice::buildInternals(ComponentBuilder& b) {
    Logic l(b);
    constantsFirst(l);
    auto num = [](size_t k) { return std::to_string(k); };
    auto in = [&](const std::string& n) { return getInputPinDynamic(n); };
    auto out = [&](const std::string& n) { return getOutputPinDynamic(n); };
    auto link = [&](const std::shared_ptr<IOComponent>& from, const std::string& a, const std::shared_ptr<IOComponent>& to, const std::string& c) {
        l.wire(from->getOutputPinDynamic(a), to->getInputPinDynamic(c));
    };
    const P rst = readWord(l, *this, "RST", 1)[0];
    // The crossbar has a port per SM, two at least; a request's tag gains the
    // port's number on the way to the L2.
    const size_t SMS = sms_, PORTS = std::max<size_t>(2, sms_);
    auto cp = part(b, families::gpuCommandProcessor(SMS), "COMMAND_PROCESSOR");
    std::vector<std::shared_ptr<IOComponent>> sm, l2, mc;
    for (size_t s = 0; s < SMS; ++s) sm.push_back(part(b, families::gpuSm(1, WARPS, THREADS, 2, 16, 4, 1), "SM_" + num(s)));
    auto xbar = part(b, families::gpuCrossbar(PORTS, SLICES), "CROSSBAR");
    for (size_t k = 0; k < SLICES; ++k) {
        l2.push_back(part(b, families::gpuL2(4 + log2Exact(PORTS)), "L2_" + num(k)));
        mc.push_back(part(b, families::gpuMemoryController(), "MEMORY_CONTROLLER_" + num(k)));
    }
    // Clock everywhere; reset everywhere, and an SM's or the L2's own reset from the command processor.
    std::vector<std::shared_ptr<IOComponent>> all{cp, xbar};
    all.insert(all.end(), sm.begin(), sm.end());
    all.insert(all.end(), l2.begin(), l2.end());
    all.insert(all.end(), mc.begin(), mc.end());
    for (const auto& p : all) l.wire(in("CLK"), p->getInputPinDynamic("CLK"));
    for (const auto& p : {cp, xbar}) l.wire(in("RST"), p->getInputPinDynamic("RST"));
    for (const auto& p : mc) l.wire(in("RST"), p->getInputPinDynamic("RST"));
    const P l2Rst = l.lor({rst, partWord(l, cp, "L2_RST", 1)[0]});
    // Local memory's place in GPU memory, for the crossbar's mapping.
    wireWord(l, partWord(l, cp, "LOCAL_BASE", 32), xbar, "LOCAL_BASE");
    wireWord(l, partWord(l, cp, "LOCAL_SIZE", 32), xbar, "LOCAL_SIZE");
    for (const auto& p : l2) wireWord(l, {l2Rst}, p, "RST");

    // ---- the command processor: the host's registers, the copy engine ----
    for (const char* n : {"REG_WE", "REG_ADDR", "REG_DATA", "HMEM_DATA_IN", "GMEM_DATA_IN"}) l.wire(in(n), cp->getInputPinDynamic(n));
    for (const char* n : {"BUSY", "COMMANDS_DONE", "ERROR", "HMEM_EN", "HMEM_WRITE", "HMEM_ADDR", "HMEM_DATA", "GMEM_EN", "GMEM_WRITE", "GMEM_ADDR",
                          "GMEM_DATA"})
        l.wire(cp->getOutputPinDynamic(n), out(n));

    // ---- the SMs ----
    for (size_t s = 0; s < SMS; ++s) {
        const std::string n = "_" + num(s);
        const P smRst = l.lor({rst, partWord(l, cp, "SM_RST" + n, 1)[0]});
        wireWord(l, {smRst}, sm[s], "RST");
        link(cp, "SM_LAUNCH" + n, sm[s], "LAUNCH");
        link(cp, "SM_CONST_WE" + n, sm[s], "CONST_WE");
        link(cp, "SM_CONST_ADDR" + n, sm[s], "CONST_ADDR");
        link(cp, "SM_CONST_DATA" + n, sm[s], "CONST_DATA");
        for (const char* c : {"CTAID_X", "CTAID_Y", "CTAID_Z"}) link(cp, std::string("SM_") + c + n, sm[s], c);
        link(sm[s], "DONE", cp, "SM_DONE" + n);
        link(sm[s], "ERROR", cp, "SM_ERROR" + n);
        l.wire(in("INST_LO" + n), sm[s]->getInputPinDynamic("INST_LO_0"));
        l.wire(in("INST_HI" + n), sm[s]->getInputPinDynamic("INST_HI_0"));
        for (const char* o : {"INST_ADDR", "FETCH", "DISPATCH", "DISPATCH_WARP", "DISPATCH_PC", "DISPATCH_EXEC"})
            l.wire(sm[s]->getOutputPinDynamic(std::string(o) + "_0"), out(o + n));
        l.wire(sm[s]->getOutputPinDynamic("FAULT_CAUSE"), out("FAULT_CAUSE" + n));
        // The SM's memory side to the crossbar.
        for (const char* f : {"VALID", "TAG", "WRITE", "LINE", "ADDR", "DATA", "SIZE", "SPACE", "THREAD", "ATOM"})
            link(sm[s], std::string("MREQ_") + f, xbar, std::string("REQ_") + f + n);
        link(sm[s], "MRSP_READY", xbar, "RSP_READY" + n);
        link(xbar, "REQ_READY" + n, sm[s], "MREQ_READY");
        for (const char* f : {"VALID", "TAG", "DATA", "BEAT", "LAST"}) link(xbar, std::string("RSP_") + f + n, sm[s], std::string("MRSP_") + f);
    }

    // A port with no SM: no requests, answers taken (none comes).
    for (size_t s = SMS; s < PORTS; ++s) {
        const std::string n = "_" + num(s);
        const P zero = l.bit(false);
        wireWord(l, {zero}, xbar, "REQ_VALID" + n);
        wireWord(l, V{l.bit(true)}, xbar, "RSP_READY" + n);
        for (const auto& [f, w] : std::initializer_list<std::pair<const char*, size_t>>{
                 {"TAG", 4}, {"WRITE", 1}, {"LINE", 1}, {"ADDR", 32}, {"DATA", 32}, {"SIZE", 3}, {"SPACE", 2}, {"THREAD", 10}, {"ATOM", 6}})
            wireWord(l, V(w, zero), xbar, std::string("REQ_") + f + n);
    }

    // ---- the memory partitions: an L2 slice and its controller ----
    for (size_t k = 0; k < SLICES; ++k) {
        const std::string n = "_" + num(k);
        for (const char* f : {"VALID", "TAG", "WRITE", "LINE", "ADDR", "DATA", "SIZE", "SPACE", "THREAD", "ATOM"})
            link(xbar, std::string("SREQ_") + f + n, l2[k], std::string("REQ_") + f);
        link(xbar, "SRSP_READY" + n, l2[k], "RSP_READY");
        link(l2[k], "REQ_READY", xbar, "SREQ_READY" + n);
        for (const char* f : {"VALID", "TAG", "DATA", "BEAT", "LAST"}) link(l2[k], std::string("RSP_") + f, xbar, std::string("SRSP_") + f + n);
        for (const char* f : {"VALID", "TAG", "WRITE", "LINE", "ADDR", "DATA", "SIZE", "SPACE", "THREAD", "ATOM"})
            link(l2[k], std::string("MREQ_") + f, mc[k], std::string("REQ_") + f);
        link(l2[k], "MRSP_READY", mc[k], "RSP_READY");
        link(mc[k], "REQ_READY", l2[k], "MREQ_READY");
        for (const char* f : {"VALID", "TAG", "DATA", "BEAT", "LAST"}) link(mc[k], std::string("RSP_") + f, l2[k], std::string("MRSP_") + f);
        l.wire(in("DRAM_DATA_IN" + n), mc[k]->getInputPinDynamic("DRAM_DATA_IN"));
        for (const char* o : {"DRAM_EN", "DRAM_WRITE", "DRAM_ADDR", "DRAM_DATA", "DRAM_SIZE", "DRAM_SPACE", "DRAM_THREAD"})
            l.wire(mc[k]->getOutputPinDynamic(o), out(o + n));
        l.wire(l2[k]->getOutputPinDynamic("HITS"), out("L2_HITS" + n));
        l.wire(l2[k]->getOutputPinDynamic("MISSES"), out("L2_MISSES" + n));
        l.wire(mc[k]->getOutputPinDynamic("ROW_HITS"), out("ROW_HITS" + n));
        l.wire(mc[k]->getOutputPinDynamic("ROW_MISSES"), out("ROW_MISSES" + n));
    }
    l.finish();
}

} // namespace circuit::gpu_hw

namespace circuit::families {
namespace {
template <size_t S> const ComponentFamily& deviceFamily() {
    static const std::string id = "gpu.device.s" + std::to_string(S);
    static const std::string type = S == 2 ? std::string("GpuDevice") : "GpuDevice<" + std::to_string(S) + ">";
    static const ComponentFamily family{id, type, [](IOComponent* p) { circuit::gpu_hw::devicePins(p, S); },
        [](const std::string& n, const std::shared_ptr<BuildContext>& c) { return Component::createWithContext<circuit::gpu_hw::GpuDevice>(c, n, S); },
        nullptr};
    return family;
}
} // namespace
const ComponentFamily& gpuDevice(size_t sms) {
    if (sms == 1) return deviceFamily<1>();
    if (sms == 2) return deviceFamily<2>();
    if (sms == 4) return deviceFamily<4>();
    throw std::invalid_argument("GpuDevice: 1, 2 or 4 SMs");
}
} // namespace circuit::families
