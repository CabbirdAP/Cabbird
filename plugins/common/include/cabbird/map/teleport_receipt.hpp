#pragma once
#include "cabbird/sdk/services/unity.h"
#include <algorithm>
#include <chrono>
#include <cstdint>

namespace player_teleport {

// The host exposes the last write across all plugins. A later result for
// another target must never advance a pending streamed-ground landing.
struct TeleportReceipt {
    using Clock = std::chrono::steady_clock;
    CabbirdUnityPlayerWriteRequestV1 request{};
    std::uint32_t previous{};
    Clock::time_point deadline{};

    CabbirdStatusV1 Submit(const CabbirdUnityPlayerTeleportServiceV1& service,
                           const CabbirdUnityPlayerWriteRequestV1& target) {
        CabbirdUnityPlayerWriteResultV1 last{sizeof(last)};
        const auto status = service.state(service.user, &last);
        if (status.code != CABBIRD_STATUS_V1_OK && status.code != CABBIRD_STATUS_V1_NOT_FOUND) return status;
        previous = last.request_sequence;
        request = target;
        deadline = Clock::now() + std::chrono::seconds(5);
        return service.teleport(service.user, &request);
    }

    enum class Verdict { Waiting, Applied, Failed };
    Verdict Poll(const CabbirdUnityPlayerTeleportServiceV1& service, CabbirdUnityPlayerWriteResultV1& result) const {
        const auto status = service.state(service.user, &result);
        if (status.code == CABBIRD_STATUS_V1_NOT_FOUND ||
            (status.code == CABBIRD_STATUS_V1_OK && (result.request_sequence == previous ||
             result.result_code == CABBIRD_UNITY_PLAYER_WRITE_V1_RESULT_PENDING)))
            return Clock::now() < deadline ? Verdict::Waiting : Verdict::Failed;
        return status.code == CABBIRD_STATUS_V1_OK &&
            result.result_code == CABBIRD_UNITY_PLAYER_WRITE_V1_RESULT_OK &&
            result.entity_id == request.entity_id && result.flags == request.flags &&
            std::equal(request.position, request.position + 3, result.applied_position)
            ? Verdict::Applied : Verdict::Failed;
    }
};

} // namespace player_teleport
