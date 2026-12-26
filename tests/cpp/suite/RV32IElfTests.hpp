#pragma once

#include "harness/TestHelpers.hpp"

class RV32IElfLoaderTest : public StandaloneVerificationTest {
protected:
    std::string getTestName() const override;
    void verifyResults() override;
};
