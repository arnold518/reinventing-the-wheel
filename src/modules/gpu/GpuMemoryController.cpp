// A GPU memory controller (Part III stage 12; the stage 12 record): behind
// one L2 slice, in front of the DRAM's data. Four banks, each with one open
// row (1 KB rows: bank = address bits 10-11, row = bits 12-31): a request
// to the open row waits t_CAS, to another row t_RP + t_RCD + t_CAS, to a
// closed bank t_RCD + t_CAS (cycles: 4 each). Then a fill moves its 8
// words, a store its word, an atomic reads its word, applies the operation
// (the one atomic unit of the memory side) and writes it back. One request
// at a time, in order; the DRAM's data is outside (a word access shown on
// DRAM_* is answered on DRAM_DATA_IN in the same cycle). Every output comes
// from a register.
//
// Pins:
//   upstream (the L2's downstream port), in: CLK, RST, REQ_VALID, REQ_TAG[4], REQ_WRITE, REQ_LINE,
//        REQ_ADDR[32], REQ_DATA[32], REQ_SIZE[3], REQ_SPACE[2], REQ_THREAD[10], REQ_ATOM[6], RSP_READY
//   upstream, out: REQ_READY, RSP_VALID, RSP_TAG[4], RSP_DATA[32], RSP_BEAT[3], RSP_LAST
//   DRAM side, out: DRAM_EN, DRAM_WRITE, DRAM_ADDR[32], DRAM_DATA[32], DRAM_SIZE[3], DRAM_SPACE[2], DRAM_THREAD[10]
//   DRAM side, in: DRAM_DATA_IN[32]
//   out: ROW_HITS[16], ROW_MISSES[16]
#include "modules/gpu/GpuMemoryController.hpp"

#include "GpuCoreParts.hpp"
#include "components/selection/FamilyRegistration.hpp"

