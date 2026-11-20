#include "components/ComponentBuilder.tpp"
#include "modules/rv32f/RV32IMFCore.hpp"
#include "modules/rv32im/RV32IMCore.hpp"
#include "modules/float/FloatUnits.hpp"
#include "modules/rv32i/RV32IDecodeControlUnit.hpp"
#include "modules/rv32i/RV32IPipelineStages.hpp"
#include "modules/rv32i/RV32IPipelineObservation.hpp"
#include "modules/rv32i/RV32IExtensionAssembly.hpp"
#include "modules/basic/Decoder.hpp"
#include "modules/basic/WordMux.hpp"
#include "modules/storage/Register.hpp"
#include "components/selection/FamilyFactories.hpp"
#include "components/selection/FamilyRegistration.hpp"
#include "components/selection/BuildContext.hpp"
#include "components/selection/ComponentCatalog.hpp"
#include "components/StructuralLogic.hpp"
#include <map>
#include <set>

using circuit::structural::Logic;
using circuit::structural::P;
using circuit::structural::V;

namespace {
// bits[low..low+width) equal to value.
P fieldIs(Logic& l, const V& bits, size_t low, size_t width, uint64_t value) {
    V matches;
    for (size_t i = 0; i < width; ++i) matches.push_back((value >> i) & 1 ? bits[low + i] : l.inv(bits[low + i]));
    return matches.size() == 1 ? matches[0] : l.all(matches);
}
V slice(const V& v, size_t first, size_t count) { return V(v.begin() + first, v.begin() + first + count); }

// The F instruction classes of a word.
struct FClass {
    P op_fp, fused, flw, fsw, csr;
    P int_destination, int_source, float_destination;
};
FClass classify(Logic& l, const V& w) {
    FClass c;
    c.op_fp = fieldIs(l, w, 0, 7, 0x53);
    const auto fused_opcode = fieldIs(l, w, 0, 2, 3);
    const auto fused_high = fieldIs(l, w, 4, 3, 0b100);
    const auto fmt_s = fieldIs(l, w, 25, 2, 0);
    c.fused = l.all({fused_opcode, fused_high, fmt_s});
    const auto word_width = fieldIs(l, w, 12, 3, 2);
    const auto load_opcode = fieldIs(l, w, 0, 7, 0x07);
    const auto store_opcode = fieldIs(l, w, 0, 7, 0x27);
    c.flw = l.land({load_opcode, word_width});
    c.fsw = l.land({store_opcode, word_width});
    const auto system = fieldIs(l, w, 0, 7, 0x73);
    const auto funct3_any = l.any({w[12], w[13]});
    c.csr = l.land({system, funct3_any});
    const auto to_int = fieldIs(l, w, 25, 7, 0x60);
    const auto mv_class = fieldIs(l, w, 25, 7, 0x70);
    const auto compare = fieldIs(l, w, 25, 7, 0x50);
    const auto from_int = fieldIs(l, w, 25, 7, 0x68);
    const auto mv_to_float = fieldIs(l, w, 25, 7, 0x78);
    const auto int_result = l.any({to_int, mv_class, compare});
    c.int_destination = l.lor({l.land({c.op_fp, int_result}), c.csr});
    const auto register_csr = l.land({c.csr, l.inv(w[14])});
    const auto int_operand = l.lor({from_int, mv_to_float});
    c.int_source = l.lor({l.land({c.op_fp, int_operand}), register_csr});
    const auto float_result = l.land({c.op_fp, l.inv(int_result)});
    c.float_destination = l.any({float_result, c.fused, c.flw});
    return c;
}
// A legal F word (OP-FP or fused): a known operation, fmt S, and a rounding
// mode 0–4 or 7 where the operation takes one; a CSR word: CSR 1–3.
P legalF(Logic& l, const V& w, const FClass& c) {
    const auto f7 = [&](uint64_t v) { return fieldIs(l, w, 25, 7, v); };
    const auto rs2_zero = fieldIs(l, w, 20, 5, 0);
    const auto rs2_le1 = fieldIs(l, w, 21, 4, 0);
    const auto f3 = slice(w, 12, 3);
    const auto f3_lt3 = l.inv(l.land({f3[0], f3[1]}));
    const auto f3_le2 = l.land({f3_lt3, l.inv(f3[2])});
    const auto f3_le1 = l.land({l.inv(f3[1]), l.inv(f3[2])});
    const auto f3_zero = fieldIs(l, w, 12, 3, 0);
    const auto rm_reserved = l.land({f3[2], l.lx({f3[0], f3[1]})});   // 5 or 6
    const auto rm_ok = l.inv(rm_reserved);
    const auto arithmetic = l.any({f7(0x00), f7(0x04), f7(0x08), f7(0x0c)});
    const auto sqrt = l.land({f7(0x2c), rs2_zero});
    const auto convert = l.land({l.lor({f7(0x60), f7(0x68)}), rs2_le1});
    const auto rounded = l.land({l.any({arithmetic, sqrt, convert}), rm_ok});
    const auto sgnj = l.land({f7(0x10), f3_le2});
    const auto minmax = l.land({f7(0x14), f3_le1});
    const auto mv_class = l.all({f7(0x70), rs2_zero, f3_le1});
    const auto compare = l.land({f7(0x50), f3_le2});
    const auto mv_to_float = l.all({f7(0x78), rs2_zero, f3_zero});
    const auto op_fp_ok = l.land({c.op_fp, l.any({rounded, sgnj, minmax, mv_class, compare, mv_to_float})});
    const auto fused_ok = l.land({c.fused, rm_ok});
    const auto csr_high = fieldIs(l, w, 22, 10, 0);
    const auto csr_low = l.lor({w[20], w[21]});
    const auto csr_ok = l.all({c.csr, csr_high, csr_low, l.inv(fieldIs(l, w, 12, 3, 4))});
    return l.any({op_fp_ok, fused_ok, csr_ok});
}

class Group : public IOComponent {
    std::string type_;
    std::function<void(IOComponent&, ComponentBuilder&)> build_;
public:
    Group(std::string name, std::string type, std::function<void(IOComponent*)> pins, std::function<void(IOComponent&, ComponentBuilder&)> build)
        : IOComponent(std::move(name), std::move(pins)), type_(std::move(type)), build_(std::move(build)) {}
    const char* getTypeName() const override { return type_.c_str(); }
    void buildInternals(ComponentBuilder& b) override { build_(*this, b); }
};

void controlPins(IOComponent* p) { circuit::families::RV32IDecodeControl.pinInitializer()(p); }

// The float load-use hazard, beside the integer one in decode: the instruction
// in decode reads a float register (rs1, rs2, rs3, or FSW's data) with the
// number the load in ID/EX writes. A load's value reaches the execute stage
// only from MEM/WB (the memory stage never forwards a load), so the reader
// waits in decode, exactly as an integer reader does. Without it a reader
// directly behind its FLW waited in execute, and that wait held the memory
// stage too: the load never finished (found 2026-11-17 by
// RV32IMFCompiledProgramTest). Any load in ID/EX counts, an integer one
// included, and register 0 is a real float register: both cost at most a
// cycle, never a result.
class FloatLoadUseHazard : public IOComponent {
public:
    explicit FloatLoadUseHazard(std::string n) : IOComponent(std::move(n), [](IOComponent* p) {
        for (auto x : {"ID_VALID", "EX_VALID", "EX_MEM_READ"}) p->addPin(x, PinType::INPUT);
        p->addPin<32>("INSTRUCTION", PinType::INPUT);
        p->addPin<5>("EX_RD", PinType::INPUT);
        p->addPin("HAZARD", PinType::OUTPUT);
    }) {}
    const char* getTypeName() const override { return "RV32IMFFloatLoadUseHazard"; }
    void buildInternals(ComponentBuilder& b) override {
        Logic l(b);
        const auto w = l.split(getInputPin<32>("INSTRUCTION"));
        const auto cls = classify(l, w);
        const auto ex_rd = l.split(getInputPin<5>("EX_RD"));
        const auto f_unit = l.lor({cls.op_fp, cls.fused});
        const auto reads1 = l.land({f_unit, l.inv(cls.int_source)});
        const auto reads2 = l.lor({f_unit, cls.fsw});
        const auto dependency = l.any({l.land({reads1, l.equal({slice(w, 15, 5), ex_rd})}),
                                       l.land({reads2, l.equal({slice(w, 20, 5), ex_rd})}),
                                       l.land({cls.fused, l.equal({slice(w, 27, 5), ex_rd})})});
        l.wire(l.all({getInputPin("ID_VALID"), getInputPin("EX_VALID"), getInputPin("EX_MEM_READ"), dependency}), getOutputPin("HAZARD"));
        l.finish();
    }
};
void decodePins(IOComponent* p) { circuit::families::RV32IDecodeStage.pinInitializer()(p); }
void executePins(IOComponent* p) {
    circuit::families::RV32IMExecuteStage.pinInitializer()(p);
    p->addPin<32>("F_EX_MEM_INSTRUCTION", PinType::INPUT);
    p->addPin<32>("F_MEM_WB_INSTRUCTION", PinType::INPUT);
    p->addPin("F_WB_COMMIT", PinType::INPUT);
    p->addPin("EX_MEM_FLUSH", PinType::INPUT);
}
void corePins(IOComponent* p) { circuit::families::RV32IMFiveStageCore.pinInitializer()(p); }
void registerFilePins(IOComponent* p) {
    for (auto n : {"CLK", "RST", "WE"}) p->addPin(n, PinType::INPUT);
    p->addPin<5>("WADDR", PinType::INPUT);
    p->addPin<32>("WDATA", PinType::INPUT);
    for (auto n : {"RADDR1", "RADDR2", "RADDR3"}) p->addPin<5>(n, PinType::INPUT);
    for (auto n : {"RDATA1", "RDATA2", "RDATA3"}) p->addPin<32>(n, PinType::OUTPUT);
}
uint32_t knownBits(const std::shared_ptr<PinBase>& pin) {
    uint32_t v = 0;
    const auto bits = pin->getValueAsVector();
    for (size_t i = 0; i < bits.size() && i < 32; ++i) if (bits[i] == LogicValue::HIGH) v |= 1u << i;
    return v;
}
} // namespace

