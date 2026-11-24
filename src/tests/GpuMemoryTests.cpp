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
#include "tests/AcceleratorTests.hpp"
#include "tests/TestHelpers.hpp"

#include <array>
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

// ---- the shared memory ----

// Random warp-wide requests; some with every thread in one bank (the worst
// conflict), some broadcasting one word. Each answer and each request's
// cycle count are checked against a model of the banks.
void sharedMemoryCheck(size_t W, const std::string& level, unsigned requests) {
    const auto made = memoryRig(families::gpuSharedMemory(W), level);
    Rig& rig = *made;
    std::mt19937 rng(11);
    std::vector<uint32_t> model(256, 0);
    rig.drive({{"RST", 1}, {"REQ_VALID", 0}});
    tick(rig);
    rig.drive({{"RST", 0}});
    unsigned conflicted = 0;
    for (unsigned n = 0; n < requests; ++n) {
        const unsigned kind = rng() % 4;
        const bool write = n < 8 || rng() % 3 == 0;
        const uint64_t mask = n < 8 ? (uint64_t(1) << W) - 1 : rng() & ((uint64_t(1) << W) - 1);
        std::vector<uint32_t> word(W), data(W);
        const uint32_t base = rng() % 256;
        for (size_t t = 0; t < W; ++t) {
            if (kind == 0) word[t] = (base + 32 * uint32_t(t)) % 256;  // one bank, different rows
            else if (kind == 1) word[t] = base;                       // one word for all
            else word[t] = rng() % 256;
            data[t] = rng();
        }
        std::map<std::string, uint64_t> in{{"REQ_VALID", 1}, {"REQ_WRITE", write}, {"REQ_MASK", mask}};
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
        // The model: a bank serves one word per cycle; the cycles are its busiest bank's distinct words.
        std::map<uint32_t, std::set<uint32_t>> perBank;
        for (size_t t = 0; t < W; ++t)
            if (mask >> t & 1) perBank[word[t] % 32].insert(word[t]);
        size_t cycles = 1;
        for (const auto& [bank, words] : perBank) cycles = std::max(cycles, words.size());
        if (cycles > 1) ++conflicted;
        require(rig.out("CONFLICT_CYCLES") == cycles, "shared memory: " + std::to_string(rig.out("CONFLICT_CYCLES")) + " cycles, the model " +
                                                          std::to_string(cycles));
        for (size_t t = 0; t < W; ++t) {
            if (!(mask >> t & 1)) continue;
            if (write) model[word[t]] = data[t]; // in thread order: the highest thread wins
            else require(rig.out("RSP_DATA_" + std::to_string(t)) == model[word[t]], "shared memory: thread " + std::to_string(t) + " read a wrong word");
        }
        tick(rig);
    }
    require(rig.out("FAULT") == 0, "shared memory: a fault without a bad address");
    // A misaligned address faults.
    rig.drive({{"REQ_VALID", 1}, {"REQ_WRITE", 0}, {"REQ_MASK", 1}, {"REQ_ADDR_0", 6}});
    tick(rig);
    rig.drive({{"REQ_VALID", 0}});
    tick(rig);
    require(rig.out("FAULT") == 1, "shared memory: no fault for a misaligned address");
    std::cout << "GpuSharedMemory<" << W << "> " << level << ": " << requests << " requests, " << conflicted << " with bank conflicts\n";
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
    rig.drive({{"RST", 1}, {"REQ_VALID", 0}, {"RSP_READY", 0}, {"MREQ_READY", 0}, {"MRSP_VALID", 0}});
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
            const bool write = rng() % 3 == 0;
            offer = {{"REQ_VALID", 1}, {"REQ_TAG", tag}, {"REQ_WRITE", write}, {"REQ_ADDR", addr}, {"REQ_DATA", rng()}, {"REQ_SIZE", sizeCode},
                     {"REQ_SPACE", isLocal ? 1 : 0}, {"REQ_THREAD", rng() % 4}};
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
            auto& space = isLocal ? local[size_t(offer["REQ_THREAD"])] : golden;
            if (space.size() < 4096) space.resize(4096, 0);
            uint32_t value = 0;
            if (write) std::memcpy(&space[addr], &offer["REQ_DATA"], bytes);
            else std::memcpy(&value, &space[addr], bytes);
            inFlight[tag] = {!write, value, bytes};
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
                if (rig.out("MREQ_WRITE")) {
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

} // namespace

void appendGpuMemoryTests(std::vector<TestRegistryEntry>& entries) {
    entries.push_back({"GpuSharedMemoryTest", "GpuSharedMemoryTest", RegisteredTestKind::Integration, {}, {}, {"simulation", "gpu"},
        [] {
            return std::make_unique<MemoryCheck>("GpuSharedMemoryTest", [] {
                sharedMemoryCheck(4, "gates", 40);
                sharedMemoryCheck(4, "compact", 200);
                sharedMemoryCheck(8, "compact", 200);
                sharedMemoryCheck(8, "block", 200);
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
