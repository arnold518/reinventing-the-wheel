#include <bit>
#include "analysis/DelayTwin.hpp"
#include "TimingGraph.hpp"
#include "components/IOComponent.hpp"
#include "basic/PinBase.hpp"
#include "modules/basic/DFlipFlop.hpp"
#include "modules/basic/DFlipFlopTiming.hpp"
#include "modules/memory/DigitalMemory.hpp"
#include "simulator/StateArchive.hpp"
#include <algorithm>
#include <typeinfo>
#include <unordered_map>
#include <unordered_set>

namespace circuit::analysis {
namespace {
using namespace detail::timing;

// Values while timing: 0, 1, 2 for X or Z, and 3 for a bit this list cannot
// work out because it comes from a leaf that is not a gate. Such a bit is
// timed by that leaf's own delays; only its value is left open.
constexpr uint8_t UNKNOWN = 2, OPAQUE = 3;
// Every change of an input walks the whole list; whole cores stay on their
// tables. Counted are the nodes walked: zero-delay wiring is passed through.
constexpr size_t LARGEST_TWIN = 60000;
// The graph is first built whole; a part far beyond the limit is refused before that.
constexpr size_t LARGEST_GRAPH = 4 * LARGEST_TWIN;
// How many of a leaf's latest input bits have every value tried (2^n evaluations).
constexpr size_t LEAF_BITS_TRIED = 6;


class GateTwin final : public circuit::DelayTwin {
public:
    struct Gate { Kind kind; int a, b; Tick delay; uint8_t constant; };
    // A flip-flop: where its data and reset arrive and its outputs leave.
    struct Flop { int d = -1, reset = -1, q = -1, q_bar = -1; Tick launch = 0; };
    struct Memory final : State {
        std::vector<uint64_t> dirty_words;
        std::vector<uint8_t> value, held;   // every node after the last change; the bit of each flip-flop
        std::vector<Tick> time, held_since;
        uint8_t clock = UNKNOWN;
        bool started = false, answered = true;
    };
    std::vector<Gate> gates;                 // by node
    std::vector<int> order;                  // gates that are computed, inputs first
    std::vector<std::vector<int>> input_nodes, output_nodes;
    std::vector<Flop> flops;
    // One output pin of a leaf that is not a gate (Gate::a is its index). It
    // follows each input that reaches it by that delay. A memory primitive
    // that describes itself also gives its value and the inputs deciding it.
    struct Leaf {
        struct Input { std::string name; int first; unsigned width; Tick delay; bool reaches; };
        std::shared_ptr<const circuit::memory_device::Primitive> part;
        std::string output;
        std::vector<int> nodes;        // the output's bits
        std::vector<Input> inputs;
    };
    std::vector<Leaf> leaves;
    int clock_input = -1;
    std::vector<uint32_t> fanout_offsets_,fanout_nodes_;
    bool incremental_ready_=false;
    void prepareIncremental() {
        // Leaves retain the original whole-list evaluation contract.
        if(flops.empty()||!leaves.empty())return;
        fanout_offsets_.assign(gates.size()+1,0);
        for(int node:order){
            const auto& gate=gates[node];
            if(gate.a>=0)++fanout_offsets_[gate.a+1];
            if(gate.b>=0&&gate.b!=gate.a)++fanout_offsets_[gate.b+1];
        }
        for(size_t i=1;i<fanout_offsets_.size();++i)fanout_offsets_[i]+=fanout_offsets_[i-1];
        fanout_nodes_.resize(fanout_offsets_.back());auto cursor=fanout_offsets_;
        for(uint32_t rank=0;rank<order.size();++rank){
            const auto& gate=gates[order[rank]];
            if(gate.a>=0)fanout_nodes_[cursor[gate.a]++]=rank;
            if(gate.b>=0&&gate.b!=gate.a)fanout_nodes_[cursor[gate.b]++]=rank;
        }
        incremental_ready_=true;
    }

