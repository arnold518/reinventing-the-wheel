# § 3.3.6. Scalable Native Devices

Each FF, SRAM, DRAM, ROM and NOR-flash native device has a structural form and a scalable behavioral form under the **same device contract**. Both have the technology's native pins and behavior. A standalone device has no request queue or response register.

| Component | Description | Structural | Behavioral |
| --- | --- | :---: | :---: |
| `FFMemory<W>`, `SRAM<W>`, `DRAM<W>`, `ROM<W>`, `NORFlash<W>` | Native device; structural form for small geometries, behavioral form for scalable capacity | Yes | Yes |

The technology pages document the structural cells and complete native interfaces. A [memory controller](../controllers.md) can drive either form of the same device contract.

## Configuration

W fixes the data-pin width: 8, 16, or 32 bits. N=`depth_words` is selected at construction. Capacity is N×W/8 bytes and must fit the 32-bit byte-address range. K=`words_per_row` describes physical row organization, not host paging. FF does not use K; the other devices accept K=1/2/4/8/16 dividing N.

| Parameter | Default | Meaning |
| --- | ---: | --- |
| `depth_words` | 4 in C++; 4096 in the Python factory | Number of addressed words |
| `paged` | 1 | Allocate host pages only when contents differ from the initial fill |
| `max_resident_bytes` | 67,108,864 | Content allocation budget; DRAM also checks row metadata |
| `record_history` | 1 | Record memory-content history |
| `max_history_bytes` | 16,777,216 | Fail-fast history budget; no silent eviction |

Geometry parameters follow the selected device; its timing comes from the active profile. Refresh is a controller's job: a DRAM device **does not refresh itself**.

Host pages cover 4096 simulated bytes and store value/known masks. Untouched capacity does not allocate content pages. DRAM keeps metadata only for visited rows, and ROM parses only the supplied image prefix. Budgets are not a process-RSS cap: event history, objects, temporary buffers, and allocator overhead also consume memory. Disable memory and simulator histories separately for long performance runs.

Python creates a 1 MiB direct FF device as follows:

```python
memory = circuit_backend.create_memory_device(
    "MEMORY", "ff", data_width=32, depth_words=262144,
    parameters={"paged": "1", "record_history": "0"},
)
```

The C++ helper is `createBehavioralMemoryDevice("MEMORY", 32, Technology::FF, config)`. The catalog ID is `memory.<technology>.device.<width>` at both fidelities. For a transaction interface, request `memory.<technology>.scalable-endpoint.<width>`; its structural form contains a controller and requires the native device's behavioral fidelity.

## 3.3.6.1. `FFMemory<W>` and other behavioral native devices

The selected technology fixes the native pin schema. Changing capacity does not change the pins; changing technology may.

### IO pins

The following table is the FF-model interface used by the embedded example and strict single-cycle core.

| Pin | Direction | Width | Description |
| --- | --- | ---: | --- |
| `WORD_ADDR` | Input | 32 | Word index, not byte address |
| `WRITE_DATA` | Input | W | Positioned store bits |
| `WRITE_MASK` | Input | W/8 | Enabled byte lanes |
| `WE`, `READ_EN` | Input | 1 | Rising-edge write enable; asynchronous read enable |
| `CLK`, `RST` | Input | 1 | Write clock; active-high storage reset |
| `READ_DATA` | Output | W | Selected word, or zero when disabled/out of range |
| `FAULT` | Output | 1 | Invalid active access; X for unknown required controls |

Other models expose the complete interfaces in [SRAM](sram.md), [DRAM](dram.md), [ROM](rom.md), and [NOR flash](nor-flash.md), including DRAM `ROW_OPEN` and flash `WRITE_ENABLED`. They do not expose REQ/RSP pins. A universal requester connects to a matching technology controller, not directly to these native pins.

### Behavior

