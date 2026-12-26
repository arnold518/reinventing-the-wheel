#include "harness/GpuUnitRun.hpp"

#include "gpu/GpuAssembler.hpp"
#include "gpu/GpuIsa.hpp"
#include "modules/gpu/GpuCore.hpp"
#include <algorithm>
#include <cstring>
#include <fstream>
#include <random>
#include <set>
#include <sstream>
#include <stdexcept>

namespace circuit::gpu_test {
using namespace circuit::gpu;

namespace {
void require(bool ok, const std::string& why) { if (!ok) throw std::runtime_error(why); }
void checkWarpView(const Rig& rig, const Retirement& r, size_t W);
void checkFinalState(const Rig& rig, size_t N, size_t W, uint64_t blockLinear, const ReferenceTrace& reference);
uint32_t atomicApply(unsigned op, bool isSigned, uint32_t old, uint32_t v);
}

std::string readText(const std::string& path) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("cannot read " + path);
    std::stringstream s;
    s << in.rdbuf();
    return s.str();
}

// One clock period with time for the core's longest paths to settle.
void tick(circuit::accelerator::test::Rig& rig) {
    for (uint64_t level : {0u, 1u, 0u}) {
        rig.drive({{"CLK", level}});
        rig.sim.advanceAndRecord(rig.now += 9000);
    }
}

// Constant bank 0 as the reference simulator fills it.
std::vector<uint32_t> constantBank(const KernelLaunch& launch) {
    std::vector<uint32_t> bank(128, 0);
    bank[0] = launch.block.x; bank[1] = launch.block.y; bank[2] = launch.block.z;
    bank[3] = launch.grid.x; bank[4] = launch.grid.y; bank[5] = launch.grid.z;
    bank[CONST_STACK_POINTER / 4] = launch.localBytesPerThread;
    for (size_t i = 0; i * 4 < launch.params.size(); ++i) {
        uint32_t v = 0;
        std::memcpy(&v, launch.params.data() + 4 * i, std::min<size_t>(4, launch.params.size() - 4 * i));
        bank[CONST_PARAMS / 4 + i] = v;
    }
    return bank;
}

// After an instruction's last write-back: the core's warp state view must
// hold, in every executing thread, the values the reference simulator wrote.
uint64_t warpViewChecks = 0;   // since the caller last cleared it
namespace {
void checkWarpView(const circuit::accelerator::test::Rig& rig, const Retirement& r, size_t W) {
    ++warpViewChecks;
    const auto view = std::dynamic_pointer_cast<circuit::gpu_hw::GpuWarpStateView>(rig.root);
    require(view != nullptr, "GpuSimtCore has no warp state view");
    const auto s = view->snapshotWarpState();
    require(s.registers.size() == W && s.predicates.size() == W, "GpuSimtCore warp view: wrong thread count");
    size_t k = 0;
    for (size_t lane = 0; lane < W; ++lane) {
        if (!(r.exec >> lane & 1)) continue;
        for (uint8_t x : r.registers) {
            const uint32_t want = r.values.at(k++);
            if (x == 255) continue;
            if (s.registers[lane].at(x) != want) {
                std::ostringstream e;
                e << "GpuSimtCore warp view: pc 0x" << std::hex << r.pc << std::dec << " thread " << lane << " R" << unsigned(x) << " = 0x"
                  << std::hex << s.registers[lane][x] << ", the reference wrote 0x" << want;
                throw std::runtime_error(e.str());
            }
        }
        for (uint8_t p : r.predicates) {
            const uint32_t want = r.values.at(k++);
            if (p >= 7) continue;
            require(uint32_t(s.predicates[lane] >> p & 1) == want, "GpuSimtCore warp view: a predicate differs from the reference");
        }
    }
}
}

