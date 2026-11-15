#include "modules/rv32i/RV32IMemoryRequest.hpp"
#include "modules/memory/MemoryController.hpp"
#include "modules/memory/MemoryStructuralBuilder.hpp"
#include "modules/memory/FlipFlopCell.hpp"
#include "modules/utility/BitAdapter.hpp"
#include "modules/utility/Rewire.hpp"
#include "modules/utility/Constant.hpp"
#include "../memory/MemoryHandshakeWiring.hpp"
#include "RV32IMemoryRequestModel.hpp"
#include "basic/LogicValueHelpers.hpp"
#include "components/BasicComponent.hpp"
#include "components/Component.hpp"
#include "modules/storage/RegisterBehavioral.hpp"
#include <array>
#include <tuple>

using namespace circuit;
using circuit::detail::StructuralWiring;

namespace {
// The requester compares all tag bits, not just the current PC's low bits.
// Keep the repeated XOR/reduction network in its own expandable block.
class RV32IRequestTagMatch : public IOComponent {
public:
    explicit RV32IRequestTagMatch(std::string name)
        : IOComponent(std::move(name), [](IOComponent* s) {
            s->addPin<32>("CURRENT", PinType::INPUT);
            s->addPin<32>("SAVED", PinType::INPUT);
            s->addPin("CHANGED", PinType::OUTPUT);
        }) {}
    const char* getTypeName() const override { return "RV32IRequestTagMatch"; }
    void buildInternals(ComponentBuilder& b) override {
        StructuralWiring w(b);
        auto current = b.addNewComponent<BitSplitter<32>>("CURRENT_TAG");
        auto saved = b.addNewComponent<BitSplitter<32>>("SAVED_TAG");
        w.connect(getInputPin<32>("CURRENT"), current->getInputPin<32>("IN"));
        w.connect(getInputPin<32>("SAVED"), saved->getInputPin<32>("IN"));
        std::vector<StructuralWiring::PinPtr> current_bits, saved_bits;
        for (size_t i = 0; i < 32; ++i) {
            current_bits.push_back(current->getOutputPin("OUT_" + std::to_string(i)));
            saved_bits.push_back(saved->getOutputPin("OUT_" + std::to_string(i)));
        }
        // One XORGate<32>; the OR tree (a reduction) stays per bit.
        const auto differences = w.gateBits(circuit::word::GateKind::Xor, "TAG_DIFFERENT", current_bits, saved_bits);
        auto changed = w.reduce("TAG_CHANGED", differences, false);
        w.connect(changed, getOutputPin("CHANGED"));
        w.finish();
    }
};
}

void rv32i::memoryRequestPins(IOComponent* s, const std::string& p) {
    for (auto n : {"REQ_VALID", "RSP_READY"}) s->addPin(p+n, PinType::OUTPUT);
    s->addPin<3>(p+"REQ_OP", PinType::OUTPUT);
    for (auto n : {"REQ_ADDR", "REQ_WRITE_DATA"}) s->addPin<32>(p+n, PinType::OUTPUT);
    s->addPin<4>(p+"REQ_WRITE_MASK", PinType::OUTPUT);
    for (auto n : {"REQ_READY", "RSP_VALID"}) s->addPin(p+n, PinType::INPUT);
    s->addPin<32>(p+"RSP_READ_DATA", PinType::INPUT);
    s->addPin<3>(p+"RSP_STATUS", PinType::INPUT);
}

