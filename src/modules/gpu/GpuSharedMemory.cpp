#include "modules/gpu/GpuSharedMemory.hpp"

#include "GpuCoreParts.hpp"
#include "components/selection/FamilyRegistration.hpp"
#include "modules/gpu/GpuL1.hpp"
#include "modules/gpu/GpuSm.hpp"

namespace circuit::gpu_hw {

using namespace circuit::floating::detail;
using namespace circuit::gpu_hw::core_parts;

namespace {
constexpr size_t ROWS = SHARED_BYTES / 4 / SHARED_BANKS; // words per bank
constexpr size_t WORD_BITS = 8;                          // a word index: 256 words
}

void sharedMemoryPins(IOComponent* p, size_t threads) {
    for (auto n : {"CLK", "RST", "REQ_VALID", "REQ_WRITE"}) p->addPin(n, PinType::INPUT);
    wordPins(p, "REQ_MASK", PinType::INPUT, threads);
    for (size_t t = 0; t < threads; ++t) {
        wordPins(p, "REQ_ADDR_" + std::to_string(t), PinType::INPUT, 16);
        wordPins(p, "REQ_DATA_" + std::to_string(t), PinType::INPUT, 32);
    }
    for (auto n : {"REQ_READY", "RSP_VALID", "FAULT"}) p->addPin(n, PinType::OUTPUT);
    for (size_t t = 0; t < threads; ++t) wordPins(p, "RSP_DATA_" + std::to_string(t), PinType::OUTPUT, 32);
    wordPins(p, "CONFLICT_CYCLES", PinType::OUTPUT, 6);
}

GpuSharedMemory::GpuSharedMemory(std::string name, size_t threads)
    : IOComponent(std::move(name), [threads](IOComponent* p) { sharedMemoryPins(p, threads); }), threads_(threads),
      type_("GpuSharedMemory<" + std::to_string(threads) + ">") {
    if (threads < 2 || threads > 32) throw std::invalid_argument("GpuSharedMemory: 2 to 32 threads");
}

void GpuSharedMemory::buildInternals(ComponentBuilder& b) {
    Logic l(b);
    constantsFirst(l);
    const size_t W = threads_;
    auto num = [](size_t k) { return std::to_string(k); };
    const P clk = readWord(l, *this, "CLK", 1)[0];
    const P rst = readWord(l, *this, "RST", 1)[0];
    const P reqValid = readWord(l, *this, "REQ_VALID", 1)[0];
    const P reqWrite = readWord(l, *this, "REQ_WRITE", 1)[0];
    const auto reqMask = readWord(l, *this, "REQ_MASK", W);
    std::vector<V> reqAddr, reqData;
    for (size_t t = 0; t < W; ++t) {
        reqAddr.push_back(readWord(l, *this, "REQ_ADDR_" + num(t), 16));
        reqData.push_back(readWord(l, *this, "REQ_DATA_" + num(t), 32));
    }

    // ---- state ----
    auto busy = stateReg(l, "BUSY", 1, clk, rst);
    auto pending = stateReg(l, "PENDING", W, clk, rst);
    auto write = stateReg(l, "WRITE", 1, clk, rst);
    auto rspValid = stateReg(l, "RSP_VALID", 1, clk, rst);
    auto fault = stateReg(l, "FAULT", 1, clk, rst);
    auto cycles = stateReg(l, "CYCLES", 6, clk, rst);
    auto lastCycles = stateReg(l, "LAST_CYCLES", 6, clk, rst);
    std::vector<StateReg> addr, data, result;
    for (size_t t = 0; t < W; ++t) {
        addr.push_back(heldReg(b, l, "ADDR_" + num(t), WORD_BITS, clk, rst));
        data.push_back(heldReg(b, l, "DATA_" + num(t), 32, clk, rst));
        result.push_back(heldReg(b, l, "LOADED_" + num(t), 32, clk, rst));
    }
    std::vector<std::vector<std::shared_ptr<IOComponent>>> words(SHARED_BANKS);
    std::vector<std::vector<V>> wordQ(SHARED_BANKS);
    for (size_t k = 0; k < SHARED_BANKS; ++k)
        for (size_t r = 0; r < ROWS; ++r) {
            auto word = part(b, families::registerWord(32), "WORD_" + num(k) + "_" + num(r));
            l.wire(clk, word->getInputPin("CLK"));
            l.wire(rst, word->getInputPin("RST"));
            words[k].push_back(word);
            wordQ[k].push_back(partWord(l, word, "Q", 32));
        }

    // ---- ACCEPT: a new request, its word indices, and whether any address is bad ----
    Signals acceptIn{{"BUSY", busy.q}, {"RSP_VALID", rspValid.q}, {"REQ_VALID", {reqValid}}, {"MASK", reqMask}};
    for (size_t t = 0; t < W; ++t) acceptIn.push_back({"ADDR_" + num(t), reqAddr[t]});
    Widths acceptOut = bitWidths({"READY", "TAKE", "BAD"});
    for (size_t t = 0; t < W; ++t) acceptOut.push_back({"WORD_" + num(t), WORD_BITS});
    const auto accept = step(b, l, "ACCEPT", "GpuShAccept", acceptIn, acceptOut,
        [W](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            const P ready = g.inv(in.at("BUSY")[0]);
            const P take = g.land({ready, in.at("REQ_VALID")[0]});
            V bad;
            Signals out{{"READY", {ready}}, {"TAKE", {take}}};
            Signals wordsOut;
            for (size_t t = 0; t < W; ++t) {
                const auto& a = in.at("ADDR_" + std::to_string(t));
                const P outside = g.lor({anyOf(g, slice(a, 10, 6)), anyOf(g, slice(a, 0, 2))});
                bad.push_back(g.land({in.at("MASK")[t], outside}));
                wordsOut.push_back({"WORD_" + std::to_string(t), slice(a, 2, WORD_BITS)});
            }
            out.push_back({"BAD", {g.land({take, anyOf(g, bad)})}});
            out.insert(out.end(), wordsOut.begin(), wordsOut.end());
            return out;
        });
    const P take = accept.at("TAKE")[0];
    for (size_t t = 0; t < W; ++t) {
        setEnable(l, addr[t], take);
        setD(l, addr[t], accept.at("WORD_" + num(t)));
        setEnable(l, data[t], take);
        setD(l, data[t], reqData[t]);
    }

    // ---- BANK_k: bank k's word this cycle: the lowest pending thread's, and every thread that wants it ----
    V servedAll(W, l.bit(false));
    std::vector<V> served(SHARED_BANKS), value(SHARED_BANKS);
    for (size_t k = 0; k < SHARED_BANKS; ++k) {
        Signals in{{"BUSY", busy.q}, {"PENDING", pending.q}, {"WRITE", write.q}, {"ME", constantBits(l, k, 5)}};
        for (size_t t = 0; t < W; ++t) {
            in.push_back({"WORD_" + num(t), addr[t].q});
            in.push_back({"DATA_" + num(t), data[t].q});
        }
        for (size_t r = 0; r < ROWS; ++r) in.push_back({"ROW_" + num(r), wordQ[k][r]});
        Widths out{{"SERVED", W}, {"VALUE", 32}, {"WDATA", 32}};
        for (size_t r = 0; r < ROWS; ++r) out.push_back({"WE_" + num(r), 1});
        const auto bank = step(b, l, "BANK_" + num(k), "GpuShBank", in, out,
            [W](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
                constantsFirst(g);
                const P busy = in.at("BUSY")[0], isWrite = in.at("WRITE")[0];
                const auto& me = in.at("ME");
                // Threads waiting for this bank, and the lowest one's word.
                V here;
                for (size_t t = 0; t < W; ++t) {
                    const auto& w = in.at("WORD_" + std::to_string(t));
                    const P mine = same(g, slice(w, 0, 5), me);
                    here.push_back(g.land({g.land({busy, in.at("PENDING")[t]}), mine}));
                }
                V word = constantBits(g, 0, WORD_BITS);
                for (size_t t = W; t-- > 0;) word = choose(g, here[t], word, in.at("WORD_" + std::to_string(t)));
                V servedHere;
                for (size_t t = 0; t < W; ++t) {
                    const P sameWord = same(g, in.at("WORD_" + std::to_string(t)), word);
                    servedHere.push_back(g.land({here[t], sameWord}));
                }
                // A write: the highest served thread's data.
                V wdata = constantBits(g, 0, 32);
                for (size_t t = 0; t < W; ++t) wdata = choose(g, servedHere[t], wdata, in.at("DATA_" + std::to_string(t)));
                const P any = anyOf(g, servedHere);
                const auto row = slice(word, 5, WORD_BITS - 5);
                std::vector<V> rows;
                for (size_t r = 0; r < ROWS; ++r) rows.push_back(in.at("ROW_" + std::to_string(r)));
                Signals out{{"SERVED", servedHere}, {"VALUE", select(g, rows, row)}, {"WDATA", wdata}};
                const P writing = g.land({any, isWrite});
                for (size_t r = 0; r < ROWS; ++r) out.push_back({"WE_" + std::to_string(r), {g.land({writing, matches(g, row, r)})}});
                return out;
            },
            "bank");
        served[k] = bank.at("SERVED");
        value[k] = bank.at("VALUE");
        for (size_t r = 0; r < ROWS; ++r) {
            wireWord(l, bank.at("WE_" + num(r)), words[k][r], "WE");
            wireWord(l, bank.at("WDATA"), words[k][r], "D");
        }
    }

    // ---- RESULT_t: thread t's loaded word, from its bank in the cycle it is served ----
    V servedBits;
    for (size_t t = 0; t < W; ++t) {
        Signals in{{"BANK", slice(addr[t].q, 0, 5)}, {"WRITE", write.q}};
        for (size_t k = 0; k < SHARED_BANKS; ++k) {
            in.push_back({"SERVED_" + num(k), {served[k][t]}});
            in.push_back({"VALUE_" + num(k), value[k]});
        }
        const auto res = step(b, l, "RESULT_" + num(t), "GpuShResult", in, {{"SERVED", 1}, {"LOAD", 1}, {"VALUE", 32}},
            [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
                constantsFirst(g);
                V servedIn;
                std::vector<V> values;
                for (size_t k = 0; k < SHARED_BANKS; ++k) {
                    servedIn.push_back(in.at("SERVED_" + std::to_string(k))[0]);
                    values.push_back(in.at("VALUE_" + std::to_string(k)));
                }
                const P any = anyOf(g, servedIn);
                const P load = g.land({any, g.inv(in.at("WRITE")[0])});
                return {{"SERVED", {any}}, {"LOAD", {load}}, {"VALUE", select(g, values, in.at("BANK"))}};
            },
            "thread");
        servedBits.push_back(res.at("SERVED")[0]);
        setEnable(l, result[t], res.at("LOAD")[0]);
        setD(l, result[t], res.at("VALUE"));
    }

    // ---- CONTROL: pending threads, the answer, faults, the cycle count ----
    const auto ctl = step(b, l, "CONTROL", "GpuShControl",
        {{"BUSY", busy.q}, {"PENDING", pending.q}, {"SERVED", servedBits}, {"TAKE", {take}}, {"MASK", reqMask}, {"REQ_WRITE", {reqWrite}},
         {"WRITE", write.q}, {"BAD", accept.at("BAD")}, {"FAULT", fault.q}, {"CYCLES", cycles.q}, {"LAST_CYCLES", lastCycles.q}},
        {{"BUSY_NEXT", 1}, {"PENDING_NEXT", W}, {"WRITE_NEXT", 1}, {"RSP_VALID_NEXT", 1}, {"FAULT_NEXT", 1}, {"CYCLES_NEXT", 6},
         {"LAST_CYCLES_NEXT", 6}},
        [W](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            auto f = [&](const char* name) { return in.at(name)[0]; };
            const P busy = f("BUSY"), take = f("TAKE");
            const auto left = andWords(g, in.at("PENDING"), notWord(g, in.at("SERVED")));
            const P finishing = g.land({busy, g.inv(anyOf(g, left))});
            V pendingNext = choose(g, busy, in.at("PENDING"), left);
            pendingNext = choose(g, take, pendingNext, in.at("MASK"));
            V busyNext = choose(g, finishing, V{busy}, V{g.bit(false)});
            busyNext = choose(g, take, busyNext, V{g.bit(true)});
            const auto writeNext = choose(g, take, in.at("WRITE"), V{f("REQ_WRITE")});
            const auto counted = increment(g, in.at("CYCLES"));
            const auto zero6 = constantBits(g, 0, 6);
            V cyclesNext = choose(g, busy, in.at("CYCLES"), counted);
            cyclesNext = choose(g, take, cyclesNext, zero6);
            const auto lastNext = choose(g, finishing, in.at("LAST_CYCLES"), counted);
            (void)W;
            return {{"BUSY_NEXT", busyNext}, {"PENDING_NEXT", pendingNext}, {"WRITE_NEXT", writeNext}, {"RSP_VALID_NEXT", {finishing}},
                    {"FAULT_NEXT", {g.lor({f("FAULT"), f("BAD")})}}, {"CYCLES_NEXT", cyclesNext}, {"LAST_CYCLES_NEXT", lastNext}};
        });
    setD(l, busy, ctl.at("BUSY_NEXT"));
    setD(l, pending, ctl.at("PENDING_NEXT"));
    setD(l, write, ctl.at("WRITE_NEXT"));
    setD(l, rspValid, ctl.at("RSP_VALID_NEXT"));
    setD(l, fault, ctl.at("FAULT_NEXT"));
    setD(l, cycles, ctl.at("CYCLES_NEXT"));
    setD(l, lastCycles, ctl.at("LAST_CYCLES_NEXT"));

    // ---- outputs: registers only ----
    const P ready = l.inv(busy.q[0]);
    driveWord(l, {ready}, *this, "REQ_READY");
    driveWord(l, rspValid.q, *this, "RSP_VALID");
    driveWord(l, fault.q, *this, "FAULT");
    driveWord(l, lastCycles.q, *this, "CONFLICT_CYCLES");
    for (size_t t = 0; t < W; ++t) driveWord(l, result[t].q, *this, "RSP_DATA_" + num(t));
    (void)servedAll;
    l.finish();
}

void registerGpuMemoryParts(ComponentCatalog& c) {
    using circuit::registration::registerStructural;
    registerStructural(c, circuit::families::gpuSharedMemory(4), "GpuSharedMemoryTest", "clock-boundary");
    registerStructural(c, circuit::families::gpuSharedMemory(8), "GpuSharedMemoryTest", "clock-boundary");
    registerStructural(c, circuit::families::gpuL1(4), "GpuL1Test", "clock-boundary");
    registerStructural(c, circuit::families::gpuL1(6), "GpuL1Test", "clock-boundary");
    registerStructural(c, circuit::families::gpuSm(4, 4, 2, 16, 4), "GpuSmTest", "clock-boundary");
    registerStructural(c, circuit::families::gpuSm(8, 8, 4, 32, 16), "GpuSmTest", "clock-boundary");
}

} // namespace circuit::gpu_hw

namespace circuit::families {
namespace {
template <size_t W> const ComponentFamily& sharedFamily() {
    static const std::string id = "gpu.shared-memory.w" + std::to_string(W) + ".k1";
    static const std::string type = "GpuSharedMemory<" + std::to_string(W) + ">";
    static const ComponentFamily family{id, type, [](IOComponent* p) { circuit::gpu_hw::sharedMemoryPins(p, W); },
        [](const std::string& n, const std::shared_ptr<BuildContext>& c) {
            return Component::createWithContext<circuit::gpu_hw::GpuSharedMemory>(c, n, W);
        },
        nullptr};
    return family;
}
} // namespace
const ComponentFamily& gpuSharedMemory(size_t threads) {
    if (threads == 4) return sharedFamily<4>();
    if (threads == 8) return sharedFamily<8>();
    throw std::invalid_argument("GpuSharedMemory: instances are 4 and 8 threads");
}
} // namespace circuit::families
