#pragma once

#include <abc/reliable_storage.hpp>

namespace cabbird {

using abc::StorageError;
using abc::StorageResult;
using abc::StorageReadResult;
using abc::StorageWriteMode;

// Keep the two-argument member used by existing Cabbird storage callbacks.
class ReliableStorage final {
public:
    explicit ReliableStorage(std::wstring_view root_directory) noexcept : storage_(root_directory) {}

    [[nodiscard]] StorageResult InitializationResult() const noexcept {
        return storage_.InitializationResult();
    }
    [[nodiscard]] StorageReadResult Read(std::wstring_view path, std::size_t max_bytes) noexcept {
        return storage_.Read(path, max_bytes);
    }
    [[nodiscard]] StorageResult WriteAtomic(
        std::wstring_view path, std::span<const std::byte> bytes) noexcept {
        return storage_.WriteAtomic(path, bytes);
    }
    [[nodiscard]] StorageResult Delete(std::wstring_view path) noexcept {
        return storage_.Delete(path);
    }

private:
    abc::ReliableStorage storage_;
};

}  // namespace cabbird
