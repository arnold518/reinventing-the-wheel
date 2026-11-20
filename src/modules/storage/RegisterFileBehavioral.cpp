#include "RegisterFileBehavioral.hpp"
#include "simulator/Simulator.hpp"
#include "simulator/SignalTrace.hpp"
#include "simulator/StateArchive.hpp"
#include <algorithm>

namespace circuit::storage {
namespace {
// The read multiplexer tree. With every address bit known each mux passes
// its selected input on unchanged (stored bits are 0, 1 or X), so the word
// is the addressed register itself; only an address with an unknown bit
// walks the tree.
std::vector<LogicValue> readWord(const std::vector<std::vector<LogicValue>>& registers,const std::vector<LogicValue>& address) {
    size_t index=0;bool known=true;
    for(size_t bit=0;bit<address.size()&&known;++bit){
        if(address[bit]==LogicValue::HIGH)index|=size_t{1}<<bit;
        else if(address[bit]!=LogicValue::LOW)known=false;
    }
    if(known&&index<registers.size())return registers[index];
    auto level=registers;
    for(size_t stage=0;level.size()>1;++stage) {
        std::vector<std::vector<LogicValue>> next(level.size()/2,std::vector<LogicValue>(level.front().size()));
        for(size_t pair=0;pair<next.size();++pair)for(size_t bit=0;bit<next[pair].size();++bit)
            next[pair][bit]=logic_values::mux2(level[2*pair][bit],level[2*pair+1][bit],address[stage]);
        level=std::move(next);
    }
    return level.front();
}
}
RegisterFileBehavioral::RegisterFileBehavioral(std::string name,size_t width,size_t count,RegisterFileConfig c)
    :BasicComponent(std::move(name),1,registerFile(width,count,c).pinInitializer()),width_(width),config_(c),
     type_(registerFile(width,count,c).typeName()),registers_(count,std::vector<LogicValue>(width,LogicValue::UNKNOWN)) {
    if(c.hardwire_zero)registers_[0].assign(width,LogicValue::LOW);
    record(0);
}
void RegisterFileBehavioral::evaluate(SimulationTime time,Simulator& sim) {
    // Only a reset that is not plainly low or a rising edge can change a
    // register (the rule in register_values::step); otherwise no copy.
    const auto reset=getInputValue("RST"),clock=getInputValue("CLK");
    const bool may_change=reset!=LogicValue::LOW||(previous_clock_==LogicValue::LOW&&clock==LogicValue::HIGH);
    Snapshot before;
    if(may_change)before=registers_;
    register_values::step(registers_,previous_clock_,reset,clock,getInputValue("REG_WRITE"),
                         getInputPinDynamic("RD_ADDR")->getValueAsVector(),getInputPinDynamic("WRITE_DATA")->getValueAsVector(),config_.hardwire_zero);
    if(may_change&&registers_!=before) {
        if(auto* trace=SignalTraceSubscription::observer(sim))trace->registersChanged(time,shared_from_this(),registers_);
        if(!sim.isHistoryRecordingEnabled())history_.clear();else record(time);
    }
    for(auto port:{"RS1","RS2"})
        _updateOutputWireDynamic(sim,std::string(port)+"_DATA",readWord(registers_,getInputPinDynamic(std::string(port)+"_ADDR")->getValueAsVector()),time);
}
void RegisterFileBehavioral::record(SimulationTime time) {
    if(!history_.empty()&&time<history_.back().first)history_.clear();
    if(!history_.empty()&&time==history_.back().first)history_.back().second=registers_;
    else if(history_.empty()||history_.back().second!=registers_)history_.emplace_back(time,registers_);
}
RegisterFileBehavioral::Snapshot RegisterFileBehavioral::getRegisterStateAtTime(SimulationTime time)const {
    if(history_.empty())return registers_;
    auto upper=std::upper_bound(history_.begin(),history_.end(),time,[](auto t,const auto& entry){return t<entry.first;});
    return upper==history_.begin()?history_.front().second:(--upper)->second;
}
void RegisterFileBehavioral::saveOwnState(circuit::state::Writer& out)const{
    out.size(registers_.size());
    for(const auto& word:registers_)out.logic(word);
    out.logic(previous_clock_);
}
void RegisterFileBehavioral::restoreOwnState(circuit::state::Reader& in){
    const auto count=registers_.size();
    registers_.assign(in.size(),{});
    for(auto& word:registers_){word=in.logicList();in.expectSize(word,width_,"register file word");}
    in.expectSize(registers_,count,"register file");
    previous_clock_=in.logic();
}
// Viewing history restarts at the restored registers.
void RegisterFileBehavioral::stateRestored(SimulationTime now,const Simulator& sim){
    history_.clear();
    if(sim.isHistoryRecordingEnabled())history_.emplace_back(now,registers_);
}
}
