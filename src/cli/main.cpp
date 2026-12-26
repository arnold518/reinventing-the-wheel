#include "cases/CaseRegistry.hpp"
#include "suite/Suite.hpp"
#include <iostream>
#include <string_view>
#ifndef __EMSCRIPTEN__
#include "Commands.hpp"
#endif

// The project's one command-line program: every case and every measurement.
namespace {
struct Measure {
    std::string_view name;
    int (*run)(int, char**);
    std::string_view about;
};
// The WebAssembly build of this program only runs cases.
const std::vector<Measure> MEASURES{
#ifndef __EMSCRIPTEN__
    {"rv32i", measureRV32I, "a program on an RV32I core (chapter 4)"},
    {"system", measureSystem, "a guest program on a computer system (chapter 5)"},
    {"accelerator", measureAccelerator, "a program on the matrix unit's machine (chapter 6)"},
    {"float", measureFloat, "float costs, numerics and programs (chapter 7)"},
    {"gpu", measureGpu, "kernels, latencies and clocks of the GPU (chapter 8)"},
    {"caches", measureCaches, "address traces through the caches (section 3.8)"},
#endif
};

int usage() {
    std::cerr << "circuitsim list                      names of every case (cases/*.json)\n"
                 "circuitsim check CASE                run one case; exit status 0 if it passes\n"
                 "circuitsim measure WHAT [options]    measure one configuration, as JSON; WHAT is\n";
    for (const auto& m : MEASURES)
        std::cerr << "    " << m.name << std::string(14 - m.name.size(), ' ') << m.about << '\n';
    std::cerr << "tools/experiments/run.py runs whole experiments.\n";
    return 2;
}

int check(const std::string& name) {
    const auto test = circuit::cases::create(name);
    if (test) return test->run() ? 0 : 1;
    std::cerr << "Unknown case: " << name << " (circuitsim list prints them)\n";
    return 2;
}
}  // namespace

int main(int argc, char** argv) {
    const std::string_view command = argc > 1 ? argv[1] : "";
    if (command == "list" || command == "check") useTestSuite();
    if (command == "list" && argc == 2) {
        for (const auto& name : circuit::cases::names()) std::cout << name << '\n';
        return 0;
    }
    if (command == "check" && argc == 3) return check(argv[2]);
    if (command == "measure" && argc > 2)
        for (const auto& m : MEASURES)
            if (m.name == argv[2]) return m.run(argc - 2, argv + 2);
    return usage();
}