| Model | Access and storage rules | Direct single-cycle CPU suitability |
| --- | --- | --- |
| FF | Asynchronous read; masked write on LOW→HIGH CLK; native reset clears all words | Yes, with sufficient combinational settling time |
| SRAM | Asynchronous CE/WE/OE (a change restarts the access, `READY` reports completion), or a clocked macro | Needs wait cycles from a controller; the clocked macro fits a clocked system directly |
| DRAM | ACT, column READ/WRITE, PRECHARGE, REFRESH; destructive sampling, restore, retention | Requires command sequencing; not an instantaneous RAM |
| ROM | Asynchronous read with `READY`; construction image with zero-filled tail; no runtime write | Needs wait cycles from a controller when the read is longer than a cycle |
| NOR flash | WREN, timed PROGRAM/ERASE, READ; programming clears bits and erase restores ones | Requires command sequencing for modifications |

The strict single-cycle system currently uses the FF model for both instruction and data storage. It ties native memory RST low so resetting the CPU preserves its images. PC, registers, and data-memory writes use the same edge. Capacity affects host storage, not a mandatory number of CPU cycles.

Image provisioning through `initializeMemoryBytes` is allowed only before the first evaluation. It is distinct from runtime pins and from reset; reset never reopens provisioning. ROM/flash provisioning describes an initial image, not an instruction that changes read-only/flash programming rules. Native-device references remain authoritative for all technology-specific behavior.

#### C++ example

This four-state FF reference spells out the direct-access behavior, with its own small four-state types. Native SRAM/DRAM/ROM/flash use the complete behavioral examples in their respective sections; choosing behavioral fidelity adds no protocol state.

```cpp
#include <cstddef>
#include <cstdint>
#include <vector>

namespace memory_native_example {
enum Bit : char { L, H, X, Z };  // four-state values
using Bits = std::vector<Bit>;   // least significant bit first

bool binary(Bit b) { return b == L || b == H; }
bool known(const Bits& v) {
    for (Bit b : v)
        if (!binary(b))
            return false;
    return true;
}
std::uint64_t number(const Bits& v) {
    std::uint64_t n = 0;
    for (std::size_t i = v.size(); i-- > 0;)
        n = (n << 1) | (v[i] == H ? 1 : 0);
    return n;
}
Bits bits(std::size_t width, std::uint64_t value) {
    Bits word(width);
    for (std::size_t i = 0; i < width; ++i)
        word[i] = (value >> i) & 1 ? H : L;
    return word;
}

template <std::size_t W>
class FF {
    std::vector<Bits> words;  // unknown at power-up
    Bit previous = X;

public:
    struct Inputs {
        Bits WORD_ADDR = bits(32, 0), WRITE_DATA = Bits(W, L), WRITE_MASK = Bits(W / 8, L);
        Bit CLK = L, RST = L, WE = L, READ_EN = L;
    };
    struct Outputs {
        Bits READ_DATA;
        Bit FAULT;
    };
    explicit FF(std::size_t count) : words(count, Bits(W, X)) {}

    // Called whenever an input changes; `time` is not needed by this model.
    Outputs evaluate(std::size_t /*time*/, const Inputs& i) {
        const bool address_known = known(i.WORD_ADDR);
        const bool mask_known = known(i.WRITE_MASK);
        const std::uint64_t word = number(i.WORD_ADDR);
        const bool selected = address_known && word < words.size();
        Bit fault = L;
        if (i.WE != L || i.READ_EN != L) {
            if (!binary(i.WE) || !binary(i.READ_EN) || !address_known || (i.WE == H && !mask_known))
                fault = X;
            else if (!selected)
                fault = H;
        }
        if (i.RST == H || !binary(i.RST)) {  // reset clears; an unknown reset makes all unknown
            for (Bits& w : words)
                w.assign(W, i.RST == H ? L : X);
        } else if (previous == L && i.CLK == H && i.WE == H && selected && mask_known && fault == L) {
            for (std::size_t byte = 0; byte < W / 8; ++byte)
                if (i.WRITE_MASK[byte] == H)
                    for (std::size_t b = byte * 8; b < byte * 8 + 8; ++b)
                        words[word][b] = i.WRITE_DATA[b] == Z ? X : i.WRITE_DATA[b];  // stored Z is X
        }
        previous = i.CLK;
        Bits result(W, L);
        if (!binary(i.READ_EN) || (i.READ_EN == H && !address_known))
            result.assign(W, X);
        else if (i.READ_EN == H && selected)
            result = words[word];
        return {result, fault};
    }
};
} // namespace memory_native_example
```

