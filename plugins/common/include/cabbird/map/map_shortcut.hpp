#pragma once
#include "map_click.hpp"
#include "cabbird/sdk/services/ui_resources.h"
#include <atomic>
#include <mutex>
#include <string_view>
#include <utility>

namespace player_teleport {

// The host arbitrates exact chords and focus. Only the press coordinates
// cross into Game, never a window or Unity object.
class MapShortcut final {
public:
    explicit MapShortcut(std::uint32_t modifier) : modifier_(modifier) {}
    bool Bound() const noexcept { return bound_.load(); }

    bool Bind(const CabbirdInputServiceV1& input, std::string_view id) {
        if (handle_.id) return true;
        CabbirdHotkeySpecV1 spec{sizeof(spec)};
        spec.id = {id.data(), id.size()};
        spec.virtual_key = 1; // VK_LBUTTON
        spec.modifiers = modifier_;
        CabbirdGenerationHandleV1 handle{};
        const auto status = input.register_hotkey(input.user, &spec, Press, this, &handle);
        if (status.code != CABBIRD_STATUS_V1_OK) return false;
        std::scoped_lock lock(mutex_);
        handle_ = handle;
        bound_.store(true);
        return true;
    }

    bool Release(const CabbirdInputServiceV1& input) {
        if (!handle_.id) return true;
        const auto status = input.release_hotkey(input.user, handle_);
        if (status.code != CABBIRD_STATUS_V1_OK && status.code != CABBIRD_STATUS_V1_NOT_FOUND) return false;
        std::scoped_lock lock(mutex_);
        bound_.store(false);
        handle_ = {};
        pending_.reset();
        return true;
    }

    std::optional<MapClick::Pixel> Take() {
        std::scoped_lock lock(mutex_);
        return std::exchange(pending_, {});
    }

private:
    static void CABBIRD_CALL Press(void* user, CabbirdGenerationHandleV1 handle,
                                    const CabbirdInputSnapshotV1* event) noexcept {
        try {
            auto& self = *static_cast<MapShortcut*>(user);
            if (!event || event->struct_size < sizeof(*event) || event->capture_flags ||
                event->modifiers != self.modifier_ || !(event->mouse_buttons & 1u) ||
                !std::isfinite(event->mouse_x) || !std::isfinite(event->mouse_y)) return;
            std::scoped_lock lock(self.mutex_);
            if (handle.id == self.handle_.id && handle.generation == self.handle_.generation)
                self.pending_ = MapClick::Pixel{event->mouse_x, event->mouse_y};
        } catch (...) {}
    }

    const std::uint32_t modifier_;
    CabbirdGenerationHandleV1 handle_{};
    std::atomic_bool bound_{};
    std::mutex mutex_;
    std::optional<MapClick::Pixel> pending_;
};

} // namespace player_teleport
