#pragma once
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

// The file a long measurement continues from (`--save FILE`): written every
// few minutes and on SIGTERM or SIGINT, always as a complete file. A run that
// finds the file continues from it. The save itself names the program, options
// and machine it belongs to and is refused by any other; the experiment runner
// also keeps the program file it was made with.
class SaveFile {
public:
    // Exit status of a run that saved and stopped: neither passed nor failed.
    static constexpr int STOPPED = 75;
    struct Stopped {};

    SaveFile(std::filesystem::path path, std::chrono::seconds interval);
    // From `--save FILE [--save-every SECONDS]`; null without --save.
    static std::unique_ptr<SaveFile> fromOptions(const std::string& path, const std::string& interval);

    // The save to continue from, or null.
    std::shared_ptr<const std::vector<uint8_t>> existing() const;
    // Asked at every cycle: a stop was requested, or the interval has passed.
    bool due();
    // Replaces the file; throws Stopped when a stop was requested.
    void write(uint64_t cycle, const std::vector<uint8_t>& save);

private:
    std::filesystem::path path_;
    std::chrono::seconds interval_;
    std::chrono::steady_clock::time_point last_ = std::chrono::steady_clock::now();
    unsigned asked_ = 0;
};