#### Unknown inputs

Stored Z becomes X. The FF model reads without any clock edge and writes only on a known LOW→HIGH transition. Unknown reset makes FF contents unknown; unknown required access controls produce FAULT=X. Reads still take time to settle, so “single-cycle” does not mean zero delay. The SRAM, DRAM and flash timing stays in force at any capacity; a large capacity does not remove it or turn it into CPU wait cycles.

### Implementation

#### Structural implementation

None at scalable capacity: a device this large is not built from gates. Its gate-level form is the expanded device of each technology's page, up to 4,096 cells.

#### Behavioral implementation

The native device contract selects its tested behavioral implementation at scalable capacity. Each technology keeps its own rules (the FF array, the SRAM access, the DRAM and NOR command controls edge for edge, the ROM read); they share host allocation and provisioning, not one universal cell algorithm.

For a visible transaction wrapper, request `memory.<technology>.scalable-endpoint.<width>`: its structural controller drives the native device at behavioral fidelity. The endpoint's fused behavioral alternative is `BehavioralMemoryEndpoint`, documented in [3.5](../controllers.md).

**Timing.** A device too large to build from gates cannot have delays proven on its own
gates. Every device is therefore also proven at 64 and 128 words, and a larger
device gets a table in which each delay keeps growing per doubling as it did
between those two sizes; its evidence line says it is an estimate. The
read path of two technologies at the proven sizes:

<!-- timing-rows
FF, scenario size | memory.ff.device.8.behavioral | WORD_ADDR → READ_DATA
FF, 64 words | memory.ff.device.8.behavioral@depth=64 | WORD_ADDR → READ_DATA
FF, 128 words | memory.ff.device.8.behavioral@depth=128 | WORD_ADDR → READ_DATA
SRAM, 64 words | memory.sram.device.8.behavioral@depth=64 | WORD_ADDR → READ_DATA
SRAM, 128 words | memory.sram.device.8.behavioral@depth=128 | WORD_ADDR → READ_DATA
-->

### Examples

The FF scenario starts with behavioral fidelity and can switch to the structural form through the profile control. It covers all four words, asynchronous reads, edge-triggered writes, byte masks, invalid addresses, and storage reset. It does not need a request-accept or response-consume edge.

<!-- simulator-examples: native-memory-device NativeMemoryDeviceTest -->

#### Embedded simulation

<div class="simulator-embed"><iframe src="../../../simulator/?scenario=native-memory-device" title="Native FF memory device" loading="lazy" allowfullscreen></iframe></div>

<a href="../../../simulator/?scenario=native-memory-device" class="md-button">Open native FF device</a>

### Source and tests

`NativeMemoryDeviceTest` supplies every displayed row. `MemoryEndpointIntegrationTest.py` compiles the exact FF example and checks its outputs against those rows. `NativeMemoryDeviceContractTest` compares behavioral and structural native devices, checks visible controllers with scalable storage for all five technologies, and exercises 256 MiB logical capacities under small resident budgets. Existing endpoint tests retain handshake/backpressure/reset coverage.

Sources: `NativeMemoryDevice.hpp/.cpp`, `MemoryDeviceStorage.hpp`, the native device implementations, and `src/cases/MemoryEndpointTests.cpp`.