namespace {
circuit::PinInitializer requesterPins(bool read_only, bool address_is_tag) {
    return [read_only, address_is_tag](IOComponent* s) {
        for (auto n : {"CLK", "RST", "ISSUE", "TAKE"}) s->addPin(n, PinType::INPUT);
        if (!address_is_tag) s->addPin<32>("TAG", PinType::INPUT);
        s->addPin<32>("ADDR", PinType::INPUT);
        if (!read_only) {
            s->addPin<32>("WRITE_DATA", PinType::INPUT);
            s->addPin<3>("OP", PinType::INPUT);
            s->addPin<4>("WRITE_MASK", PinType::INPUT);
        }
        for (auto n : {"DONE", "FAULT"}) s->addPin(n, PinType::OUTPUT);
        s->addPin<32>("READ_DATA", PinType::OUTPUT);
        rv32i::memoryRequestPins(s, "BUS_");
    };
}

// The requester as one part. It evaluates the gate-level form's own handshake
// logic and registers by their four-state rules, so an unknown input leaves X
// exactly where the gates hold X. (The behavioral cores keep the same rule as
// plain numbers in rv32i::MemoryRequestState.)
class RV32IMemoryRequestBehavioral final : public BasicComponent {
public:
    RV32IMemoryRequestBehavioral(std::string name, bool read_only, bool address_is_tag)
        : BasicComponent(std::move(name), 1, requesterPins(read_only, address_is_tag)),
          read_only_(read_only), address_is_tag_(address_is_tag) {}
    const char* getTypeName() const override {
        return read_only_ && address_is_tag_ ? "RV32IFetchRequest" : RV32IMemoryRequest::TypeName;
    }
    void evaluate(SimulationTime time, Simulator& simulator) override {
        using namespace circuit::logic_values;
        const auto reset = getInputValue("RST"), clock = getInputValue("CLK");
        const auto running = notGate(reset);
        const auto issue = sanitizeBit(getInputValue("ISSUE")), take = sanitizeBit(getInputValue("TAKE"));
        const auto request_ready = sanitizeBit(getInputValue("BUS_REQ_READY"));
        const auto response_valid = sanitizeBit(getInputValue("BUS_RSP_VALID"));
        const auto current = getInputPin<32>(address_is_tag_ ? "ADDR" : "TAG")->getValueAsVector();
        struct Nets { LogicValue start, valid, ready, done, busy, sent, abandoned; };
        const auto nets = [&] {
            const auto start = andGate(andGate(issue, notGate(busy_)), running);
            auto mismatch = LogicValue::LOW;
            const auto& saved = words_[address_is_tag_ ? 2 : 0];
            for (size_t bit = 0; bit < 32; ++bit) mismatch = orGate(mismatch, xorGate(current[bit], saved[bit]));
            const auto discard = andGate(busy_, orGate(abandoned_, mismatch));
            const auto sending = andGate(orGate(busy_, issue), notGate(sent_));
            const auto valid = andGate(sending, running);
            const auto accepted = andGate(valid, request_ready);
            const auto consume = orGate(take, discard);
            const auto response_running = andGate(orGate(sent_, sending), running);
            const auto unfinished = notGate(andGate(andGate(response_running, response_valid), consume));
            return Nets{start, valid, andGate(response_running, consume),
                        andGate(andGate(andGate(orGate(sent_, accepted), response_valid), notGate(discard)), running),
                        andGate(orGate(busy_, start), unfinished), andGate(orGate(sent_, accepted), unfinished),
                        andGate(andGate(busy_, discard), unfinished)};
        };
        const auto before = nets();
        const bool edge = previous_clock_ == LogicValue::LOW && clock == LogicValue::HIGH;
        for (size_t index = 0; index < WORDS; ++index) {
            if (!present(index)) continue;
            auto previous = previous_clock_;
            registerStep(words_[index], previous, reset, clock, before.start, getInputPinDynamic(INPUTS[index])->getValueAsVector());
        }
        const auto state = [&](LogicValue& bit, LogicValue next) {
            if (reset == LogicValue::HIGH) bit = LogicValue::LOW;
            else if (reset != LogicValue::LOW) bit = bit == LogicValue::LOW ? LogicValue::LOW : LogicValue::UNKNOWN;
            else if (edge) bit = next;
        };
        state(busy_, before.busy); state(sent_, before.sent); state(abandoned_, before.abandoned);
        previous_clock_ = clock;

        const auto now = nets();
        _updateOutputWire(simulator, "BUS_REQ_VALID", now.valid, time);
        _updateOutputWire(simulator, "BUS_RSP_READY", now.ready, time);
        _updateOutputWire(simulator, "DONE", now.done, time);
        for (size_t index = 1; index < WORDS; ++index) {
            const auto name = std::string("BUS_REQ_") + INPUTS[index];
            if (!present(index)) {
                _updateOutputWireDynamic(simulator, name, std::vector<LogicValue>(
                    words_[index].size(), index == 4 ? LogicValue::HIGH : LogicValue::LOW), time);
                continue;
            }
            auto value = getInputPinDynamic(INPUTS[index])->getValueAsVector();
            for (size_t bit = 0; bit < value.size(); ++bit) value[bit] = mux2(sanitizeBit(value[bit]), words_[index][bit], busy_);
            _updateOutputWireDynamic(simulator, name, value, time);
        }
        auto fault = LogicValue::LOW;
        for (const auto bit : getInputPin<3>("BUS_RSP_STATUS")->getValueAsVector())
            fault = orGate(fault, bit);
        _updateOutputWire(simulator, "FAULT", fault, time);
        _updateOutputWire<32>(simulator, "READ_DATA", getInputPin<32>("BUS_RSP_READ_DATA")->getValueAsVector(), time);
    }
private:
    // The request registers: tag, operation, address, write data, write mask.
    static constexpr size_t WORDS = 5;
    static constexpr const char* INPUTS[WORDS] = {"TAG", "OP", "ADDR", "WRITE_DATA", "WRITE_MASK"};
    bool present(size_t index) const { return index == 0 ? !address_is_tag_ : index == 2 || !read_only_; }
    bool read_only_, address_is_tag_;
    LogicValue busy_ = LogicValue::UNKNOWN, sent_ = LogicValue::UNKNOWN, abandoned_ = LogicValue::UNKNOWN;
    std::array<std::vector<LogicValue>, WORDS> words_{
        std::vector<LogicValue>(32, LogicValue::UNKNOWN), std::vector<LogicValue>(3, LogicValue::UNKNOWN),
        std::vector<LogicValue>(32, LogicValue::UNKNOWN), std::vector<LogicValue>(32, LogicValue::UNKNOWN),
        std::vector<LogicValue>(4, LogicValue::UNKNOWN)};
    LogicValue previous_clock_ = LogicValue::UNKNOWN;
};
}

