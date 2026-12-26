#pragma once

#include "simulator/SimulationTest.hpp"
#include <functional>
#include <memory>
#include <string>
#include <vector>

// A case is one run that checks itself. cases/*.json defines each one: its
// name, kind, contracts, labels, time limit and place in the menu. C++ only
// adds how to build it. See docs/reference/cases.md.
namespace circuit::cases {

enum class CaseKind { Infrastructure, Semantic, Integration, TruthTable, Sequential, Memory, Program };

// How to build the case that cases/*.json calls `name`.
struct CaseFactory {
    std::string name;
    std::function<std::unique_ptr<SimulationTest>()> create;
};

struct Case {
    std::string name;
    std::string logical_test_id;
    CaseKind kind = CaseKind::Infrastructure;
    std::vector<std::string> contract_ids;  // the contracts this case checks
    std::string scenario_id;
    std::vector<std::string> labels;
    bool visualizable = false;              // offered by the visualizer
    std::function<std::unique_ptr<SimulationTest>()> create;
};

// Adds the factories that only a check program links (tests/cpp/suite). Call
// it before the registry is first used.
using CaseSource = void (*)(std::vector<CaseFactory>&);
void addCaseSource(CaseSource source);

const char* toString(CaseKind kind);
// Every case that this program can build, in the order of the definitions.
const std::vector<Case>& all();
// Defined cases that this program has no factory for.
std::vector<std::string> withoutFactory();
std::unique_ptr<SimulationTest> create(const std::string& name);
std::vector<std::string> names();

}  // namespace circuit::cases
