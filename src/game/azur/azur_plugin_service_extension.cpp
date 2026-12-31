#include "cabbird/unity_plugin_service_extension.hpp"
#include "cabbird/unity_plugin_capabilities.hpp"
#include "cabbird/unity_method_hook.hpp"
#include "cabbird/adapter_service_registry.hpp"
#include "cabbird/obfuscated_literal.hpp"
#include "cabbird/sdk/services/unity.h"
#include "cabbird/sdk/services/player_motion.h"
#include <abc/unity/unity_plugin_service_extension.hpp>
#include <atomic>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>
#include <utility>

namespace cabbird {
namespace {
CabbirdStatusV1 StatusV1(std::uint32_t code, const char* message = nullptr) noexcept {
    return {code, 0, {message, message ? std::strlen(message) : 0U}};
}
struct UnityPluginGenerationContext final {
    struct MotionRequest final {
        const CabbirdUnityPlayerMotionServiceV1* adapter{};
        CabbirdGenerationHandleV1 native_handle{};
        std::atomic_bool revoked{};
        ~MotionRequest() {
            if (adapter && native_handle.id && !revoked.exchange(true)) {
                try { static_cast<void>(adapter->release(adapter->user, native_handle)); }
                catch (...) {}
            }
        }
    };
    abc::PluginExtensionOwner owner;
    std::shared_ptr<abc::PluginScope> scope;
    const abc::PluginCapabilityGrant* capabilities{};
    std::uint64_t generation{};
    std::shared_ptr<void> common_context;
    const CabbirdUnityPlayerServiceV1* adapter_player{};
    CabbirdUnityPlayerServiceV1 player_service{};
    const CabbirdUnityPlayerMotionServiceV1* adapter_motion{};
    CabbirdUnityPlayerMotionServiceV1 motion_service{};
    std::mutex motion_mutex;
    std::unordered_map<std::uint64_t, std::shared_ptr<MotionRequest>> motion_requests;
};
bool ValidServiceContext(const UnityPluginGenerationContext* context) noexcept {
    if (!context || !context->scope || !context->owner.is_valid) return false;
    try {
        return context->owner.is_valid() && context->generation == context->scope->Generation() &&
            context->owner.plugin_id == context->scope->Owner();
    } catch (...) { return false; }
}
abc::PluginScope::CallbackLease AcquireServiceCallback(const UnityPluginGenerationContext* context) noexcept {
    if (!context || !context->owner.acquire_callback) return {};
    try { return context->owner.acquire_callback(); } catch (...) { return {}; }
}
CabbirdStatusV1 RequirePlayerTeleportCapability(const UnityPluginGenerationContext* context) noexcept {
    if (context == nullptr) {
        return StatusV1(CABBIRD_STATUS_V1_INVALID_ARGUMENT, "plugin service context is invalid");
    }
    if (context->capabilities && context->capabilities->AuthorizeCapability("unity-player-teleport").allowed) {
        return StatusV1(CABBIRD_STATUS_V1_OK);
    }
    return StatusV1(
        CABBIRD_STATUS_V1_PERMISSION_DENIED,
        "manifest capability unity-player-teleport is required to write the player");
}

const CabbirdUnityPlayerServiceV1* AdapterPlayer(const UnityPluginGenerationContext* context) noexcept {
    const CabbirdUnityPlayerServiceV1* const player =
        context == nullptr ? nullptr : context->adapter_player;
    return player != nullptr && player->snapshot != nullptr ? player : nullptr;
}

CabbirdStatusV1 PlayerSnapshotV1Impl(
    void* user, CabbirdUnityPlayerSnapshotV1* snapshot) {
    const auto* context = static_cast<const UnityPluginGenerationContext*>(user);
    if (!ValidServiceContext(context)) {
        return StatusV1(CABBIRD_STATUS_V1_INVALID_ARGUMENT, "plugin service context is invalid");
    }
    const CabbirdUnityPlayerServiceV1* const player = AdapterPlayer(context);
    if (player == nullptr) {
        return StatusV1(CABBIRD_STATUS_V1_UNAVAILABLE, "player service is not ready");
    }
    auto callback = AcquireServiceCallback(context);
    if (!callback) {
        return StatusV1(CABBIRD_STATUS_V1_UNAVAILABLE, "plugin scope is stopping");
    }
    return player->snapshot(player->user, snapshot);
}

CabbirdStatusV1 PlayerWritePositionV1Impl(
    void* user, const CabbirdUnityPlayerWriteRequestV1* request) {
    const auto* context = static_cast<const UnityPluginGenerationContext*>(user);
    if (!ValidServiceContext(context)) {
        return StatusV1(CABBIRD_STATUS_V1_INVALID_ARGUMENT, "plugin service context is invalid");
    }
    const CabbirdStatusV1 authorization = RequirePlayerTeleportCapability(context);
    if (authorization.code != CABBIRD_STATUS_V1_OK) return authorization;
    const CabbirdUnityPlayerServiceV1* const player = AdapterPlayer(context);
    if (player == nullptr || player->write_position == nullptr) {
        return StatusV1(CABBIRD_STATUS_V1_UNAVAILABLE, "player service is not ready");
    }
    auto callback = AcquireServiceCallback(context);
    if (!callback) {
        return StatusV1(CABBIRD_STATUS_V1_UNAVAILABLE, "plugin scope is stopping");
    }
    return player->write_position(player->user, request);
}

CabbirdStatusV1 PlayerWriteStateV1Impl(
    void* user, CabbirdUnityPlayerWriteResultV1* result) {
    const auto* context = static_cast<const UnityPluginGenerationContext*>(user);
    if (!ValidServiceContext(context)) {
        return StatusV1(CABBIRD_STATUS_V1_INVALID_ARGUMENT, "plugin service context is invalid");
    }
    const CabbirdStatusV1 authorization = RequirePlayerTeleportCapability(context);
    if (authorization.code != CABBIRD_STATUS_V1_OK) return authorization;
    const CabbirdUnityPlayerServiceV1* const player = AdapterPlayer(context);
    if (player == nullptr || player->write_state == nullptr) {
        return StatusV1(CABBIRD_STATUS_V1_UNAVAILABLE, "player service is not ready");
    }
    auto callback = AcquireServiceCallback(context);
    if (!callback) {
        return StatusV1(CABBIRD_STATUS_V1_UNAVAILABLE, "plugin scope is stopping");
    }
    return player->write_state(player->user, result);
}

void RevokePlayerMotion(UnityPluginGenerationContext* context, std::uint64_t token) noexcept {
    std::shared_ptr<UnityPluginGenerationContext::MotionRequest> request;
    {
        std::scoped_lock lock(context->motion_mutex);
        const auto found = context->motion_requests.find(token);
        if (found == context->motion_requests.end()) return;
        request = std::move(found->second);
        context->motion_requests.erase(found);
    }
    if (!request->revoked.exchange(true)) {
        try { static_cast<void>(request->adapter->release(request->adapter->user, request->native_handle)); }
        catch (...) {}
    }
}
CabbirdStatusV1 CABBIRD_CALL PlayerMotionAcquireV1(void* user,
    const CabbirdUnityPlayerMotionRequestV1* request, CabbirdGenerationHandleV1* handle) noexcept {
    auto* context = static_cast<UnityPluginGenerationContext*>(user);
    if (handle) *handle = {};
    if (!ValidServiceContext(context) || !handle || !context->adapter_motion)
        return StatusV1(CABBIRD_STATUS_V1_INVALID_ARGUMENT, "invalid player motion context or output");
    auto lease = AcquireServiceCallback(context);
    if (!lease) return StatusV1(CABBIRD_STATUS_V1_UNAVAILABLE, "plugin scope is stopping");
    try {
        auto registration = std::make_shared<UnityPluginGenerationContext::MotionRequest>();
        registration->adapter = context->adapter_motion;
        auto token = std::make_shared<std::uint64_t>();
        const auto status = registration->adapter->acquire(registration->adapter->user, request, &registration->native_handle);
        if (status.code != CABBIRD_STATUS_V1_OK) return status;
        struct Adoption {
            std::shared_ptr<abc::PluginScope> scope;
            std::uint64_t token{};
            bool complete{};
            ~Adoption() { if (token && !complete) static_cast<void>(scope->Release(token)); }
        } adoption{context->scope};
        const auto resource = context->scope->Register(abc::PluginResourceKind::MotionControl,
            CABBIRD_TEXT("cabbird.unity.player-motion.request"), [context, token] { RevokePlayerMotion(context, *token); });
        if (!resource) {
            return StatusV1(CABBIRD_STATUS_V1_UNAVAILABLE, "plugin scope is stopping");
        }
        *token = resource;
        adoption.token = resource;
        {
            std::scoped_lock lock(context->motion_mutex);
            context->motion_requests.emplace(resource, registration);
        }
        adoption.complete = true;
        *handle = {resource, context->generation};
        return StatusV1(CABBIRD_STATUS_V1_OK);
    } catch (...) { return StatusV1(CABBIRD_STATUS_V1_FAILED, "player motion acquisition failed"); }
}
CabbirdStatusV1 CABBIRD_CALL PlayerMotionUpdateV1(void* user, CabbirdGenerationHandleV1 handle,
    const CabbirdUnityPlayerMotionRequestV1* request) noexcept {
    auto* context = static_cast<UnityPluginGenerationContext*>(user);
    if (!ValidServiceContext(context)) return StatusV1(CABBIRD_STATUS_V1_INVALID_ARGUMENT);
    auto lease = AcquireServiceCallback(context);
    if (!lease) return StatusV1(CABBIRD_STATUS_V1_UNAVAILABLE, "plugin scope is stopping");
    try {
        std::shared_ptr<UnityPluginGenerationContext::MotionRequest> registration;
        {
            std::scoped_lock lock(context->motion_mutex);
            const auto found = context->motion_requests.find(handle.id);
            if (handle.generation != context->generation || found == context->motion_requests.end())
                return StatusV1(CABBIRD_STATUS_V1_NOT_FOUND);
            registration = found->second;
        }
        if (registration->revoked.load()) return StatusV1(CABBIRD_STATUS_V1_NOT_FOUND);
        return registration->adapter->update(registration->adapter->user, registration->native_handle, request);
    } catch (...) { return StatusV1(CABBIRD_STATUS_V1_FAILED, "player motion update failed"); }
}
CabbirdStatusV1 CABBIRD_CALL PlayerMotionReleaseV1(void* user, CabbirdGenerationHandleV1 handle) noexcept {
    auto* context = static_cast<UnityPluginGenerationContext*>(user);
    if (!ValidServiceContext(context)) return StatusV1(CABBIRD_STATUS_V1_INVALID_ARGUMENT);
    auto lease = AcquireServiceCallback(context);
    if (!lease) return StatusV1(CABBIRD_STATUS_V1_UNAVAILABLE, "plugin scope is stopping");
    if (handle.generation != context->generation) return StatusV1(CABBIRD_STATUS_V1_NOT_FOUND);
    // Scope token authorization prevents one plugin from releasing another's request.
    {
        std::scoped_lock lock(context->motion_mutex);
        if (!context->motion_requests.contains(handle.id)) return StatusV1(CABBIRD_STATUS_V1_NOT_FOUND);
    }
    return StatusV1(context->scope->Release(handle.id) ? CABBIRD_STATUS_V1_OK : CABBIRD_STATUS_V1_NOT_FOUND);
}


CabbirdStatusV1 CABBIRD_CALL PlayerSnapshotV1(void* user, CabbirdUnityPlayerSnapshotV1* snapshot) noexcept {
    try { return PlayerSnapshotV1Impl(user, snapshot); }
    catch (...) { return StatusV1(CABBIRD_STATUS_V1_FAILED, "player service callback failed"); }
}

CabbirdStatusV1 CABBIRD_CALL PlayerWritePositionV1(void* user, const CabbirdUnityPlayerWriteRequestV1* request) noexcept {
    try { return PlayerWritePositionV1Impl(user, request); }
    catch (...) { return StatusV1(CABBIRD_STATUS_V1_FAILED, "player service callback failed"); }
}

CabbirdStatusV1 CABBIRD_CALL PlayerWriteStateV1(void* user, CabbirdUnityPlayerWriteResultV1* result) noexcept {
    try { return PlayerWriteStateV1Impl(user, result); }
    catch (...) { return StatusV1(CABBIRD_STATUS_V1_FAILED, "player service callback failed"); }
}
class AzurPluginServiceExtension final : public abc::IPluginServiceExtension {
public:
    AzurPluginServiceExtension() : common_(abc::unity::CreateUnityPluginServiceExtension(
        {&InvokeUnityMethodHookRuntime})) {}
    void RegisterCapabilities(abc::PluginCapabilityPolicyBuilder& builder) const override {
        RegisterUnityPluginCapabilities(builder);
    }
    std::shared_ptr<void> CreatePluginContext(const abc::PluginExtensionOwner& owner) override {
        auto context = std::make_shared<UnityPluginGenerationContext>();
        context->owner = owner;
        context->scope = owner.scope;
        context->capabilities = owner.capabilities;
        context->generation = owner.generation;
        context->common_context = common_->CreatePluginContext(owner);
        return context;
    }
    abc::abi::StatusV1 QueryService(void* user, std::string_view suffix,
        std::uint32_t minimum_version, const void** table) noexcept override {
        if (!table) return StatusV1(CABBIRD_STATUS_V1_INVALID_ARGUMENT);
        *table = nullptr;
        auto* context = static_cast<UnityPluginGenerationContext*>(user);
        if (!ValidServiceContext(context)) return StatusV1(CABBIRD_STATUS_V1_INVALID_ARGUMENT);
        try {
            if (suffix == "unity.player") {
                const auto* adapter = static_cast<const CabbirdUnityPlayerServiceV1*>(
                    ProcessAdapterServices().Query(CABBIRD_UNITY_PLAYER_SERVICE_V1_ID, minimum_version));
                if (!adapter || adapter->struct_size < sizeof(*adapter) || !adapter->snapshot)
                    return StatusV1(CABBIRD_STATUS_V1_UNAVAILABLE, "player service is not ready");
                {
                    std::scoped_lock lock(context->motion_mutex);
                    context->adapter_player = adapter;
                    // The append-only read table still has write entries. Their per-call
                    // unity-player-teleport grant is enforced by these generation wrappers.
                    context->player_service = {sizeof(context->player_service), adapter->service_version,
                        context, PlayerSnapshotV1, PlayerWritePositionV1, PlayerWriteStateV1};
                }
                *table = &context->player_service;
                return StatusV1(CABBIRD_STATUS_V1_OK);
            }
            if (suffix == "unity.player-motion") {
                const auto* adapter = static_cast<const CabbirdUnityPlayerMotionServiceV1*>(
                    ProcessAdapterServices().Query(CABBIRD_UNITY_PLAYER_MOTION_SERVICE_V1_ID, minimum_version));
                if (!adapter || adapter->struct_size < sizeof(*adapter) || !adapter->acquire ||
                    !adapter->update || !adapter->release)
                    return StatusV1(CABBIRD_STATUS_V1_UNAVAILABLE, "player motion service is not ready");
                {
                    std::scoped_lock lock(context->motion_mutex);
                    context->adapter_motion = adapter;
                    context->motion_service = {sizeof(context->motion_service), adapter->service_version,
                        context, PlayerMotionAcquireV1, PlayerMotionUpdateV1, PlayerMotionReleaseV1};
                }
                *table = &context->motion_service;
                return StatusV1(CABBIRD_STATUS_V1_OK);
            }
            return common_->QueryService(context->common_context.get(), suffix, minimum_version, table);
        } catch (...) { return StatusV1(CABBIRD_STATUS_V1_FAILED, "Unity service query failed"); }
    }
    bool RevokeScope(void* user, std::chrono::steady_clock::time_point deadline,
        abc::PluginExtensionRevokePhase phase) noexcept override {
        auto* context = static_cast<UnityPluginGenerationContext*>(user);
        if (!context) return true;
        // Revoke every source even when another provider refuses or the deadline expired.
        bool revoked = common_->RevokeScope(context->common_context.get(), deadline, phase);
        try {
            // Motion release removes host intent only and is valid from every domain.
            std::vector<std::uint64_t> motions;
            {
                std::scoped_lock lock(context->motion_mutex);
                for (const auto& [token, registration] : context->motion_requests) motions.push_back(token);
            }
            for (const auto token : motions) {
                if (!context->scope->Release(token)) RevokePlayerMotion(context, token);
            }
            return revoked && (phase == abc::PluginExtensionRevokePhase::PreStop ||
                motions.empty() || std::chrono::steady_clock::now() < deadline);
        } catch (...) { return false; }
    }
    std::uint64_t Revision() const noexcept override { return common_->Revision(); }
    std::vector<abc::PluginExtensionServiceView> Services() const override { return common_->Services(); }
    const void* RawProvider(std::string_view id, std::uint32_t version) const noexcept override {
        return common_->RawProvider(id, version);
    }
private:
    std::shared_ptr<abc::IPluginServiceExtension> common_;
};
}
std::shared_ptr<abc::IPluginServiceExtension> CreateUnityPluginServiceExtension() {
    return std::make_shared<AzurPluginServiceExtension>();
}
}