namespace circuit::families {
const ComponentFamily RV32IMemoryRequest{
    "rv32i.memory-request", ::RV32IMemoryRequest::TypeName, requesterPins(false, false),
    [](const std::string& name, const std::shared_ptr<BuildContext>& context) {
        return Component::createWithContext<::RV32IMemoryRequest>(context, name);
    },
    [](const std::string& name, const std::shared_ptr<BuildContext>& context) {
        return Component::createWithContext<RV32IMemoryRequestBehavioral>(context, name, false, false);
    }};
}

RV32IMemoryRequest::RV32IMemoryRequest(std::string name, bool read_only, bool address_is_tag, bool overlapped, bool behind_router)
    : IOComponent(std::move(name), [read_only, address_is_tag, overlapped](IOComponent* s) {
          requesterPins(read_only, address_is_tag)(s);
          if (overlapped) { s->addPin<32>("NEXT_ADDR", PinType::INPUT); s->addPin("ADVANCE", PinType::INPUT); }
      }),
      read_only_(read_only), address_is_tag_(address_is_tag), overlapped_(overlapped), behind_router_(behind_router) {
    if (overlapped && !(read_only && address_is_tag)) throw std::invalid_argument("Only a fetch requester overlaps");
}

// The overlapped fetch requester (§ 6.3). The same three state bits as the
// plain one; in addition, when the answer of a request accepted in an
// earlier cycle is taken (TAKE) while the core advances its PC (ADVANCE),
// a new request for NEXT_ADDR is offered in that same cycle. A pipelined
// router takes it at the edge it hands over the answer, so fetches can
// follow each other every cycle. If the core's PC is not NEXT_ADDR after all
// (a redirect), the saved address differs and the answer is discarded, as
// for any stale fetch.
void RV32IMemoryRequest::buildOverlapped(ComponentBuilder& b) {
    StructuralWiring w(b);
    auto state = [&](const char* name) {
        auto cell = b.add(families::ClockedStateBit, name);
        for (auto p : {"CLK", "RST"}) w.connect(getInputPin(p), cell->getInputPin(p));
        return cell;
    };
    auto busy = state("BUSY"), sent = state("SENT"), abandoned = state("ABANDONED");
    const auto busy_q = busy->getOutputPin("Q"), sent_q = sent->getOutputPin("Q");
    auto running = w.invert("RUNNING", getInputPin("RST"));
    auto idle = w.invert("IDLE", busy_q);
    auto unsent = w.invert("UNSENT", sent_q);
    auto start = w.reduce("START", {getInputPin("ISSUE"), idle, running}, true);
    auto address = b.add(families::registerWord(32), "REQUEST_ADDR");
    for (auto p : {"CLK", "RST"}) w.connect(getInputPin(p), address->getInputPin(p));
    auto compare = b.addNewComponent<RV32IRequestTagMatch>("TAG_MATCH");
    w.connect(getInputPin<32>("ADDR"), compare->getInputPin<32>("CURRENT"));
    w.connect(address->getOutputPin<32>("Q"), compare->getInputPin<32>("SAVED"));
    auto discard = w.both("DISCARD", busy_q, w.either("STALE", abandoned->getOutputPin("Q"), compare->getOutputPin("CHANGED")));
    auto matching = w.invert("MATCHING", discard);
    auto sending = w.both("SENDING", w.either("REQUEST_PRESENT", busy_q, getInputPin("ISSUE")), unsent);
    auto valid = w.both("VALID", sending, running);
    auto consume = w.either("CONSUME", getInputPin("TAKE"), discard);
    auto response_running = w.both("RESPONSE_RUNNING", w.either("RESPONSE_PRESENT", sent_q, sending), running);
    auto finished = w.reduce("FINISHED", {response_running, getInputPin("BUS_RSP_VALID"), consume}, true);
    // The overlapped start: an answer of an earlier-accepted request is taken
    // and the PC advances.
    auto overlap = w.reduce("OVERLAP_START", {finished, sent_q, getInputPin("TAKE"), getInputPin("ADVANCE"),
                                              getInputPin("ISSUE"), running}, true);
    w.connect(w.either("CAPTURE", start, overlap), address->getInputPin("WE"));
    w.connect(memory_detail::payloadMux(b, w, "CAPTURE_ADDR", getInputPin<32>("ADDR"), getInputPin<32>("NEXT_ADDR"), sent_q),
              address->getInputPin<32>("D"));
    auto held = memory_detail::payloadMux(b, w, "SELECT_ADDR", getInputPin<32>("ADDR"), address->getOutputPin<32>("Q"), busy_q);
    // The address is chosen by the registered SENT bit, not by the late
    // overlap decision: while a request is in flight, the only request that
    // can be offered (and captured) is the overlapped one, for NEXT_ADDR; so
    // the address is ready early and only VALID waits for the answer.
    w.connect(memory_detail::payloadMux(b, w, "OFFER_ADDR", held, getInputPin<32>("NEXT_ADDR"), sent_q), getOutputPin<32>("BUS_REQ_ADDR"));
    auto offered = w.either("OFFERED", valid, overlap);
    auto ready_in = getInputPin("BUS_REQ_READY");
    auto accepted = w.both("ACCEPTED", valid, ready_in);
    auto accepted_next = w.both("ACCEPTED_NEXT", overlap, ready_in);
    auto unfinished = w.invert("UNFINISHED", finished);
    w.connect(w.either("NEXT_BUSY", w.both("KEEP_BUSY", w.either("BUSY_OR_START", busy_q, start), unfinished), overlap), busy->getInputPin("D"));
    w.connect(w.either("NEXT_SENT", w.both("KEEP_SENT", w.either("SENT_OR_ACCEPTED", sent_q, accepted), unfinished), accepted_next),
              sent->getInputPin("D"));
    w.connect(w.both("KEEP_ABANDONED", w.both("DISCARD_NEXT", busy_q, discard), unfinished), abandoned->getInputPin("D"));
    auto op = b.addNewComponent<ConstantValue<3>>("READ_OPERATION", 0);
    auto data = b.addNewComponent<ConstantValue<32>>("NO_WRITE_DATA", 0);
    auto mask = b.addNewComponent<ConstantValue<4>>("FULL_READ_MASK", 15);
    w.connect(op->getOutputPin<3>("OUT"), getOutputPin<3>("BUS_REQ_OP"));
    w.connect(data->getOutputPin<32>("OUT"), getOutputPin<32>("BUS_REQ_WRITE_DATA"));
    w.connect(mask->getOutputPin<4>("OUT"), getOutputPin<4>("BUS_REQ_WRITE_MASK"));
    // Behind a registered router (always so for the overlapped requester's
    // machines) an answer belongs to a request sent at an earlier edge.
    auto response = w.both("RESPONSE", sent_q, getInputPin("BUS_RSP_VALID"));
    w.connect(w.reduce("DONE_RUNNING", {response, matching, running}, true), getOutputPin("DONE"));
    w.connect(offered, getOutputPin("BUS_REQ_VALID"));
    w.connect(w.both("READY_RUNNING", response_running, consume), getOutputPin("BUS_RSP_READY"));
    auto status = b.addNewComponent<BitSplitter<3>>("STATUS");
    w.connect(getInputPin<3>("BUS_RSP_STATUS"), status->getInputPin<3>("IN"));
    w.connect(w.reduce("FAULT", {status->getOutputPin("OUT_0"), status->getOutputPin("OUT_1"), status->getOutputPin("OUT_2")}, false), getOutputPin("FAULT"));
    w.connect(getInputPin<32>("BUS_RSP_READ_DATA"), getOutputPin<32>("READ_DATA"));
    w.finish();
}

