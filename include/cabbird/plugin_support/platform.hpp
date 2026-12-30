#pragma once

#include <cstdint>
#include <functional>
#include <thread>

namespace cabbird::plugins::platform {

using ThreadId = std::uint64_t;

// Thread affinity is a plugin contract. Keep it independent of the host OS API.
inline ThreadId CurrentThreadId() noexcept {
    return static_cast<ThreadId>(std::hash<std::thread::id>{}(std::this_thread::get_id()));
}

} // namespace cabbird::plugins::platform
