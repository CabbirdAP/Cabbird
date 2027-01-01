#pragma once

namespace special_kibo::detail {
// Per-report business outcome; independent of the hook transport and packet layout.
enum class PacketResult { Ignored, Observed, Replaced, Failed };
}
