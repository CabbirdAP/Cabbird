#pragma once

#include "unity_runtime.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>

namespace object_inspector {

struct HookMonitorSnapshot {
    bool available{false};
    bool paused{false};
    bool ignoreTick{true};
    uint64_t revision{1};
};

// Standalone-safe degraded monitor:
// Stock Cabbird SDK only exposes cabbird.unity.method-hook v1, which requires a plugin-resident
// detour trampoline whose post-end_callback epilogue cannot be safely drained across hot-unload
// without host-owned observer dispatch. To preserve zero host modifications and full unload
// safety, method call monitoring cleanly degrades to unavailable on stock host builds.
class HookMonitor {
public:
    static constexpr const char* kUnavailableMessage = "Unity method-hook service is unavailable in this session";

    void Bind(const CabbirdIl2CppServiceV2* il2cppService) noexcept {
        il2cpp_ = il2cppService;
    }

    void Unbind() noexcept {
        il2cpp_ = nullptr;
    }

    bool IsAvailable() const noexcept {
        return false;
    }

    void SetIgnoreTick(bool v) noexcept {
        ignoreTick_.store(v, std::memory_order_release);
        revision_.fetch_add(1, std::memory_order_relaxed);
    }

    bool IgnoreTick() const noexcept {
        return ignoreTick_.load(std::memory_order_acquire);
    }

    uint64_t Revision() const noexcept {
        return revision_.load(std::memory_order_acquire);
    }

    bool ReleaseAll(bool = false) noexcept {
        revision_.fetch_add(1, std::memory_order_relaxed);
        return true;
    }

    std::shared_ptr<HookMonitorSnapshot> BuildSnapshot() const {
        auto snap = std::make_shared<HookMonitorSnapshot>();
        snap->available = false;
        snap->paused = false;
        snap->ignoreTick = IgnoreTick();
        snap->revision = Revision();
        return snap;
    }

private:
    const CabbirdIl2CppServiceV2* il2cpp_{};
    std::atomic_bool ignoreTick_{true};
    std::atomic<uint64_t> revision_{1};
};

} // namespace object_inspector
