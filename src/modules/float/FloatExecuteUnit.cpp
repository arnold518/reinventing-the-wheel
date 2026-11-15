#include "FloatLogic.hpp"
#include "components/GateListPartBehavioral.hpp"

namespace circuit::floating {
using namespace detail;

namespace {
void executePins(IOComponent* p) {
    for (auto n : {"CLK", "RST", "START", "CANCEL", "TAKE"}) p->addPin(n, PinType::INPUT);
    p->addPin<32>("INSTRUCTION", PinType::INPUT);
    p->addPin<3>("FRM", PinType::INPUT);
    for (auto n : {"FA", "FB", "FC", "XA"}) p->addPin<32>(n, PinType::INPUT);
    p->addPin("BUSY", PinType::OUTPUT);
    p->addPin("DONE", PinType::OUTPUT);
    p->addPin<32>("RESULT", PinType::OUTPUT);
    p->addPin<5>("FLAGS", PinType::OUTPUT);
}
// bits[low..low+width) equal to value.
P fieldIs(Logic& l, const V& bits, size_t low, size_t width, uint64_t value) {
    V matches;
    for (size_t i = 0; i < width; ++i) matches.push_back((value >> i) & 1 ? bits[low + i] : l.inv(bits[low + i]));
    return allOf(l, matches);
}
} // namespace

FloatExecuteUnit::FloatExecuteUnit(std::string name) : IOComponent(std::move(name), executePins) {}

void FloatExecuteUnit::buildInternals(ComponentBuilder& b) {
    Logic l(b);
    const auto clk = getInputPin("CLK"), rst = getInputPin("RST");
    const auto one = l.bit(true);
    // State: BUSY from an accepted START until TAKE or CANCEL; a step count.
    auto busy_reg = l.reg("BUSY", 1, clk, rst, one);
    const auto busy = busy_reg->getOutputPinDynamic("Q");
    const auto idle = l.inv(busy);
    const auto accept = l.land({getInputPin("START"), idle});
    // Operands held from START.
    V in = l.split(getInputPin<32>("INSTRUCTION"));
    in = concat(in, l.split(getInputPin<3>("FRM")));
    for (auto n : {"FA", "FB", "FC", "XA"}) in = concat(in, l.split(getInputPin<32>(n)));
    const auto held = registerBits(l, "OPERANDS", in, clk, rst, accept);
    const V word = slice(held, 0, 32), frm = slice(held, 32, 3), fa = slice(held, 35, 32), fb = slice(held, 67, 32),
            fc = slice(held, 99, 32), xa = slice(held, 131, 32);
    // Decode.
    const auto fused = fieldIs(l, word, 4, 3, 0b100);                 // opcodes 0x43, 0x47, 0x4b, 0x4f
    const auto op_fp = fieldIs(l, word, 0, 7, 0x53);
    const auto funct7 = [&](uint64_t v) { return l.land({op_fp, fieldIs(l, word, 25, 7, v)}); };
    const auto is_add = funct7(0x00), is_sub = funct7(0x04), is_mul = funct7(0x08), is_div = funct7(0x0c), is_sqrt = funct7(0x2c);
    const auto is_sgnj = funct7(0x10), is_minmax = funct7(0x14), is_to_int = funct7(0x60), is_mv_class = funct7(0x70);
    const auto is_compare = funct7(0x50), is_from_int = funct7(0x68), is_mv_to_float = funct7(0x78);
    const V funct3 = slice(word, 12, 3);
    const auto dynamic = allOf(l, funct3);
    const V rm = choose(l, dynamic, funct3, frm);
    const auto fma_op = l.any({fused, is_add, is_sub, is_mul});
    const auto divide_op = l.lor({is_div, is_sqrt});
    // FMA operands.
    const auto unit_one = constantBits(l, 0x3f800000u, 32);
    const auto add_or_sub = l.lor({is_add, is_sub});
    const auto fma_b = choose(l, add_or_sub, fb, unit_one);
    V signed_zero = constantBits(l, 0, 31);
    signed_zero.push_back(l.lx({fa[31], fb[31]}));
    const auto fma_c_mul = choose(l, is_mul, fc, signed_zero);
    const auto fma_c = choose(l, add_or_sub, fma_c_mul, fb);
    const auto negate_product = l.land({fused, word[3]});
    const auto fused_negate_addend = l.land({fused, word[2]});
    const auto negate_addend = l.lor({fused_negate_addend, is_sub});
    auto fma = b.add(families::floatFmaPipelined(fp::FP32), "FMA");
    l.wire(clk, fma->getInputPin("CLK"));
    l.wire(rst, fma->getInputPin("RST"));
    l.wire(l.join(fa), fma->getInputPinDynamic("A"));
    l.wire(l.join(fma_b), fma->getInputPinDynamic("B"));
    l.wire(l.join(fma_c), fma->getInputPinDynamic("C"));
    l.wire(negate_product, fma->getInputPin("NEG_PRODUCT"));
    l.wire(negate_addend, fma->getInputPin("NEG_ADDEND"));
    l.wire(l.join(rm), fma->getInputPin<3>("RM"));
    l.wire(busy, fma->getInputPin("VALID_IN"));
    // Divide and square root: started the edge after START.
    const size_t cw = 3;
    auto count_reg = l.reg("STEP", cw, clk, rst, one);
    const auto count = l.split(count_reg->getOutputPinDynamic("Q"));
    const auto first = l.land({busy, l.inv(anyOf(l, count))});
    auto divider = b.add(families::floatDivSqrt(fp::FP32), "DIV_SQRT");
    l.wire(clk, divider->getInputPin("CLK"));
    l.wire(rst, divider->getInputPin("RST"));
    l.wire(l.land({first, divide_op}), divider->getInputPin("START"));
    l.wire(is_sqrt, divider->getInputPin("OP"));
    l.wire(l.join(fa), divider->getInputPinDynamic("A"));
    l.wire(l.join(fb), divider->getInputPinDynamic("B"));
    l.wire(l.join(rm), divider->getInputPin<3>("RM"));
    l.wire(getInputPin("TAKE"), divider->getInputPin("TAKE"));
    // The one-edge operations.
    auto compare = b.add(families::floatCompare(fp::FP32), "COMPARE");
    l.wire(l.join(fa), compare->getInputPinDynamic("A"));
    l.wire(l.join(fb), compare->getInputPinDynamic("B"));
    auto classify = b.add(families::floatClassify(fp::FP32), "CLASSIFY");
    l.wire(l.join(fa), classify->getInputPinDynamic("A"));
    const auto unsigned_conversion = word[20];
    const auto signed_conversion = l.inv(unsigned_conversion);
    auto to_int = b.add(families::floatToInt(fp::FP32), "TO_INT");
    l.wire(l.join(fa), to_int->getInputPinDynamic("A"));
    l.wire(l.join(rm), to_int->getInputPin<3>("RM"));
    l.wire(signed_conversion, to_int->getInputPin("SIGNED"));
    auto from_int = b.add(families::intToFloat(fp::FP32), "FROM_INT");
    l.wire(l.join(xa), from_int->getInputPin<32>("A"));
    l.wire(l.join(rm), from_int->getInputPin<3>("RM"));
    l.wire(signed_conversion, from_int->getInputPin("SIGNED"));
    // Sign injection: funct3 0 FSGNJ, 1 FSGNJN, 2 FSGNJX.
    const auto inverted_sign = l.inv(fb[31]);
    const auto xor_sign = l.lx({fa[31], fb[31]});
    const auto sign_n = l.choose({funct3[0], fb[31], inverted_sign});
    const auto injected = l.choose({funct3[1], sign_n, xor_sign});
    V sgnj = slice(fa, 0, 31);
    sgnj.push_back(injected);
    // Results and flags of each class.
    const auto zero5 = constantBits(l, 0, 5);
    const auto max_bits = l.split(compare->getOutputPinDynamic("MAX"));
    const auto min_bits = l.split(compare->getOutputPinDynamic("MIN"));
    const auto min_max = choose(l, funct3[0], min_bits, max_bits);
    const auto signalling = compare->getOutputPin("SIGNALLING");
    const auto unordered = compare->getOutputPin("UNORDERED");
    V min_max_flags = constantBits(l, 0, 4);
    min_max_flags.push_back(signalling);
    // FEQ (funct3 2) is quiet; FLT (1) and FLE (0) signal on any NaN.
    const auto le_or_lt = l.choose({funct3[0], compare->getOutputPin("LE"), compare->getOutputPin("LT")});
    const auto compare_bit = l.choose({funct3[1], le_or_lt, compare->getOutputPin("EQ")});
    V compare_value = constantBits(l, 0, 31);
    compare_value.insert(compare_value.begin(), compare_bit);
    const auto compare_invalid = l.choose({funct3[1], unordered, signalling});
    V compare_flags = constantBits(l, 0, 4);
    compare_flags.push_back(compare_invalid);
    V class_value = l.split(classify->getOutputPin<10>("CLASS"));
    class_value = widen(l, class_value, 32);
    const auto mv_or_class = choose(l, funct3[0], fa, class_value);   // funct3 0 FMV.X.W, 1 FCLASS
    struct Option { P select; V value, flags; };
    const std::vector<Option> options{
        {fma_op, l.split(fma->getOutputPinDynamic("Y")), l.split(fma->getOutputPin<5>("FLAGS"))},
        {divide_op, l.split(divider->getOutputPinDynamic("Y")), l.split(divider->getOutputPin<5>("FLAGS"))},
        {is_sgnj, sgnj, zero5},
        {is_minmax, min_max, min_max_flags},
        {is_to_int, l.split(to_int->getOutputPin<32>("Y")), l.split(to_int->getOutputPin<5>("FLAGS"))},
        {is_mv_class, mv_or_class, zero5},
        {is_compare, compare_value, compare_flags},
        {is_from_int, l.split(from_int->getOutputPinDynamic("Y")), l.split(from_int->getOutputPin<5>("FLAGS"))},
        {is_mv_to_float, xa, zero5}};
    V result = constantBits(l, 0, 32), flags = zero5;
    for (const auto& o : options) {
        result = choose(l, o.select, result, o.value);
        flags = choose(l, o.select, flags, o.flags);
    }
    // Ready: one-edge operations after one edge, the FMA after four, the
    // divider at its DONE.
    const auto one_edge = l.inv(l.lor({fma_op, divide_op}));
    const auto counted = anyOf(l, count);
    const auto four = l.land({count[2], one});
    const auto fma_ready = l.land({fma_op, four});
    const auto simple_ready = l.land({one_edge, counted});
    const auto divide_ready = l.land({divide_op, divider->getOutputPin("DONE")});
    const auto ready = l.any({fma_ready, simple_ready, divide_ready});
    const auto done = l.land({busy, ready});
    // Count up to 4 while busy; clear on START.
    const auto saturated = count[2];
    const auto not_saturated = l.inv(saturated);
    const auto count_zero = constantBits(l, 0, cw);
    const auto count_up = slice(addWide(l, count, count_zero, not_saturated), 0, cw);
    const auto zero_count = constantBits(l, 0, cw);
    const auto next_count = choose(l, busy, zero_count, count_up);
    l.wire(l.join(choose(l, accept, next_count, zero_count)), count_reg->getInputPinDynamic("D"));
    const auto release = l.lor({getInputPin("TAKE"), getInputPin("CANCEL")});
    const auto finished = l.land({done, getInputPin("TAKE")});
    const auto cancelled = l.land({busy, getInputPin("CANCEL")});
    const auto leaving = l.lor({finished, cancelled});
    const auto stay = l.land({busy, l.inv(leaving)});
    (void)release;
    l.wire(l.lor({accept, stay}), busy_reg->getInputPinDynamic("D"));
    l.wire(busy, getOutputPin("BUSY"));
    l.wire(done, getOutputPin("DONE"));
    l.drive(result, getOutputPin<32>("RESULT"));
    l.drive(flags, getOutputPin<5>("FLAGS"));
    l.finish();
}

} // namespace circuit::floating

namespace circuit::families {
const ComponentFamily FloatExecuteUnit{"float.execute-unit.fp32", floating::FloatExecuteUnit::TypeName, floating::executePins,
    [](const std::string& n, const std::shared_ptr<BuildContext>& c) { return Component::createWithContext<floating::FloatExecuteUnit>(c, n); }};
}