    // Every bit of one leaf output. With all inputs at 0 or 1 a leaf that
    // describes itself is final once the inputs deciding it are; otherwise
    // it waits for every input that reaches it.
    static void settleLeaf(const Leaf& leaf, std::vector<uint8_t>& value, std::vector<Tick>& time) {
        using namespace circuit::memory_device;
        bool open = !leaf.part, binary = true;
        Tick all = NEVER;
        for (const auto& input : leaf.inputs) {
            if (!input.reaches) continue;
            for (unsigned bit = 0; bit < input.width; ++bit) {
                const uint8_t level = value[input.first + bit];
                open = open || level == OPAQUE;
                binary = binary && level < UNKNOWN;
                if (time[input.first + bit] != NEVER) all = std::max(all, time[input.first + bit] + input.delay);
            }
        }
        Primitive::Values in, out;
        Primitive::Deciders deciders;
        if (!open) {
            for (const auto& input : leaf.inputs) {
                auto& bits = in[input.name];
                bits.resize(input.width);
                for (unsigned bit = 0; bit < input.width; ++bit) {
                    const uint8_t level = value[input.first + bit];
                    bits[bit] = level == 0 ? LogicValue::LOW : level == 1 ? LogicValue::HIGH : LogicValue::UNKNOWN;
                }
            }
            open = !leaf.part->settled(in, out, deciders) || !out.contains(leaf.output) || out[leaf.output].size() != leaf.nodes.size();
        }
        Tick at = all;
        if (!open && binary) if (const auto decided = deciders.find(leaf.output); decided != deciders.end() && !decided->second.empty()) {
            at = NEVER;
            for (const auto& input : leaf.inputs) if (input.reaches && decided->second.contains(input.name))
                for (unsigned bit = 0; bit < input.width; ++bit)
                    if (time[input.first + bit] != NEVER) at = std::max(at, time[input.first + bit] + input.delay);
        }
        // Bit by bit: an output bit that comes out the same whatever the
        // latest input bits are does not wait for them. The input bits are
        // taken latest first, and every value of the ones taken so far is
        // tried; the first group that can change the bit is the one it waits for.
        std::vector<Tick> by_bit(leaf.nodes.size(), at);
        if (!open && binary) {
            struct Late { Tick at; LogicValue* bit; Tick delay; };
            std::vector<Late> late;
            for (const auto& input : leaf.inputs) if (input.reaches)
                for (unsigned bit = 0; bit < input.width; ++bit)
                    late.push_back({time[input.first + bit], &in[input.name][bit], input.delay});
            std::sort(late.begin(), late.end(), [](const Late& a, const Late& b) { return a.at > b.at; });
            const Primitive::Values final_in = in;
            const auto final_out = out[leaf.output];
            std::vector<uint8_t> waits(leaf.nodes.size(), 0);
            std::vector<Tick> found(leaf.nodes.size(), NEVER);
            size_t taken = 0;
            bool complete = true;
            while (taken < late.size()) {
                size_t group = taken;
                Tick delay = 0;
                while (group < late.size() && late[group].at == late[taken].at) delay = std::max(delay, late[group++].delay);
                const Tick group_at = late[taken].at == NEVER ? NEVER : late[taken].at + delay;
                if (group > LEAF_BITS_TRIED) {
                    // Too many to try: whatever is still undecided waits for this group.
                    for (size_t bit = 0; bit < waits.size(); ++bit) if (!waits[bit]) { waits[bit] = 1; found[bit] = group_at; }
                    complete = false;
                    break;
                }
                taken = group;
                std::vector<uint8_t> moves(waits.size(), 0);
                for (size_t code = 0; code < (size_t(1) << taken); ++code) {
                    for (size_t index = 0; index < taken; ++index) *late[index].bit = (code >> index) & 1 ? LogicValue::HIGH : LogicValue::LOW;
                    Primitive::Values tried;
                    Primitive::Deciders unused;
                    if (!leaf.part->settled(in, tried, unused) || tried[leaf.output].size() != final_out.size()) { complete = false; break; }
                    for (size_t bit = 0; bit < moves.size(); ++bit) moves[bit] |= tried[leaf.output][bit] != final_out[bit];
                }
                if (!complete) {
                    for (size_t bit = 0; bit < waits.size(); ++bit) if (!waits[bit]) { waits[bit] = 1; found[bit] = group_at; }
                    break;
                }
                for (size_t bit = 0; bit < waits.size(); ++bit) if (!waits[bit] && moves[bit]) { waits[bit] = 1; found[bit] = group_at; }
            }
            in = final_in;
            // A bit no input can change never moves.
            for (size_t bit = 0; bit < by_bit.size(); ++bit) by_bit[bit] = std::min(by_bit[bit], found[bit]);
        }
        for (size_t bit = 0; bit < leaf.nodes.size(); ++bit) {
            if (leaf.nodes[bit] < 0) continue;
            const auto level = open ? LogicValue::UNKNOWN : out[leaf.output][bit];
            value[leaf.nodes[bit]] = open ? OPAQUE : level == LogicValue::LOW ? 0 : level == LogicValue::HIGH ? 1 : UNKNOWN;
            time[leaf.nodes[bit]] = by_bit[bit];
        }
    }