FloatRegisterFile::FloatRegisterFile(std::string name) : IOComponent(std::move(name), registerFilePins) {}

void FloatRegisterFile::buildInternals(ComponentBuilder& b) {
    Logic l(b);
    auto decoder = b.add(circuit::families::decoder(5), "WRITE_SELECT");
    l.wire(getInputPin<5>("WADDR"), decoder->getInputPinDynamic("ADDR"));
    l.wire(getInputPin("WE"), decoder->getInputPin("ENABLE"));
    std::vector<std::shared_ptr<IOComponent>> regs;
    for (size_t r = 0; r < 32; ++r) {
        auto reg = b.add(circuit::families::registerWord(32), "F" + std::to_string(r));
        l.wire(getInputPin("CLK"), reg->getInputPin("CLK"));
        l.wire(getInputPin("RST"), reg->getInputPin("RST"));
        l.wire(decoder->getOutputPin("OUT" + std::to_string(r)), reg->getInputPin("WE"));
        l.wire(getInputPin<32>("WDATA"), reg->getInputPinDynamic("D"));
        regs.push_back(reg);
    }
    for (int port = 1; port <= 3; ++port) {
        auto mux = b.add(circuit::word::mux(32, 32), "READ" + std::to_string(port));
        l.wire(getInputPin<5>("RADDR" + std::to_string(port)), mux->getInputPinDynamic("SEL"));
        for (size_t r = 0; r < 32; ++r) l.wire(regs[r]->getOutputPinDynamic("Q"), mux->getInputPinDynamic("IN" + std::to_string(r)));
        l.wire(mux->getOutputPinDynamic("OUT"), getOutputPin<32>("RDATA" + std::to_string(port)));
    }
    l.finish();
}

