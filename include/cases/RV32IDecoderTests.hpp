#pragma once

#include "harness/ComponentTestModel.hpp"
#include "harness/TestHelpers.hpp"
#include <string>

class RV32IDecoderTest : public StandaloneVerificationTest {
public:
    std::string getTestName() const override;

protected:
    void verifyResults() override;
};

class RV32IBitPatternMatcherTest
    : public circuit::test::ComponentScenarioTest {
public:
    RV32IBitPatternMatcherTest();
    bool run() override;
};
