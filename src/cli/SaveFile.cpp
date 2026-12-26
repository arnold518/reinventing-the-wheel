#include "SaveFile.hpp"
#include <csignal>
#include <fcntl.h>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <unistd.h>

namespace {
volatile std::sig_atomic_t stop_requested = 0;
void requestStop(int) { stop_requested = 1; }
}

SaveFile::SaveFile(std::filesystem::path path, std::chrono::seconds interval) : path_(std::move(path)), interval_(interval) {
    std::signal(SIGTERM, requestStop);
    std::signal(SIGINT, requestStop);
}

std::unique_ptr<SaveFile> SaveFile::fromOptions(const std::string& path, const std::string& interval) {
    if (path.empty()) return nullptr;
    return std::make_unique<SaveFile>(path, std::chrono::seconds(interval.empty() ? 300 : std::stoul(interval)));
}

std::shared_ptr<const std::vector<uint8_t>> SaveFile::existing() const {
    if (!std::filesystem::exists(path_)) return nullptr;
    std::ifstream in(path_, std::ios::binary);
    auto bytes = std::make_shared<const std::vector<uint8_t>>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    if (in.bad() || bytes->empty()) throw std::runtime_error("Cannot read the save " + path_.string());
    std::cerr << "continuing from " << path_.string() << '\n';
    return bytes;
}

bool SaveFile::due() {
    if (stop_requested) return true;
    // Reading the clock costs more than a quiet cycle.
    return ++asked_ % 64 == 0 && std::chrono::steady_clock::now() - last_ >= interval_;
}

void SaveFile::write(uint64_t cycle, const std::vector<uint8_t>& save) {
    auto temporary = path_;
    temporary += ".tmp";
    const auto fail = [&] { throw std::runtime_error("Cannot write the save " + temporary.string()); };
    const int file = ::open(temporary.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (file < 0) fail();
    for (size_t at = 0; at < save.size();) {
        const auto n = ::write(file, save.data() + at, save.size() - at);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { ::close(file); fail(); }
        at += static_cast<size_t>(n);
    }
    // On the disk before the old save goes: a power loss keeps one of the two.
    if (::fsync(file) != 0) { ::close(file); fail(); }
    if (::close(file) != 0) fail();
    std::filesystem::rename(temporary, path_);
    last_ = std::chrono::steady_clock::now();
    std::cerr << "saved at cycle " << cycle << " (" << save.size() << " bytes)\n";
    if (stop_requested) throw Stopped{};
}