namespace circuit::gpu_hw {

using namespace circuit::floating::detail;
using namespace circuit::gpu_hw::core_parts;

namespace {
constexpr size_t BANKS = 4, ROW_BITS = 20;
constexpr uint64_t T_CAS = 4, T_RCD = 4, T_RP = 4;
enum Phase : uint64_t { P_IDLE = 0, P_WAIT = 1, P_ACCESS = 2, P_ANSWER = 3, P_WRITE_BACK = 4 };
// A request: tag 0-3, write 4, line 5, address 6-37, data 38-69, size 70-72, space 73-74, thread 75-84, atom 85-90.
constexpr size_t REQ_BITS = 91;
}

void memoryControllerPins(IOComponent* p) {
    for (auto n : {"CLK", "RST", "REQ_VALID", "REQ_WRITE", "REQ_LINE", "RSP_READY"}) p->addPin(n, PinType::INPUT);
    wordPins(p, "REQ_TAG", PinType::INPUT, 4);
    wordPins(p, "REQ_ADDR", PinType::INPUT, 32);
    wordPins(p, "REQ_DATA", PinType::INPUT, 32);
    wordPins(p, "REQ_SIZE", PinType::INPUT, 3);
    wordPins(p, "REQ_SPACE", PinType::INPUT, 2);
    wordPins(p, "REQ_THREAD", PinType::INPUT, 10);
    wordPins(p, "REQ_ATOM", PinType::INPUT, 6);
    wordPins(p, "DRAM_DATA_IN", PinType::INPUT, 32);
    for (auto n : {"REQ_READY", "RSP_VALID", "RSP_LAST", "DRAM_EN", "DRAM_WRITE"}) p->addPin(n, PinType::OUTPUT);
    wordPins(p, "RSP_TAG", PinType::OUTPUT, 4);
    wordPins(p, "RSP_DATA", PinType::OUTPUT, 32);
    wordPins(p, "RSP_BEAT", PinType::OUTPUT, 3);
    wordPins(p, "DRAM_ADDR", PinType::OUTPUT, 32);
    wordPins(p, "DRAM_DATA", PinType::OUTPUT, 32);
    wordPins(p, "DRAM_SIZE", PinType::OUTPUT, 3);
    wordPins(p, "DRAM_SPACE", PinType::OUTPUT, 2);
    wordPins(p, "DRAM_THREAD", PinType::OUTPUT, 10);
    for (auto n : {"ROW_HITS", "ROW_MISSES"}) wordPins(p, n, PinType::OUTPUT, 16);
}

GpuMemoryController::GpuMemoryController(std::string name) : IOComponent(std::move(name), memoryControllerPins) {}

void GpuMemoryController::buildInternals(ComponentBuilder& b) {
    Logic l(b);
    constantsFirst(l);
    auto in1 = [&](const char* n) { return readWord(l, *this, n, 1)[0]; };
    const P clk = in1("CLK"), rst = in1("RST");
    const auto incoming = concat(concat(concat(readWord(l, *this, "REQ_TAG", 4), V{in1("REQ_WRITE"), in1("REQ_LINE")}),
                                        concat(readWord(l, *this, "REQ_ADDR", 32), readWord(l, *this, "REQ_DATA", 32))),
                                 concat(concat(readWord(l, *this, "REQ_SIZE", 3), readWord(l, *this, "REQ_SPACE", 2)),
                                        concat(readWord(l, *this, "REQ_THREAD", 10), readWord(l, *this, "REQ_ATOM", 6))));
    const auto dramIn = readWord(l, *this, "DRAM_DATA_IN", 32);

    // ---- state ----
    const Queue inq = makeQueue(b, l, "IN", REQ_BITS, clk, rst);
    auto phase = stateReg(l, "PHASE", 3, clk, rst);
    auto count = stateReg(l, "COUNT", 4, clk, rst);
    auto beat = stateReg(l, "BEAT", 3, clk, rst);
    auto req = heldReg(b, l, "CURRENT", REQ_BITS, clk, rst);
    auto word = heldReg(b, l, "WORD", 32, clk, rst); // the word read
    std::vector<StateReg> open, row;
    for (size_t k = 0; k < BANKS; ++k) {
        open.push_back(stateReg(l, "OPEN_" + std::to_string(k), 1, clk, rst));
        row.push_back(heldReg(b, l, "ROW_" + std::to_string(k), ROW_BITS, clk, rst));
    }
    auto dramValid = stateReg(l, "DRAM_VALID", 1, clk, rst);
    auto dram = heldReg(b, l, "DRAM", 1 + 32 + 32 + 3 + 2 + 10, clk, rst); // write, address, data, size, space, thread
    auto rspValid = stateReg(l, "RSP_VALID", 1, clk, rst);
    auto rsp = heldReg(b, l, "RSP", 4 + 32 + 3 + 1, clk, rst);
    auto hits = stateReg(l, "ROW_HITS", 16, clk, rst), misses = stateReg(l, "ROW_MISSES", 16, clk, rst);

    // ---- CONTROL: start, wait, access, answer, write back ----
    const auto& head = inq.e0.q;
    const auto& cur = req.q;
    Signals cin{{"PHASE", phase.q}, {"COUNT", count.q}, {"BEAT", beat.q}, {"HEAD_VALID", inq.v0.q}, {"HEAD_ADDR", slice(head, 6, 32)},
                {"CUR", cur}, {"WORD", word.q}, {"DRAM_IN", dramIn}, {"RSP_VALID", rspValid.q}, {"RSP_READY", {in1("RSP_READY")}},
                {"HITS", hits.q}, {"MISSES", misses.q}};
    for (size_t k = 0; k < BANKS; ++k) {
        cin.push_back({"OPEN_" + std::to_string(k), open[k].q});
        cin.push_back({"ROW_" + std::to_string(k), row[k].q});
    }
    Widths cout{{"START", 1}, {"PHASE_NEXT", 3}, {"COUNT_NEXT", 4}, {"BEAT_NEXT", 3}, {"WORD_LOAD", 1}, {"DRAM_LOAD", 1}, {"DRAM_VALID_NEXT", 1},
                {"DRAM_D", 80}, {"RSP_LOAD", 1}, {"RSP_VALID_NEXT", 1}, {"RSP_D", 40}, {"HITS_NEXT", 16}, {"MISSES_NEXT", 16}};
    for (size_t k = 0; k < BANKS; ++k) {
        cout.push_back({"OPEN_NEXT_" + std::to_string(k), 1});
        cout.push_back({"ROW_LOAD_" + std::to_string(k), 1});
    }
    const auto ctl = step(b, l, "CONTROL", "GpuMcControl", cin, cout,
        [](ComponentBuilder&, Logic& g, const StepValues& in) -> Signals {
            constantsFirst(g);
            auto f = [&](const char* n) { return in.at(n)[0]; };
            const auto& ph = in.at("PHASE");
            const P idle = matches(g, ph, P_IDLE), waiting = matches(g, ph, P_WAIT), access = matches(g, ph, P_ACCESS);
            const P answer = matches(g, ph, P_ANSWER), writeBack = matches(g, ph, P_WRITE_BACK);
            const auto& cur = in.at("CUR");
            const P curWrite = cur[4], curLine = cur[5];
            const auto curAddr = slice(cur, 6, 32), curData = slice(cur, 38, 32);
            const auto curAtom = slice(cur, 85, 6);
            const P curAtomic = curAtom[4];
            // Start: the head's bank and row against the open rows.
            const auto headAddr = in.at("HEAD_ADDR");
            const auto bank = slice(headAddr, 10, 2), headRow = slice(headAddr, 12, ROW_BITS);
            V openBits;
            std::vector<V> rows;
            for (size_t k = 0; k < BANKS; ++k) {
                openBits.push_back(in.at("OPEN_" + std::to_string(k))[0]);
                rows.push_back(in.at("ROW_" + std::to_string(k)));
            }
            const P isOpen = bitAt(g, openBits, bank);
            const auto openRow = select(g, rows, bank);
            const P rowHit = g.land({isOpen, same(g, openRow, headRow)});
            const P start = g.land({idle, f("HEAD_VALID")});
            // Cycles to wait, less one (the start cycle).
            const auto hitWait = constantBits(g, T_CAS - 1, 4);
            const auto missWait = constantBits(g, T_RP + T_RCD + T_CAS - 1, 4);
            const auto closedWait = constantBits(g, T_RCD + T_CAS - 1, 4);
            V wait = choose(g, isOpen, closedWait, missWait);
            wait = choose(g, rowHit, wait, hitWait);
            const P counted = g.inv(anyOf(g, in.at("COUNT")));
            const auto countDown = decrementOrZero(g, in.at("COUNT"));
            // The DRAM access register: the word now due (a fill's word: BEAT when leaving the wait, the next
            // one when leaving an answer).
            const auto& bt = in.at("BEAT");
            const auto nextBeat = increment(g, bt);
            const auto accessBeat = choose(g, answer, bt, nextBeat);
            V wordAddr = curAddr;
            for (size_t i = 0; i < 3; ++i) wordAddr[2 + i] = g.lor({g.land({curLine, accessBeat[i]}), g.land({g.inv(curLine), curAddr[2 + i]})});
            const auto zero32 = constantBits(g, 0, 32);
            const auto four = constantBits(g, 4, 3);
            const auto size = choose(g, g.lor({curLine, curAtomic}), slice(cur, 70, 3), four);
            const auto rest = concat(concat(size, slice(cur, 73, 2)), slice(cur, 75, 10));
            const auto readAccess = concat(concat(V{g.bit(false)}, wordAddr), concat(zero32, rest));
            const auto storeAccess = concat(concat(V{g.bit(true)}, wordAddr), concat(curData, rest));
            const auto updated = atomicResult(g, slice(curAtom, 0, 4), curAtom[5], in.at("WORD"), curData);
            const auto atomicWrite = concat(concat(V{g.bit(true)}, wordAddr), concat(updated, rest));
            const P plainStore = g.land({curWrite, g.inv(curAtomic)});
            // Leaving the wait: show the access.
            const P toAccess = g.land({waiting, counted});
            // In the access cycle the DRAM answers; at the edge the word is kept.
            const P rspFree = g.lor({g.inv(f("RSP_VALID")), f("RSP_READY")});
            // Answer: a read's (or fill word's) data, an atomic's old word, a store's acknowledgement.
            const P lastBeat = g.lor({g.inv(curLine), matches(g, bt, 7)});
            const P answered = g.land({answer, rspFree});
            const P moreBeats = g.land({answered, g.inv(lastBeat)});
            const P atomicAnswered = g.land({answered, curAtomic});
            const P finish = g.lor({g.land({answered, g.land({lastBeat, g.inv(curAtomic)})}), writeBack});
            V phNext = ph;
            auto setPh = [&](P when, uint64_t v) {
                const auto value = constantBits(g, v, 3);
                phNext = choose(g, when, phNext, value);
            };
            setPh(start, P_WAIT);
            setPh(toAccess, P_ACCESS);
            setPh(access, P_ANSWER);
            setPh(moreBeats, P_ACCESS);
            setPh(atomicAnswered, P_WRITE_BACK);
            setPh(finish, P_IDLE);
            V countNext = choose(g, waiting, in.at("COUNT"), countDown);
            countNext = choose(g, start, countNext, wait);
            const auto beatUp = increment(g, bt);
            const auto beat0 = constantBits(g, 0, 3);
            V beatNext = choose(g, moreBeats, bt, beatUp);
            beatNext = choose(g, start, beatNext, beat0);
            // DRAM register: shown during ACCESS (read or store) and WRITE_BACK (the atomic's new word).
            const auto access0 = choose(g, plainStore, readAccess, storeAccess);
            const auto dramD = choose(g, atomicAnswered, access0, atomicWrite);
            const P dramLoad = g.lor({g.lor({toAccess, moreBeats}), atomicAnswered});
            const P dramValidNext = dramLoad;
            // The answer: tag, data (the word read, or the old word), beat, last.
            const auto rspD = concat(concat(slice(cur, 0, 4), in.at("DRAM_IN")), concat(bt, V{lastBeat}));
            const P rspLoad = g.land({access, rspFree});
            (void)rspLoad;
            Signals out{{"START", {start}}, {"PHASE_NEXT", phNext}, {"COUNT_NEXT", countNext}, {"BEAT_NEXT", beatNext}, {"WORD_LOAD", {access}},
                        {"DRAM_LOAD", {dramLoad}}, {"DRAM_VALID_NEXT", {dramValidNext}}, {"DRAM_D", dramD}};
            // The answer register is loaded in ANSWER from the kept word.
            const auto answerD = concat(concat(slice(cur, 0, 4), in.at("WORD")), concat(bt, V{lastBeat}));
            const P rspStays = g.land({f("RSP_VALID"), g.inv(f("RSP_READY"))});
            out.push_back({"RSP_LOAD", {answered}});
            out.push_back({"RSP_VALID_NEXT", {g.lor({answered, rspStays})}});
            out.push_back({"RSP_D", answerD});
            (void)rspD;
            const auto hitsUp = increment(g, in.at("HITS"));
            const auto missesUp = increment(g, in.at("MISSES"));
            out.push_back({"HITS_NEXT", choose(g, g.land({start, rowHit}), in.at("HITS"), hitsUp)});
            out.push_back({"MISSES_NEXT", choose(g, g.land({start, g.inv(rowHit)}), in.at("MISSES"), missesUp)});
            for (size_t k = 0; k < BANKS; ++k) {
                const P thisBank = g.land({start, matches(g, bank, k)});
                out.push_back({"OPEN_NEXT_" + std::to_string(k), {g.lor({openBits[k], thisBank})}});
                out.push_back({"ROW_LOAD_" + std::to_string(k), {thisBank}});
            }
            return out;
        });
    auto C = [&](const char* n) { return ctl.at(n)[0]; };
    wireQueue(b, l, "IN_QUEUE", inq, in1("REQ_VALID"), incoming, C("START"));
    setEnable(l, req, C("START"));
    setD(l, req, head);
    setD(l, phase, ctl.at("PHASE_NEXT"));
    setD(l, count, ctl.at("COUNT_NEXT"));
    setD(l, beat, ctl.at("BEAT_NEXT"));
    setEnable(l, word, C("WORD_LOAD"));
    setD(l, word, dramIn);
    setEnable(l, dram, C("DRAM_LOAD"));
    setD(l, dram, ctl.at("DRAM_D"));
    setD(l, dramValid, ctl.at("DRAM_VALID_NEXT"));
    setEnable(l, rsp, C("RSP_LOAD"));
    setD(l, rsp, ctl.at("RSP_D"));
    setD(l, rspValid, ctl.at("RSP_VALID_NEXT"));
    setD(l, hits, ctl.at("HITS_NEXT"));
    setD(l, misses, ctl.at("MISSES_NEXT"));
    for (size_t k = 0; k < BANKS; ++k) {
        setD(l, open[k], ctl.at("OPEN_NEXT_" + std::to_string(k)));
        setEnable(l, row[k], C(("ROW_LOAD_" + std::to_string(k)).c_str()));
        setD(l, row[k], slice(slice(head, 6, 32), 12, ROW_BITS));
    }

    // ---- outputs: registers only ----
    const P ready = l.inv(inq.v1.q[0]);
    driveWord(l, {ready}, *this, "REQ_READY");
    driveWord(l, rspValid.q, *this, "RSP_VALID");
    driveWord(l, slice(rsp.q, 0, 4), *this, "RSP_TAG");
    driveWord(l, slice(rsp.q, 4, 32), *this, "RSP_DATA");
    driveWord(l, slice(rsp.q, 36, 3), *this, "RSP_BEAT");
    driveWord(l, slice(rsp.q, 39, 1), *this, "RSP_LAST");
    driveWord(l, dramValid.q, *this, "DRAM_EN");
    driveWord(l, slice(dram.q, 0, 1), *this, "DRAM_WRITE");
    driveWord(l, slice(dram.q, 1, 32), *this, "DRAM_ADDR");
    driveWord(l, slice(dram.q, 33, 32), *this, "DRAM_DATA");
    driveWord(l, slice(dram.q, 65, 3), *this, "DRAM_SIZE");
    driveWord(l, slice(dram.q, 68, 2), *this, "DRAM_SPACE");
    driveWord(l, slice(dram.q, 70, 10), *this, "DRAM_THREAD");
    driveWord(l, hits.q, *this, "ROW_HITS");
    driveWord(l, misses.q, *this, "ROW_MISSES");
    l.finish();
}

} // namespace circuit::gpu_hw

namespace circuit::families {
const ComponentFamily& gpuMemoryController() {
    static const ComponentFamily family{"gpu.memory-controller", "GpuMemoryController", circuit::gpu_hw::memoryControllerPins,
        [](const std::string& n, const std::shared_ptr<BuildContext>& c) {
            return Component::createWithContext<circuit::gpu_hw::GpuMemoryController>(c, n);
        },
        nullptr};
    return family;
}
} // namespace circuit::families
