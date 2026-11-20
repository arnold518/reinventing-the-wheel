// The size facts the documentation shows for a part's compact form, in one
// generated file (tools/timing/part-facts.generated.json): how many parts its
// gate-level form has, how many of them are (one-bit) gates, and how many
// bits it stores in flip-flops. tools/mkdocs_facts.py
// renders them next to the slowest proven path from the delay tables.
//
//   documentation_part_facts --write FILE CONTRACT[@KEY=VALUE,...] ...
//   documentation_part_facts --check FILE
//
// --write builds each named contract at gate level (every part structural)
// and merges its entry into FILE, keeping the other entries; --check builds
// every entry of FILE again and fails on any difference. Build one large
// part per run under a memory cap: a gate-level float unit can hold tens of
// thousands of parts.
#include "components/IOComponent.hpp"
#include "components/selection/BuiltinComponentCatalog.hpp"
#include "components/selection/StandardProfiles.hpp"
#include <fstream>
#include <iostream>
#include <map>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <string>

namespace {
struct Facts {
    size_t parts = 0, gates = 0, storage_bits = 0, wiring = 0;
};

size_t outputWidth(const std::shared_ptr<Component>& c) {
    size_t width = 0;
    if (auto io = std::dynamic_pointer_cast<IOComponent>(c))
        for (const auto& [name, pin] : io->getAllOutputPins()) width += pin->getWidth();
    return width;
}

void count(const std::shared_ptr<Component>& c, Facts& f) {
    ++f.parts;
    // A gate-level flip-flop is two gated latches; it holds one bit.
    if (std::string(c->getTypeName()) == "DFlipFlop") ++f.storage_bits;
    if (!c->getChildren().empty()) {
        for (const auto& child : c->getChildren()) count(child, f);
        return;
    }
    const std::string type = c->getTypeName();
    if (type.find("Gate") != std::string::npos || type == "Inverter" || type == "Buffer") {
        ++f.gates;
    } else if (type.find("Splitter") != std::string::npos || type.find("Joiner") != std::string::npos ||
               type.find("Rewire") != std::string::npos || type.find("Constant") != std::string::npos) {
        ++f.wiring;
    } else {
        // A leaf that is not a gate in a gate-level build is a storage cell
        // with its own measured contract (a state bit, a flip-flop cell).
        f.storage_bits += outputWidth(c) == 2 ? 1 : outputWidth(c);
    }
}

std::pair<std::string, circuit::ParameterMap> parse(const std::string& key) {
    circuit::ParameterMap parameters;
    const auto at = key.find('@');
    if (at == std::string::npos) return {key, parameters};
    std::stringstream rest(key.substr(at + 1));
    for (std::string kv; std::getline(rest, kv, ',');) {
        const auto eq = kv.find('=');
        if (eq == std::string::npos) throw std::invalid_argument("bad parameter in " + key);
        parameters[kv.substr(0, eq)] = kv.substr(eq + 1);
    }
    return {key.substr(0, at), parameters};
}

Facts measure(const std::string& key) {
    const auto [contract, parameters] = parse(key);
    auto built = circuit::builtinComponentCatalog().createRoot({contract, "GATES", parameters}, circuit::strictAllStructural());
    Facts f;
    count(built.root, f);
    return f;
}

std::string line(const std::string& key, const Facts& f) {
    std::ostringstream out;
    out << "  \"" << key << "\": {\"parts\": " << f.parts << ", \"gates\": " << f.gates
        << ", \"storage_bits\": " << f.storage_bits << ", \"wiring\": " << f.wiring << "}";
    return out.str();
}

std::map<std::string, std::string> read(const std::string& path) {
    std::map<std::string, std::string> entries;
    std::ifstream in(path);
    const std::regex entry(R"re(^  "([^"]+)": (\{.*\}),?$)re");
    for (std::string text; std::getline(in, text);) {
        std::smatch m;
        if (std::regex_match(text, m, entry)) entries[m[1]] = "  \"" + std::string(m[1]) + "\": " + std::string(m[2]);
    }
    return entries;
}

void write(const std::string& path, const std::map<std::string, std::string>& entries) {
    std::ofstream out(path);
    out << "{\n";
    size_t i = 0;
    for (const auto& [key, text] : entries) out << text << (++i < entries.size() ? ",\n" : "\n");
    out << "}\n";
}
}  // namespace

int main(int argc, char** argv) {
    try {
        if (argc < 3) throw std::invalid_argument("Usage: documentation_part_facts --write FILE CONTRACT... | --check FILE");
        const std::string mode = argv[1], path = argv[2];
        if (mode == "--write") {
            auto entries = read(path);
            for (int i = 3; i < argc; ++i) {
                const std::string key = argv[i];
                entries[key] = line(key, measure(key));
                std::cout << entries[key] << "\n";
            }
            write(path, entries);
            return 0;
        }
        if (mode == "--check") {
            size_t differences = 0;
            for (const auto& [key, text] : read(path)) {
                const auto fresh = line(key, measure(key));
                if (fresh != text) {
                    std::cerr << "differs: " << fresh << "\n  stored: " << text << "\n";
                    ++differences;
                }
            }
            if (differences) return 1;
            std::cout << "part facts match\n";
            return 0;
        }
        throw std::invalid_argument("first argument is --write or --check");
    } catch (const std::exception& e) {
        std::cerr << "documentation_part_facts: " << e.what() << "\n";
        return 1;
    }
}
