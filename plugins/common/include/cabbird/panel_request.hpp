// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "cabbird/sdk/cpp.hpp"
#include "cabbird/sdk/services/ipc.h"

#include <charconv>
#include <cstdint>
#include <cstring>
#include <string_view>

namespace cabbird::plugins::panel_link {
// An in-process navigation request. No storage, networking or game commands.
// Ownership is compared locally. Never copy these bytes to an upload DTO.
struct Selection {
    std::uint64_t time{};
    std::uint32_t player{},hero{},level{},reserved{};
    bool Current(std::uint64_t now) const noexcept {
        return time && time<=now && now-time<3000 && player && hero && hero<=0x7fffffff &&
               level && level<=999 && !reserved;
    }
    bool Matches(std::string_view account) const noexcept {
        std::uint32_t n{};
        const auto end=account.find('-');
        if(!player || end==account.npos || end==0 || end+1>=account.size())return false;
        const auto r=std::from_chars(account.data(),account.data()+end,n);
        return r.ec==std::errc{} && r.ptr==account.data()+end && n==player;
    }
};
static_assert(sizeof(Selection)==24);

inline CabbirdIpcEndpointSelectorV1 Selector() noexcept {
    CabbirdIpcEndpointSelectorV1 s{sizeof(s)};
    s.endpoint_id=sdk::StringView("cabbird.special-kibo-daily.preview");
    s.major_version=1;
    // SHA-256 cabbird.daily.preview/v1;le;u64:time;u32:player;u32:hero;u32:level;u32:reserved
    s.request_schema={{0xf6,0x1c,0x1d,0xbd,0xf8,0x9a,0x5,0x6b,0x52,0x92,0x9,0x67,0x1d,0x79,0xc4,0xd6,0xe4,0x36,0xa5,0x88,0x8e,0xe3,0x67,0xcc,0xe4,0x63,0xaf,0x9b,0x3e,0xfa,0xfd,0xe8}};
    // SHA-256 cabbird.daily.preview/v1;le;u8:accepted
    s.response_schema={{0x22,0x32,0x4c,0xe9,0x76,0xfc,0xf7,0x75,0x54,0x22,0x84,0x60,0x91,0xf5,0xf1,0xe6,0xb4,0xf,0x40,0xa3,0xf,0x24,0x56,0x64,0x67,0x9c,0xec,0xfb,0x58,0xde,0x76,0x41}};
    return s;
}
inline CabbirdIpcEndpointDescriptorV1 Endpoint() noexcept {
    const auto s=Selector();
    CabbirdIpcEndpointDescriptorV1 d{sizeof(d)};
    d.endpoint_id=s.endpoint_id;
    d.major_version=s.major_version;
    d.request_schema=s.request_schema;
    d.response_schema=s.response_schema;
    d.modes=CABBIRD_IPC_MODE_V1_ASYNC_REQUEST;
    d.affinity=CABBIRD_IPC_AFFINITY_V1_WORKER;
    d.reentrancy=CABBIRD_IPC_REENTRANCY_V1_REJECT;
    d.maximum_request_bytes=sizeof(Selection);
    d.maximum_response_bytes=1;
    d.maximum_queue_depth=1;
    d.timeout_milliseconds=2000;
    return d;
}
inline Selection Read(const CabbirdIpcRequestContextV1* caller,CabbirdByteSpanV1 bytes,
                      std::uint64_t now) noexcept {
    Selection s{};
    if(!caller || caller->struct_size<sizeof(*caller) || !caller->caller_plugin_id.data ||
       std::string_view(caller->caller_plugin_id.data,caller->caller_plugin_id.size)!="carolbcsi.damage-stats" ||
       !bytes.data || bytes.size!=sizeof(s))return {};
    std::memcpy(&s,bytes.data,sizeof(s));
    return s.Current(now)?s:Selection{};
}
} // namespace cabbird::plugins::panel_link
