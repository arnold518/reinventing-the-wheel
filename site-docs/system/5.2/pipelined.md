# § 5.2.4. The Pipelined Bus

The bus of [5.2.2](bus.md) follows the port's rules strictly: one request,
then its answer, then the next request. On a zero-wait memory an
instruction fetch still takes three cycles, because each part on the way
adds a wait that is not memory time
([bus record](https://github.com/arnold518/reinventing-the-wheel/blob/alpha/docs/records/2026-11-10-bus-interconnect-speedup.md)):

1. the router registers the request, offering it to the target one edge
   later, and takes the next request only after the answer has gone;
2. the arbiter takes no answer in the cycle it accepts a request;
3. the core offers its next fetch only in the cycle after taking an answer.

The **pipelined bus** removes these three waits together. It is not a new
part: it is an option of three existing ones, which a machine description
turns on as a set.

| Part | Option | Change |
| --- | --- | --- |
| `BusRouter<W>` ([5.2.1](router.md)) | `pipelined=1` | Takes the next request at the edge the previous answer is taken (its register stays: the address decode still has a full cycle) |
| `TwoPortMemoryArbiter<W>` ([§ 3.5](../../memory/controllers.md)) | `pipelined=1` (also the memory subsystem's own fetch/data arbiter, [§ 5.3](../5.3.md)) | From idle, the accepted request's same-cycle answer passes straight through; the next request is accepted at the edge the current one completes |
| RV32IM core ([§ 5.1.3](../5.1/core.md)) | `overlapped_fetch=1` | The fetch requester starts the next fetch in the cycle it takes an answer, for the address the PC will hold after that edge |

A bus with `"pipelined": true` in its description builds every router with
`pipelined=1` ([5.2.2](bus.md)). The port's rules still hold: each port
carries one request at a time, and the next one is taken at the edge the
answer is taken instead of one edge later.

## Behavior

**Wrong-path fetches.** The core's next PC is a guess when the instruction
just fetched is a branch the predictor gets wrong. Such a fetch is
discarded as any stale fetch is: the requester compares the address it
fetched with the core's PC and drops a mismatching answer. So the overlap
changes only when fetches happen, never which instructions run;
`PipelinedBusTest` checks that the instruction count and the results stay
the same.

**Memory.** The memory controller of chapter 3 already accepts a new
request at the edge its current one completes, and keeps a finished answer
in its response buffer; it needs no change.

**What stays.** A router still holds one request at a time, so a memory
with wait states (SRAM's one cycle) is not fully hidden: the answer must
come back before the router takes the next request. A two-deep router is
left for later.

**Timing.** The clock certificates of the machines on this bus are in
[§ 5.7](../5.7.md). Two designs of the core's overlapped fetch keep the
chapter-5 clock there. Where two pipelined arbiters, or two pipelined
routers, meet with no register between them, the timing analysis cannot
rule out a combinational cycle that never closes in a real run, so the
machine is not certified: FF memory (its zero-wait endpoint behind the
memory subsystem's pipelined arbiter) and the two-bus machine
([§ 5.7](../5.7.md)).

**A shared port's arbiter stays plain.** Where two masters share a target
port, the bus adds its own arbiter in front of the memory subsystem's.
That one is always the plain arbiter, even on the pipelined bus; otherwise
two pipelined arbiters would meet. Only the accelerator machine has such a
port (the core's data port and the matrix unit's DMA,
[§ 6](../../accelerator/index.md)). Measured on its `demo-n4` program: with
the plain arbiter, 42,128 cycles and certified at 4,254 ps; with a
registered bridge between the two arbiters instead, 46,352; with both
pipelined, 42,111 and not certified.

## Default

Since 2026-11-13 the machines use the pipelined bus: the descriptions in
`systems/` (the games machines of [§ 5.6](../5.6.md) and the two
accelerator machines of [§ 6](../../accelerator/index.md)) set the bus's
`"pipelined": true`, the memory subsystem's `pipelined=1` and the core's
`overlapped_fetch=1`, together with the array multiplier
([§ 5.1.1.7](../5.1/arithmetic.md#5117-arraymuldivunitw)). The parts
themselves keep the one-request protocol as their default, so the memory
arrangements of chapter 3 and § 4.7, built from the parts without a machine
description, are unchanged.

The machine option `bus=single` (with `multiplier=iterative`) gives back
the one-request bus ([§ 5.5](../5.5.md)); the published long games were
recorded on it and keep it when they are replayed.
`circuitsim measure accelerator --single-bus` and the runner's
`pipelined_bus=false` do the same for the accelerator machines.

## Examples

The pipelined bus has no scenario of its own: its effect is on cycle
counts, which a timeline of a few transfers does not show. It is measured
on whole programs: `PipelinedBusTest` runs the accelerator machine's two
demonstration programs (`demo-cpu`, `demo-n4`) on the plain and the
pipelined bus, and [§ 6.6](../../accelerator/6.6.md#the-bus-and-the-multiplier)
reports a matrix-multiply program on both: with the array multiplier, the
pipelined bus halves the CPU's cycles (the same 729,492 instructions in
3.23 million cycles instead of 6.56 million).

## Source and tests

Pipelined options in the [router](https://github.com/arnold518/reinventing-the-wheel/blob/alpha/src/modules/device/DeviceBus.cpp),
the [two-port arbiter](https://github.com/arnold518/reinventing-the-wheel/blob/alpha/src/modules/memory/TwoPortMemoryArbiter.cpp),
the [memory subsystem](https://github.com/arnold518/reinventing-the-wheel/blob/alpha/src/system/MemorySubsystem.cpp)
and the [core's fetch requester](https://github.com/arnold518/reinventing-the-wheel/blob/alpha/src/modules/rv32i/RV32IMemoryRequest.cpp);
[tests](https://github.com/arnold518/reinventing-the-wheel/blob/alpha/src/cases/AcceleratorMachineTests.cpp)
(in the file of the accelerator machine, where the option was first built).

| Test | Coverage |
| --- | --- |
| `PipelinedBusTest` | The memory subsystem with FF, SRAM and DRAM, fetch port alone and both ports: random reads and writes checked against a host memory, plain and pipelined arbiter; cycles compared. Then 6,000 accesses per memory with requesters that refuse answers in a random third of the cycles (a core stalled on its other port). Whole programs (`demo-cpu`, `demo-n4`) on the plain and the pipelined bus: same results and instruction counts, fewer cycles |
| `ComputerSystemTimingTest`, `AcceleratorMachineTimingTest` | Clock certificates on both buses ([§ 5.7](../5.7.md)), and the configurations expected to stay uncertified |

`PipelinedBusTest` checks the memory subsystem and whole programs; the
router's `pipelined=1` is exercised only inside those programs, not by a
random-traffic comparison of its own as `BusInterconnectTest` does for the
plain router.