std::array<uint32_t, 32> FloatRegisterFile::values() const {
    std::array<uint32_t, 32> out{};
    for (size_t r = 0; r < 32; ++r)
        for (const auto& child : getChildren())
            if (child->getName() == "F" + std::to_string(r))
                if (auto io = std::dynamic_pointer_cast<IOComponent>(child)) out[r] = knownBits(io->getOutputPinDynamic("Q"));
    return out;
}

RV32IMFDecodeControlUnit::RV32IMFDecodeControlUnit(std::string n) : IOComponent(std::move(n), controlPins) {}

// FLW and FSW reach the RV32IM decoder as LW and SW (bit 2 of the opcode
// cleared); the other F and CSR words get their control here.
void RV32IMFDecodeControlUnit::buildInternals(ComponentBuilder& b) {
    Logic l(b);
    const auto word = l.split(getInputPin<32>("INSTRUCTION"));
    const auto cls = classify(l, word);
    const auto load_store = l.lor({cls.flw, cls.fsw});
    V mapped = word;
    mapped[2] = l.land({word[2], l.inv(load_store)});
    auto base = b.add(circuit::families::RV32IMDecodeControl, "INTEGER_M");
    l.drive(mapped, base->getInputPin<32>("INSTRUCTION"));
    const auto legal = legalF(l, word, cls);
    const auto f_core = l.all({l.any({cls.op_fp, cls.fused, cls.csr}), legal});
    for (const auto& [name, pin] : getAllOutputPins()) {
        const auto old = base->getOutputPinDynamic(name);
        if (name == "RS1_ADDR" || name == "RS2_ADDR" || name == "RD_ADDR") { l.out(old, pin); continue; }
        V value = l.split(old);
        if (name == "REG_WRITE") value = V{l.land({value[0], l.inv(cls.flw)})};
        if (name == "USES_RS2") value = V{l.land({value[0], l.inv(cls.fsw)})};
        // The F core values: LEGAL, the integer write/source, the ALU result written back.
        V f_value(pin->getWidth(), l.bit(false));
        if (name == "LEGAL") f_value[0] = l.bit(true);
        if (name == "REG_WRITE") f_value[0] = cls.int_destination;
        if (name == "USES_RS1") f_value[0] = cls.int_source;
        if (name == "WRITEBACK_SEL") f_value[0] = l.bit(true);
        if (name == "MEM_SIZE") f_value[1] = l.bit(true);
        l.drive(l.mux({f_core, value, f_value}), pin);
    }
    l.finish();
}

