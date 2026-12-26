# § 5.1.1. Multiply and Divide Units

RV32IM adds eight instructions to RV32I: four multiplies (`MUL`, `MULH`,
`MULHSU`, `MULHU`) and four divides (`DIV`, `DIVU`, `REM`, `REMU`). Their
hardware is first built the way a person multiplies and divides on paper:
one bit per clock edge, with a small adder or subtractor doing each step. A
32-bit operation takes one launch edge and then 32 step edges.

The section then builds the faster multiplier a real processor uses: an
**array multiplier** that forms the whole product in one combinational pass
([5.1.1.6](#5116-arraymultiplierw)), and the M unit built with it, which
multiplies in 2 edges ([5.1.1.7](#5117-arraymuldivunitw)). Division stays
iterative in both units. The machines of [§ 5.3](../5.3.md) use the array
unit; the multiply-add cells of the AI accelerator
([§ 6.1](../../accelerator/6.1.md)) and the float units of chapter 7 are
built on the same multiplier tree.

| Component | Description | Structural | Behavioral |
| --- | --- | :---: | :---: |
| `MultiplyStep<W>` | One shift-and-add step: add the multiplicand when the current bit is 1 | Yes | Yes, explicit gate-list form |
| `DivideStep<W>` | One restoring-division step: subtract the divisor when it fits | Yes | Yes, explicit gate-list form |
| `Multiplier<W>` | W steps of `MultiplyStep<W>` with a launch/result handshake | Yes | No |
| `Divider<W>` | W steps of `DivideStep<W>` with the same handshake | Yes | No |
| `MulDivUnit<W>` | A multiplier and a divider behind one interface, selected by the instruction's funct3 | Yes | Yes (W = 32) |
| `ArrayMultiplier<W>` | W × W product in one pass: partial products, a Dadda tree, a prefix adder | Yes | Yes (compiled gate list) |
| `ArrayMulDivUnit<W>` | `MulDivUnit<W>` with the array multiplier: multiply in 2 edges, divide still iterative | Yes | Yes (compiled gate list) |

All seven support W = 4, 8, 16 and 32 (catalog `arithmetic.multiply-step.W`,
`arithmetic.divide-step.W`, `arithmetic.iterative.multiplier.W`,
`arithmetic.iterative.divider.W`, `arithmetic.iterative.mul-div.W`,
`arithmetic.array-multiplier.W`, `arithmetic.array-mul-div.W`). The core
uses W = 32; the 4-bit forms are small enough to inspect bit by bit.

The step components' compact forms come from the shared gate-list registry.
They are selected by an explicit choice, such as collapsing that component
in the explorer; general compact preferences keep their gates. This does
not add compact standalone `Multiplier<W>` or `Divider<W>` roots.

### A worked example

`7 × 5` with W = 4 (`A` = 0111, `B` = 0101). Each step looks at one bit of
`B`, from the lowest, and adds `A` into the high half when that bit is 1;
then the pair (high half, low half) shifts right one place.

| Step | Bit of B | High half before | Added | Sum (carry, 4 bits) | After shift: high · low |
| ---: | :---: | ---: | ---: | ---: | --- |
| 1 | 1 | 0000 | 0111 | 0 0111 | 0011 · 1... |
| 2 | 0 | 0011 | 0000 | 0 0011 | 0001 · 11.. |
| 3 | 1 | 0001 | 0111 | 0 1000 | 0100 · 011. |
| 4 | 0 | 0100 | 0000 | 0 0100 | 0010 · 0011 |

The result is high 0010, low 0011: 0010 0011 = 35. Division runs the same
way backwards: shift one dividend bit into the remainder, and subtract the
divisor when it fits, writing a quotient bit of 1.

## 5.1.1.1. `MultiplyStep<W>`

### IO pins

| Pin | Direction | Width | Meaning |
| --- | --- | ---: | --- |
| `A` | Input | W | Multiplicand |
| `BIT` | Input | 1 | Current multiplier bit |
| `HI` | Input | W | Running high half |
| `CARRY` | Output | 1 | Carry out of the addition |
| `SUM` | Output | W | `HI + (BIT ? A : 0)`, W bits |

### Behavior

`SUM` and `CARRY` are `HI + (BIT ? A : 0)` as a W+1-bit result. The part is
combinational. `BIT = 0` adds nothing.

#### C++ example

```cpp
#include <cstdint>

struct StepSum {
    uint32_t SUM;
    bool CARRY;
};

template <unsigned W>  // 4, 8, 16 or 32
StepSum multiply_step_ref(uint32_t hi, uint32_t a, bool bit) {
    constexpr uint64_t mask = (uint64_t{1} << W) - 1;
    const uint64_t sum = (hi & mask) + (bit ? (a & mask) : 0);  // W + 1 bits
    return {uint32_t(sum & mask), (sum >> W) != 0};
}
```

<!-- cpp-example-rows: multiply-step multiply_step_ref<4>(HI, A, BIT) -> SUM CARRY -->

This binary function describes the settled outputs; the wide temporary
keeps the carry even at W = 32. It is not a registered behavioral
implementation. In the circuit, a known `BIT = 0` masks even unknown bits
of `A`; uncertainty in `HI` can still reach the sum. With `BIT = X` or `Z`,
each AND lane follows the usual four-state rules rather than a branch.

### Implementation

#### Structural implementation

One `ANDGate<W>` masks `A` with `BIT` (the bit is spread to every lane by
wiring), and an adder adds the result to `HI`: full adders at W = 4, the
[`ParallelPrefixAdder<W>`](../../alu/2.1.md) of § 2 at 8, 16 and 32 bits.

#### Behavioral implementation

A [compiled gate list](../../basic/1.2.md#compact-parts) of the step's gates, on delays proven on them when
it is first built. It is chosen only explicitly, by collapsing the step in
the simulator; a compact parent unit has these gates inside its own list.

<!-- compact-facts: arithmetic.multiply-step.4 -->

### Examples

<!-- simulator-examples: multiply-step MultiplyStepScenarioTest -->

<div class="simulator-embed">
  <iframe src="../../../simulator/?scenario=multiply-step&amp;embed=1" title="MultiplyStep<4> simulation" loading="lazy" allowfullscreen></iframe>
</div>

<a href="../../../simulator/?scenario=multiply-step" class="md-button">Open the full visualizer</a>

## 5.1.1.2. `DivideStep<W>`

### IO pins

| Pin | Direction | Width | Meaning |
| --- | --- | ---: | --- |
| `BIT` | Input | 1 | Next dividend bit shifted in |
| `DIVISOR` | Input | W | Divisor |
| `REMAINDER` | Input | W | Partial remainder |
| `NEXT_REMAINDER` | Output | W | Remainder after this step |
| `QUOTIENT_BIT` | Output | 1 | 1 when the divisor was subtracted |

### Behavior

Shift `REMAINDER` left by one place, bring in `BIT`, and compare the W+1-bit
result with `DIVISOR`. When it is at least the divisor, subtract and set
`QUOTIENT_BIT`; otherwise keep it. `NEXT_REMAINDER` is the low W bits. Every
binary input is defined, including a zero divisor (the step always
subtracts).

#### C++ example

```cpp
struct StepDifference {
    uint32_t NEXT_REMAINDER;
    bool QUOTIENT_BIT;
};

template <unsigned W>
StepDifference divide_step_ref(uint32_t remainder, uint32_t divisor, bool bit) {
    constexpr uint64_t mask = (uint64_t{1} << W) - 1;
    const uint64_t shifted = (uint64_t(remainder & mask) << 1) | (bit ? 1 : 0);  // W + 1 bits
    const uint64_t d = divisor & mask;
    const bool subtract = shifted >= d;
    return {uint32_t((subtract ? shifted - d : shifted) & mask), subtract};
}
```

<!-- cpp-example-rows: divide-step divide_step_ref<4>(REMAINDER, DIVISOR, BIT) -> NEXT_REMAINDER QUOTIENT_BIT -->

This binary function describes the settled outputs. It is not a registered
behavioral implementation. The wide temporary matters: discarding the old
remainder's top bit before the comparison gives the wrong quotient bit.

### Implementation

#### Structural implementation

A subtractor computes the shifted remainder minus the divisor; the bit that
was shifted out of the remainder and the subtractor's carry together decide
whether the divisor fits, so no W+1-bit pin is needed. One `Mux<2,W>` chooses
the difference or the shifted remainder.

#### Behavioral implementation

A [compiled gate list](../../basic/1.2.md#compact-parts) of the step's gates, chosen as the multiply step's is.

<!-- compact-facts: arithmetic.divide-step.4 -->

### Examples

<!-- simulator-examples: divide-step DivideStepScenarioTest -->

<div class="simulator-embed">
  <iframe src="../../../simulator/?scenario=divide-step&amp;embed=1" title="DivideStep<4> simulation" loading="lazy" allowfullscreen></iframe>
</div>

<a href="../../../simulator/?scenario=divide-step" class="md-button">Open the full visualizer</a>

## 5.1.1.3. `Multiplier<W>`

### IO pins

| Pin | Direction | Width | Meaning |
| --- | --- | ---: | --- |
| `A` | Input | W | First operand |
| `B` | Input | W | Second operand |
| `CANCEL` | Input | 1 | Synchronously discard the operation, even while paused |
| `CLK` | Input | 1 | Rising edges launch and step the operation |
| `ENABLE` | Input | 1 | Low pauses iteration and completion |
| `RST` | Input | 1 | Active-high reset: discards any operation |
| `SIGNED_A` | Input | 1 | Treat A as signed for HI |
| `SIGNED_B` | Input | 1 | Treat B as signed for HI |
| `START` | Input | 1 | Launch request |
| `TAKE` | Input | 1 | Consume a completed result |
| `BUSY` | Output | 1 | An operation is iterating |
| `DONE` | Output | 1 | A result is held |
| `HI` | Output | W | High W bits of the product |
| `LO` | Output | W | Low W bits of the product |
| `READY` | Output | 1 | A launch would be accepted |

### Behavior

| Edge (with `ENABLE` = 1) | Effect |
| --- | --- |
| `START` and `READY` | Capture `A`, `B` and the signedness; `BUSY` rises |
| Each of the next W edges | One `MultiplyStep<W>`: add, then shift the product pair |
| After the last step | `DONE` rises; `HI`, `LO` hold the product |
| `TAKE` while `DONE` | Release the result; `READY` rises |

`LO` is the low half for every signedness. For `HI`, a signed operand that
is negative contributes a correction: the unsigned high half minus the other
operand. `ENABLE` = 0 pauses the steps and holds a finished result. `CANCEL`
discards the operation on the next edge even while paused; `RST` clears
everything at once. A `START` while not `READY` is ignored; changing `A` or
`B` after launch has no effect.

#### C++ example

The product, and the handshake every iterative unit of this page shares:

```cpp
template <unsigned W>
struct Product {
    uint32_t HI, LO;
};

// The operand as a number: two's complement when its flag says signed.
template <unsigned W>
int64_t operand_value(uint32_t v, bool is_signed) {
    constexpr uint64_t mask = (uint64_t{1} << W) - 1;
    const uint64_t bits = v & mask;
    return is_signed && ((bits >> (W - 1)) & 1) ? int64_t(bits) - int64_t(mask + 1) : int64_t(bits);
}

template <unsigned W>
Product<W> multiply_ref(uint32_t a, uint32_t b, bool signed_a, bool signed_b) {
    constexpr uint64_t mask = (uint64_t{1} << W) - 1;
    // 2W <= 64 bits: the low 2W bits of the 64-bit product are exact.
    const uint64_t p = uint64_t(operand_value<W>(a, signed_a)) * uint64_t(operand_value<W>(b, signed_b));
    return {uint32_t((p >> W) & mask), uint32_t(p & mask)};
}

// One launch edge, `steps` step edges, then a result held until TAKE.
template <typename Result>
struct HandshakeRef {
    bool BUSY = false, DONE = false;
    unsigned left = 0;
    Result result{};
    bool READY() const { return !BUSY && !DONE; }  // and RST, CANCEL low

    // One rising edge; `steps` and `launched` describe the operation START
    // would launch (its result from the operands present now).
    void edge(bool rst, bool enable, bool cancel, bool start, bool take,
              unsigned steps, Result launched) {
        if (rst || cancel) {  // CANCEL acts even while ENABLE is low
            BUSY = DONE = false;
            return;
        }
        if (!enable)
            return;
        if (BUSY) {
            if (--left == 0) {
                BUSY = false;
                DONE = true;
            }
        } else if (DONE) {
            DONE = !take;
        } else if (start) {
            BUSY = true;
            left = steps;
            result = launched;
        }
    }
};
// Multiplier<W>: HandshakeRef<Product<W>>, steps = W, launched = multiply_ref<W>(A, B, SIGNED_A, SIGNED_B).
```

This model describes the outputs after each edge (`RST` is in fact
asynchronous). It is not a registered behavioral implementation.

### Implementation

#### Structural implementation

| Group | Contents |
| --- | --- |
| `CONTROL` | Busy and done state, a $\log_2 W$-bit step counter, enables |
| `OPERANDS` | The captured operands and signedness |
| `DATAPATH` | High and low product registers, `MultiplyStep<W>`, next-value muxes |
| `RESULT` | The signed correction of the high half |

#### Behavioral implementation

No compact form of its own. Its `MultiplyStep<W>` can be collapsed to its
compiled gate list; inside the compact `MulDivUnit<32>` and the core, the
whole multiplier is part of that unit's list ([5.1.1.5](#5115-muldivunitw)).

### Examples

The recording covers unsigned, signed and mixed-sign products, high-word
boundaries, a pause, a held result, consumption, cancellation while paused
and reset during an operation.

<!-- simulator-examples: multiplier-w32 MultiplierWidth32ScenarioTest -->

<div class="simulator-embed">
  <iframe src="../../../simulator/?scenario=multiplier-w32&amp;embed=1" title="Multiplier<32> simulation" loading="lazy" allowfullscreen></iframe>
</div>

<a href="../../../simulator/?scenario=multiplier-w32" class="md-button">Open the full visualizer</a>

## 5.1.1.4. `Divider<W>`

### IO pins

| Pin | Direction | Width | Meaning |
| --- | --- | ---: | --- |
| `A` | Input | W | Dividend |
| `B` | Input | W | Divisor |
| `CANCEL` | Input | 1 | Synchronously discard the operation, even while paused |
| `CLK` | Input | 1 | Rising edges launch and step the operation |
| `ENABLE` | Input | 1 | Low pauses iteration and completion |
| `RST` | Input | 1 | Active-high reset: discards any operation |
| `SIGNED` | Input | 1 | Signed division |
| `START` | Input | 1 | Launch request |
| `TAKE` | Input | 1 | Consume a completed result |
| `BUSY` | Output | 1 | An operation is iterating |
| `DONE` | Output | 1 | A result is held |
| `QUOTIENT` | Output | W | Quotient |
| `READY` | Output | 1 | A launch would be accepted |
| `REMAINDER` | Output | W | Remainder |

### Behavior

The same handshake as the multiplier: one launch edge, W step edges, a held
result. `SIGNED` divides the magnitudes and then fixes the signs: the
quotient rounds toward zero and the remainder takes the dividend's sign.
Two cases follow the RISC-V M rules rather than trapping:

| Case | Quotient | Remainder |
| --- | --- | --- |
| Divide by zero | all ones ($2^W - 1$, or −1 signed) | the dividend |
| Signed overflow (most negative ÷ −1) | the most negative value | 0 |

#### C++ example

The quotient and remainder; the handshake is the multiplier's
`HandshakeRef` with W steps.

```cpp
template <unsigned W>
struct Division {
    uint32_t QUOTIENT, REMAINDER;
};

template <unsigned W>
Division<W> divide_ref(uint32_t a, uint32_t b, bool is_signed) {
    constexpr uint64_t mask = (uint64_t{1} << W) - 1;
    a &= mask;
    b &= mask;
    if (b == 0)
        return {uint32_t(mask), a};  // all ones, and the dividend
    if (!is_signed)
        return {a / b, a % b};
    const int64_t x = operand_value<W>(a, true), y = operand_value<W>(b, true);
    if (x == -(int64_t{1} << (W - 1)) && y == -1)
        return {a, 0};  // the one signed overflow: the most negative value
    // C++ division rounds toward zero; the remainder takes the dividend's sign.
    return {uint32_t(uint64_t(x / y) & mask), uint32_t(uint64_t(x % y) & mask)};
}
```

This binary function describes the result. It is not a registered
behavioral implementation.

### Implementation

#### Structural implementation

| Group | Contents |
| --- | --- |
| `CONTROL` | Busy and done state, step counter, enables |
| `OPERANDS` | Divisor magnitude, dividend magnitude, captured signs |
| `DATAPATH` | Quotient and remainder registers, `DivideStep<W>`, next-value muxes |
| `RESULT` | Sign correction and the divide-by-zero rule |

#### Behavioral implementation

No compact form of its own, for the same reasons as `Multiplier<W>`: its
`DivideStep<W>` can be collapsed, and the compact `MulDivUnit<32>` holds the
whole divider in its list.

### Examples

The recording covers nonzero remainders, each negative operand, division by
zero, signed overflow, pause, hold, consume, cancellation while paused and
reset during an operation.

<!-- simulator-examples: divider-w32 DividerWidth32ScenarioTest -->

<div class="simulator-embed">
  <iframe src="../../../simulator/?scenario=divider-w32&amp;embed=1" title="Divider<32> simulation" loading="lazy" allowfullscreen></iframe>
</div>

<a href="../../../simulator/?scenario=divider-w32" class="md-button">Open the full visualizer</a>

## 5.1.1.5. `MulDivUnit<W>`

### IO pins

| Pin | Direction | Width | Meaning |
| --- | --- | ---: | --- |
| `A` | Input | W | rs1 value |
| `B` | Input | W | rs2 value |
| `CANCEL` | Input | 1 | Synchronously discard the operation, even while paused |
| `CLK` | Input | 1 | Rising edges launch and step the operation |
| `ENABLE` | Input | 1 | Low pauses iteration and completion |
| `OP` | Input | 3 | Operation: instruction funct3 |
| `RST` | Input | 1 | Active-high reset: discards any operation |
| `START` | Input | 1 | Launch request |
| `TAKE` | Input | 1 | Consume a completed result |
| `BUSY` | Output | 1 | An operation is iterating |
| `DONE` | Output | 1 | A result is held |
| `READY` | Output | 1 | A launch would be accepted |
| `RESULT` | Output | W | Selected result |

### Behavior

`OP` is the instruction's funct3:

| OP | Instruction | RESULT |
| ---: | --- | --- |
| 0 | `MUL` | Low half of the product |
| 1 | `MULH` | High half, both signed |
| 2 | `MULHSU` | High half, A signed, B unsigned |
| 3 | `MULHU` | High half, both unsigned |
| 4 | `DIV` | Signed quotient |
| 5 | `DIVU` | Unsigned quotient |
| 6 | `REM` | Signed remainder |
| 7 | `REMU` | Unsigned remainder |

The launch captures `OP` with the operands; the handshake, latency and
cancellation are those of the units inside.

`READY` describes an idle slot, not permission to ignore `ENABLE`: a launch
needs `ENABLE && START && READY`. While disabled, `TAKE` does not release a
finished result. `CANCEL` has priority over normal busy/done updates even
when disabled, but does not promise that the old result bits become zero;
only a result with `DONE = 1` is valid. Consuming a result and launching the
next operation require separate edges because `READY` is low while `DONE`
is high. Reset clears the stored state after its propagation delay.

The numerical instruction results and latency tests use known binary
operands and controls after reset. Four-state signals still flow through
the gates; no numerical multiply/divide result is promised for unknown
operands or ambiguous clock edges.

#### C++ example

```cpp
template <unsigned W>
uint32_t muldiv_ref(unsigned op, uint32_t a, uint32_t b) {
    switch (op & 7) {
    case 0: return multiply_ref<W>(a, b, false, false).LO;  // MUL: any signedness
    case 1: return multiply_ref<W>(a, b, true, true).HI;    // MULH
    case 2: return multiply_ref<W>(a, b, true, false).HI;   // MULHSU
    case 3: return multiply_ref<W>(a, b, false, false).HI;  // MULHU
    case 4: return divide_ref<W>(a, b, true).QUOTIENT;      // DIV
    case 5: return divide_ref<W>(a, b, false).QUOTIENT;     // DIVU
    case 6: return divide_ref<W>(a, b, true).REMAINDER;     // REM
    default: return divide_ref<W>(a, b, false).REMAINDER;   // REMU
    }
}
// MulDivUnit<W>: HandshakeRef<uint32_t>, steps = W, launched = muldiv_ref<W>(OP, A, B).
```

This binary function describes `RESULT`. It is not a registered behavioral
implementation.

### Implementation

#### Structural implementation

A `Multiplier<W>` and a `Divider<W>` side by side, an operation register and
`RESULT_SELECTION`, the muxes that pick the product half or the quotient or
remainder. Exactly one engine takes each launch.

#### Behavioral implementation

At W = 32, a [compiled gate list](../../basic/1.2.md#compact-parts) of this unit's own gates, its
registers kept as stored bits, on a delay table proven on the same circuit.
It keeps the 33-edge latency and the handshake; it is not a host
multiplication.

<!-- compact-facts: arithmetic.iterative.mul-div.32 -->

**Timing.** Under a synchronous binary boundary, the structural unit
certifies a minimum clock period of 48 unit ticks, 2322 ps (embedded) and
1620 ps (desktop); `RV32IMTimingTest` derives each.

The selected paths below come directly from the stored default 32-bit table,
with reset inactive. Setup and clock-to-output values describe propagation
around an edge; the 33-edge algorithm latency is separate. The standalone
clock certificate also accounts for the falling-edge input constraints and
can exceed the table's internal register-to-register period.

<!-- timing-rows
Edge to result | arithmetic.iterative.mul-div.32.behavioral | CLK ↑ → RESULT
Launch setup | arithmetic.iterative.mul-div.32.behavioral | START before CLK ↑
Operand setup | arithmetic.iterative.mul-div.32.behavioral | A before CLK ↑
Cancel to ready | arithmetic.iterative.mul-div.32.behavioral | CANCEL → READY
-->

### Examples

The recording runs all eight operations, divide by zero, signed overflow,
and the pause, cancel and reset transitions.

<!-- simulator-examples: muldiv-w32 MulDivUnitWidth32ScenarioTest -->

<div class="simulator-embed">
  <iframe src="../../../simulator/?scenario=muldiv-w32&amp;embed=1" title="MulDivUnit<32> simulation" loading="lazy" allowfullscreen></iframe>
</div>

<a href="../../../simulator/?scenario=muldiv-w32" class="md-button">Open the full visualizer</a>

## 5.1.1.6. `ArrayMultiplier<W>`

### IO pins

| Pin | Direction | Width | Meaning |
| --- | --- | ---: | --- |
| `A`, `B` | Input | W each | Operands |
| `SIGNED_A`, `SIGNED_B` | Input | 1 each | Read that operand as two's complement |
| `LO`, `HI` | Output | W each | Low and high halves of the 2W-bit product |

The sign inputs are those of the iterative `Multiplier<W>`
([5.1.1.3](#5113-multiplierw)), so the four RV32IM multiplies map onto them
in the same way: `MUL` and `MULHU` unsigned, `MULH` both signed, `MULHSU`
A signed.

### Behavior

Combinational: `{HI, LO}` settles to A × B, each operand read as signed or
unsigned as its flag says. The result is exact; nothing is truncated.

#### C++ example

The product is `multiply_ref` of [5.1.1.3](#5113-multiplierw). This example
computes it the way the tree adds it (Baugh-Wooley, below). An operand is
its W bits read unsigned, minus $2^W$ when its sign $s$ is 1, so

$$
A 	imes B = A_u B_u - s_B A_u 2^W - s_A B_u 2^W + s_A s_B 2^{2W},
$$

and modulo $2^{2W}$ each negative row $-s\,X\,2^W$ is $(2^W - sX)\,2^W$:
the row's bits inverted plus one, at column W.

```cpp
template <unsigned W>
Product<W> array_multiply_ref(uint32_t a, uint32_t b, bool signed_a, bool signed_b) {
    constexpr uint64_t mask = (uint64_t{1} << W) - 1;
    a &= mask;
    b &= mask;
    const bool sa = signed_a && ((a >> (W - 1)) & 1);  // the sign bits
    const bool sb = signed_b && ((b >> (W - 1)) & 1);
    uint64_t sum = 0;  // wraps modulo 2^64; only the low 2W bits are kept
    for (unsigned j = 0; j < W; ++j)  // partial products: A AND b_j at column j
        if ((b >> j) & 1)
            sum += uint64_t(a) << j;
    sum += ((mask + 1) - (sb ? a : 0)) << W;  // -sB * A * 2^W
    sum += ((mask + 1) - (sa ? b : 0)) << W;  // -sA * B * 2^W
    // sA * sB * 2^(2W) lies above the result.
    return {uint32_t((sum >> W) & mask), uint32_t(sum & mask)};
}
```

<!-- cpp-example-rows: array-multiplier-w4 array_multiply_ref<4>(A, B, SIGNED_A, SIGNED_B) -> LO HI -->

This binary function describes the settled outputs. It is not a registered
behavioral implementation. `ArrayMultiplierTest` checks the circuit against
an independent 128-bit form of the same rule.

#### Unknown inputs and timing

The gates follow the usual four-state rules: a known-zero bit of B masks
its unsigned partial-product row, and unknown bits make the columns they
reach unknown. `SystolicArrayTest` checks the case the AI accelerator
relies on: an unknown input times a zero weight gives 0 through the 8-bit
signed tree ([§ 6.2](../../accelerator/6.2.md)). There is no clock. The
settling time is the longest path through the tree and the final adder (see
the comparison below).

### Implementation

#### Structural implementation

The multiplier is built the way a hardware multiplier usually is, in three
layers:

1. **Partial products.** For each bit `b_j` of B, one word AND gate forms
   `A AND b_j`, the row of A shifted to column j. A W-bit product has W such
   rows.
2. **Reduction tree.** A [Dadda tree](https://en.wikipedia.org/wiki/Dadda_multiplier)
   of full and half adders squeezes the columns of bits down to two rows.
   Each stage reduces every column to the next height of the sequence
   2, 3, 4, 6, 9, 13, 19, 28, … using as few adders as possible; a full
   adder takes three bits of a column and gives one back plus a carry into
   the next column.
3. **Final adder.** The two remaining rows are added by the existing
   parallel-prefix adders ([§ 2.1](../../alu/2.1.md)): 8, 16 or 32 bits at a
   time, carries chained between them.

**Signed operands (Baugh-Wooley).** Each operand gets one extra bit, its
sign $s = \mathrm{SIGNED} \land \text{top bit}$, worth $-2^W$. The products of a sign bit with an
ordinary bit are negative; they enter the tree inverted (NAND), and a
constant one at column W for each signed operand corrects the sum.
The sign-times-sign term and the corrections above bit 2W fall outside the
result. Unsigned operands give `s = 0` and the same tree.

| Part | Gates |
| --- | --- |
| Partial products | W word AND gates of width W; two inverted rows for the signs |
| `HA_s_c_k`, `FA_s_c_k` | The Dadda stages: stage s, column c, cell k |
| `FINAL_ADD_k` | Prefix adders for the last two rows |

#### Behavioral implementation

A [compiled gate list](../../basic/1.2.md#compact-parts) of the tree's gates, so it is exact for every
input, X and Z included. No host multiplication runs inside it.

<!-- compact-facts: arithmetic.array-multiplier.32 -->

### Iterative versus array multiplier

The iterative multiplier of [5.1.1.3](#5113-multiplierw) and this one compute
the same products. They differ in when the answer is there, and in how many
gates that costs:

| Multiplier | Gates and storage leaves | Clock edges per product | Settling time, `embedded` (65 nm) |
| --- | ---: | ---: | ---: |
| `Multiplier<8>` (iterative) | 1,334 | 9 | one step per edge |
| `ArrayMultiplier<8>` | 605 | combinational | 1,672 ps |
| `Multiplier<16>` | 2,585 | 17 | one step per edge |
| `ArrayMultiplier<16>` | 2,049 | combinational | 2,242 ps |
| `Multiplier<32>` | 5,168 | 33 | one step per edge |
| `ArrayMultiplier<32>` | 7,160 | combinational | 2,704 ps |
| `MulDivUnit<32>` | 11,572 | 33 (multiply and divide) | |
| `ArrayMulDivUnit<32>` | 16,360 | 2 (multiply), 33 (divide) | |

Counts are the primitive gates and storage cells of the all-gates build
(the iterative units' registers are built from gates too); the settling time
is the timing analyzer's latest input-to-output path. At 32 bits the array
is about 40 % larger than the iterative multiplier and finishes in 2.7 ns,
well inside the 4.5 ns clock of this chapter, instead of 33 clock edges
(about 150 ns at that clock). From 8 to 32 bits its delay grows by 1.6×
while its width grows 4× (the tree's depth grows with $\log W$). At 8 bits
the array is even smaller than the iterative unit, which needs registers
and a step counter; that is why the accelerator's multiply-add cell, which
must finish a product every edge, uses the 8-bit tree.

The iterative one reuses one adder W times, one bit per clock edge; the
array spends a separate adder for nearly every partial-product bit. The
numbers come from `circuitsim measure accelerator --parts` (2026-11-10).

### Examples

Unsigned, signed and mixed products at W = 4, including the most negative
operand (−8 × −8 = 64) and the largest unsigned one (15 × 15 = 225).
Checkpoint names are `AxB` with each operand's value as its sign flag reads
it (the bits 1111 are −1 when signed), followed by `u` or `s` for each
operand.

<!-- simulator-examples: array-multiplier-w4 ArrayMultiplierWidth4ScenarioTest -->

<div class="simulator-embed">
  <iframe src="../../../simulator/?scenario=array-multiplier-w4&amp;embed=1" title="ArrayMultiplier&lt;4&gt; simulation" loading="lazy" allowfullscreen></iframe>
</div>

<a href="../../../simulator/?scenario=array-multiplier-w4" class="md-button">Open the full visualizer</a>

## 5.1.1.7. `ArrayMulDivUnit<W>`

`MulDivUnit<W>` ([5.1.1.5](#5115-muldivunitw)) with its iterative multiplier
replaced by an **array multiply unit**.

### IO pins

| Pin | Direction | Width | Meaning |
| --- | --- | ---: | --- |
| `A` | Input | W | rs1 value |
| `B` | Input | W | rs2 value |
| `CANCEL` | Input | 1 | Synchronously discard the operation, even while paused |
| `CLK` | Input | 1 | Rising edges launch and step the operation |
| `ENABLE` | Input | 1 | Low pauses iteration and completion |
| `OP` | Input | 3 | Operation: instruction funct3 (0–3 multiplies, 4–7 divides) |
| `RST` | Input | 1 | Active-high reset: discards any operation |
| `START` | Input | 1 | Launch request |
| `TAKE` | Input | 1 | Consume a completed result |
| `BUSY` | Output | 1 | An operation is in progress |
| `DONE` | Output | 1 | A result is held |
| `READY` | Output | 1 | A launch would be accepted |
| `RESULT` | Output | W | Selected result |

The pins, `OP` codes and handshake are those of `MulDivUnit<W>`: `START`
with `OP` and the operands while `READY`, `DONE` when the result is on
`RESULT`, `TAKE` to hand it over; `CANCEL` and `ENABLE` as before.

### Behavior

| Edge | Multiply (OP 0–3) | Divide (OP 4–7) |
| --- | --- | --- |
| Launch | Operands and sign flags are registered | Operands are registered |
| Next edge | The array multiplier's product is registered; `DONE` | First of W division steps |
| W-th edge after launch | | Quotient or remainder ready; `DONE` |

So a multiply takes **2 edges** instead of W + 1. Divisions keep the
iterative divider (W + 1 edges), as most processors do: a one-pass divider
is far larger than a multiplier. As in `MulDivUnit<W>`, `READY` is low while
`DONE` is high, so taking a result and launching the next operation need
separate edges.

**The core's `multiplier` option.** The RV32IM core
([§ 5.1.3](core.md)) takes this unit with the parameter `multiplier=array`
(default `iterative`). The core's other parts and its handshake with the M
unit are unchanged; only the number of edges a multiply holds the pipeline
differs. The compact core compiles the core's own gates, so the option holds
in both forms. The machines of [§ 5.3](../5.3.md) set `multiplier=array` in
their descriptions (their default since 2026-11-13).

#### C++ example

`RESULT` is `muldiv_ref` of [5.1.1.5](#5115-muldivunitw); only the step
count changes:

```cpp
// ArrayMulDivUnit<W>: HandshakeRef<uint32_t>, launched = muldiv_ref<W>(OP, A, B).
template <unsigned W>
unsigned array_muldiv_steps(unsigned op) {
    return (op & 4) ? W : 1;  // a divide: W steps; a multiply: the product is registered at the next edge
}
```

This is a model of the timing rule, not a registered behavioral
implementation.

#### Unknown inputs and timing

As for `MulDivUnit<W>`: the results are specified for known operands and
controls after reset. Four-state values still flow through the gates; no
numerical result is promised for unknown operands. The multiply's
combinational path (the whole array multiplier) lies between two registers,
so it must settle within one clock period: at 32 bits, 2.7 ns in the
`embedded` profile.

### Implementation

#### Structural implementation

| Part | Type | Responsibility |
| --- | --- | --- |
| `MULTIPLY` | `ArrayMultiplyUnit<W>` | Below |
| `DIVIDE` | `Divider<W>` | The iterative divider of [5.1.1.4](#5114-dividerw) |
| `OPERATION` | `Register<3>` | `OP`, captured at the launch for the result selection |
| `RESULT_SELECTION` | `MulDivResultSelection<W>` | `LO`, `HI`, quotient or remainder by the saved `OP`, as in `MulDivUnit<W>` |
| Loose gates | | `READY` (both engines ready), the launch, the sign flags from `OP`, `BUSY` and `DONE` (either engine) |

Exactly one engine takes each launch: `OP` bit 2 picks the divider.

##### `ArrayMultiplyUnit<W>` (`MULTIPLY`)

| Pin | Direction | Width | Meaning |
| --- | --- | ---: | --- |
| `CLK`, `RST`, `ENABLE`, `CANCEL`, `START`, `TAKE` | Input | 1 | The handshake of the iterative `Multiplier<W>` |
| `A`, `B` | Input | W | Operands |
| `SIGNED_A`, `SIGNED_B` | Input | 1 | Sign flags, from `OP` |
| `READY`, `BUSY`, `DONE` | Output | 1 | As in `Multiplier<W>` |
| `LO`, `HI` | Output | W | The registered product |

The launch edge registers the operands and sign flags (`OPERAND_A`,
`OPERAND_B`, `SIGNED_A_STATE`, `SIGNED_B_STATE`) and sets `BUSY_STATE`; the
next edge registers the `ARRAY` multiplier's halves in `PRODUCT_LOW` and
`PRODUCT_HIGH` and moves `BUSY_STATE` into `DONE_STATE`, which holds until
`TAKE`. It is the iterative control with a single step. `READY` is low
while `RST` or `CANCEL` is high or an operation is busy or done; `CANCEL`
clears both state bits at the next edge, even with `ENABLE` low.

#### Behavioral implementation

A [compiled gate list](../../basic/1.2.md#compact-parts) of the unit's own gates, its registers kept as
stored bits, on delays proven on the same gates. It keeps the 2-edge and
W + 1-edge latencies and the handshake; it is not a host multiplication.

<!-- compact-facts: arithmetic.array-mul-div.32 -->

### Examples

At W = 4: `MUL` 7 × 5, `MULH` −3 × 5, `MULHSU` −8 × 3, `MULHU` 15 × 15
(each launched, done one edge later, then taken), and `DIV` −7 ÷ 2 = −3,
whose result appears four edges after its launch edge (each step is a
row). Then the divide's edge cases, each launched, done and taken: `DIVU`
9 ÷ 0 = 15 (all ones, as RISC-V defines division by zero), `REM` −7 mod 3
= −1 (the sign of the dividend), and `DIV` −8 ÷ −1 = −8 (the one signed
overflow). Last, a divide is cancelled one step in: at the `CANCEL` edge
`BUSY` and `DONE` fall, and `READY` returns once `CANCEL` is released.
Checkpoint names give each operand as the operation reads it (`neg3` is
−3).

<!-- simulator-examples: array-muldiv-w4 ArrayMulDivUnitWidth4ScenarioTest -->

<div class="simulator-embed">
  <iframe src="../../../simulator/?scenario=array-muldiv-w4&amp;embed=1" title="ArrayMulDivUnit&lt;4&gt; simulation" loading="lazy" allowfullscreen></iframe>
</div>

<a href="../../../simulator/?scenario=array-muldiv-w4" class="md-button">Open the full visualizer</a>

## Source and tests

- [Interfaces and supported widths](https://github.com/arnold518/reinventing-the-wheel/blob/alpha/include/modules/rv32im/MulDiv.hpp)
- [Structural assembly](https://github.com/arnold518/reinventing-the-wheel/blob/alpha/src/modules/rv32im/MulDiv.cpp), [iteration, datapath and sign-correction groups](https://github.com/arnold518/reinventing-the-wheel/blob/alpha/src/modules/rv32im/ArithmeticGroups.hpp)
- [Compact gate-list implementation](https://github.com/arnold518/reinventing-the-wheel/blob/alpha/src/modules/rv32im/MulDivBehavioral.cpp), [functional tests](https://github.com/arnold518/reinventing-the-wheel/blob/alpha/tests/cpp/suite/RV32IMPhase3Tests.cpp), [clock certificates](https://github.com/arnold518/reinventing-the-wheel/blob/alpha/tests/cpp/RV32IMTimingTest.cpp)
- [Shared explicit compact registry](https://github.com/arnold518/reinventing-the-wheel/blob/alpha/src/components/selection/GateListCompact.cpp) adds the step forms after module registration.
- [Array multiplier, array M unit and their catalog entries](https://github.com/arnold518/reinventing-the-wheel/blob/alpha/src/modules/composite/ArrayMultiplier.cpp), [the Dadda tree](https://github.com/arnold518/reinventing-the-wheel/blob/alpha/src/modules/composite/MultiplierTree.hpp), [interface](https://github.com/arnold518/reinventing-the-wheel/blob/alpha/include/modules/composite/ArrayMultiplier.hpp), [tests and recorded scenarios](https://github.com/arnold518/reinventing-the-wheel/blob/alpha/src/cases/AcceleratorTests.cpp) (in the file of the chapter-6 parts, where they were first built)

| Test | Coverage |
| --- | --- |
| `MultiplyStepTest`, `DivideStepTest` | Every 4-bit input combination and 128 spread input cases at each of 8, 16 and 32 bits (64 operand pairs × both BIT values), against an integer reference, structural and with compact children |
| `MultiplierWidth32Test`, `DividerWidth32Test`, `MulDivUnitWidth32Test` | Launch, latency, pause, hold, cancel, reset; signed and unsigned boundaries |
| `MulDivGateLevelTest` | The fully gate-level unit: an exhaustive 4-bit `MulDivUnit<4>`, boundary 8/16/32-bit operands |
| `WidthComponentsTest` | Latency and results at W = 4, 8, 16, 32 |
| `GateListCompactEquivalenceTest` | Explicit compact step forms versus their gates: binary, dense four-state and single-X/Z vectors |
| `ArrayMultiplierTest` | W = 4 exhaustive (all 256 pairs × 4 sign modes); W = 8, 16, 32 boundary and seeded random pairs; gates and compact against a 128-bit reference |
| `ArrayMulDivUnitTest` | All eight M operations against an independent reference: W = 4 exhaustive on both forms, W = 8 and 32 boundary and random; a multiply is `DONE` exactly 2 edges after `START`, a divide W + 1 |
| `*ScenarioTest` | The recorded examples above, both available fidelities |

The scenarios check settled values at their checkpoints, not exact edge
times. `ArrayMulDivUnitTest` does not test `CANCEL`, `ENABLE` low or reset
during an operation; those paths are the unchanged ones of `MulDivUnit<W>`.
`ArrayMulDivUnitWidth4ScenarioTest` checks one cancelled divide on both
forms.
