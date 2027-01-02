// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

void MarkActivity(skd_notice::Activity& day, int minute, int category, int action) {
    using namespace skd_notice;
    // 1 enabled, 2 observed use, 3 disabled, 4 viewed, 5 provider no
    // longer observed, 6 session start, 7 verified notice, 8 session end.
    if (minute < 0 || minute >= 1440 || (category > 11 && !KnownSignal(category))) return;
    if (action == 1 || action == 2) {
        if (const int group = Category(category); group >= 0) day.flags[group] |= unsigned(action);
        if (KnownSignal(category)) {
            day.signals[category] |= action;
            day.signals[Code(ModuleId(category))] |= action;
        }
    }
    if (!day.detailed) return;
    if (day.latest.empty()) {
        for (const auto& event : day.events) day.latest[event[1]] = {event[0], event[2]};
    }
    auto& last = day.latest[category];
    if (last[1] == action && (action == 1 || action == 3 || action == 5 || last[0] == minute)) return;
    last = {minute, action};
    if (day.events.size() >= 32768) {
        // Keep the day-wide aggregates and newest evidence even on an
        // unusually busy client. Mark the interval as incomplete in the UI.
        day.events.erase(day.events.begin(), day.events.begin() + 2048);
        day.truncated = true;
    }
    day.events.push_back({minute, category, action});
}

// Called with the journal lock. Only successful daily operations use this
// path. Merely opening a journal page never counts as using the feature.
void RecordDailyUse(Context& c, int feature) {
    using namespace skd_notice;
    auto& s = c.notices;
    if (s.live.empty() || !SessionReady(c) || PlayerKey(c, c.account) != s.live ||
        !c.clock.Synced() || c.clock.CivilDay() != s.liveDay) return;
    const auto pos = s.data.profiles.find(s.live);
    if (pos == s.data.profiles.end() || !pos->second.Observing()) return;
    auto& day = pos->second.activity[s.liveDay];
    const auto wall = c.clock.Wall();
    const auto count = day.events.size();
    MarkActivity(day, wall.wHour * 60 + wall.wMinute, Code(daily, feature), 2);
    if (count != day.events.size()) NoticeChanged(c);
}

void ApplySample(skd_notice::Activity& day, skd_notice::Service::Live& prior,
                 int id, int minute, const cabbird::plugins::usage::Sample* sample) {
    using namespace skd_notice;
    if (!sample) {
        if (prior.present) MarkActivity(day, minute, Code(id), 5);
        prior = {};
        return;
    }
    if (!prior.present) MarkActivity(day, minute, Code(id), 1);
    const auto touched = (sample->enabled ^ prior.enabled) | sample->started | sample->stopped | sample->used;
    for (int bit = 0; bit < 16; ++bit) {
        const int mask = 1 << bit;
        if (!(mask & touched)) continue;
        const int code = Code(id, bit + 1);
        const bool on = (sample->enabled & mask) != 0;
        // Sub-poll start and stop flags establish both transitions. Keep
        // their final state without fabricating sub-second timestamps.
        if (on && (mask & sample->stopped)) MarkActivity(day, minute, code, 3);
        if (!on && (mask & sample->started)) MarkActivity(day, minute, code, 1);
        if (on && (mask & (sample->started | (sample->enabled ^ prior.enabled) | sample->stopped)))
            MarkActivity(day, minute, code, 1);
        if (sample->used & mask) MarkActivity(day, minute, code, 2);
        if (!on && (mask & (sample->stopped | (sample->enabled ^ prior.enabled) | sample->started)))
            MarkActivity(day, minute, code, 3);
    }
    prior = {true, sample->enabled};
}

// Worker only. During IPC the journal is unlocked and the provider touches
// only its own atomic flags. A login, day or permission change invalidates
// the entire poll. A stale generation never supplies the next user's events.
void PollActivity(Context& c) {
    using namespace skd_notice;
    using namespace cabbird::plugins::usage;
    auto& s = c.notices;
    std::uint64_t session{};
    auto ready = [&] {
        return c.running && !s.live.empty() && s.ipc && s.ipc->invoke && s.session && !s.unreadable &&
            SessionReady(c) && PlayerKey(c, c.account) == s.live && c.clock.Synced() &&
            c.clock.CivilDay() == s.liveDay && s.data.profiles.contains(s.live) &&
            s.data.profiles.at(s.live).Observing();
    };
    {
        std::scoped_lock lock(c.mutex);
        if (!s.pollDue || !ready()) return;
        session = s.session;
        s.pollDue = false;
    }
    struct Result { Sample sample; bool ok{}, absent{}; };
    std::array<Result, modules.size()> readings{};
    for (const auto& module : modules) {
        if (module.id == daily) continue;
        auto& result = readings[module.id - 1];
        const auto selector = Selector(module.endpoint);
        std::size_t bytes{};
        const auto status = s.ipc->invoke(s.ipc->user, &selector,
            {reinterpret_cast<const std::uint8_t*>(&session), sizeof(session)},
            {reinterpret_cast<std::uint8_t*>(&result.sample), sizeof(Sample)}, &bytes);
        result.ok = Succeeded(status) && bytes == sizeof(Sample);
        result.absent = status.code == CABBIRD_STATUS_V1_NOT_FOUND;
    }
    std::scoped_lock lock(c.mutex);
    if (!ready() || s.session != session) return;
    auto& day = s.data.profiles.at(s.live).activity.at(s.liveDay);
    const auto before = day.events.size();
    const auto signals = day.detailed ? std::map<int,int>{} : day.signals;
    for (const auto& module : modules) {
        const auto& result = readings[module.id - 1];
        if (!result.ok && !result.absent) continue;
        ApplySample(day, s.modulesLive[module.id - 1], module.id, s.lastMinute,
                    result.ok ? &result.sample : nullptr);
    }
    if (day.events.size() != before || (!day.detailed && signals != day.signals)) ++s.version;
}