RV32IMFDecodeStage::RV32IMFDecodeStage(std::string n) : IOComponent(std::move(n), decodePins) {}
void RV32IMFDecodeStage::buildInternals(ComponentBuilder& b) {
    registers_ = rv32i::detail::buildDecodeBlueprint(*this, b, circuit::families::RV32IMFDecodeControl,
        [](ComponentBuilder& builder) -> std::shared_ptr<IOComponent> { return builder.addNewComponent<FloatLoadUseHazard>("FLOAT_LOAD_USE"); });
}
std::vector<std::vector<LogicValue>> RV32IMFDecodeStage::getRegisterStateAtTime(SimulationTime t) const {
    auto v = std::dynamic_pointer_cast<RegisterStateView>(registers_);
    if (!v) throw std::logic_error("F core register observation unavailable");
    return v->getRegisterStateAtTime(t);
}

RV32IMFExecuteStage::RV32IMFExecuteStage(std::string n, bool array_multiplier)
    : IOComponent(std::move(n), executePins), array_multiplier_(array_multiplier) {}

void RV32IMFExecuteStage::buildInternals(ComponentBuilder& b) {
    Logic l(b);
    // The RV32IM execute stage, with every input it has.
    auto integer = b.addNewComponent<RV32IMExecuteStage>("INTEGER_M", array_multiplier_);
    for (const auto& [n, p] : integer->getAllInputPins()) l.wire(getInputPinDynamic(n), p);
    // The integer operand (rs1) forwarded, as the M operands are.
    auto forward = rv32i::detail::addForwardedOperands(b, "F_OPERANDS");
    for (auto n : {"EX_MEM_VALID", "EX_MEM_RD", "EX_MEM_REG_WRITE", "EX_MEM_RESULT_READY", "EX_MEM_VALUE", "MEM_WB_VALID", "MEM_WB_RD",
                   "MEM_WB_REG_WRITE", "MEM_WB_VALUE"})
        l.wire(getInputPinDynamic(n), forward->getInputPinDynamic(n));
    l.wire(getInputPin<32>("IN_RS1_VALUE"), forward->getInputPin<32>("RS1_VALUE"));
    l.wire(getInputPin<32>("IN_RS2_VALUE"), forward->getInputPin<32>("RS2_VALUE"));
    const auto addresses = l.split(getInputPin<32>("IN_REGISTER_ADDRESSES"));
    l.drive(slice(addresses, 0, 5), forward->getInputPin<5>("ID_EX_RS1"));
    l.drive(slice(addresses, 5, 5), forward->getInputPin<5>("ID_EX_RS2"));
    const auto word = l.split(getInputPin<32>("IN_INSTRUCTION"));
    const auto cls = classify(l, word);
    // The float registers: written at commit from writeback.
    const auto wb_word = l.split(getInputPin<32>("F_MEM_WB_INSTRUCTION"));
    const auto wb_cls = classify(l, wb_word);
    const auto ex_mem_word = l.split(getInputPin<32>("F_EX_MEM_INSTRUCTION"));
    const auto ex_mem_cls = classify(l, ex_mem_word);
    registers_ = b.add(circuit::families::FloatRegisterFile, "FLOAT_REGISTERS");
    l.wire(getInputPin("CLK"), registers_->getInputPin("CLK"));
    l.wire(getInputPin("RST"), registers_->getInputPin("RST"));
    l.wire(l.land({getInputPin("F_WB_COMMIT"), wb_cls.float_destination}), registers_->getInputPin("WE"));
    l.wire(getInputPin<5>("MEM_WB_RD"), registers_->getInputPin<5>("WADDR"));
    l.wire(getInputPin<32>("MEM_WB_VALUE"), registers_->getInputPin<32>("WDATA"));
    const V fields[3] = {slice(word, 15, 5), slice(word, 20, 5), slice(word, 27, 5)};
    for (int i = 0; i < 3; ++i) l.drive(fields[i], registers_->getInputPin<5>("RADDR" + std::to_string(i + 1)));
    // Forwarding: EX/MEM first, then MEM/WB, then the register file.
    const auto ex_mem_rd = l.split(getInputPin<5>("EX_MEM_RD"));
    const auto mem_wb_rd = l.split(getInputPin<5>("MEM_WB_RD"));
    const auto ex_mem_float = l.land({getInputPin("EX_MEM_VALID"), ex_mem_cls.float_destination});
    const auto mem_wb_float = l.land({getInputPin("MEM_WB_VALID"), wb_cls.float_destination});
    const auto ex_mem_value = l.split(getInputPin<32>("EX_MEM_VALUE"));
    const auto mem_wb_value = l.split(getInputPin<32>("MEM_WB_VALUE"));
    const auto not_ready = l.inv(getInputPin("EX_MEM_RESULT_READY"));
    V operands[3];
    P pending[3];
    for (int i = 0; i < 3; ++i) {
        const auto from_ex_mem = l.land({ex_mem_float, l.equal({fields[i], ex_mem_rd})});
        const auto from_mem_wb = l.land({mem_wb_float, l.equal({fields[i], mem_wb_rd})});
        const auto file = l.split(registers_->getOutputPin<32>("RDATA" + std::to_string(i + 1)));
        const auto late = l.mux({from_mem_wb, file, mem_wb_value});
        operands[i] = l.mux({from_ex_mem, late, ex_mem_value});
        pending[i] = l.land({from_ex_mem, not_ready});
    }
    // Which float registers this instruction reads.
    const auto f_unit = l.lor({cls.op_fp, cls.fused});
    const auto reads1 = l.land({f_unit, l.inv(cls.int_source)});
    const auto reads2 = l.any({f_unit, cls.fsw});
    const auto waits = l.any({l.land({pending[0], reads1}), l.land({pending[1], reads2}), l.land({pending[2], cls.fused})});
    // Control: as MExecutionControl.
    const auto control = l.split(getInputPin<32>("IN_CONTROL"));
    const auto status = l.split(getInputPin<32>("IN_FETCH_STATUS"));
    const auto terminal = l.any({control[5], control[6], status[0], status[1]});
    const auto live = l.all({getInputPin("IN_VALID"), control[0], l.inv(terminal), l.inv(getInputPin("CANCEL"))});
    const auto eligible = l.land({live, f_unit});
    // fcsr (bits 7:5 frm, 4:0 fflags).
    fcsr_ = b.add(circuit::families::registerWord(8), "FCSR");
    const auto fcsr = l.split(fcsr_->getOutputPinDynamic("Q"));
    l.wire(getInputPin("CLK"), fcsr_->getInputPin("CLK"));
    l.wire(getInputPin("RST"), fcsr_->getInputPin("RST"));
    // The arithmetic.
    auto unit = b.add(circuit::families::FloatExecuteUnit, "FLOAT_UNIT");
    for (auto n : {"CLK", "RST", "CANCEL", "TAKE"}) l.wire(getInputPin(n), unit->getInputPin(n));
    l.wire(l.land({eligible, l.inv(waits)}), unit->getInputPin("START"));
    l.wire(getInputPin<32>("IN_INSTRUCTION"), unit->getInputPin<32>("INSTRUCTION"));
    l.drive(slice(fcsr, 5, 3), unit->getInputPin<3>("FRM"));
    l.drive(operands[0], unit->getInputPin<32>("FA"));
    l.drive(operands[1], unit->getInputPin<32>("FB"));
    l.drive(operands[2], unit->getInputPin<32>("FC"));
    const auto int_operand = l.split(forward->getOutputPin<32>("VALUE_A"));
    l.drive(int_operand, unit->getInputPin<32>("XA"));
    const auto f_wait = l.land({eligible, l.inv(unit->getOutputPin("DONE"))});
    const auto store_wait = l.all({live, cls.fsw, pending[1]});
    // CSR instructions on fflags (1), frm (2), fcsr (3).
    const auto csr_live = l.land({live, cls.csr});
    const auto csr_number = slice(word, 20, 2);
    const auto is_fflags = fieldIs(l, csr_number, 0, 2, 1), is_frm = fieldIs(l, csr_number, 0, 2, 2);
    V old_value = V(fcsr.begin(), fcsr.end());
    V fflags_value = slice(fcsr, 0, 5);
    while (fflags_value.size() < 8) fflags_value.push_back(l.bit(false));
    V frm_value = slice(fcsr, 5, 3);
    while (frm_value.size() < 8) frm_value.push_back(l.bit(false));
    old_value = l.mux({is_fflags, old_value, fflags_value});
    old_value = l.mux({is_frm, old_value, frm_value});
    // The operand: rs1's value, or the 5-bit immediate for the I forms.
    V operand = slice(int_operand, 0, 8);
    V immediate = slice(word, 15, 5);
    while (immediate.size() < 8) immediate.push_back(l.bit(false));
    operand = l.mux({word[14], operand, immediate});
    // funct3[1:0]: 1 write, 2 set, 3 clear.
    V written, set, cleared;
    for (size_t i = 0; i < 8; ++i) {
        written.push_back(operand[i]);
        set.push_back(l.lor({old_value[i], operand[i]}));
        cleared.push_back(l.land({old_value[i], l.inv(operand[i])}));
    }
    V field_new = l.mux({word[13], written, l.mux({word[12], set, cleared})});
    // Put the field back into fcsr.
    V csr_next;
    for (size_t i = 0; i < 8; ++i) {
        P bit = field_new[i];
        if (i < 5) bit = l.mux({is_frm, V{bit}, V{fcsr[i]}})[0];                       // frm leaves fflags
        else {
            const auto from_frm = field_new[i - 5];
            bit = l.mux({is_fflags, V{bit}, V{fcsr[i]}})[0];                            // fflags leaves frm
            bit = l.mux({is_frm, V{bit}, V{from_frm}})[0];
        }
        csr_next.push_back(bit);
    }
    // fcsr changes when the instruction leaves execute.
    const auto leaving = l.all({getInputPin("TAKE"), l.inv(getInputPin("EX_MEM_FLUSH"))});
    const auto flags = l.split(unit->getOutputPin<5>("FLAGS"));
    V accumulated;
    for (size_t i = 0; i < 8; ++i) accumulated.push_back(i < 5 ? l.lor({fcsr[i], flags[i]}) : fcsr[i]);
    l.drive(l.mux({cls.csr, accumulated, csr_next}), fcsr_->getInputPinDynamic("D"));
    const auto f_or_csr = l.lor({eligible, csr_live});
    l.wire(l.land({leaving, f_or_csr}), fcsr_->getInputPin("WE"));
    // Results.
    V csr_result = old_value;
    while (csr_result.size() < 32) csr_result.push_back(l.bit(false));
    const auto integer_result = l.split(integer->getOutputPin<32>("OUT_ALU_RESULT"));
    const auto with_f = l.mux({f_unit, integer_result, l.split(unit->getOutputPin<32>("RESULT"))});
    const auto result = l.mux({cls.csr, with_f, csr_result});
    const auto store = l.mux({cls.fsw, l.split(integer->getOutputPin<32>("OUT_STORE_DATA")), operands[1]});
    for (const auto& [n, p] : integer->getAllOutputPins()) {
        if (n == "OUT_ALU_RESULT") l.drive(result, getOutputPin<32>(n));
        else if (n == "OUT_STORE_DATA") l.drive(store, getOutputPin<32>(n));
        else if (n == "EXECUTION_WAIT") l.wire(l.any({p, f_wait, store_wait}), getOutputPin(n));
        else l.wire(p, getOutputPinDynamic(n));
    }
    l.finish();
}