// Runs every warp of the launch on a core, one after another; returns the
// retirements per (block, warp) and the cycles taken. With `reference`, the
// warp state view is checked after every retirement.
uint64_t runOnCore(circuit::accelerator::test::Rig& rig, size_t W, const Program& program, const KernelLaunch& launch, GlobalMemory& mem,
                   std::map<WarpKey, std::vector<Retired>>& trace, const std::map<WarpKey, std::vector<Retirement>>* reference) {
    std::mt19937 rng(5);
    const std::vector<uint32_t> bank = constantBank(launch);
    uint64_t cycles = 0;
    const uint64_t threadsPerBlock = launch.block.count();
    for (uint32_t bz = 0; bz < launch.grid.z; ++bz)
        for (uint32_t by = 0; by < launch.grid.y; ++by)
            for (uint32_t bx = 0; bx < launch.grid.x; ++bx)
                for (uint64_t first = 0; first < threadsPerBlock; first += W) {
                    const uint64_t blockLinear = (uint64_t(bz) * launch.grid.y + by) * launch.grid.x + bx;
                    auto& retired = trace[{blockLinear, unsigned(first / W)}];
                    rig.drive({{"RST", 1}, {"VALID_THREADS", 0}});
                    tick(rig);
                    rig.drive({{"RST", 0}});
                    for (size_t i = 0; i < bank.size(); ++i)
                        if (bank[i] || i < 6) {
                            rig.drive({{"CONST_WE", 1}, {"CONST_ADDR", i}, {"CONST_DATA", bank[i]}});
                            tick(rig);
                        }
                    rig.drive({{"CONST_WE", 0}});
                    std::map<std::string, uint64_t> ids = {{"CTAID_X", bx}, {"CTAID_Y", by}, {"CTAID_Z", bz}};
                    uint64_t valid = 0;
                    for (size_t t = 0; t < W; ++t) {
                        const uint64_t i = first + t;
                        if (i < threadsPerBlock) valid |= uint64_t(1) << t;
                        ids["TID_X_" + std::to_string(t)] = i % launch.block.x;
                        ids["TID_Y_" + std::to_string(t)] = (i / launch.block.x) % launch.block.y;
                        ids["TID_Z_" + std::to_string(t)] = i / (uint64_t(launch.block.x) * launch.block.y);
                    }
                    rig.drive(ids);
                    std::vector<std::vector<uint8_t>> local(W, std::vector<uint8_t>(launch.localBytesPerThread, 0));
                    rig.drive({{"VALID_THREADS", valid}});
                    int waitLeft = -1;
                    for (uint64_t c = 0;; ++c) {
                        if (c > 200000) throw std::runtime_error("GpuSimtCore: no DONE after 200,000 cycles");
                        if (rig.out("ERROR")) {
                            std::ostringstream e;
                            e << "GpuSimtCore: fault at pc 0x" << std::hex << rig.out("INST_ADDR") << ", cause bits 0x" << rig.out("FAULT_CAUSE")
                              << std::dec << ", block " << blockLinear << " warp " << first / W << ", after " << retired.size() << " retirements";
                            throw std::runtime_error(e.str());
                        }
                        if (rig.out("DONE")) break;
                        const uint64_t at = rig.out("INST_ADDR") / 16;
                        Word128 w{};
                        if (at < program.instructions.size()) w = encode(program.instructions[at]);
                        std::map<std::string, uint64_t> in = {{"INST_LO", w.lo}, {"INST_HI", w.hi}, {"MEM_READY", 0}, {"MEM_DATA_IN", 0}};
                        rig.drive(in);
                        if (rig.out("MEM_REQ")) {
                            if (waitLeft < 0) waitLeft = int(rng() % 3);
                            if (waitLeft-- == 0) {
                                waitLeft = -1;
                                static const unsigned sizes[] = {1, 1, 2, 2, 4, 8, 16, 0};
                                const unsigned bytes = sizes[rig.out("MEM_SIZE")];
                                const uint32_t addr = uint32_t(rig.out("MEM_ADDR"));
                                const bool isLocal = rig.out("MEM_SPACE") == 1;
                                const unsigned thread = unsigned(rig.out("MEM_THREAD"));
                                uint8_t* p;
                                if (isLocal) {
                                    if (addr + bytes > local[thread].size()) throw std::runtime_error("core: local access out of range");
                                    p = local[thread].data() + addr;
                                } else {
                                    if (uint64_t(addr) + bytes > mem.size()) throw std::runtime_error("core: global access out of range");
                                    p = mem.bytes().data() + addr;
                                }
                                uint32_t data = 0;
                                if (rig.out("MEM_WRITE")) {
                                    const uint32_t v = uint32_t(rig.out("MEM_DATA_OUT"));
                                    std::memcpy(p, &v, bytes);
                                } else {
                                    std::memcpy(&data, p, bytes);
                                }
                                rig.drive({{"MEM_READY", 1}, {"MEM_DATA_IN", data}});
                            }
                        } else {
                            waitLeft = -1;
                        }
                        const bool retiring = rig.out("RETIRE") != 0;
                        if (retiring) retired.push_back({uint32_t(rig.out("RETIRE_PC")), rig.out("RETIRE_EXEC")});
                        tick(rig);
                        ++cycles;
                        if (retiring && reference) {
                            const auto& want = reference->at({blockLinear, unsigned(first / W)});
                            // A different instruction is reported by the trace comparison.
                            const size_t i = retired.size() - 1;
                            if (i < want.size() && want[i].pc == retired[i].pc && want[i].exec == retired[i].exec) checkWarpView(rig, want[i], W);
                        }
                    }
                }
    return cycles;
}

