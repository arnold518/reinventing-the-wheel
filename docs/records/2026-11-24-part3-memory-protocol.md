# Part III: the GPU memory protocol (numbered requests)

Started: 2026-11-24. Status: closed (2026-11-24). Code state: `alpha` after stage 9
([stage 9 record](2026-11-24-part3-stage9-many-warps.md)).

## Summary

Decision D7 of the [roadmap](2026-11-09-gpu-and-ai-accelerator-roadmap.md)
(2026-11-18): a stage of its own between stages 9 and 10, "numbered
requests, several in flight, and a clock certificate where two pipelined
arbiters meet" (the evaluation's item P5). The project's memory protocol
carries one request per port, answered before the next; the GPU needs
many loads of many warps in flight, answered in any order. This stage
defines the tagged protocol, puts it on the sub-partition's load/store
unit, and states the register rule that lets two pipelined units meet
without a combinational path between them.

## 2026-11-24 — Plan

### The protocol

Two channels, each a valid/ready handshake that transfers on the rising
edge where both are high.

| Channel | Signals (requester → memory unless marked) |
| --- | --- |
| Request | `REQ_VALID`, `REQ_TAG[4]`, `REQ_WRITE`, `REQ_ADDR[32]`, `REQ_DATA[32]`, `REQ_SIZE[3]`, `REQ_SPACE[2]`, `REQ_THREAD[10]`; `REQ_READY` (memory → requester) |
| Response | `RSP_VALID`, `RSP_TAG[4]`, `RSP_DATA[32]` (memory → requester); `RSP_READY` |

- **Numbered:** every request carries a tag the requester chose from its
  free tags; the response carries it back. Up to 16 requests per
  requester in flight; responses in any order.
- **Stores are answered too** (a response with no data), so the requester
  knows when a store is done: the dependency barrier of a memory
  instruction is released when every one of its requests is answered.
- **Order:** the memory keeps the order of two requests to the same
  address (one address always goes to the same in-order bank or slice;
  the test memory is in order). Requests to different addresses may
  overtake each other.

### The register rule (the clock certificate)

Every output of a unit on a protocol channel comes from the unit's
registers alone: no combinational path from a protocol input to a
protocol output (Moore outputs). Then no path crosses from one unit
through another, however many pipelined units meet, and the clock period
is the longest path inside any one unit. The tests check the rule
structurally: from each protocol output, back through combinational parts,
no protocol input of the same unit is reached.

### The load/store unit with tags

- A table of outstanding requests (tag → warp, thread, destination
  register, size, sign extension, instruction slot).
- Instruction slots: the unit takes a new memory instruction as soon as
  the previous one has *sent* all its requests; each slot counts its
  requests not yet answered and releases its warp's write barrier when the
  count reaches zero.
- Responses with data wait in a register until their bank's write port is
  free; `RSP_READY` is low while it is full.
- `LDC` still reads constant bank 0 inside the unit.

### Measurement

Stage 9's latency table again, with 1, 4 and 16 tags: memory latency
hidden behind memory.

## 2026-11-24 — Built

**Code.** The sub-partition's data port is the tagged protocol
(`GpuSubPartition.cpp`): a registered request register (`RQ_VALID`, `RQ`)
loaded with the served thread's request and the lowest free tag
(`LSU_SEND`); a tag table (`TAG_VALID_k`, `TAG_INFO_k`: warp, thread,
destination register, load size, slot); two response registers
(`LSU_RESPONSE`; `RSP_READY` is the inverse of the second one's valid
bit); `TAG_LOOKUP` and `LOAD` (sign or zero extension, the stage-8 step)
for the first waiting answer; `LSU_WRITE` (an answer, else a waiting
`LDC` value); two instruction slots (`LSU_SLOTS`) that count each
instruction's unanswered requests and release its write barrier at zero.
The sender takes a new memory instruction as soon as the previous one has
sent its requests. Contract IDs gain the number of tags:
`gpu.sub-partition.n4.w4.l2.r16.t4`, `gpu.sub-partition.n8.w8.l4.r32.t16`,
and `.t1`, `.t4` of the large one for the measurement; stage 9's IDs are
gone (no layout or profile held them).

Decided while building (mine):

- **Two instruction slots.** Enough for one instruction's requests to
  drain while the next one sends; a third instruction waits.
- **The rule's test is stricter than the gates need.** The walk treats a
  step as depending on all its inputs, so `RSP_READY` is one inverter of a
  register outside any step.
- **The test memory takes effect when it takes a request** and answers
  later in any order. Same-address order then holds by construction, as
  for an in-order bank.

**Tests.** `GpuSubPartitionTest`: the register rule (the walk first finds
the stage-8 core's `RETIRE` depending on `VALID_THREADS`, then no input
behind any data-port output of the small unit at Block: 6 parts walked);
the seven kernels and `barrier_neighbour` against a test memory that
refuses a quarter of requests at random and answers after 0–3 cycles,
out of order, and checks that no tag is reused in flight. All pass
(2,434 s). Small unit (4 tags), cycles: `saxpy` 1,233 (stage 9: 1,396),
`collatz_steps` 32,759, `if_else` 1,182, `normalize4` 1,819, `dense` 858,
`conv3x3_relu` 3,937 (4,229), `stencil5` 1,725, `barrier_neighbour` 810
(857); the same at Block. Large unit (16 tags): 687 (877), 19,965,
571, 1,768, 605, 3,159 (3,752), 1,231, 1,734 (2,090). (Stage 9's memory
answered after 0–2 waits; this one also refuses requests, so the numbers
are close but not the same experiment.)

## 2026-11-24 — The latency table (measured after the stage's commit)

`GpuLatencyHidingTest` on `gpu.sub-partition.n8.w8.l4.r32` with compact
children: `saxpy` over 64 threads (192 requests), the same work in blocks
of 1, 2, 4 or 8 warps, memory answering each request a fixed number of
cycles after taking it (cycles):

| Tags | Latency | 1 warp per block | 2 | 4 | 8 |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 20 | 5,544 | 5,332 | 5,286 | 5,263 |
| 4 | 20 | 2,136 | 1,900 | 1,842 | 1,813 |
| 16 | 20 | 1,528 | 1,164 | 1,114 | 1,098 |
| 4 | 100 | 5,976 | 5,740 | 5,682 | 5,653 |
| 16 | 100 | 2,808 | 2,124 | 2,074 | 2,058 |
| 16 | 1 | 1,224 | 1,016 | 988 | 978 |

(Stage 9, one request at a time: 4,963 to 5,112 at latency 20 and
20,323 to 20,472 at 100.) With T tags about T requests overlap: at
latency 100, 16 tags take 2,058 cycles instead of 20,323, ten times
fewer, and at 16 tags the memory's latency costs about 1,100 cycles over
the 978 of a nearly immediate memory. Warps now matter too: one warp per
block cannot keep 16 requests going (2,808), two or more can (2,124 to
2,058).

The rows for `conv3x3_relu` with one tag were stopped after an hour of
the run (they repeat stage 9's single request and take about 112,000
cycles); that row was removed from the test. The rows for
`conv3x3_relu` and `collatz_steps` with 16 tags were not run here.

## 2026-11-24 — Closed

The stage's subject is built and measured. The sub-partition's changed
steps got their stored tables with stage 10's rewrite. Not run: the
latency rows of `conv3x3_relu` and `collatz_steps` with 16 tags, the
gate-level sub-partition, the full suite. Follow-up: the
[stage 10 record](2026-11-24-part3-stage10-sm-memory.md).
