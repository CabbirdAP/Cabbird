// Alt-click map teleport from #352, using the host's controlled player and
// confirmed position writes. All movement and metadata access is Game-only.
#pragma once

#include "cabbird/map/map_runtime.hpp"
#include "cabbird/map/map_shortcut.hpp"
#include "cabbird/map/teleport_receipt.hpp"
#include "cabbird/plugin_support/spatial.hpp"
#include "cabbird/sdk/services/player_motion.h"

namespace special_kibo_map {

class MapTeleport final {
    using Clock = std::chrono::steady_clock;
    using Receipt = player_teleport::TeleportReceipt;
    using Vec3 = player_teleport::Vec3;
    enum class Step { Idle, Holding, Sampling, Landing, Returning };
    Step step_{};
    CabbirdGenerationHandleV1 hold_{};
    Receipt receipt_;
    std::uint64_t generation_{}, entity_{};
    std::int32_t world_{};
    Vec3 target_{}, origin_{};
    float searchHeight_{};
    Clock::time_point expires_{}, nextSample_{};

    static Vec3 Position(const CabbirdUnityPlayerSnapshotV1& snapshot) {
        return {static_cast<float>(snapshot.position[0]), static_cast<float>(snapshot.position[1]),
                static_cast<float>(snapshot.position[2])};
    }

    void Submit(Vec3 position, Step next) {
        CabbirdUnityPlayerWriteRequestV1 request{sizeof(request)};
        request.entity_id = entity_;
        request.position[0] = position.x;
        request.position[1] = position.y;
        request.position[2] = position.z;
        player_teleport::Require(cabbird::plugins::ValidVector(request.position), "Invalid map position");
        const auto status = receipt_.Submit(*teleport, request);
        if (!cabbird::sdk::Succeeded(status))
            player_teleport::Fail("player-teleport request failed, status " + std::to_string(status.code));
        step_ = next;
    }

public:
    const CabbirdUnityPlayerServiceV1* player{};
    const CabbirdUnityPlayerTeleportServiceV1* teleport{};
    const CabbirdUnityPlayerMotionServiceV1* motion{};
    std::int32_t collisionMask{};
    bool Available() const {
        return player && player->snapshot && teleport && teleport->teleport && teleport->state &&
            motion && motion->acquire && motion->release && motion->update && collisionMask > 0;
    }
    bool Active() const { return step_ != Step::Idle || hold_.id; }

    bool Stop() {
        step_ = Step::Idle;
        if (!hold_.id) return true;
        const auto status = motion->release(motion->user, hold_);
        if (!cabbird::sdk::Succeeded(status) && status.code != CABBIRD_STATUS_V1_NOT_FOUND) return false;
        hold_ = {};
        return true;
    }

    enum class Event { None, Started, Landed, Returned };
    Event Tick(player_teleport::MapRuntime& map, const player_teleport::Managed& m,
               std::optional<player_teleport::MapClick::Pixel> click) {
        using player_teleport::Require;
        if (step_ == Step::Idle && hold_.id) Require(Stop(), "Could not release player position hold");
        if (step_ == Step::Idle && !click) return Event::None;
        const auto now = Clock::now();
        auto* page = step_ == Step::Idle ? map.OpenMap(m) : nullptr;
        if (step_ == Step::Idle) {
            if (!page) return Event::None;
            world_ = map.OpenWorld(m, page);
            Require(world_ > 0, "Open the current world map");
        } else Require(map.CurrentWorld(m) == world_, "World changed while landing");

        const auto snapshot = cabbird::plugins::ReadPlayer(player);
        Require(cabbird::plugins::PlayerValid(snapshot), "Controlled player unavailable");
        CabbirdUnityPlayerMotionRequestV1 request{sizeof(request)};
        request.mode = CABBIRD_UNITY_PLAYER_MOTION_V1_HOLD_POSITION;
        request.entity_id = snapshot.entity_id;
        if (step_ == Step::Idle) {
            generation_ = snapshot.generation;
            entity_ = snapshot.entity_id;
            origin_ = Position(snapshot);
            const player_teleport::Vec2 pixel{click->x, click->y};
            target_ = map.Cursor(m, page, searchHeight_, &pixel);
            target_.y = origin_.y;
            Vec3 destination{};
            const bool ready = map.Ground(m, target_, {false, true, true, searchHeight_, collisionMask}, destination);
            if (!ready) destination = map.GroundHold(m, target_, false, searchHeight_);
            Require(cabbird::sdk::Succeeded(motion->acquire(motion->user, &request, &hold_)),
                    "Could not acquire player position hold");
            Submit(destination, ready ? Step::Landing : Step::Holding);
            expires_ = now + std::chrono::seconds(10);
            return Event::Started;
        }
        Require(generation_ == snapshot.generation && entity_ == snapshot.entity_id, "Controlled player changed");
        Require(cabbird::sdk::Succeeded(motion->update(motion->user, hold_, &request)), "Player position hold lost");
        if (step_ != Step::Sampling) {
            CabbirdUnityPlayerWriteResultV1 result{sizeof(result)};
            const auto verdict = receipt_.Poll(*teleport, result);
            if (verdict == Receipt::Verdict::Waiting) return Event::None;
            Require(verdict == Receipt::Verdict::Applied, "Map teleport was not confirmed");
            if (step_ == Step::Landing || step_ == Step::Returning) {
                const bool landed = step_ == Step::Landing;
                Require(Stop(), "Could not release player position hold");
                return landed ? Event::Landed : Event::Returned;
            }
            step_ = Step::Sampling;
            nextSample_ = now;
        }
        if (now >= nextSample_) {
            nextSample_ = now + std::chrono::milliseconds(100);
            Vec3 ground{};
            if (map.Ground(m, target_, {false, true, false, searchHeight_, collisionMask}, ground))
                Submit(ground, Step::Landing);
            else if (now >= expires_) Submit(origin_, Step::Returning);
        }
        return Event::None;
    }
};
} // namespace special_kibo_map
