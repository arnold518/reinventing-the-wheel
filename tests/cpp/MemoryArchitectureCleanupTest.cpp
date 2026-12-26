#include "catalog/BuiltinComponentCatalog.hpp"
#include "components/selection/StandardProfiles.hpp"
#include "modules/memory/NativeMemoryDevice.hpp"
#include "modules/memory/MemoryStorage.hpp"
#include "rv32i/RV32IInstructionOracle.hpp"
#include "rv32i/RV32IProgram.hpp"
#include "cases/CaseRegistry.hpp"
#include "suite/Suite.hpp"
#include <algorithm>
#include <iostream>
#include <stdexcept>

namespace {
void check(bool ok, const std::string& message) { if (!ok) throw std::runtime_error(message); }
template<class F> void rejects(F f) {
    bool rejected = false;
    try { f(); } catch (const std::exception&) { rejected = true; }
    check(rejected, "Retired or invalid operation accepted");
}
}

int main() {
    useTestSuite();
    try {
        const auto& catalog = circuit::builtinComponentCatalog();
        for (const auto* id : {"rv32i.memory.64k-x32", "memory.word-array.4x32", "memory.word-array.32x32",
                "memory.bus-adapter.width32", "alu.width8", "rv32i.alu32", "rv32i.alu32-core",
                "arithmetic.adder.width8", "arithmetic.adder.width32", "mux.8to1.width8",
                "arithmetic.multiplier.32", "arithmetic.divider.32", "rv32im.mul-div.32", "device.register-port.32",
                "bus.address-router.32", "bus.instruction-guard.32", "video.indexed-pixel.32", "device.framebuffer.32"})
            rejects([&] { catalog.contract(id); });
        for (const auto* model : {"sram", "rom", "ideal-reference"})
            for (const auto* width : {"8", "16", "32"})
                rejects([&] { catalog.contract(std::string("memory.container.") + model + "." + width); });
        // The relay technology named "container" is retired under both spellings.
        for (const auto* id : {"memory.endpoint.container.8", "memory.container.endpoint.8",
                "memory.controller.container.8", "memory.container.controller.8"})
            rejects([&] { catalog.contract(id); });
        // Retired contract spellings are rejected rather than redirected.
        for (const auto& [retired, current] : std::initializer_list<std::pair<const char*, const char*>>{
                {"memory.write-enabled-bit", "memory.ff.cell"}, {"memory.ff-word.8", "memory.ff.word.8"},
                {"memory.register.32", "storage.register.32"}, {"memory.register.1", "storage.register.1"},
                {"memory.clocked-state-bit", "storage.state-bit"},
                {"memory.ff-storage-bank.16", "memory.ff.bank.16"}, {"memory.container.ff.32", "memory.ff.device.32"},
                {"memory.device.dram.8", "memory.dram.device.8"},
                {"memory.dram.scalable-device.8", "memory.dram.device.8"},
                {"memory.controller.nor-flash.16", "memory.nor-flash.controller.16"},
                {"memory.endpoint.sram.32", "memory.sram.endpoint.32"},
                {"memory.scalable.rom.8", "memory.rom.scalable-endpoint.8"},
                {"memory.matrix.row-decoder", "memory.shared.row-decoder"},
                {"memory.transaction-port.8", "memory.shared.transaction-port.8"},
                {"memory.response-buffer.32", "memory.shared.response-buffer.32"}}) {
            rejects([&]{catalog.contract(retired);});
            check(catalog.contract(current).id==current,"Current contract missing");
            check(catalog.implementationsFor(retired).empty(),"Retired contract has implementations");
        }
        for (size_t width : {8, 16, 32}) {
            const auto id = "memory.ff.device." + std::to_string(width);
            // These IDs remain valid for saved fidelity profiles.
            check(catalog.implementation(id + ".behavioral").contract_id == id, "Lost FF behavioral ID");
            check(catalog.implementation(id + ".structural-slice").contract_id == id, "Lost FF structural ID");
            for (const auto* technology : {"ff", "sram", "dram", "rom", "nor-flash"}) {
                const auto legacy = "memory." + std::string(technology) + ".scalable-device." + std::to_string(width);
                const auto native = "memory." + std::string(technology) + ".device." + std::to_string(width);
                rejects([&]{catalog.contract(legacy);});
                check(catalog.contract(native).id==native,"Native device contract missing");
            }
        }
        for (const auto& contract : catalog.contracts()) {
            check(contract.id.find(".scalable-device.") == std::string::npos,
                  "Scalable device remains a separate contract");
            for (const auto& implementation : catalog.implementationsFor(contract.id)) {
                check(implementation.concrete_type_name.find("MemoryContainer") == std::string::npos,
                      "Container remains a concrete implementation");
                for (const auto& test : implementation.evidence.contract_tests)
                    check(bool(circuit::cases::create(test)), "Catalog evidence points to a removed scenario");
            }
        }

        // Provision real current devices through the generic capability. The last
        // byte is legal; crossing the boundary is not. No legacy memory class.
        auto device = createBehavioralMemoryDevice("M",32,circuit::memory::Technology::FF,
            circuit::memory::EndpointConfig{.depth_words = 4});
        auto view = std::dynamic_pointer_cast<MemoryStateView>(device);
        view->clearMemoryImage();
        rv32i::RV32IProgram::fromBytes({0xaa, 0xbb}).loadInto(*view, 14);
        check(view->memoryStorage().readBytes(14, 2) == std::vector<uint8_t>({0xaa,0xbb}), "Image loading changed");
        rejects([&] { rv32i::RV32IProgram::fromBytes({1,2}).loadInto(*view, 15); });

        // Historical zero writes and unchanged-value writes must remain visible.
        MemoryStorage storage(4, 32, LogicValue::LOW);
        std::vector<LogicValue> zero(8, LogicValue::LOW), ones(8, LogicValue::HIGH);
        storage.writeLogic(10, 0, zero, true);
        storage.writeLogic(20, 0, zero, true);
        check(storage.getTouchedWordCountAtTime(9) == 0, "Write appeared before its timestamp");
        check(storage.getTouchedWordCountAtTime(10) == 1, "Zero write was lost");
        check(storage.getByteWritesInTimeRange(10,20).at(0) == 0, "Repeated zero write was lost");
        storage.writeLogic(30, 15, ones, true);
        storage.fill(40, LogicValue::LOW);
        check(storage.getTouchedWordCountAtTime(40) == 0, "Reset did not clear touched words");
        check(storage.getWordsAtTime(30,12,1)[0].second[31] == LogicValue::HIGH, "Reset erased earlier history");
        storage.setHistoryRecordingEnabled(false);
        rejects([&] { storage.getWordsAtTime(30,12,1); });

        // The answer-sheet adapter reads storage without mutating it; the owner
        // records the actual write at its simulated timestamp.
        MemoryStorage instructions(4,32,LogicValue::LOW), data(4,32,LogicValue::LOW);
        instructions.loadBytes(0, rv32i::RV32IProgram::fromWords({0x00102023u}).bytes()); // sw x1,0(x0)
        rv32i::RV32IState state;
        state.writeRegister(1,0x12345678u);
        auto trace = rv32i::RV32IInstructionOracle::stepWithoutDataMemoryWrite(state,instructions,data);
        check(trace.memory.kind == rv32i::RV32IMemoryAccessKind::Write && trace.memory.write_data == 0x12345678u,
              "Answer sheet lost write intent");
        check(data.readBytes(0,4) == std::vector<uint8_t>(4,0), "Oracle performed an unrecorded write");
        std::cout << "Memory architecture cleanup contracts passed\n";
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
