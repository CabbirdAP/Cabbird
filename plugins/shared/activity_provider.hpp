// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include "cabbird/sdk/cpp.hpp"
#include "cabbird/sdk/services/ipc.h"

#include <windows.h>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

namespace cabbird::plugins::usage {

// A separate instance in each DLL. The only cross-plugin interface is the
// optional, generation-owned IPC endpoint. No user, input or game values.
struct Sample {
    std::uint16_t enabled{}, started{}, stopped{}, used{};
};
static_assert(sizeof(Sample) == 8 && std::atomic<std::uint64_t>::is_always_lock_free);

inline CabbirdIpcEndpointSelectorV1 Selector(std::string_view endpoint) noexcept {
    CabbirdIpcEndpointSelectorV1 id{sizeof(id)};
    id.endpoint_id = sdk::StringView(endpoint);
    id.major_version = 1;
    // SHA-256 of the following UTF-8 wire contracts.
    // cabbird.usage/request/v1;le;u64:session
    id.request_schema = {{0x67, 0x0f, 0x24, 0x2e, 0x3a, 0x53, 0xab, 0xb4, 0x51, 0xcb, 0xa0, 0xc6, 0x30, 0x67, 0xf4, 0xff, 0x9f, 0x90, 0x61, 0xec, 0xea, 0xdf, 0x20, 0x7f, 0x4c, 0x3a, 0x2b, 0x67, 0x51, 0xee, 0x0b, 0x02}};
    // cabbird.usage/response/v1;le;u16:enabled;u16:started;u16:stopped;u16:used
    id.response_schema = {{0xa7, 0xff, 0xa8, 0x97, 0xd2, 0x3e, 0xa9, 0xcf, 0x10, 0x23, 0xd6, 0xfc, 0xe4, 0x06, 0xcc, 0xb6, 0x16, 0x1f, 0x55, 0x20, 0xdb, 0xe6, 0xad, 0xd7, 0x50, 0x41, 0x6d, 0x42, 0xf7, 0x35, 0x6f, 0x86}};
    return id;
}

namespace detail {
struct Provider {
    std::atomic<std::uint64_t> bits{}, until{}, session{};
    const CabbirdIpcServiceV1* ipc{};
    CabbirdGenerationHandleV1 endpoint{};
    CabbirdPluginDescriptorV1 callbacks{};
};
inline constinit Provider provider;

inline CabbirdStatusV1 CABBIRD_CALL Read(void*, const CabbirdIpcRequestContextV1* caller,
    CabbirdByteSpanV1 request, CabbirdMutableByteSpanV1 response, std::size_t* count) noexcept {
    if (!caller || caller->struct_size < sizeof(*caller) || !caller->caller_plugin_id.data ||
        std::string_view(caller->caller_plugin_id.data, caller->caller_plugin_id.size) != "cabbird.special-kibo-daily")
        return {CABBIRD_STATUS_V1_PERMISSION_DENIED, 0, {}};
    if (!request.data || request.size != sizeof(std::uint64_t) || !response.data ||
        response.size < sizeof(Sample) || !count) return {CABBIRD_STATUS_V1_INVALID_ARGUMENT, 0, {}};
    std::uint64_t session{};
    std::memcpy(&session, request.data, sizeof(session));
    const auto now = GetTickCount64();
    const bool continuing = session && provider.session.exchange(session) == session && now < provider.until;
    const auto bits = provider.bits.fetch_and(0xffff);
    Sample result{static_cast<std::uint16_t>(bits)};
    if (continuing) {
        result.started = static_cast<std::uint16_t>(bits >> 16);
        result.stopped = static_cast<std::uint16_t>(bits >> 32);
        result.used = static_cast<std::uint16_t>(bits >> 48);
    }
    provider.until.store(session ? now + 6000 : 0);
    *count = sizeof(result);
    std::memcpy(response.data, &result, sizeof(result));
    return sdk::Ok();
}

inline CabbirdStatusV1 CABBIRD_CALL Load(const CabbirdHostApiV1* host, void** out) {
    auto& p = provider;
    p.ipc = nullptr;
    p.endpoint = {};
    p.until = p.session = p.bits = 0;
    const auto status = p.callbacks.on_load(host, out);
    if (sdk::Succeeded(status)) {
        const auto ipc = sdk::Host(host).Query<CabbirdIpcServiceV1>(CABBIRD_IPC_SERVICE_V1_ID);
        if (ipc && ipc->struct_size >= sizeof(CabbirdIpcServiceV1) &&
            ipc->register_endpoint && ipc->unregister_endpoint) p.ipc = ipc.get();
    }
    return status;
}

inline CabbirdStatusV1 CABBIRD_CALL Start(void* ctx) {
    auto& p = provider;
    auto status = p.callbacks.on_start(ctx);
    if (sdk::Succeeded(status) && p.ipc && !p.endpoint.id) {
        try {
            const auto name = std::string(p.callbacks.id.data, p.callbacks.id.size) + ".usage";
            const auto wire = Selector(name);
            CabbirdIpcEndpointDescriptorV1 d{sizeof(d)};
            d.endpoint_id = wire.endpoint_id;
            d.major_version = wire.major_version;
            d.request_schema = wire.request_schema;
            d.response_schema = wire.response_schema;
            d.affinity = CABBIRD_IPC_AFFINITY_V1_CALLER;
            d.modes = CABBIRD_IPC_MODE_V1_SYNC_REQUEST;
            d.maximum_request_bytes = sizeof(std::uint64_t);
            d.maximum_response_bytes = sizeof(Sample);
            d.maximum_queue_depth = 1;
            d.timeout_milliseconds = 50;
            if (!sdk::Succeeded(p.ipc->register_endpoint(p.ipc->user, &d, Read, nullptr, &p.endpoint)))
                p.endpoint = {};
        } catch (...) { p.endpoint = {}; }
    }
    return status;
}

inline CabbirdStatusV1 CABBIRD_CALL Stop(void* ctx, std::uint32_t deadline) {
    auto& p = provider;
    p.until = p.session = 0;
    if (p.ipc && p.endpoint.id) {
        p.ipc->unregister_endpoint(p.ipc->user, p.endpoint);
        p.endpoint = {};
    }
    return p.callbacks.on_stop(ctx, deadline);
}
} // namespace detail

// Attach exactly once at the public entry point. Identifiers, window
// ownership, plugin context, original update and draw calls remain intact.
inline void Attach(CabbirdPluginDescriptorV1& d) noexcept {
    if (!d.on_load || !d.on_start || !d.on_stop || d.on_load == detail::Load) return;
    detail::provider.callbacks = d;
    d.on_load = detail::Load;
    d.on_start = detail::Start;
    d.on_stop = detail::Stop;
}

inline void EnabledMask(std::uint16_t mask, std::uint16_t value) noexcept {
    auto& p = detail::provider;
    auto old = p.bits.load(std::memory_order_relaxed);
    for (;;) {
        const auto changes = (old ^ value) & mask;
        if (!changes) return;
        auto next = old ^ changes;
        if (p.until.load(std::memory_order_relaxed) > GetTickCount64())
            next |= ((changes & next) << 16) | ((changes & old) << 32);
        if (p.bits.compare_exchange_weak(old, next, std::memory_order_relaxed)) return;
    }
}
inline void Enabled(bool on, std::uint16_t mask = 1) noexcept {
    EnabledMask(mask, on ? mask : 0);
}
inline void Used(std::uint16_t mask = 1) noexcept {
    auto& p = detail::provider;
    const auto bits = std::uint64_t{mask} << 48;
    if (!mask || (p.bits.load(std::memory_order_relaxed) & bits) == bits) return;
    const auto until = p.until.load(std::memory_order_relaxed);
    if (until && GetTickCount64() < until) p.bits.fetch_or(bits, std::memory_order_relaxed);
}

} // namespace cabbird::plugins::usage
