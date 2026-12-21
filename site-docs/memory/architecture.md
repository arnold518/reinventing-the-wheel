# § 3.1. Memory Architecture

This chapter builds memories the way the rest of the project builds logic:
from cells, through rows and banks, to complete devices, and then puts a
common transaction port in front of them. Five technologies share that
structure: flip-flop storage, SRAM, DRAM, ROM and NOR flash. Caches, which
sit above the transaction port, have their [own section](caches.md).

| Section | What it covers |
| --- | --- |
| 3.1 Memory Architecture (this page) | Layers, addressing, devices and endpoints, the two forms, time and unknown values |
| [3.2 Shared Building Blocks](building-blocks.md) | Decoders, column multiplexers, write distribution, read columns, output buffers, and the timing parts the devices and controllers are built from |
| [3.3 Memory Technologies](technologies/index.md) | The five technologies, each from cell to device, and the scalable native devices |
| [3.4 Transaction Protocol](transactions.md) | The request/response port every memory and cache uses |
| [3.5 Controllers and Endpoints](controllers.md) | The controller that turns transactions into native device operations, and the endpoint that pairs it with a device |
| [3.6 Memory Timing](timing.md) | How access times are built, and measured latencies in every timing profile |
| [3.7 Caches](caches.md) | Caches above the transaction port |
| [3.8 Cache Experiments](cache-experiments.md) | What caches do for access patterns over DRAM |

## Storage layers

<!-- diagram: memory-storage -->

| Layer | What it does | What it does not do |
| --- | --- | --- |
| Cell | Holds one bit and makes the technology's own state changes | Address decoding |
| Word or row | Groups cells under shared controls | A complete addressed interface |
| Bank | Organizes words or rows and their column circuits | Request or response buffering |
| Native device | Adds addressing, access control and the technology's public pins | A technology-independent protocol |
| Endpoint | Puts a controller in front of the device: the common transaction port | Caching or arbitration between requesters |

These are common **roles**, not a common cell interface. A flip-flop cell is
written on a clock edge; an SRAM cell through a pair of complementary
bitlines; a DRAM cell is read destructively and must be restored; a ROM cell
cannot be written at all; a NOR-flash cell is programmed from 1 to 0 and
erased back to 1 a block at a time.

## Width, capacity and geometry

| Parameter | Meaning | Supported values |
| --- | --- | --- |
| W | Bits per addressed word | 8, 16, 32 |
| `depth_words` (N) | Number of addressable words | Positive; the capacity must fit a 32-bit byte address |
| `words_per_row` (K) | Words sharing one wordline | A power of two dividing N: up to 16 in gate-level devices, up to 1,024 in compact ones (SRAM: 64); flip-flop storage has no rows |

W selects a C++ template specialization; N and K are construction
parameters. A memory has $N/K$ rows of $W \cdot K$ bit columns, $N W / 8$
bytes in all. Word address A lies in row $\lfloor A/K \rfloor$ at slot
$A \bmod K$, and its bit b is column $\mathrm{slot} \cdot W + b$. For
example, W = 8, N = 4, K = 2 is two rows of 16 cells, four bytes in all.

Native devices take **word addresses**, except that a DRAM command carries a
row or a column slot. The transaction port, the caches and the memory
inspector use **byte addresses**; the controller turns byte address B of an
aligned W-bit access into word $B / (W/8)$.

A gate-level device or bank is limited to **4,096 cells**. Larger memories
use the compact form of the same device, which is limited only by the 32-bit
byte address and the host's memory ([3.3.6](technologies/scalable.md)).

## Devices, controllers and endpoints

<!-- diagram: memory-endpoints -->

A **native device** has the pins its technology really has: chip and output
enables for SRAM and ROM, a command bus and a clock for DRAM and NOR flash, a
clock and write enable for flip-flop storage. A requester that speaks that
interface connects there directly.

A **controller** turns the common [transaction protocol](transactions.md)
into that native interface: it checks each request, sequences the device's
signals over the clock cycles the access needs, and holds the response until
the requester takes it. Its size depends on the port width, not on the
memory's depth. A **memory endpoint** is a controller and one device of the
same technology and geometry. The RV32I cores and the caches talk to
endpoints only, so a core can use any technology without changing.

The two device boxes in the figure are **alternatives**, not two memories:
the gate-level device or its compact form, with the same native pins. For
large memories and long programs, the whole endpoint also has one fused
compact form ([3.5](controllers.md)).

## Two forms of every device

Every memory part has a **structural** form, built from smaller parts, and
most have a **behavioral** (compact) form with the same pins that computes
the same results directly; [3.3](technologies/index.md) lists which exist.

Some electrical behavior cannot be built from logic gates: the charge on a
DRAM cell, a bitline being pulled down, a sense amplifier deciding. Each of
these is a small named **primitive** whose behavior and delay are stated on
its page, and "structural" means composition down to those primitives, not a
transistor-level simulation. Everything around them, the address decoders,
the timing chains that sequence an access, the controllers, is built from
gates.

The compact form must match the structural form at every recorded checkpoint
of its scenario, and it runs on the delays proven on the gates. Internal
events and glitches need not be identical.

## Time in memories

An access takes gate delays for its logic (decoders, multiplexers, the
controller) and delay lines for its electrical steps (bitline discharge,
sensing, DRAM restore, flash programming). The delay lines' lengths come from
the [timing profile](../basic/1.2.md) and grow with the number of rows.

The asynchronous devices (SRAM, ROM) **time themselves**: a chain of gates and
delay lines inside the device starts when the address or controls change and
raises `READY` when the data is valid. The clocked devices (flip-flop storage,
the on-chip SRAM macro, DRAM, NOR flash) take commands on clock edges, and
the controller counts the cycles an access needs at its clock.
[3.6 Memory Timing](timing.md) explains how an access time is built, where
the profiles' numbers come from, and the measured latency of every
technology.

## Unknown values

A stored Z becomes X. An unknown address or control makes the outputs
unknown, and an unknown value written to a cell is stored as X. A DRAM row
that has not been refreshed within its retention time reads as X; ROM and
flash keep their contents for the whole simulation. Wear, power and analog
bitline contention are not modelled.

## In the simulator

Gate-level banks are drawn with rows top to bottom and cells left to right
in column order. These are logical drawings, not chip floorplans. Compact
devices show a window of memory words and the words recently touched instead
of thousands of cells. The [simulator](../visualizer.md)'s memory inspector
shows a memory's contents without performing an access.
