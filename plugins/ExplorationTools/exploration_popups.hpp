#pragma once
#include "exploration_access.hpp"
#include <array>

namespace exploration {
// On clients without these pages, checkPageOpen logs a missing PageConfig
// and a stack trace for every probe. Discover the optional names from live
// pages first. Only the availability flags survive a Game callback.
class PopupPages final {
public:
    bool Open(Access& a, Object* ui, std::string_view name, ULONGLONG now) {
        for (std::size_t i{}; i < names_.size(); ++i) {
            if (name != names_[i]) continue;
            if (!known_[i] && now >= next_) {
                next_ = now + 250;
                try { Discover(a); }
                catch (const std::exception&) { /* Retry discovery next poll without blocking known pages. */ }
            }
            if (!known_[i]) return false;
            break;
        }
        return a.Boolean(a.Call(ui, "checkPageOpen", {a.String(name)}));
    }
private:
    void Discover(Access& a) {
        constexpr auto manager = "Azur.Gameplay.UI.UIManager";
        const auto* all = a.r.TryMethod(manager, "GetAllPages", "System.Collections.Generic.List<Azur.Gameplay.UI.Page>",
            {"Azur.Gameplay.EUIGroup"}, true);
        if (!all) return;
        // Groups are sparse. Passing a guessed group to UIManager can throw.
        for (auto* key : a.r.Keys(a.Static(manager, "m_groupMode"))) {
            auto group = a.Int(key);
            for (auto* page : a.Items(a.r.Invoke(all, nullptr, {&group}))) {
                auto* name = a.Get(page, "pageName");
                if (!name) name = a.Get(a.Get(page, "scriptObject"), "pageName");
                if (!name) name = a.Get(page, "name");
                if (!name || a.Type(name) != "System.String") continue;
                const auto text = a.Text(name);
                for (std::size_t i{}; i < names_.size(); ++i)
                    if (text == names_[i]) known_[i] = true;
            }
        }
    }
    static constexpr std::array<std::string_view,3> names_{"pageCommonReward","pageChallengeSuccess","pageChallengeResult"};
    std::array<bool,names_.size()> known_{};
    ULONGLONG next_{};
};
} // namespace exploration