// An atomic as the reference simulator does it (U32 and S32; op 0 ADD ... 8 EXCH).
namespace {
uint32_t atomicApply(unsigned op, bool isSigned, uint32_t old, uint32_t v) {
    switch (op) {
    case 0: return old + v;
    case 1: return isSigned ? uint32_t(std::min(int32_t(old), int32_t(v))) : std::min(old, v);
    case 2: return isSigned ? uint32_t(std::max(int32_t(old), int32_t(v))) : std::max(old, v);
    case 3: return old >= v ? 0 : old + 1;
    case 4: return (old == 0 || old > v) ? v : old - 1;
    case 5: return old & v;
    case 6: return old | v;
    case 7: return old ^ v;
    default: return v;
    }
}
}

// Every warp's registers and predicates at the end of a block: the last
// values the reference simulator wrote.
namespace {
void checkFinalState(const Rig& rig, size_t N, size_t W, uint64_t blockLinear, const std::map<WarpKey, std::vector<Retirement>>& reference) {
    const auto view = std::dynamic_pointer_cast<circuit::gpu_hw::GpuWarpStateView>(rig.root);
    require(view != nullptr && view->warpCount() == N, "GpuSubPartition: no warp state view for every warp");
    for (size_t w = 0; w < N; ++w) {
        const auto it = reference.find({blockLinear, unsigned(w)});
        if (it == reference.end()) continue;
        std::map<std::pair<size_t, unsigned>, uint32_t> regs, preds;
        for (const auto& r : it->second) {
            size_t k = 0;
            // The word an atomic returns depends on the order in which warps
            // reach the word, which the hardware does not share with the
            // reference: such a register is not compared (memory is).
            const bool orderDependent = r.op == Op::ATOMS || r.op == Op::ATOMG;
            for (size_t lane = 0; lane < W; ++lane) {
                if (!(r.exec >> lane & 1)) continue;
                for (uint8_t x : r.registers) {
                    const uint32_t v = r.values.at(k++);
                    if (x == 255) continue;
                    if (orderDependent) regs.erase({lane, x});
                    else regs[{lane, x}] = v;
                }
                for (uint8_t p : r.predicates) {
                    const uint32_t v = r.values.at(k++);
                    if (p < 7) preds[{lane, p}] = v;
                }
            }
        }
        const auto s = view->snapshotWarpState(w);
        for (const auto& [at, want] : regs)
            if (s.registers.at(at.first).at(at.second) != want) {
                std::ostringstream e;
                e << "GpuSubPartition: block " << blockLinear << " warp " << w << " thread " << at.first << " R" << at.second << " = 0x" << std::hex
                  << s.registers[at.first][at.second] << " at the end, the reference wrote 0x" << want;
                throw std::runtime_error(e.str());
            }
        for (const auto& [at, want] : preds)
            require(uint32_t(s.predicates.at(at.first) >> at.second & 1) == want, "GpuSubPartition: a final predicate differs from the reference");
    }
}
}

