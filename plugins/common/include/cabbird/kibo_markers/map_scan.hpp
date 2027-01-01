#pragma once
#include "cabbird/sdk/il2cpp.hpp"
#include "cabbird/sdk/profile.hpp"
#include "cabbird/sdk/localization.hpp"
#include <array>
#include <cstdint>
#include <memory>
#include <string>

namespace special_kibo {
enum class ScanPhase { Idle, Loading, Preparing, Scanning, Suspended, Complete, NoPoints, MapChanged,
                       Failed, CleanupPending, Unavailable, Partial, Cancelled, ControlTimeout,
                       Queued, RequestFailed };

// Reuse the journal's labels. Unknown maps retain a usable label instead of an internal ID.
inline std::string MapTitle(const cabbird::sdk::Localizer& text, int id, bool current = true) {
    switch (id) {
    case 100: return text.Text("hour.valley", "Verdant Valley");
    case 101: return text.Text("hour.city", "Flis City");
    case 200: return text.Text("hour.village", "Xialulu Village");
    default: return current ? text.Text("map.current", "Current map") :
                              text.Text("hour.world", "Overworld · map unconfirmed");
    }
}

// Only value data crosses from the Game callback to the window.
struct ScanSnapshot {
    ScanPhase phase{};
    std::int32_t map{};
    std::size_t completed{}, total{}, missing{};

    bool Busy() const noexcept {
        return phase == ScanPhase::Preparing || phase == ScanPhase::Scanning || phase == ScanPhase::Suspended ||
               phase == ScanPhase::Queued || phase == ScanPhase::CleanupPending;
    }

    // A missing HUD says nothing about the progress of the underlying operation.
    ScanSnapshot ForDisplay(bool updated, bool hudReady, bool requested) const noexcept {
        if (Busy() || phase == ScanPhase::Failed || phase == ScanPhase::RequestFailed ||
            phase == ScanPhase::ControlTimeout || phase == ScanPhase::Cancelled ||
            phase == ScanPhase::MapChanged || phase == ScanPhase::Unavailable) return *this;
        if (!updated) return requested ? ScanSnapshot{ScanPhase::Unavailable} : *this;
        if (!hudReady) return {ScanPhase::Loading};
        return *this;
    }

    std::string Message(const cabbird::sdk::Localizer& text) const {
        switch (phase) {
        case ScanPhase::Idle: return {};
        case ScanPhase::Loading: return text.Text("scan.loading", "Scan unavailable until the map and markers load");
        case ScanPhase::Queued: return text.Text("scan.queued", "Scan queued");
        case ScanPhase::RequestFailed: return text.Text("error.markers", "Wait for the map to load and scan again");
        case ScanPhase::ControlTimeout: return text.Text("error.control", "Character control unavailable for 8s");
        case ScanPhase::Preparing: return text.Text("scan.preparing", "Preparing map areas");
        case ScanPhase::Suspended: return text.Text("scan.suspended", "Scan paused while loading");
        case ScanPhase::NoPoints: return text.Text("scan.no-points", "No map coordinates available");
        case ScanPhase::MapChanged: return text.Text("scan.map-changed", "Map changed");
        case ScanPhase::Failed: return text.Text("scan.failed", "Scan failed, check the log");
        case ScanPhase::CleanupPending: return text.Text("error.cleanup", "Cleanup incomplete, retry cleanup before scanning");
        case ScanPhase::Unavailable: return text.Text("scan.unavailable", "Map markers unavailable");
        case ScanPhase::Scanning:
        case ScanPhase::Cancelled:
        case ScanPhase::Partial:
        case ScanPhase::Complete: break;
        }
        const auto scene = MapTitle(text, map);
        const auto done = std::to_string(completed);
        const auto count = std::to_string(total);
        const std::array<std::string_view, 3> progress{scene, done, count};
        if (phase == ScanPhase::Cancelled) {
            const auto stopped = text.Text("scan.cancelled", "Scan stopped");
            return total ? stopped + "  " + text.Format("scan.progress", "{0} - {1}/{2} areas scanned", progress) : stopped;
        }
        if (phase == ScanPhase::Scanning)
            return text.Format("scan.progress", "{0} - {1}/{2} areas scanned", progress);
        if (!missing) return text.Format("scan.complete", "{0} - completed {1}/{2} areas", progress);
        const auto omitted = std::to_string(missing);
        const std::array<std::string_view, 4> partial{scene, done, count, omitted};
        return text.Format("scan.partial", "{0} - {1}/{2} areas, {3} points without coordinates", partial);
    }
};

class MapScan final {
public:
    MapScan(const cabbird::sdk::Host&, const cabbird::sdk::Localizer&, const cabbird::sdk::Profile&);
    ~MapScan();
    // Automatic waits 1s after a new map is ready; manual bypasses the delay and map latch.
    void Tick(const cabbird::sdk::il2cpp::Context&, bool automatic, bool manual = false,
              bool markersReady = true) noexcept;
    void ResetAutomaticDelay() noexcept;
    [[nodiscard]] std::int32_t CollisionMask() const noexcept;
    void Cancel(const cabbird::sdk::il2cpp::Context&) noexcept;
    CabbirdStatusV1 Cleanup(const cabbird::sdk::il2cpp::Context&) noexcept;
    [[nodiscard]] bool Stopped() const noexcept;
    [[nodiscard]] bool InProgress() const noexcept;
    [[nodiscard]] std::int32_t Map() const noexcept;
    [[nodiscard]] bool MapReady() const noexcept; // Game only, for display readiness
    [[nodiscard]] ScanSnapshot Snapshot() const noexcept; // Game only
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace special_kibo
