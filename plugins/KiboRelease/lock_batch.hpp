// lock_batch.hpp -- locks or unlocks the chosen pets, one request at a time.
//
// The game has no request for many pets at once: PetManager.ReqLockPet takes
// one pet.  The batch sends one request, waits for its reply, waits the delay
// the player chose and sends the next, so the server sees the pace of a hand.
//
// DOMAIN: Begin, Tick and Reset run in the game domain.  Only the ids of the
// pets and the GC handles of the reply destination survive between callbacks.

#pragma once

#include "cabbird/plugin_support/inventory_native.hpp"
#include "cabbird/plugin_support/native_reply.hpp"

#include <cstdint>
#include <utility>
#include <vector>

namespace cabbird::plugins::kibo_release {

class LockBatch final {
public:
    using Runtime = cabbird::plugins::native::Runtime;
    using Object = cabbird::plugins::native::Object;

    void Begin(Runtime& r, std::uint32_t owner, std::vector<std::uint64_t> pets, bool lock) {
        Reset(r);
        inventory::Require(owner && inventory::Owner(r) == owner, "Account changed; read the warehouse again");
        owner_ = owner;
        pets_ = std::move(pets);
        lock_ = lock;
        running_ = true;
    }

    // `delay` is the pause after a reply before the next request, in
    // milliseconds.
    void Tick(Runtime& r, std::uint64_t now, std::uint64_t delay) {
        if (!running_) return;
        if (inbox_.Active()) {
            if (const auto reply = inbox_.Poll(r)) {
                inbox_.Reset(r);
                if (reply->code == 0) settled_.push_back(pets_[next_]);
                else code_ = reply->code;
                ++next_;
                sendAt_ = now + delay;
                // The last reply ends the batch at once, and not a delay
                // later, so a stop pressed then does not cut a finished one.
                if (next_ >= pets_.size()) Finish(r, 0);
            } else if (now >= started_ + kReplyTimeout) {
                Finish(r, -1);
            }
            return;
        }
        // A stop waits for the reply of the request that is out, for the
        // server may have done it and the pet must be counted.
        if (stopping_) { Finish(r, -5); return; }
        // The player is not there while a map loads.  The batch waits for
        // the player and goes on, unless it is another one.
        const auto owner = inventory::Owner(r);
        if (owner != owner_) {
            if (owner) Finish(r, -3);
            return;
        }
        if (now < sendAt_) return;
        Send(r, now);
    }

    // Asks the batch to stop once the request that is out has its reply.
    void RequestStop() noexcept { stopping_ = true; }

    // Ends a batch that cannot go on at once, and keeps what it has done.
    void Stop(Runtime& r, std::int32_t code) noexcept {
        if (running_) Finish(r, code);
    }

    void Reset(Runtime& r) noexcept {
        inbox_.Reset(r);
        owner_ = 0; next_ = 0; code_ = 0; started_ = 0; sendAt_ = 0;
        lock_ = false; running_ = false; finished_ = false; stopping_ = false;
        pets_.clear(); settled_.clear();
    }
    bool ReleaseHandles(const CabbirdIl2CppServiceV2* service) noexcept { return inbox_.Release(service); }

    bool Running() const noexcept { return running_; }
    bool Finished() const noexcept { return finished_; }
    bool Lock() const noexcept { return lock_; }
    // Zero when every pet is in the state that was asked for.  Otherwise the
    // last refusal of the server, or: -1 the server did not answer, -3 the
    // account changed, -5 the player stopped the batch, 10811 a pet is gone,
    // 10846 a request did not go out, or the code the caller gave to Stop.
    std::int32_t Code() const noexcept { return code_; }
    // The pets the server has put into the state that was asked for.
    const std::vector<std::uint64_t>& Settled() const noexcept { return settled_; }
    std::size_t Handled() const noexcept { return next_; }
    std::size_t Total() const noexcept { return pets_.size(); }

private:
    static constexpr std::uint64_t kReplyTimeout = 12000;

    void Finish(Runtime& r, std::int32_t code) noexcept {
        inbox_.Reset(r);
        running_ = false;
        finished_ = true;
        if (code) code_ = code;
    }

    // Sends the request of the next pet that is still in the warehouse.
    //
    // The scan says which pets are not yet in the state that is asked for.
    // The lock the game shows is not asked again, for the game may show it
    // only when the server tells it so.
    void Send(Runtime& r, std::uint64_t now) {
        auto* owned = inventory::OwnPets(r, inventory::Store(r));
        while (next_ < pets_.size() && !Present(r, owned, pets_[next_])) {
            code_ = 10811;
            ++next_;
        }
        if (next_ >= pets_.size()) { Finish(r, 0); return; }
        auto id = pets_[next_];
        auto lock = lock_;
        try {
            // The inbox is installed before the call, for the game may answer
            // at once.
            inbox_.Create(r);
            started_ = now;
            inventory::Call(r, inventory::Manager(r), "ReqLockPet", "System.Void",
                {"System.UInt64", "System.Boolean", "Azur.Gameplay.Core.Net.OnNetMsgCallback"},
                {&id, &lock, inbox_.Callback(r)});
        } catch (...) { Finish(r, 10846); throw; }
    }

    static bool Present(Runtime& r, Object* owned, std::uint64_t id) {
        return r.Value<bool>(inventory::Call(r, owned, "ContainsKey", "System.Boolean", {"System.UInt64"}, {&id}));
    }

    cabbird::plugins::native::ReplyInbox inbox_;
    std::uint32_t owner_{};
    std::vector<std::uint64_t> pets_, settled_;
    std::size_t next_{};
    std::int32_t code_{};
    std::uint64_t started_{}, sendAt_{};
    bool lock_{}, running_{}, finished_{}, stopping_{};
};

}  // namespace cabbird::plugins::kibo_release
