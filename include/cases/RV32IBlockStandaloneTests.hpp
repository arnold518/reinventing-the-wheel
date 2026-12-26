#pragma once

#include "harness/ComponentTestModel.hpp"

class RV32IDecodeControlUnitTest
    : public circuit::test::ComponentScenarioTest {
public:
    RV32IDecodeControlUnitTest();
};

class RV32IExecutionControlStatusUnitTest
    : public circuit::test::ComponentScenarioTest {
public:
    RV32IExecutionControlStatusUnitTest();
};
