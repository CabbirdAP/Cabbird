#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <stop_token>
#include <string>

namespace cabbird::launcher {

struct ModDownloadProgress final {
    std::atomic<long long> bytes{};
    std::atomic<long long> total{};
    std::atomic<bool> cancel{};
};

// Call on the launcher worker. GameBanana attachment validation and final-file
// publication stay with DownloadGameBananaFile; this writes its temporary file.
[[nodiscard]] bool DownloadModArchive(const std::string& url,
    const std::filesystem::path& destination, ModDownloadProgress* progress = nullptr,
    const std::wstring& proxy = {}, std::stop_token stop = {}, std::uint64_t expected_size = 0);

} // namespace cabbird::launcher
