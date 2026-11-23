# Part III: the GPU memory protocol (numbered requests)

Started: 2026-11-24. Status: open. Code state: `alpha` after stage 9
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