std::array<uint32_t, 32> RV32IMFExecuteStage::floatRegisters() const {
    auto file = std::dynamic_pointer_cast<FloatRegisterFile>(registers_);
    if (!file) throw std::logic_error("float register file not built");
    return file->values();
}
uint32_t RV32IMFExecuteStage::fcsr() const { return fcsr_ ? knownBits(fcsr_->getOutputPinDynamic("Q")) : 0; }

RV32IMFFiveStageCore::RV32IMFFiveStageCore(std::string n, rv32i::PredictionConfig prediction)
    : IOComponent(std::move(n), corePins), prediction_(prediction) { prediction_.validate(); }

namespace circuit::families {
extern const ComponentFamily RV32IMFExecuteStageArrayMultiplier;
}

void RV32IMFFiveStageCore::buildInternals(ComponentBuilder& b) {
    const auto& parameters = b.getBuildContext() ? b.getBuildContext()->parameters() : circuit::ParameterMap{};
    const bool array = rv32im::arrayMultiplier(parameters);
    rv32i::detail::FiveStageFamilies f{circuit::families::RV32IMFDecodeStage,
        array ? circuit::families::RV32IMFExecuteStageArrayMultiplier : circuit::families::RV32IMFExecuteStage,
        circuit::families::RV32IMPipelineCoordinator,
        [](IOComponent& root, ComponentBuilder&, circuit::detail::StructuralWiring& w, const rv32i::detail::FiveStageNodes& n) {
            for (auto p : {"CLK", "RST", "ENABLE"}) w.connect(root.getInputPin(p), n.execute->getInputPin(p));
            auto cancel = w.reduce("M_CANCEL", {n.memory->getOutputPin("PRETERMINAL"), n.parts.writeback->getOutputPin("TERMINAL"),
                                                n.parts.status->getOutputPin("HALTED"), n.parts.status->getOutputPin("TRAPPED")}, false);
            w.connect(cancel, n.execute->getInputPin("CANCEL"));
            w.connect(n.coordinator->getOutputPin("EX_MEM_WRITE"), n.execute->getInputPin("TAKE"));
            w.connect(n.coordinator->getOutputPin("EX_MEM_FLUSH"), n.execute->getInputPin("EX_MEM_FLUSH"));
            w.connect(n.execute->getOutputPin("EXECUTION_WAIT"), n.coordinator->getInputPin("EXECUTION_WAIT"));
            w.connect(n.coordinator->getOutputPin("EXECUTION_STALL"), root.getOutputPin("EXECUTION_STALL"));
            w.connect(n.ex_mem->getOutputPinDynamic("Q_INSTRUCTION"), n.execute->getInputPinDynamic("F_EX_MEM_INSTRUCTION"));
            w.connect(n.parts.retirement->getOutputPinDynamic("Q_INSTRUCTION"), n.execute->getInputPinDynamic("F_MEM_WB_INSTRUCTION"));
            w.connect(n.parts.writeback->getOutputPin("COMMIT_VALID"), n.execute->getInputPin("F_WB_COMMIT"));
        }};
    f.overlapped_fetch = rv32im::overlappedFetch(parameters);
    auto p = rv32i::detail::buildFiveStageBlueprint(*this, b, prediction_, f);
    retirement_ = p.retirement; decode_ = p.decode; writeback_ = p.writeback; status_ = p.status;
    for (const auto& child : getChildren())
        if (child->getName() == "EXECUTE") execute_ = std::dynamic_pointer_cast<IOComponent>(child);
}
rv32i::RV32IArchitecturalState RV32IMFFiveStageCore::snapshotPipelineState(uint32_t pc) const {
    return rv32i::detail::snapshotFiveStage({retirement_, decode_, writeback_, status_}, pc);
}
RV32IRetirementObservation RV32IMFFiveStageCore::pendingRetirement() const {
    return rv32i::observeRetirementPacket(*retirement_, writeback_->getOutputPin("TERMINAL")->getValue() == LogicValue::HIGH);
}
std::array<uint32_t, 32> RV32IMFFiveStageCore::floatRegisters() const {
    auto stage = std::dynamic_pointer_cast<RV32IMFExecuteStage>(execute_);
    if (!stage) throw std::logic_error("RV32IMF execute stage not built");
    return stage->floatRegisters();
}
uint32_t RV32IMFFiveStageCore::fcsr() const {
    auto stage = std::dynamic_pointer_cast<RV32IMFExecuteStage>(execute_);
    return stage ? stage->fcsr() : 0;
}

