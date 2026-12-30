// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "cabbird/sdk/cpp.hpp"
#include "cabbird/sdk/services/ipc.h"

namespace cabbird::plugins::activity {
// Process-local only. The two identifiers reject an event crossing logins.
// No names, settings, text or user input are exchanged. The daily journal
// keeps its own consent state and never forwards this record to a server.
enum Feature : std::uint16_t { Skill=1, Capture=2, Evolve=4, Incubate=8 };
struct Report {
    std::uint64_t display;
    std::uint32_t player;
    std::uint16_t enabled,used;
};
static_assert(sizeof(Report)==16);
inline CabbirdIpcEndpointSelectorV1 Selector() {
    CabbirdIpcEndpointSelectorV1 item{sizeof(item)};
    item.endpoint_id=sdk::StringView("cabbird.special-kibo-daily.activity");
    item.major_version=1;
    // SHA-256 of these UTF-8 contract strings without line breaks.
    // cabbird.special-kibo-daily.activity/request/v1;le;u64:display;u32:player;u16:enabled;u16:used
    item.request_schema={{0xe4,0xc8,0x9f,0x35,0xc6,0x02,0x87,0x10,0x9c,0x41,0xa9,0xe4,0xb8,0x13,0xf2,0x6b,0xe0,0x2b,0xf4,0x01,0xa1,0x00,0xf0,0xee,0x92,0x3a,0x6c,0x16,0xb8,0x82,0x5a,0x0c}};
    // cabbird.special-kibo-daily.activity/response/v1;u8:received
    item.response_schema={{0xd1,0x31,0x40,0x38,0x47,0x0d,0x49,0xd7,0x92,0x1b,0xe8,0xd3,0x0b,0xb5,0x41,0x73,0xd4,0x64,0x47,0x56,0x58,0xcb,0xd1,0x7f,0x62,0x71,0x05,0x7b,0x95,0xee,0x43,0xd7}};
    return item;
}
inline CabbirdIpcEndpointDescriptorV1 Endpoint() {
    const auto id=Selector();
    CabbirdIpcEndpointDescriptorV1 item{sizeof(item)};
    item.endpoint_id=id.endpoint_id;
    item.major_version=1;
    item.request_schema=id.request_schema;
    item.response_schema=id.response_schema;
    item.affinity=CABBIRD_IPC_AFFINITY_V1_CALLER;
    item.modes=CABBIRD_IPC_MODE_V1_SYNC_REQUEST;
    item.maximum_request_bytes=sizeof(Report);
    item.maximum_response_bytes=1;
    item.maximum_queue_depth=1;
    item.timeout_milliseconds=50;
    return item;
}
inline void Notify(const CabbirdIpcServiceV1* ipc,const Report& report) noexcept {
    if (!ipc || !report.player || !report.display) return;
    const auto id=Selector();
    std::uint8_t received{};
    std::size_t size{};
    ipc->invoke(ipc->user,&id,{reinterpret_cast<const std::uint8_t*>(&report),sizeof(report)},{&received,1},&size);
}
}
