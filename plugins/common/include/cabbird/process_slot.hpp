// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include <windows.h>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>
#include <nlohmann/json.hpp>

namespace cabbird::plugins {

// The game has a single history reply slot and a single map scan owner.
// The SDK also permits loading the standalone adapters from a different DLL.
// Use handle lifetime instead of thread affinity, including during hot reload.
class ProcessSlot {
    struct Close { void operator()(void* h) const noexcept { CloseHandle(h); } };
    std::unique_ptr<void, Close> handle_;
public:
    bool TryAcquire(const wchar_t* resource) {
        if (handle_) return true;
        const auto key = std::wstring(L"Local\\Cabbird.") + resource + L".v1." +
                         std::to_wstring(GetCurrentProcessId());
        SetLastError(ERROR_SUCCESS);
        HANDLE candidate = CreateEventW(nullptr, TRUE, FALSE, key.c_str());
        const auto error = GetLastError();
        if (!candidate) return false;
        if (error == ERROR_ALREADY_EXISTS) {
            CloseHandle(candidate);
            return false;
        }
        handle_.reset(candidate);
        return true;
    }
    void Release() noexcept { handle_.reset(); }
};

// Only a known adapter can participate. Unknown legacy versions still
// suppress the embedded owner. Never read a sibling's private settings.
inline bool CooperatingPackage(const std::filesystem::path& dir, std::string_view id,
                               std::string_view version) noexcept {
    try {
        const auto path = dir / "manifest.json";
        std::error_code ec;
        if (std::filesystem::file_size(path, ec) > 64 * 1024 || ec) return false;
        std::ifstream input(path, std::ios::binary);
        if (!input) return false;
        const auto manifest = nlohmann::json::parse(input, nullptr, false);
        return manifest.is_object() && manifest.value("id", "") == id &&
               manifest.value("version", "") == version && manifest.value("entry", "") == "plugin.dll";
    } catch (...) { return false; }
}
} // namespace cabbird::plugins
