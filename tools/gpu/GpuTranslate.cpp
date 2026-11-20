// gpu_translate: PTX to the GPU's machine code (Part III stage 7).
//
//   gpu_translate [--volta] [--kernel NAME] [--words] FILE.ptx
//
// Prints each kernel's assembly (the PTX lines as comments), its shared and
// local memory sizes and register count; --words also prints the encoded
// 128-bit words. Pascal-style binary unless --volta.
#include "gpu/PtxTranslator.hpp"

#include <cstdio>
#include <fstream>
#include <iostream>
#include <sstream>

using namespace circuit::gpu;

int main(int argc, char **argv) {
    TranslateOptions opt;
    std::string file, only;
    bool words = false;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--volta") opt.binary = Binary::Volta;
        else if (a == "--kernel" && i + 1 < argc) only = argv[++i];
        else if (a == "--words") words = true;
        else if (!a.empty() && a[0] != '-') file = a;
        else {
            std::cerr << "usage: gpu_translate [--volta] [--kernel NAME] [--words] FILE.ptx\n";
            return 2;
        }
    }
    if (file.empty()) {
        std::cerr << "usage: gpu_translate [--volta] [--kernel NAME] [--words] FILE.ptx\n";
        return 2;
    }
    std::ifstream in(file);
    if (!in) {
        std::cerr << "cannot read " << file << "\n";
        return 1;
    }
    std::stringstream text;
    text << in.rdbuf();
    try {
        const ptx::Module m = ptx::parse(text.str());
        for (const auto &k : m.kernels) {
            if (!only.empty() && k.name != only) continue;
            const TranslatedKernel t = translate(k, opt);
            std::cout << t.assembly;
            std::cout << "// " << t.program.instructions.size() << " instructions, " << t.registers << " registers, " << t.predicates
                      << " predicates, shared " << t.sharedBytes << " bytes, local " << t.localBytesPerThread << " bytes per thread\n";
            if (words)
                for (const auto &w : t.program.words()) {
                    char buf[48];
                    std::snprintf(buf, sizeof buf, "%016llx_%016llx\n", (unsigned long long)w.hi, (unsigned long long)w.lo);
                    std::cout << buf;
                }
            std::cout << "\n";
        }
    } catch (const std::exception &e) {
        std::cerr << e.what() << "\n";
        return 1;
    }
    return 0;
}