// Runs a launch's blocks one after another on a sub-partition; records the
// dispatches per (block, warp). The test memory takes one request per cycle
// and answers it `latency` cycles after taking it; with a negative latency it
// refuses requests at random and answers after 0-3 cycles, so answers
// overtake each other. Accesses take effect when a request is taken.
SubPartitionRun runOnSubPartition(Rig& rig, size_t N, size_t W, const Program& program, const KernelLaunch& launch, GlobalMemory& mem,
                                  std::map<WarpKey, std::vector<Retired>>& trace, int latency,
                                  const std::map<WarpKey, std::vector<Retirement>>* reference) {
    std::mt19937 rng(5);
    const std::vector<uint32_t> bank = constantBank(launch);
    const uint64_t threadsPerBlock = launch.block.count();
    require(threadsPerBlock <= N * W, "GpuSubPartition: the block is larger than the sub-partition");
    SubPartitionRun run;
    for (uint32_t bz = 0; bz < launch.grid.z; ++bz)
        for (uint32_t by = 0; by < launch.grid.y; ++by)
            for (uint32_t bx = 0; bx < launch.grid.x; ++bx) {
                const uint64_t blockLinear = (uint64_t(bz) * launch.grid.y + by) * launch.grid.x + bx;
                rig.drive({{"RST", 1}, {"LAUNCH", 0}, {"REQ_READY", 0}, {"RSP_VALID", 0}, {"BAR_LOCAL", 1}, {"BAR_GO", 0}, {"SP_INDEX", 0}, {"SP_SHIFT", 0}});
                tick(rig);
                rig.drive({{"RST", 0}});
                for (size_t i = 0; i < bank.size(); ++i)
                    if (bank[i] || i < 6) {
                        rig.drive({{"CONST_WE", 1}, {"CONST_ADDR", i}, {"CONST_DATA", bank[i]}});
                        tick(rig);
                    }
                rig.drive({{"CONST_WE", 0}, {"CTAID_X", bx}, {"CTAID_Y", by}, {"CTAID_Z", bz}, {"LAUNCH", 1}});
                tick(rig);
                rig.drive({{"LAUNCH", 0}});
                std::vector<std::vector<uint8_t>> local(threadsPerBlock, std::vector<uint8_t>(launch.localBytesPerThread, 0));
                struct Pending {
                    uint64_t due;
                    uint32_t tag, data;
                };
                std::vector<Pending> pending;
                std::set<uint32_t> inFlight;
                for (uint64_t c = 0;; ++c) {
                    if (c > 400000) throw std::runtime_error("GpuSubPartition: no DONE after 400,000 cycles");
                    if (rig.out("ERROR")) {
                        std::ostringstream e;
                        e << "GpuSubPartition: fault, cause bits 0x" << std::hex << rig.out("FAULT_CAUSE") << std::dec << ", block " << blockLinear
                          << ", after " << run.dispatches << " dispatches";
                        throw std::runtime_error(e.str());
                    }
                    if (rig.out("DONE")) {
                        require(pending.empty() && inFlight.empty(), "GpuSubPartition: DONE with requests unanswered");
                        break;
                    }
                    const uint64_t at = rig.out("INST_ADDR") / 16;
                    Word128 w{};
                    if (at < program.instructions.size()) w = encode(program.instructions[at]);
                    const bool ready = latency >= 0 || rng() % 4 != 0;
                    int offer = -1;
                    for (size_t i = 0; i < pending.size(); ++i)
                        if (pending[i].due <= c && (offer < 0 || pending[i].due < pending[size_t(offer)].due)) offer = int(i);
                    std::map<std::string, uint64_t> in{{"INST_LO", w.lo}, {"INST_HI", w.hi}, {"REQ_READY", ready ? 1 : 0}, {"RSP_VALID", 0},
                                                       {"RSP_TAG", 0}, {"RSP_DATA", 0}};
                    if (offer >= 0) {
                        in["RSP_VALID"] = 1;
                        in["RSP_TAG"] = pending[size_t(offer)].tag;
                        in["RSP_DATA"] = pending[size_t(offer)].data;
                    }
                    rig.drive(in);
                    if (rig.out("FETCH")) ++run.fetches;
                    const bool answered = offer >= 0 && rig.out("RSP_READY");
                    if (rig.out("REQ_VALID") && ready) {
                        ++run.requests;
                        const uint32_t tag = uint32_t(rig.out("REQ_TAG"));
                        require(!inFlight.count(tag), "GpuSubPartition: a tag reused while in flight");
                        inFlight.insert(tag);
                        static const unsigned sizes[] = {1, 1, 2, 2, 4, 8, 16, 0};
                        const unsigned bytes = sizes[rig.out("REQ_SIZE")];
                        const uint32_t addr = uint32_t(rig.out("REQ_ADDR"));
                        const bool isLocal = rig.out("REQ_SPACE") == 1;
                        const size_t thread = size_t(rig.out("REQ_THREAD"));
                        uint8_t* p;
                        if (isLocal) {
                            require(thread < local.size() && addr + bytes <= local[thread].size(), "sub-partition: local access out of range");
                            p = local[thread].data() + addr;
                        } else {
                            require(uint64_t(addr) + bytes <= mem.size(), "sub-partition: global access out of range");
                            p = mem.bytes().data() + addr;
                        }
                        uint32_t data = 0;
                        const uint64_t atom = rig.out("REQ_ATOM");
                        if (atom >> 4 & 1) {
                            std::memcpy(&data, p, 4);
                            const uint32_t v = atomicApply(unsigned(atom & 15), (atom >> 5 & 1) != 0, data, uint32_t(rig.out("REQ_DATA")));
                            std::memcpy(p, &v, 4);
                        } else if (rig.out("REQ_WRITE")) {
                            const uint32_t v = uint32_t(rig.out("REQ_DATA"));
                            std::memcpy(p, &v, bytes);
                        } else {
                            std::memcpy(&data, p, bytes);
                        }
                        const uint64_t wait = latency < 0 ? rng() % 4 : uint64_t(latency);
                        pending.push_back({c + 1 + wait, tag, data});
                    }
                    if (answered) {
                        inFlight.erase(pending[size_t(offer)].tag);
                        pending.erase(pending.begin() + offer);
                    }
                    if (rig.out("DISPATCH")) {
                        trace[{blockLinear, unsigned(rig.out("DISPATCH_WARP"))}].push_back({uint32_t(rig.out("DISPATCH_PC")), rig.out("DISPATCH_EXEC")});
                        ++run.dispatches;
                    }
                    tick(rig);
                    ++run.cycles;
                }
                if (reference) checkFinalState(rig, N, W, blockLinear, *reference);
            }
    return run;
}