void RV32IMemoryRequest::buildInternals(ComponentBuilder& b) {
    if (overlapped_) { buildOverlapped(b); return; }
    StructuralWiring w(b);
    auto state = [&](const char* name) {
        auto cell = b.add(families::ClockedStateBit, name);
        for (auto p : {"CLK", "RST"}) w.connect(getInputPin(p), cell->getInputPin(p));
        return cell;
    };
    auto busy = state("BUSY"), sent = state("SENT"), abandoned = state("ABANDONED");
    auto running = w.invert("RUNNING", getInputPin("RST"));
    auto idle = w.invert("IDLE", busy->getOutputPin("Q"));
    auto unsent = w.invert("UNSENT", sent->getOutputPin("Q"));
    auto issue_idle = w.both("ISSUE_IDLE", getInputPin("ISSUE"), idle);
    auto start = w.both("START", issue_idle, running);
    std::shared_ptr<IOComponent> tag;
    for (auto [input, output, width] : std::vector<std::tuple<std::string,std::string,size_t>>{
            {"TAG","",32}, {"OP","REQ_OP",3}, {"ADDR","REQ_ADDR",32},
            {"WRITE_DATA","REQ_WRITE_DATA",32}, {"WRITE_MASK","REQ_WRITE_MASK",4}}) {
        if (address_is_tag_ && input == "TAG") continue;
        if (read_only_ && (input == "OP" || input == "WRITE_DATA" || input == "WRITE_MASK")) continue;
        auto reg = b.add(families::registerWord(width), "REQUEST_"+input);
        for (auto p : {"CLK", "RST"}) w.connect(getInputPin(p), reg->getInputPin(p));
        w.connect(start, reg->getInputPin("WE"));
        w.connect(getInputPinDynamic(input), reg->getInputPinDynamic("D"));
        if (output.empty() || (address_is_tag_ && input == "ADDR")) tag=reg;
        else w.connect(memory_detail::payloadMux(b,w,"SELECT_"+input,getInputPinDynamic(input),reg->getOutputPinDynamic("Q"),busy->getOutputPin("Q")),getOutputPinDynamic("BUS_"+output));
        if (address_is_tag_ && input == "ADDR")
            w.connect(memory_detail::payloadMux(b,w,"SELECT_"+input,getInputPinDynamic(input),reg->getOutputPinDynamic("Q"),busy->getOutputPin("Q")),getOutputPin<32>("BUS_REQ_ADDR"));
    }
    if (read_only_) {
        auto op = b.addNewComponent<ConstantValue<3>>("READ_OPERATION", 0);
        auto data = b.addNewComponent<ConstantValue<32>>("NO_WRITE_DATA", 0);
        auto mask = b.addNewComponent<ConstantValue<4>>("FULL_READ_MASK", 15);
        w.connect(op->getOutputPin<3>("OUT"), getOutputPin<3>("BUS_REQ_OP"));
        w.connect(data->getOutputPin<32>("OUT"), getOutputPin<32>("BUS_REQ_WRITE_DATA"));
        w.connect(mask->getOutputPin<4>("OUT"), getOutputPin<4>("BUS_REQ_WRITE_MASK"));
    }
    auto compare = b.addNewComponent<RV32IRequestTagMatch>("TAG_MATCH");
    w.connect(getInputPin<32>(address_is_tag_ ? "ADDR" : "TAG"), compare->getInputPin<32>("CURRENT"));
    w.connect(tag->getOutputPin<32>("Q"), compare->getInputPin<32>("SAVED"));
    auto mismatch = compare->getOutputPin("CHANGED");
    auto discard = w.both("DISCARD",busy->getOutputPin("Q"),w.either("STALE", abandoned->getOutputPin("Q"), mismatch));
    auto matching = w.invert("MATCHING", discard);
    auto sending = w.both("SENDING", w.either("REQUEST_PRESENT",busy->getOutputPin("Q"),getInputPin("ISSUE")), unsent);
    auto valid = w.both("VALID", sending, running);
    auto accepted = w.both("ACCEPTED", valid, getInputPin("BUS_REQ_READY"));
    auto consume = w.either("CONSUME", getInputPin("TAKE"), discard);
    auto eligible = behind_router_ ? sent->getOutputPin("Q") : w.either("RESPONSE_ELIGIBLE",sent->getOutputPin("Q"),accepted);
    // Prepare the independent request/response qualifications before the late
    // TAKE decision. Reassociation preserves all four-state gate values.
    auto response_present=w.either("RESPONSE_PRESENT",sent->getOutputPin("Q"),sending);
    auto response_running=w.both("RESPONSE_RUNNING",response_present,running);
    auto ready = w.both("READY_RUNNING", response_running, consume);
    auto can_finish=w.both("CAN_FINISH",response_running,getInputPin("BUS_RSP_VALID"));
    auto finished = w.both("FINISHED", can_finish, consume);
    auto unfinished = w.invert("UNFINISHED", finished);
    auto busy_next = w.either("BUSY_NEXT", busy->getOutputPin("Q"), start);
    auto sent_next = w.either("SENT_NEXT", sent->getOutputPin("Q"), accepted);
    auto discard_next = w.both("DISCARD_NEXT", busy->getOutputPin("Q"), discard);
    w.connect(w.both("KEEP_BUSY", busy_next, unfinished), busy->getInputPin("D"));
    w.connect(w.both("KEEP_SENT", sent_next, unfinished), sent->getInputPin("D"));
    w.connect(w.both("KEEP_ABANDONED", discard_next, unfinished), abandoned->getInputPin("D"));
    auto response = w.both("RESPONSE", eligible, getInputPin("BUS_RSP_VALID"));
    auto usable = w.both("USABLE", response, matching);
    w.connect(w.both("DONE_RUNNING", usable, running), getOutputPin("DONE"));
    w.connect(valid, getOutputPin("BUS_REQ_VALID"));
    w.connect(ready, getOutputPin("BUS_RSP_READY"));
    auto status = b.addNewComponent<BitSplitter<3>>("STATUS");
    w.connect(getInputPin<3>("BUS_RSP_STATUS"), status->getInputPin<3>("IN"));
    w.connect(w.reduce("FAULT", {status->getOutputPin("OUT_0"),status->getOutputPin("OUT_1"),status->getOutputPin("OUT_2")},false),getOutputPin("FAULT"));
    // Not a buffered response: the endpoint owns the data until it is taken.
    w.connect(getInputPin<32>("BUS_RSP_READ_DATA"), getOutputPin<32>("READ_DATA"));
    w.finish();
}
