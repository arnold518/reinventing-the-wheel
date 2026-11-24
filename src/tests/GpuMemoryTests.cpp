// Stage 10's memory units on their own (the stage 10 record): the shared
// memory against a model of its banks, the L1 against a test memory and the
// order in which it took its requests.
#include "tests/GpuTests.hpp"

#include "components/BasicComponent.hpp"
#include "components/selection/BuiltinComponentCatalog.hpp"
#include "components/selection/FidelityPresets.hpp"
#include "components/selection/StandardProfiles.hpp"
#include "modules/gpu/GpuL1.hpp"
#include "modules/gpu/GpuSharedMemory.hpp"
#include "modules/gpu/GpuSfu.hpp"
#include "modules/gpu/GpuTensorUnit.hpp"
#include "gpu/GpuTensorStep.hpp"
#include "gpu/GpuIsa.hpp"
#include "gpu/GpuLaneValue.hpp"
#include "tests/AcceleratorTests.hpp"
#include "tests/TestHelpers.hpp"

#include <array>
#include <bit>
#include <cstring>
#include <iostream>
#include <map>
#include <random>
#include <set>
#include <sstream>

namespace circuit::gpu_test {

namespace {

using circuit::accelerator::test::Rig;

void require(bool ok, const std::string& why) {
    if (!ok) throw std::runtime_error(why);
}

class MemoryCheck : public StandaloneVerificationTest {
    std::string name_;
    std::function<void()> check_;
public:
    MemoryCheck(std::string n, std::function<void()> f) : name_(std::move(n)), check_(std::move(f)) {}
    std::string getTestName() const override { return name_; }
    void verifyResults() override {
        BasicComponent::resetSetupViolations();
        check_();
        require(BasicComponent::setupViolations() == 0, "GPU memory check observed setup violations");
    }
};

// As GpuTests.cpp: "gates", "compact" (compact children, steps as single parts) or "block".
std::unique_ptr<Rig> memoryRig(const ComponentFamily& family, const std::string& level) {
    if (level == "gates") return std::make_unique<Rig>(family, false);
    if (level == "compact") {
        const auto profile = BuildProfileBuilder("gpu-compact-children")
                                 .addRule(preferFidelity(Fidelity::Behavioral, ProfileSelector::any()))
                                 .addRule(preferFidelity(Fidelity::Behavioral, ProfileSelector::contract("block.step")))
                                 .unavailablePolicy(UnavailableFidelityPolicy::UseOnlyAvailableAndRecordException)
                                 .build();
        return std::make_unique<Rig>(std::string(family.id()), profile);
    }
    return std::make_unique<Rig>(std::string(family.id()), circuit::fidelityPreset("block", builtinComponentCatalog()));
}

void tick(Rig& rig) {
    for (uint64_t level : {0u, 1u, 0u}) {
        rig.drive({{"CLK", level}});
        rig.sim.advanceAndRecord(rig.now += 9000);
    }
}

// An atomic as the reference simulator does it (U32 and S32; op 0 ADD ... 8 EXCH).
uint32_t atomicModel(unsigned op, bool isSigned, uint32_t old, uint32_t v) {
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

// ---- the shared memory ----

// Random warp-wide requests; some with every thread in one bank (the worst
// conflict), some broadcasting one word. Each answer and each request's
// cycle count are checked against a model of the banks.
// Atomic requests (every operation, U32 and S32) are applied one thread at a
// time per word in thread order, each answered with the word before its update.
void sharedMemoryCheck(size_t W, size_t K, const std::string& level, unsigned requests) {
    const auto made = memoryRig(families::gpuSharedMemory(W, K), level);
    Rig& rig = *made;
    std::mt19937 rng(11);
    const uint32_t words = 256 * uint32_t(K);
    std::vector<uint32_t> model(words, 0);
    unsigned atomics = 0;
    rig.drive({{"RST", 1}, {"REQ_VALID", 0}});
    tick(rig);
    rig.drive({{"RST", 0}});
    unsigned conflicted = 0;
    for (unsigned n = 0; n < requests; ++n) {
        const unsigned kind = rng() % 4;
        const bool atomic = n >= 8 && rng() % 4 == 0;
        const bool write = !atomic && (n < 8 || rng() % 3 == 0);
        const unsigned op = rng() % 9;
        const bool isSigned = rng() % 2;
        atomics += atomic;
        const uint64_t mask = n < 8 ? (uint64_t(1) << W) - 1 : rng() & ((uint64_t(1) << W) - 1);
        std::vector<uint32_t> word(W), data(W);
        const uint32_t base = rng() % words;
        for (size_t t = 0; t < W; ++t) {
            if (kind == 0) word[t] = (base + 32 * uint32_t(t)) % words; // one bank, different rows
            else if (kind == 1) word[t] = base;                         // one word for all
            else word[t] = rng() % words;
            data[t] = rng() % 7 == 0 ? rng() % 5 : rng();
        }
        const uint64_t atomField = atomic ? (op | 16u | (isSigned ? 32u : 0u)) : 0;
        std::map<std::string, uint64_t> in{{"REQ_VALID", 1}, {"REQ_WRITE", write}, {"REQ_ATOM", atomField}, {"REQ_MASK", mask}};
        for (size_t t = 0; t < W; ++t) {
            in["REQ_ADDR_" + std::to_string(t)] = 4 * word[t];
            in["REQ_DATA_" + std::to_string(t)] = data[t];
        }
        require(rig.out("REQ_READY") == 1, "shared memory: not ready for a new request");
        rig.drive(in);
        tick(rig);
        rig.drive({{"REQ_VALID", 0}});
        unsigned waited = 0;
        while (!rig.out("RSP_VALID")) {
            require(++waited < 64, "shared memory: no answer");
            tick(rig);
        }
        // The model: a bank serves one word per cycle, so the cycles are its busiest bank's distinct words; an atomic
        // request serves one thread per cycle (one atomic unit), so the cycles are its threads.
        std::map<uint32_t, std::set<uint32_t>> perBank;
        std::map<uint32_t, size_t> threadsPerBank;
        for (size_t t = 0; t < W; ++t)
            if (mask >> t & 1) {
                perBank[word[t] % 32].insert(word[t]);
                ++threadsPerBank[word[t] % 32];
            }
        size_t cycles = 1;
        for (const auto& [bank, ws] : perBank) cycles = std::max(cycles, ws.size());
        if (atomic) cycles = std::max<size_t>(1, std::popcount(mask));
        if (cycles > 1) ++conflicted;
        require(rig.out("CONFLICT_CYCLES") == cycles, "shared memory: " + std::to_string(rig.out("CONFLICT_CYCLES")) + " cycles, the model " +
                                                          std::to_string(cycles));
        for (size_t t = 0; t < W; ++t) {
            if (!(mask >> t & 1)) continue;
            if (atomic) {
                require(rig.out("RSP_DATA_" + std::to_string(t)) == model[word[t]], "shared memory: an atomic answered a wrong old word");
                model[word[t]] = atomicModel(op, isSigned, model[word[t]], data[t]);
            } else if (write) model[word[t]] = data[t]; // in thread order: the highest thread wins
            else require(rig.out("RSP_DATA_" + std::to_string(t)) == model[word[t]], "shared memory: thread " + std::to_string(t) + " read a wrong word");
        }
        tick(rig);
    }
    require(rig.out("FAULT") == 0, "shared memory: a fault without a bad address");
    // A misaligned address faults.
    rig.drive({{"REQ_VALID", 1}, {"REQ_WRITE", 0}, {"REQ_ATOM", 0}, {"REQ_MASK", 1}, {"REQ_ADDR_0", 6}});
    tick(rig);
    rig.drive({{"REQ_VALID", 0}});
    tick(rig);
    require(rig.out("FAULT") == 1, "shared memory: no fault for a misaligned address");
    std::cout << "GpuSharedMemory<" << W << "," << K << "> " << level << ": " << requests << " requests (" << atomics << " atomic), " << conflicted
              << " taking more than one cycle\n";
}

// ---- the L1 ----

// Random global and local loads and stores of 1, 2 and 4 bytes in a small
// region (so lines hit, miss and are shared), from up to 16 tags at once,
// with random back-pressure. The test memory answers fills word by word and
// every request after 0-5 cycles, out of order. Every load's answer must be
// what memory held when the L1 took the request.
void l1Check(const std::string& level, unsigned requests) {
    const auto made = memoryRig(families::gpuL1(4), level);
    Rig& rig = *made;
    std::mt19937 rng(17);
    std::vector<uint8_t> golden(4096, 0), memory(4096, 0);
    for (size_t i = 0; i < golden.size(); ++i) golden[i] = memory[i] = uint8_t(rng());
    std::map<size_t, std::vector<uint8_t>> local, localMemory;
    rig.drive({{"RST", 1}, {"REQ_VALID", 0}, {"RSP_READY", 0}, {"MREQ_READY", 0}, {"MRSP_VALID", 0}, {"REQ_ATOM", 0}});
    tick(rig);
    rig.drive({{"RST", 0}});
    struct Want {
        bool load;
        uint32_t value;
        unsigned bytes;
    };
    std::map<uint32_t, Want> inFlight; // upstream tag → what its answer must be
    struct Answer {
        uint64_t due;
        uint32_t tag, data, beat;
        bool last;
    };
    std::vector<Answer> answers;
    std::set<uint32_t> downTags;
    unsigned issued = 0, answered = 0, loads = 0;
    bool offering = false;
    std::map<std::string, uint64_t> offer;
    for (uint64_t c = 0; answered < requests; ++c) {
        require(c < 200000, "L1: requests not answered");
        // Upstream: offer a new request while tags are free.
        if (!offering && issued < requests && inFlight.size() < 16) {
            uint32_t tag = 0;
            while (inFlight.count(tag)) ++tag;
            const unsigned sizeCode = std::array<unsigned, 4>{0, 2, 4, 4}[rng() % 4];
            const unsigned bytes = sizeCode == 0 ? 1 : sizeCode == 2 ? 2 : 4;
            const uint32_t addr = (rng() % 2048) & ~(bytes - 1); // four times the cache: lines are evicted
            const bool isLocal = rng() % 8 == 0;
            const bool atomic = !isLocal && rng() % 8 == 0;
            const bool write = !atomic && rng() % 3 == 0;
            const uint64_t atomField = atomic ? (rng() % 9) | 16u | (rng() % 2 ? 32u : 0u) : 0;
            offer = {{"REQ_VALID", 1}, {"REQ_TAG", tag}, {"REQ_WRITE", write}, {"REQ_ADDR", atomic ? addr & ~3u : addr}, {"REQ_DATA", rng()},
                     {"REQ_SIZE", atomic ? 4 : sizeCode}, {"REQ_SPACE", isLocal ? 1 : 0}, {"REQ_THREAD", rng() % 4}, {"REQ_ATOM", atomField}};
            offering = true;
        }
        if (offering) rig.drive(offer);
        else rig.drive({{"REQ_VALID", 0}});
        // Downstream: take requests at random; offer the earliest due answer.
        const bool mreqReady = rng() % 4 != 0;
        int pick = -1;
        for (size_t i = 0; i < answers.size(); ++i)
            if (answers[i].due <= c && (pick < 0 || answers[i].due < answers[size_t(pick)].due)) pick = int(i);
        std::map<std::string, uint64_t> down{{"MREQ_READY", mreqReady}, {"MRSP_VALID", 0}, {"MRSP_TAG", 0}, {"MRSP_DATA", 0}, {"MRSP_BEAT", 0},
                                             {"MRSP_LAST", 0}, {"RSP_READY", rng() % 5 != 0}};
        if (pick >= 0) {
            const auto& a = answers[size_t(pick)];
            down["MRSP_VALID"] = 1;
            down["MRSP_TAG"] = a.tag;
            down["MRSP_DATA"] = a.data;
            down["MRSP_BEAT"] = a.beat;
            down["MRSP_LAST"] = a.last;
        }
        rig.drive(down);
        // What happens at this edge.
        const bool upTaken = offering && rig.out("REQ_READY");
        if (upTaken) {
            const uint32_t tag = uint32_t(offer["REQ_TAG"]), addr = uint32_t(offer["REQ_ADDR"]);
            const unsigned sizeCode = unsigned(offer["REQ_SIZE"]);
            const unsigned bytes = sizeCode == 0 ? 1 : sizeCode == 2 ? 2 : 4;
            const bool write = offer["REQ_WRITE"] != 0, isLocal = offer["REQ_SPACE"] == 1;
            const uint64_t atom = offer["REQ_ATOM"];
            auto& space = isLocal ? local[size_t(offer["REQ_THREAD"])] : golden;
            if (space.size() < 4096) space.resize(4096, 0);
            uint32_t value = 0;
            if (atom >> 4 & 1) {
                std::memcpy(&value, &space[addr], 4);
                const uint32_t v = atomicModel(unsigned(atom & 15), (atom >> 5 & 1) != 0, value, uint32_t(offer["REQ_DATA"]));
                std::memcpy(&space[addr], &v, 4);
            } else if (write) std::memcpy(&space[addr], &offer["REQ_DATA"], bytes);
            else std::memcpy(&value, &space[addr], bytes);
            inFlight[tag] = {!write, value, (atom >> 4 & 1) ? 4u : bytes};
            offering = false;
            ++issued;
        }
        if (rig.out("MREQ_VALID") && mreqReady) {
            const uint32_t tag = uint32_t(rig.out("MREQ_TAG")), addr = uint32_t(rig.out("MREQ_ADDR"));
            require(!downTags.count(tag), "L1: a downstream tag reused while in flight");
            downTags.insert(tag);
            const uint64_t due = c + 1 + rng() % 6;
            if (rig.out("MREQ_LINE")) {
                require(addr % 32 == 0 && rig.out("MREQ_SPACE") == 0, "L1: a fill not of a whole global line");
                for (uint32_t k = 0; k < 8; ++k) {
                    uint32_t w = 0;
                    std::memcpy(&w, &memory[addr + 4 * k], 4);
                    answers.push_back({due + k, tag, w, k, k == 7});
                }
            } else {
                const unsigned sizeCode = unsigned(rig.out("MREQ_SIZE"));
                const unsigned bytes = sizeCode == 0 || sizeCode == 1 ? 1 : sizeCode == 2 || sizeCode == 3 ? 2 : 4;
                const bool isLocal = rig.out("MREQ_SPACE") == 1;
                auto& space = isLocal ? localMemory[size_t(rig.out("MREQ_THREAD"))] : memory;
                if (space.size() < 4096) space.resize(4096, 0);
                uint32_t w = 0;
                const uint64_t atom = rig.out("MREQ_ATOM");
                if (atom >> 4 & 1) {
                    std::memcpy(&w, &space[addr], 4);
                    const uint32_t v = atomicModel(unsigned(atom & 15), (atom >> 5 & 1) != 0, w, uint32_t(rig.out("MREQ_DATA")));
                    std::memcpy(&space[addr], &v, 4);
                } else if (rig.out("MREQ_WRITE")) {
                    const uint32_t v = uint32_t(rig.out("MREQ_DATA"));
                    std::memcpy(&space[addr], &v, bytes);
                } else {
                    std::memcpy(&w, &space[addr], bytes);
                }
                answers.push_back({due, tag, w, 0, true});
            }
        }
        if (pick >= 0 && rig.out("MRSP_READY")) {
            if (answers[size_t(pick)].last) downTags.erase(answers[size_t(pick)].tag);
            answers.erase(answers.begin() + pick);
        }
        if (rig.out("RSP_VALID") && down["RSP_READY"]) {
            const uint32_t tag = uint32_t(rig.out("RSP_TAG"));
            const auto it = inFlight.find(tag);
            require(it != inFlight.end(), "L1: an answer for a tag not in flight");
            if (it->second.load) {
                const uint32_t mask = it->second.bytes == 4 ? 0xffffffffu : (1u << (8 * it->second.bytes)) - 1;
                const uint32_t got = uint32_t(rig.out("RSP_DATA")) & mask;
                if (got != it->second.value) {
                    std::ostringstream e;
                    e << "L1 " << level << ": tag " << tag << " loaded 0x" << std::hex << got << ", memory held 0x" << it->second.value;
                    throw std::runtime_error(e.str());
                }
                ++loads;
            }
            inFlight.erase(it);
            ++answered;
        }
        tick(rig);
    }
    std::cout << "GpuL1<4> " << level << ": " << requests << " requests (" << loads << " loads), " << rig.out("HITS") << " hits, "
              << rig.out("MISSES") << " misses, " << rig.out("FILLS") << " line fills\n";
}

// ---- the special-function unit ----

// MUFU.EX2, LG2 and RSQ of random and special inputs, with -B and |B|: every
// result against the instruction's meaning (gpu::laneValue, which uses the
// rule of GpuSpecialFunction.hpp).
void sfuCheck(const std::string& level, unsigned operations) {
    const auto made = memoryRig(families::gpuSfu(), level);
    Rig& rig = *made;
    std::mt19937 rng(31);
    rig.drive({{"RST", 1}, {"START", 0}, {"TAKE", 0}, {"OPCODE", uint64_t(gpu::Op::MUFU)}, {"A", 0}});
    tick(rig);
    rig.drive({{"RST", 0}});
    const uint32_t special[] = {0, 0x80000000u, 0x3f800000u, 0xbf800000u, 0x7f800000u, 0xff800000u, 0x7fc00000u, 0x00000001u, 0x00800000u,
                                0x42fe0000u, 0x43000000u, 0xc3150000u, 0xc3160000u, 0x40000000u, 0x40800000u, 0x3f000000u, 0x7f7fffffu};
    unsigned checked = 0;
    for (unsigned n = 0; n < operations; ++n) {
        const unsigned fn = std::array<unsigned, 3>{2, 3, 5}[n % 3];
        uint32_t b = n / 3 < std::size(special) ? special[n / 3] : uint32_t(rng());
        if (n % 5 == 4) b = (b & 0x807fffffu) | uint32_t(120 + rng() % 16) << 23; // near 1
        const bool neg = rng() % 4 == 0, absolute = rng() % 4 == 0;
        gpu::Instruction in;
        in.op = gpu::Op::MUFU;
        in.modifiers = fn | (neg ? 1u << 5 : 0) | (absolute ? 1u << 6 : 0);
        const uint32_t want = gpu::laneValue(in, 0, b, 0, false, false, false).value;
        rig.drive({{"MODS", in.modifiers}, {"B", b}, {"START", 1}});
        tick(rig);
        rig.drive({{"START", 0}});
        require(rig.out("DONE") == 1, "SFU: no DONE one edge after START");
        if (rig.out("Y") != want) {
            std::ostringstream e;
            e << "SFU " << level << ": MUFU fn " << fn << " of 0x" << std::hex << b << (neg ? " (-B)" : "") << (absolute ? " (|B|)" : "") << " gave 0x"
              << rig.out("Y") << ", the rule 0x" << want;
            throw std::runtime_error(e.str());
        }
        rig.drive({{"TAKE", 1}});
        tick(rig);
        rig.drive({{"TAKE", 0}});
        require(rig.out("DONE") == 0, "SFU: DONE held after TAKE");
        ++checked;
    }
    std::cout << "GpuSfu " << level << ": " << checked << " operations equal to the rule\n";
}

} // namespace

// The tensor unit alone (stage 11): `steps` HMMA steps of random operands
// (FP16 values of every kind, now and then an infinity, a NaN or a zero)
// against the rule of GpuTensorStep.hpp.
void tensorUnitCheck(const std::string& level, unsigned steps) {
    const auto made = memoryRig(families::gpuTensorUnit(), level);
    Rig& rig = *made;
    std::mt19937 rng(57);
    rig.drive({{"RST", 1}, {"START", 0}, {"TAKE", 0}, {"TILE", 0}});
    tick(rig);
    rig.drive({{"RST", 0}});
    auto half = [&]() -> uint32_t {
        switch (rng() % 16) {
        case 0: return 0x7c00u | (rng() & 1) << 15;           // infinity
        case 1: return 0x7e00u;                               // NaN
        case 2: return (rng() & 1) << 15;                     // zero
        case 3: return rng() & 0x83ffu;                       // subnormal
        default: return (rng() & 1) << 15 | (8 + rng() % 16) << 10 | (rng() & 0x3ff);
        }
    };
    uint64_t cycles = 0;
    for (unsigned n = 0; n < steps; ++n) {
        const unsigned q = rng() % 8;
        std::array<uint32_t, gpu::TENSOR_THREADS> a{}, b{}, c{};
        std::map<std::string, uint64_t> in{{"TILE", q}, {"START", 1}};
        for (unsigned t = 0; t < gpu::TENSOR_THREADS; ++t) {
            a[t] = half() | half() << 16;
            b[t] = half() | half() << 16;
            float f = std::uniform_real_distribution<float>(-8, 8)(rng);
            std::memcpy(&c[t], &f, 4);
            if (rng() % 32 == 0) c[t] = 0x7f800000u;
            in["A_" + std::to_string(t)] = a[t];
            in["B_" + std::to_string(t)] = b[t];
            in["C_" + std::to_string(t)] = c[t];
        }
        const auto want = gpu::hmmaStep(q, a, b, c);
        rig.drive(in);
        tick(rig);
        rig.drive({{"START", 0}});
        unsigned waited = 1;
        while (!rig.out("DONE")) {
            require(rig.out("BUSY") == 1, "tensor unit: not busy before DONE");
            require(++waited < 20, "tensor unit: no DONE");
            tick(rig);
        }
        cycles += waited;
        for (unsigned t = 0; t < gpu::TENSOR_THREADS; ++t)
            if (rig.out("D_" + std::to_string(t)) != want[t]) {
                std::ostringstream e;
                e << "tensor unit " << level << ": step " << n << " (T" << q << ") thread " << t << " gave 0x" << std::hex << rig.out("D_" + std::to_string(t))
                  << ", the rule 0x" << want[t];
                throw std::runtime_error(e.str());
            }
        rig.drive({{"TAKE", 1}});
        tick(rig);
        rig.drive({{"TAKE", 0}});
        require(rig.out("DONE") == 0 && rig.out("BUSY") == 0, "tensor unit: DONE or BUSY held after TAKE");
    }
    std::cout << "GpuTensorUnit " << level << ": " << steps << " HMMA steps equal to the rule, DONE " << double(cycles) / steps
              << " edges after START\n";
}

void appendGpuMemoryTests(std::vector<TestRegistryEntry>& entries) {
    entries.push_back({"GpuSharedMemoryTest", "GpuSharedMemoryTest", RegisteredTestKind::Integration, {}, {}, {"simulation", "gpu"},
        [] {
            return std::make_unique<MemoryCheck>("GpuSharedMemoryTest", [] {
                sharedMemoryCheck(4, 1, "gates", 40);
                sharedMemoryCheck(4, 1, "compact", 200);
                sharedMemoryCheck(8, 1, "compact", 200);
                sharedMemoryCheck(8, 1, "block", 200);
                sharedMemoryCheck(8, 2, "compact", 200);
            });
        },
        false});
    entries.push_back({"GpuSfuTest", "GpuSfuTest", RegisteredTestKind::Integration, {}, {}, {"simulation", "gpu"},
        [] {
            return std::make_unique<MemoryCheck>("GpuSfuTest", [] {
                sfuCheck("gates", 300);
                sfuCheck("compact", 3000);
                sfuCheck("block", 600);
            });
        },
        false});
    entries.push_back({"GpuL1Test", "GpuL1Test", RegisteredTestKind::Integration, {}, {}, {"simulation", "gpu"},
        [] {
            return std::make_unique<MemoryCheck>("GpuL1Test", [] {
                l1Check("compact", 600);
                l1Check("block", 300);
            });
        },
        false});
}

} // namespace circuit::gpu_test
