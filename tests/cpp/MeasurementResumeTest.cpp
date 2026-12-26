#include "harness/Rig.hpp"
#include "runtime/AcceleratorGuest.hpp"
#include "simulator/MachineState.hpp"
#include <algorithm>
#include <iostream>
#include <map>
#include <stdexcept>

// Saved machines continue exactly, for the parts the experiments use:
//   MeasurementResumeTest endpoints   every memory technology, saved after
//                                     each clock phase of a run of requests
//   MeasurementResumeTest machines    accelerator machines on each main memory
// A resumed run's later complete save must equal the uninterrupted run's byte
// for byte, so every wire, pin, queued event and part state is equal.
namespace {
using namespace circuit;
using accelerator::test::Rig;
using Bytes = std::vector<uint8_t>;
void require(bool ok, const std::string& why) { if (!ok) throw std::runtime_error(why); }

Bytes save(const Rig& rig) {
    state::Writer w;
    state::saveMachine(rig.root, rig.sim, w);
    return w.take();
}

// Requests at pseudo-random addresses, some held at the response, one half
// clock per step.
void step(Rig& rig, size_t n) {
    const uint64_t request = n / 24, phase = n % 24;
    const uint64_t mixed = (request * 2654435761u) >> 7;
    rig.drive({{"CLK", n & 1}, {"REQ_VALID", phase < 4}, {"REQ_OP", request % 3 == 2 ? 0 : request % 3}, {"REQ_ADDR", (mixed % 32) * 4},
               {"REQ_WRITE_DATA", mixed & 0xffffffff}, {"REQ_WRITE_MASK", 15}, {"RSP_READY", phase > 18}});
}

void endpoint(const std::string& technology) {
    const std::string contract = "memory." + technology + ".endpoint.32";
    constexpr size_t STEPS = 24 * 9;
    std::map<size_t, std::pair<SimulationTime, Bytes>> saves;
    Rig whole(contract, true);
    for (size_t n = 0; n < STEPS; ++n) {
        if (n % 7 == 3) saves[n] = {whole.now, save(whole)};
        step(whole, n);
    }
    const auto expected = save(whole);
    for (const auto& [at, saved] : saves) {
        Rig resumed(contract, true);
        state::Reader in(saved.second);
        state::restoreMachine(resumed.root, resumed.sim, in);
        resumed.now = saved.first;
        for (size_t n = at; n < STEPS; ++n) step(resumed, n);
        const auto got = save(resumed);
        if (got != expected) {
            const auto first = std::mismatch(got.begin(), got.end(), expected.begin(), expected.end()).first - got.begin();
            std::cerr << got.size() << " and " << expected.size() << " bytes, first difference at " << first << '\n';
        }
        require(got == expected, technology + ": the run resumed at step " + std::to_string(at) + " ends in another state");
    }
    std::cout << technology << ": " << saves.size() << " saves resumed exactly\n";
}

void machine(const std::string& program, size_t matrix, const std::string& memory) {
    runtime::AcceleratorRunOptions o;
    o.matrix = matrix;
    o.memory = memory;
    if (memory == "dram") o.dram_retention = 64000000000;
    const auto elf = runtime::acceleratorFixture(program);
    struct Enough {};
    // Far enough for the caches, buses and units to be busy at the save.
    constexpr uint64_t FIRST = 3000, LAST = 5000;
    const auto run = [&](std::shared_ptr<const Bytes> from) {
        std::map<uint64_t, Bytes> saves;
        auto options = o;
        options.resume = from;
        options.save_at = [](uint64_t cycle) { return cycle == FIRST || cycle == LAST; };
        options.on_save = [&](uint64_t cycle, Bytes bytes) {
            // The seconds run so far (before the end tag) are host time.
            std::fill(bytes.end() - 12, bytes.end() - 4, uint8_t(0));
            saves[cycle] = std::move(bytes);
            if (cycle == LAST) throw Enough{};
        };
        try { runtime::runAcceleratorGuest(elf, options); } catch (const Enough&) {}
        require(saves.contains(LAST), program + " ended before the last save");
        return saves;
    };
    const auto whole = run(nullptr);
    const auto resumed = run(std::make_shared<const Bytes>(whole.at(FIRST)));
    require(resumed.at(LAST) == whole.at(LAST), program + " on " + memory + ": the resumed run ends in another state");
    std::cout << program << " on " << memory << ": resumed exactly (" << whole.at(LAST).size() << " bytes)\n";
}
}

int main(int argc, char** argv) {
    try {
        const std::string what = argc > 1 ? argv[1] : "";
        if (what == "endpoints") for (const char* technology : {"ff", "sram", "dram", "rom", "nor-flash"}) endpoint(technology);
        else if (what == "machines") {
            for (const char* memory : {"ff", "sram", "dram"}) machine("matmul-n4", 4, memory);
            machine("matmul-cpu", 0, "sram");
        } else throw std::invalid_argument("Usage: MeasurementResumeTest endpoints|machines");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
