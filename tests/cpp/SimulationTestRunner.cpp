#include "cases/CaseRegistry.hpp"
#include "suite/Suite.hpp"
#include <iostream>
#include <memory>
#include <string>

namespace {
void printUsage(const char* executable_name) {
    std::cerr << "Usage: " << executable_name << " <test-name>\n";
    std::cerr << "Available tests:\n";
    for (const auto& name : circuit::cases::names()) {
        std::cerr << "  " << name << "\n";
    }
}
}

int main(int argc, char** argv) {
    useTestSuite();
    if (argc != 2) {
        printUsage(argv[0]);
        return 2;
    }

    std::string test_name = argv[1];
    if (test_name == "--list") {
        for (const auto& name : circuit::cases::names()) {
            std::cout << name << '\n';
        }
        return 0;
    }
    auto test = circuit::cases::create(test_name);
    if (!test) {
        std::cerr << "Unknown test: " << test_name << "\n";
        printUsage(argv[0]);
        return 2;
    }

    return test->run() ? 0 : 1;
}