namespace circuit::families {
const ComponentFamily FloatRegisterFile{"rv32f.register-file", ::FloatRegisterFile::TypeName, registerFilePins,
                                        structuralFactory<::FloatRegisterFile>()};
const ComponentFamily RV32IMFDecodeControl{"rv32imf.decode-control", RV32IMFDecodeControlUnit::TypeName, controlPins,
                                           structuralFactory<RV32IMFDecodeControlUnit>()};
const ComponentFamily RV32IMFDecodeStage{"rv32imf.pipeline.stage.decode", ::RV32IMFDecodeStage::TypeName, decodePins,
                                         structuralFactory<::RV32IMFDecodeStage>()};
const ComponentFamily RV32IMFExecuteStage{"rv32imf.pipeline.stage.execute", ::RV32IMFExecuteStage::TypeName, executePins,
    [](const std::string& n, const std::shared_ptr<BuildContext>& c) { return Component::createWithContext<::RV32IMFExecuteStage>(c, n, false); }};
const ComponentFamily RV32IMFExecuteStageArrayMultiplier{"rv32imf.pipeline.stage.execute-array-multiplier", ::RV32IMFExecuteStage::TypeName, executePins,
    [](const std::string& n, const std::shared_ptr<BuildContext>& c) { return Component::createWithContext<::RV32IMFExecuteStage>(c, n, true); }};
const ComponentFamily RV32IMFFiveStageCore{"rv32imf.core.educational-five-stage", ::RV32IMFFiveStageCore::TypeName, corePins,
    [](const std::string& n, const std::shared_ptr<BuildContext>& c) {
        return Component::createWithContext<::RV32IMFFiveStageCore>(c, n, c ? rv32i::predictionConfig(rv32im::predictionParameters(c->parameters()))
                                                                              : rv32i::PredictionConfig{});
    }};
}

namespace rv32imf {
void registerCore(circuit::ComponentCatalog& c) {
    using circuit::registration::registerStructural;
    registerStructural(c, circuit::families::FloatRegisterFile, "RV32IMFCoreTest", "clock-boundary");
    registerStructural(c, circuit::families::RV32IMFDecodeControl, "RV32IMFCoreTest", "stable-after-settle", {}, {}, "known-binary");
    registerStructural(c, circuit::families::RV32IMFDecodeStage, "RV32IMFCoreTest", "clock-boundary", {}, {"register-state-view"}, "known-binary");
    registerStructural(c, circuit::families::RV32IMFExecuteStage, "RV32IMFCoreTest", "clock-boundary", {}, {}, "known-binary");
    registerStructural(c, circuit::families::RV32IMFExecuteStageArrayMultiplier, "RV32IMFCoreTest", "clock-boundary", {}, {}, "known-binary");
    registerStructural(c, circuit::families::RV32IMFFiveStageCore, "RV32IMFCoreTest", "instruction-commit", rv32im::supportsCoreParameters,
                       {"rv32i-pipeline-state-view", "rv32i-retirement-view"}, "known-binary");
}
}