    void saveState(const State* state, circuit::state::Writer& out) const override {
        const auto& m = dynamic_cast<const Memory&>(*state);
        out.size(m.dirty_words.size());
        for (auto word : m.dirty_words) out.u64(word);
        out.bytes(m.value);
        out.bytes(m.held);
        out.size(m.time.size());
        for (auto tick : m.time) out.i64(static_cast<int64_t>(tick));
        out.size(m.held_since.size());
        for (auto tick : m.held_since) out.i64(static_cast<int64_t>(tick));
        out.u8(m.clock);
        out.boolean(m.started);
        out.boolean(m.answered);
    }
    void restoreState(State* state, circuit::state::Reader& in) const override {
        auto& m = dynamic_cast<Memory&>(*state);
        m.dirty_words.assign(in.size(), 0);
        for (auto& word : m.dirty_words) word = in.u64();
        // Saved between changes, so no gate is waiting; a save from before
        // wiring was passed through has more words.
        if (incremental_ready_) m.dirty_words.assign((order.size() + 63) / 64, 0);
        m.value = in.bytes();
        m.held = in.bytes();
        in.expectSize(m.held, flops.size(), "gate-list flip-flops");
        m.time.assign(in.size(), 0);
        for (auto& tick : m.time) tick = static_cast<Tick>(in.i64());
        m.held_since.assign(in.size(), 0);
        for (auto& tick : m.held_since) tick = static_cast<Tick>(in.i64());
        in.expectSize(m.held_since, flops.size(), "gate-list flip-flop times");
        m.clock = in.u8();
        m.started = in.boolean();
        m.answered = in.boolean();
    }
    std::unique_ptr<State> start() const override {
        if (flops.empty()) return nullptr;
        auto memory = std::make_unique<Memory>();
        memory->held.assign(flops.size(), UNKNOWN);
        memory->held_since.assign(flops.size(), NEVER);
        return memory;
    }

