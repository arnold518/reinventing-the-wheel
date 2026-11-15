#pragma once

#include "simulator/SimulationTime.hpp"

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

// The delays of the leaf parts: the parts that have no gate-level form of
// their own. Every other part takes its timing from its gates, either by
// being built from them or, in compact form, from the delay table proven on
// them (ProvenPartDelays) for the same profile.
//
// One profile is active for the whole process. Choose it before building a
// circuit: a part reads its delay when it is constructed. The environment
// variable CIRCUITSIM_TIMING_PROFILE selects the starting profile; the
// default is "unit", every gate one tick, the timing all earlier results use.
namespace circuit::timing {

enum class Leaf {
    Not, And, Nand, Or, Nor, Xor,
    // A bus splitter is wiring and has no delay in any profile ("unit" charged
    // it one tick until 2026-10-27).
    Splitter,
    // The symbolic memory primitives that stand for electrical behavior
    // (cell access, bitlines, sense amplifiers, read columns, output buffers,
    // DRAM and flash cells) and the memory control primitives that are still
    // written in C++.
    MemoryPrimitive,
};

struct TimingProfile {
    std::string name;
    std::string description;
    // Picoseconds per tick, or 0 for an abstract tick.
    SimulationTime tick_picoseconds = 0;
    SimulationTime not_gate = 1, and_gate = 1, nand_gate = 1, or_gate = 1, nor_gate = 1, xor_gate = 1;
    SimulationTime splitter = 1;
    SimulationTime memory_primitive = 1;
    // Measured, not chosen: the contracts of the two gate-level loops that
    // path analysis cannot bound, found by trying every case under this
    // profile's gate delays (DFlipFlopTimingTest, SRAMCellTimingTest check
    // them). Values in ticks.
    struct FlipFlop {
        SimulationTime setup = 6, hold = 1, clock_to_output_minimum = 3, clock_to_output_maximum = 4,
               minimum_high = 2, minimum_low = 6;
    } flip_flop;
    struct SRAMCell {
        SimulationTime earliest = 2, latest = 3, minimum_spacing = 2;
    } sram_cell;
    // Analog intervals of the memory devices, as delay lines and as the delays
    // of the electrical stand-in primitives that share them (ticks). A
    // replica path uses the same value as the path it copies.
    struct Memory {
        SimulationTime sram_settle = 32, sram_precharge = 32, sram_bitline_base = 64, sram_bitline_per_row = 0;
        SimulationTime rom_settle = 32, rom_column_base = 96, rom_column_per_row = 0;
        // Global wire of a multi-subarray on-chip SRAM, per subarray of grid
        // side it crosses (each way).
        SimulationTime sram_wire_per_side = 2;
        // DRAM command intervals: ACTIVATE (wordline, sense, restore),
        // READ (column), WRITE (drive on, drive off, recovery), PRECHARGE
        // (close, precharge, equalize). REFRESH is ACTIVATE then PRECHARGE.
        SimulationTime dram_wordline = 32, dram_sense_base = 32, dram_sense_per_row = 0, dram_restore = 32;
        SimulationTime dram_read = 32, dram_write_on = 32, dram_write_off = 32, dram_write_recovery = 32;
        SimulationTime dram_close = 32, dram_precharge = 32, dram_equalize = 32;
        // NOR flash: the read column's sensing time (base and per row) and the
        // two steps after a program/erase pulse.
        SimulationTime nor_read = 96, nor_read_per_row = 0, nor_pulse_end = 32, nor_recovery = 32;
        // DRAM cell retention defaults: the device's (ticks a row keeps its
        // charge unrefreshed) and the scalable endpoint's. The endpoint's is a
        // real DRAM's 64 ms refresh period in every profile: the unit
        // profile's endpoint has no refresh, and a shorter retention made
        // long programs read X (§ 6.6); the small gate-level device keeps a
        // short retention so its refresh can be seen.
        SimulationTime dram_device_retention = 100000, dram_endpoint_retention = 64'000'000'000ull;
        // REFRESH: the full restore after sensing (to tRAS) and the rest of
        // the part's tRFC (a real REFRESH covers several rows); 0 leaves the
        // step out.
        SimulationTime dram_refresh_restore = 0, dram_refresh_extra = 0;
        // The reference system's DRAM: refresh period per REFRESH command
        // (tREFI, ticks; 0 keeps the endpoint's own cycle count) and words
        // per row of a 32-bit channel. Experiments take their geometry and
        // refresh rate from these.
        SimulationTime dram_refresh_interval = 0;
        size_t dram_row_words = 2;
        // NOR flash program and erase pulses (EndpointConfig defaults).
        SimulationTime nor_program = 128, nor_erase = 256;
        SimulationTime norRead(size_t rows) const { return checkedTimeAdd(nor_read, checkedTimeMultiply(nor_read_per_row, rows)); }
        SimulationTime dramSense(size_t rows) const { return checkedTimeAdd(dram_sense_base, checkedTimeMultiply(dram_sense_per_row, rows)); }
        SimulationTime sramBitline(size_t rows) const { return checkedTimeAdd(sram_bitline_base, checkedTimeMultiply(sram_bitline_per_row, rows)); }
        SimulationTime romColumn(size_t rows) const { return checkedTimeAdd(rom_column_base, checkedTimeMultiply(rom_column_per_row, rows)); }
    } memory;
    // Where the numbers come from.
    std::string sources;

    SimulationTime delay(Leaf leaf) const;
};

const TimingProfile& activeTimingProfile();
// Throws std::invalid_argument for an unknown name.
void setActiveTimingProfile(std::string_view name);
const TimingProfile& timingProfile(std::string_view name);
std::vector<std::string> timingProfileNames();

inline SimulationTime leafDelay(Leaf leaf) { return activeTimingProfile().delay(leaf); }
inline bool unitTiming() { return activeTimingProfile().name == "unit"; }

} // namespace circuit::timing