// As runOnSubPartition, with the memory behind the SM's L1: it takes one
// request per cycle (refusing at random when `latency` is negative), answers
// a line fill with its 8 words in order and any other request with one
// answer, each `latency` cycles after taking it (0-3 at random when
// negative, so answers overtake each other).
SmRun runOnSm(Rig& rig, size_t SP, size_t N, size_t W, const Program& program, const KernelLaunch& launch, GlobalMemory& mem,
              std::map<WarpKey, std::vector<Retired>>& trace, int latency, const std::map<WarpKey, std::vector<Retirement>>* reference) {
    std::mt19937 rng(5);
    const std::vector<uint32_t> bank = constantBank(launch);
    const uint64_t threadsPerBlock = launch.block.count();
    require(threadsPerBlock <= SP * N * W, "GpuSm: the block is larger than the SM");
    require(launch.sharedBytes <= (SP > 1 ? 2048u : 1024u), "GpuSm: the block needs more shared memory than the SM has");
    SmRun run;
    for (uint32_t bz = 0; bz < launch.grid.z; ++bz)
        for (uint32_t by = 0; by < launch.grid.y; ++by)
            for (uint32_t bx = 0; bx < launch.grid.x; ++bx) {
                const uint64_t blockLinear = (uint64_t(bz) * launch.grid.y + by) * launch.grid.x + bx;
                rig.drive({{"RST", 1}, {"LAUNCH", 0}, {"MREQ_READY", 0}, {"MRSP_VALID", 0}});
                tick(rig);
                rig.drive({{"RST", 0}});
                for (size_t i = 0; i < bank.size(); ++i)
                    if (bank[i] || i < 6) {
                        rig.drive({{"CONST_WE", 1}, {"CONST_ADDR", i}, {"CONST_DATA", bank[i]}});
                        tick(rig);
                    }
                rig.drive({{"CONST_WE", 0}, {"CTAID_X", bx}, {"CTAID_Y", by}, {"CTAID_Z", bz}, {"LAUNCH", 1}});
                tick(rig);
                rig.drive({{"LAUNCH", 0}});
                std::vector<std::vector<uint8_t>> local(threadsPerBlock, std::vector<uint8_t>(launch.localBytesPerThread, 0));
                struct Answer {
                    uint64_t due;
                    uint32_t tag, data, beat;
                    bool last;
                };
                std::vector<Answer> answers;
                std::set<uint32_t> inFlight;
                for (uint64_t c = 0;; ++c) {
                    if (c > 400000) throw std::runtime_error("GpuSm: no DONE after 400,000 cycles");
                    if (rig.out("ERROR")) {
                        std::ostringstream e;
                        e << "GpuSm: fault, cause bits 0x" << std::hex << rig.out("FAULT_CAUSE") << std::dec << ", block " << blockLinear << ", after "
                          << run.dispatches << " dispatches";
                        throw std::runtime_error(e.str());
                    }
                    if (rig.out("DONE")) {
                        require(answers.empty() && inFlight.empty(), "GpuSm: DONE with requests unanswered");
                        break;
                    }
                    const bool ready = latency >= 0 || rng() % 4 != 0;
                    int offer = -1;
                    for (size_t i = 0; i < answers.size(); ++i)
                        if (answers[i].due <= c && (offer < 0 || answers[i].due < answers[size_t(offer)].due)) offer = int(i);
                    std::map<std::string, uint64_t> in{{"MREQ_READY", ready ? 1 : 0}, {"MRSP_VALID", 0}, {"MRSP_TAG", 0}, {"MRSP_DATA", 0},
                                                       {"MRSP_BEAT", 0}, {"MRSP_LAST", 0}};
                    for (size_t k = 0; k < SP; ++k) {
                        const std::string s = "_" + std::to_string(k);
                        const uint64_t at = rig.out("INST_ADDR" + s) / 16;
                        Word128 w{};
                        if (at < program.instructions.size()) w = encode(program.instructions[at]);
                        in["INST_LO" + s] = w.lo;
                        in["INST_HI" + s] = w.hi;
                    }
                    if (offer >= 0) {
                        const auto& a = answers[size_t(offer)];
                        in["MRSP_VALID"] = 1;
                        in["MRSP_TAG"] = a.tag;
                        in["MRSP_DATA"] = a.data;
                        in["MRSP_BEAT"] = a.beat;
                        in["MRSP_LAST"] = a.last;
                    }
                    rig.drive(in);
                    const bool answered = offer >= 0 && rig.out("MRSP_READY");
                    if (rig.out("MREQ_VALID") && ready) {
                        ++run.requests;
                        const uint32_t tag = uint32_t(rig.out("MREQ_TAG")), addr = uint32_t(rig.out("MREQ_ADDR"));
                        require(!inFlight.count(tag), "GpuSm: a tag reused while in flight");
                        inFlight.insert(tag);
                        const uint64_t due = c + 1 + (latency < 0 ? rng() % 4 : uint64_t(latency));
                        if (rig.out("MREQ_LINE")) {
                            require(uint64_t(addr) + 32 <= mem.size(), "GpuSm: a line fill out of range");
                            ++run.fills;
                            for (uint32_t k = 0; k < 8; ++k) {
                                uint32_t v = 0;
                                std::memcpy(&v, mem.bytes().data() + addr + 4 * k, 4);
                                answers.push_back({due + k, tag, v, k, k == 7});
                            }
                        } else {
                            static const unsigned sizes[] = {1, 1, 2, 2, 4, 8, 16, 0};
                            const unsigned bytes = sizes[rig.out("MREQ_SIZE")];
                            const bool isLocal = rig.out("MREQ_SPACE") == 1;
                            const size_t thread = size_t(rig.out("MREQ_THREAD"));
                            uint8_t* q;
                            if (isLocal) {
                                require(thread < local.size() && addr + bytes <= local[thread].size(), "GpuSm: local access out of range");
                                q = local[thread].data() + addr;
                            } else {
                                require(uint64_t(addr) + bytes <= mem.size(), "GpuSm: global access out of range");
                                q = mem.bytes().data() + addr;
                            }
                            uint32_t data = 0;
                            const uint64_t atom = rig.out("MREQ_ATOM");
                            if (atom >> 4 & 1) {
                                std::memcpy(&data, q, 4);
                                const uint32_t v = atomicApply(unsigned(atom & 15), (atom >> 5 & 1) != 0, data, uint32_t(rig.out("MREQ_DATA")));
                                std::memcpy(q, &v, 4);
                            } else if (rig.out("MREQ_WRITE")) {
                                const uint32_t v = uint32_t(rig.out("MREQ_DATA"));
                                std::memcpy(q, &v, bytes);
                            } else {
                                std::memcpy(&data, q, bytes);
                            }
                            answers.push_back({due, tag, data, 0, true});
                        }
                    }
                    if (answered) {
                        if (answers[size_t(offer)].last) inFlight.erase(answers[size_t(offer)].tag);
                        answers.erase(answers.begin() + offer);
                    }
                    for (size_t k = 0; k < SP; ++k) {
                        const std::string s = "_" + std::to_string(k);
                        if (!rig.out("DISPATCH" + s)) continue;
                        trace[{blockLinear, unsigned(rig.out("DISPATCH_WARP" + s))}].push_back(
                            {uint32_t(rig.out("DISPATCH_PC" + s)), rig.out("DISPATCH_EXEC" + s)});
                        ++run.dispatches;
                    }
                    tick(rig);
                    ++run.cycles;
                }
                if (reference) checkFinalState(rig, SP * N, W, blockLinear, *reference);
            }
    run.hits = rig.out("L1_HITS");
    run.misses = rig.out("L1_MISSES");
    return run;
}

UnitRun runSubPartitionLaunch(Rig& rig, size_t N, size_t W, const Program& program, const KernelLaunch& launch, GlobalMemory& memory, int latency) {
    std::map<WarpKey, std::vector<Retired>> trace;
    const auto run = runOnSubPartition(rig, N, W, program, launch, memory, trace, latency, nullptr);
    return {run.cycles, run.dispatches, run.requests, 0, 0, 0};
}

UnitRun runSmLaunch(Rig& rig, size_t SP, size_t N, size_t W, const Program& program, const KernelLaunch& launch, GlobalMemory& memory, int latency) {
    std::map<WarpKey, std::vector<Retired>> trace;
    const auto run = runOnSm(rig, SP, N, W, program, launch, memory, trace, latency, nullptr);
    return {run.cycles, run.dispatches, run.requests, run.fills, run.hits, run.misses};
}

} // namespace circuit::gpu_test