    bool settle(State* state, long long now, const std::vector<std::vector<LogicValue>>& values,
                const std::vector<std::vector<long long>>& changed, std::vector<long long>& settled,
                std::vector<std::vector<uint8_t>>& result) const override {
        thread_local std::vector<uint8_t> full_value;
        thread_local std::vector<Tick> full_time;
        const auto code = [](LogicValue level) { return uint8_t(level == LogicValue::LOW ? 0 : level == LogicValue::HIGH ? 1 : UNKNOWN); };
        auto* memory = static_cast<Memory*>(state);
        auto& value=memory?memory->value:full_value;
        auto& time=memory?memory->time:full_time;
        const bool incremental=memory&&memory->started&&incremental_ready_;
        bool answered = true;
        if (memory) {
            const uint8_t clock = clock_input >= 0 ? code(values[clock_input][0]) : UNKNOWN;
            // A falling clock edge alone moves nothing: the last answer stands.
            if (memory->started && memory->clock == 1 && clock == 0) {
                bool alone = true;
                for (size_t pin = 0; alone && pin < changed.size(); ++pin) if (int(pin) != clock_input)
                    for (const auto at : changed[pin]) alone = alone && at != now;
                if (alone) { memory->clock = clock; return memory->answered; }
            }
            if (memory->started && clock == UNKNOWN && memory->clock != UNKNOWN) {
                // An unknown clock may or may not have been an edge.
                for (size_t flop = 0; flop < flops.size(); ++flop) if (memory->held[flop] != UNKNOWN) {
                    memory->held[flop] = UNKNOWN;
                    memory->held_since[flop] = now + flops[flop].launch;
                }
                answered = false;
            }
            if (memory->started && memory->clock == 0 && clock == 1) for (size_t flop = 0; flop < flops.size(); ++flop) {
                // The edge takes what stood at the data input before this
                // change, if it had been quiet for the setup time.
                const auto& f = flops[flop];
                const uint8_t reset = f.reset >= 0 ? memory->value[f.reset] : 0;
                const bool quiet = memory->time[f.d] == NEVER || memory->time[f.d] + Tick(circuit::dflipflop_timing::setup()) <= now;
                const uint8_t next = reset == 0 ? (quiet ? std::min(memory->value[f.d], UNKNOWN) : UNKNOWN) : reset == 1 ? 0 : UNKNOWN;
                // An unknown bit may switch at any edge: its outputs are timed
                // from this edge too, not only when the held value changes.
                if (next != memory->held[flop] || next == UNKNOWN) { memory->held[flop] = next; memory->held_since[flop] = now + f.launch; }
            }
            memory->clock = clock;
        }
        if(!incremental){
            value.resize(gates.size());time.resize(gates.size());
            for(size_t node=0;node<gates.size();++node){value[node]=gates[node].constant;time[node]=NEVER;}
            if(memory&&incremental_ready_){memory->dirty_words.assign((order.size()+63)/64,0);}
        }
        const auto notify=[&](int node){
            if(incremental)for(uint32_t at=fanout_offsets_[node];at<fanout_offsets_[node+1];++at){
                const auto rank=fanout_nodes_[at];
                memory->dirty_words[rank/64]|=uint64_t(1)<<(rank%64);
            }
        };
        const auto assign=[&](int node,uint8_t next,Tick at){
            const bool changed=value[node]!=next||time[node]!=at;
            value[node]=next;time[node]=at;if(changed)notify(node);
        };
        for (size_t pin = 0; pin < input_nodes.size(); ++pin) for (size_t bit = 0; bit < input_nodes[pin].size(); ++bit) {
            const int node = input_nodes[pin][bit];
            if (node < 0) continue;
            assign(node,code(values[pin][bit]),changed[pin][bit]);
        }
        if (memory) for (size_t flop = 0; flop < flops.size(); ++flop) {
            const auto& f = flops[flop];
            const uint8_t held = memory->held[flop];
            if(f.q>=0)assign(f.q,held,memory->held_since[flop]);
            if(f.q_bar>=0)assign(f.q_bar,held>1?UNKNOWN:1-held,memory->held_since[flop]);
        }
        const auto later = [](Tick at, Tick delay) { return at == NEVER ? NEVER : at + delay; };
        thread_local std::vector<uint8_t> leaf_done;
        leaf_done.assign(leaves.size(), 0);
        // Incremental calls visit only gates whose inputs changed, in
        // topological order (ordered 64-bit dirty masks); first calls,
        // stateless twins and twins with leaves evaluate every gate.
        size_t position=0;
        while(true){
            int node;
            if(incremental){
                while(position<memory->dirty_words.size()&&!memory->dirty_words[position])++position;
                if(position==memory->dirty_words.size())break;
                const auto bit=std::countr_zero(memory->dirty_words[position]);
                memory->dirty_words[position]&=memory->dirty_words[position]-1;
                node=order[position*64+bit];
            }else{
                if(position==order.size())break;
                node=order[position++];
            }
            const auto previous=incremental?value[node]:uint8_t(0);
            const auto previous_time=incremental?time[node]:NEVER;
            const auto& gate = gates[node];
            if (gate.kind == Kind::Hub) {
                if (!leaf_done[gate.a]) settleLeaf(leaves[gate.a], value, time);
                leaf_done[gate.a] = 1;
                continue;
            }
            const uint8_t a = value[gate.a], b = gate.b >= 0 ? value[gate.b] : a;
            const Tick ta = time[gate.a], tb = gate.b >= 0 ? time[gate.b] : ta;
            // An unknown result is open only if nothing but leaves made it unknown.
            const uint8_t unknown = (a == UNKNOWN || b == UNKNOWN) ? UNKNOWN : OPAQUE;
            // An input at the controlling value decides the output alone, from
            // the moment it is final. Otherwise the output waits for both.
            const auto decided = [&](uint8_t controlling) {
                if (a == controlling && b == controlling) return later(std::min(ta, tb), gate.delay);
                if (a == controlling) return later(ta, gate.delay);
                if (b == controlling) return later(tb, gate.delay);
                return later(std::max(ta, tb), gate.delay);
            };
            switch (gate.kind) {
            case Kind::Buf: value[node] = a; time[node] = later(ta, gate.delay); break;
            case Kind::Not: value[node] = a > 1 ? a : 1 - a; time[node] = later(ta, gate.delay); break;
            case Kind::And: case Kind::Nand: {
                const uint8_t out = (a == 0 || b == 0) ? 0 : (a == 1 && b == 1) ? 1 : unknown;
                value[node] = gate.kind == Kind::And || out > 1 ? out : 1 - out;
                time[node] = decided(0);
                break;
            }
            case Kind::Or: case Kind::Nor: {
                const uint8_t out = (a == 1 || b == 1) ? 1 : (a == 0 && b == 0) ? 0 : unknown;
                value[node] = gate.kind == Kind::Or || out > 1 ? out : 1 - out;
                time[node] = decided(1);
                break;
            }
            default: // Xor
                value[node] = (a > 1 || b > 1) ? unknown : a ^ b;
                time[node] = later(std::max(ta, tb), gate.delay);
            }
            if(incremental&&(value[node]!=previous||time[node]!=previous_time))notify(node);
        }
        if (memory) {
            // A reset in progress is outside what the flip-flop's timing was measured for.
            for (size_t flop = 0; flop < flops.size(); ++flop) {
                const uint8_t reset = flops[flop].reset >= 0 ? value[flops[flop].reset] : 0;
                if (reset == 0) continue;
                answered = false;
                const uint8_t next = reset == 1 ? 0 : UNKNOWN;
                if (next != memory->held[flop] || next == UNKNOWN) { memory->held[flop] = next; memory->held_since[flop] = now; }
            }
            memory->started = true;
            memory->answered = answered;
        }
        settled.assign(output_nodes.size(), NEVER);
        result.resize(output_nodes.size());
        for (size_t pin = 0; pin < output_nodes.size(); ++pin) {
            result[pin].resize(output_nodes[pin].size());
            for (size_t bit = 0; bit < output_nodes[pin].size(); ++bit) {
                const int node = output_nodes[pin][bit];
                settled[pin] = std::max<long long>(settled[pin], time[node]);
                result[pin][bit] = value[node];
            }
        }
        return answered;
    }
};
} // namespace

std::shared_ptr<const circuit::DelayTwin> buildDelayTwin(const std::shared_ptr<Component>& root, std::string* why) {
    const auto no = [&](const std::string& reason) { if (why) *why = reason; return nullptr; };
    const auto part = std::dynamic_pointer_cast<IOComponent>(root);
    if (!part) return no("not a part with pins");
    GraphRequest request;
    request.check_clocks = false;
    Graph graph;
    std::vector<std::string> diagnostics;
    if (!buildGraph(root, request, graph, diagnostics)) return no(diagnostics.empty() ? "no timing graph" : diagnostics.front());
    if (graph.has_loop) return no("a loop");
    if (!graph.parts.empty()) return no("a memory endpoint inside");
    for (const auto& hub : graph.hubs) if (hub.launch != NEVER) return no("a leaf with a clock that is not a flip-flop");
    if (graph.self_timed || graph.clock_inputs.size() > 1) return no("more than one clock, or a part that times itself");
    if (graph.nodes.size() > LARGEST_GRAPH) return no(std::to_string(graph.nodes.size()) + " graph nodes");
    auto twin = std::make_shared<GateTwin>();
    const auto flops_of = [&](size_t index) -> GateTwin::Flop& {
        if (twin->flops.size() <= index) twin->flops.resize(index + 1);
        return twin->flops[index];
    };
    // The flip-flops, found by the pins the graph keeps for them: an output
    // that only launches, a data input that is captured, a reset held low.
    std::unordered_map<const Component*, size_t> flop_of;
    const auto flop = [&](const PinBase* pin) -> GateTwin::Flop* {
        const auto owner = pin ? pin->getOwner() : nullptr;
        if (!owner || typeid(*owner) != typeid(DFlipFlop)) return nullptr;
        return &flops_of(flop_of.emplace(owner.get(), flop_of.size()).first->second);
    };
    twin->gates.reserve(graph.nodes.size());
    std::unordered_set<int> root_inputs;
    for (const auto& [name, pin] : part->getAllInputPins())
        if (const auto first = graph.first_bit.find(pin.get()); first != graph.first_bit.end())
            for (unsigned bit = 0; bit < pin->getWidth(); ++bit) root_inputs.insert(first->second + int(bit));
    for (size_t index = 0; index < graph.nodes.size(); ++index) {
        const auto& node = graph.nodes[index];
        if (node.kind == Kind::Part) return no("a memory endpoint inside");
        const bool source = node.kind == Kind::Stable || node.kind == Kind::Source;
        const bool leaf = node.kind == Kind::Hub;
        if (!source && !leaf && node.a < 0) return no("a gate without inputs");
        twin->gates.push_back({node.kind, leaf ? node.owner : node.a, leaf ? -1 : node.b, source ? 0 : node.delay,
                               uint8_t(node.constant == 0 || node.constant == 1 ? node.constant : UNKNOWN)});
        if (node.kind != Kind::Source || root_inputs.contains(int(index))) continue;
        // A changing bit that is not an input must be a flip-flop's output.
        auto* owner = flop(node.pin);
        if (!owner) {
            // An input pin nothing drives never changes; any other source is
            // a part with state this list cannot follow.
            if (node.pin && node.pin->getType() == PinType::OUTPUT) return no("stored state that is not a plain flip-flop");
            continue;
        }
        const auto name = node.pin->getName();
        (name == "Q" ? owner->q : owner->q_bar) = int(index);
        owner->launch = node.delay;
    }
    if (!graph.groups.empty()) for (const auto& [node, setup] : graph.groups.front().endpoints) {
        auto* owner = flop(graph.nodes[node].pin);
        if (!owner) return no("a captured input that is not a flip-flop's");
        owner->d = node;
    }
    for (const auto& [node, held, name] : graph.required) {
        auto* owner = flop(graph.nodes[node].pin);
        if (!owner || held != 0) return no("a held input that is not a flip-flop's reset");
        owner->reset = node;
    }
    for (const auto& f : twin->flops) if (f.d < 0) return no("a flip-flop without a data input in the graph");
    if (!twin->flops.empty()) {
        if (graph.clock_inputs.size() != 1) return no("flip-flops without one clock input");
    }
    // One entry per leaf output, with the leaf's inputs as the graph numbers them.
    twin->leaves.resize(graph.hubs.size());
    for (size_t index = 0; index < graph.nodes.size(); ++index) {
        const auto& node = graph.nodes[index];
        if (node.kind != Kind::Hub) continue;
        auto& leaf = twin->leaves[node.owner];
        const auto owner = node.pin ? std::dynamic_pointer_cast<IOComponent>(node.pin->getOwner()) : nullptr;
        if (!owner) return no("a leaf output without an owner");
        if (leaf.nodes.empty()) {
            leaf.output = node.pin->getName();
            leaf.nodes.assign(node.pin->getWidth(), -1);
            leaf.part = std::dynamic_pointer_cast<const circuit::memory_device::Primitive>(owner);
            const auto& arcs = graph.hubs[node.owner].inputs;
            for (const auto& [name, pin] : owner->getAllInputPins()) {
                const auto first = graph.first_bit.find(pin.get());
                if (first == graph.first_bit.end()) { leaf.part.reset(); continue; }
                GateTwin::Leaf::Input input{name, first->second, static_cast<unsigned>(pin->getWidth()), 0, false};
                for (const auto& [in, delay] : arcs) if (in >= input.first && in < input.first + int(input.width)) {
                    input.reaches = true;
                    input.delay = std::max(input.delay, delay);
                }
                leaf.inputs.push_back(std::move(input));
            }
            // Every timed arc must be one of the leaf's own input pins.
            size_t reached = 0;
            for (const auto& input : leaf.inputs) if (input.reaches) reached += input.width;
            if (reached != arcs.size()) return no("a leaf timed from something other than its input pins");
        }
        if (node.bit < leaf.nodes.size()) leaf.nodes[node.bit] = int(index);
    }
    for (const int node : graph.order) {
        const auto kind = graph.nodes[node].kind;
        if (kind != Kind::Stable && kind != Kind::Source) twin->order.push_back(node);
    }
    const auto pins = [&](const std::map<std::string, std::shared_ptr<PinBase>>& all, std::vector<std::pair<std::string, size_t>>& names,
                          std::vector<std::vector<int>>& nodes, bool must_exist) {
        for (const auto& [name, pin] : all) {
            names.emplace_back(name, pin->getWidth());
            auto& bits = nodes.emplace_back(pin->getWidth(), -1);
            const auto first = graph.first_bit.find(pin.get());
            if (first == graph.first_bit.end()) { if (must_exist) return false; continue; }
            for (size_t bit = 0; bit < bits.size(); ++bit) bits[bit] = first->second + int(bit);
        }
        return true;
    };
    pins(part->getAllInputPins(), twin->inputs, twin->input_nodes, false);
    if (!twin->flops.empty()) {
        for (size_t pin = 0; pin < twin->inputs.size(); ++pin) if (twin->inputs[pin].first == graph.clock_inputs.front()) twin->clock_input = int(pin);
        if (twin->clock_input < 0 || twin->inputs[twin->clock_input].second != 1) return no("a clock that is not a one-bit input");
    }
    if (!pins(part->getAllOutputPins(), twin->outputs, twin->output_nodes, true)) return no("an output outside the graph");
    // An input the graph treats as a constant would hide its changes.
    for (const auto& bits : twin->input_nodes) for (const int node : bits)
        if (node >= 0 && graph.nodes[node].kind != Kind::Source && twin->flops.empty()) return no("an input the graph holds constant");
    // A zero-delay buffer (a Rewire, or a word gate's split and join) gives
    // its input's value at its input's time, so a gate may read that input
    // directly. Such a buffer stays in the list only where something other
    // than a gate reads it: an output, a flip-flop or a leaf.
    {
        std::vector<uint8_t> root_input(twin->gates.size(), 0);
        for (const auto& bits : twin->input_nodes) for (const int node : bits) if (node >= 0) root_input[node] = 1;
        const auto passes = [&](int node) {
            return node >= 0 && !root_input[node] && twin->gates[node].kind == Kind::Buf && twin->gates[node].delay == 0;
        };
        const auto through = [&](int node) {
            while (passes(node)) node = twin->gates[node].a;
            return node;
        };
        std::vector<uint8_t> read(twin->gates.size(), 0);
        const auto keep = [&](int node) { if (node >= 0) read[node] = 1; };
        for (const auto& bits : twin->output_nodes) for (const int node : bits) keep(node);
        for (const auto& f : twin->flops) { keep(f.d); keep(f.reset); }
        for (const auto& leaf : twin->leaves) for (const auto& input : leaf.inputs)
            for (unsigned bit = 0; bit < input.width; ++bit) keep(input.first + int(bit));
        for (const int node : twin->order) {
            auto& gate = twin->gates[node];
            if (gate.kind == Kind::Hub) continue;
            gate.a = through(gate.a);
            if (gate.b >= 0) gate.b = through(gate.b);
        }
        std::erase_if(twin->order, [&](int node) { return passes(node) && !read[node]; });
    }
    if (twin->order.size() > LARGEST_TWIN) return no(std::to_string(twin->order.size()) + " gate nodes");
    if (why) *why = std::to_string(twin->order.size()) + " gate nodes";
    twin->prepareIncremental();
    // Values are exact for plain gates only: no flip-flops, and no leaf (a
    // memory primitive may hold state the list does not see).
    twin->exact_values = twin->flops.empty() && twin->leaves.empty();
    std::unordered_map<int, std::pair<int, int>> input_bit;
    for (size_t pin = 0; pin < twin->input_nodes.size(); ++pin)
        for (size_t bit = 0; bit < twin->input_nodes[pin].size(); ++bit)
            if (twin->input_nodes[pin][bit] >= 0) input_bit.emplace(twin->input_nodes[pin][bit], std::pair<int, int>(int(pin), int(bit)));
    twin->wired.resize(twin->output_nodes.size());
    for (size_t pin = 0; pin < twin->output_nodes.size(); ++pin) {
        twin->wired[pin].assign(twin->output_nodes[pin].size(), {-1, -1});
        for (size_t bit = 0; bit < twin->output_nodes[pin].size(); ++bit) {
            int node = twin->output_nodes[pin][bit];
            while (node >= 0 && !input_bit.contains(node) && twin->gates[node].kind == Kind::Buf && twin->gates[node].delay == 0)
                node = twin->gates[node].a;
            if (const auto found = input_bit.find(node); found != input_bit.end()) twin->wired[pin][bit] = found->second;
        }
    }
    return twin;
}

} // namespace circuit::analysis
