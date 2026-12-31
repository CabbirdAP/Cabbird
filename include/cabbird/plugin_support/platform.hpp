#pragma once

#include <thread>

namespace cabbird::plugins::platform {

// A default-constructed id is distinct from every running thread.
using ThreadId = std::thread::id;

// Thread affinity is a plugin contract. Keep it independent of the host OS API.
inline ThreadId CurrentThreadId() noexcept {
    return std::this_thread::get_id();
}

} // namespace cabbird::plugins::platform
