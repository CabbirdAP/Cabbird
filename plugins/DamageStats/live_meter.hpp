// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "kibo_appearance.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <compare>
#include <string>
#include <vector>
#include <utility>

namespace damage_stats {
struct HitKey {
    std::uint64_t id;
    int version;
    std::uint32_t index;
    bool operator==(const HitKey&) const = default;
};

class HitWindow {
    bool primed{};
    std::vector<HitKey> previous;
public:
    std::vector<std::size_t> Update(const std::vector<HitKey>& current) {
        std::vector<std::size_t> fresh;
        if (primed) {
            for (std::size_t i = 0; i < current.size(); ++i) {
                if (std::find(previous.begin(), previous.end(), current[i]) == previous.end())
                    fresh.push_back(i);
            }
        }
        previous = current;
        primed = true;
        return fresh;
    }
};

struct LiveDetail {
    double damage{};
    unsigned hits{};
    std::string target;
};
enum class SourceKind { Unknown, Hero, Pet };
struct LiveSource {
    std::string actor;
    int skill{};
    std::string target;
    SourceKind kind{};
    std::uint64_t targetId{};
    auto operator<=>(const LiveSource&) const = default;
};
struct LiveRow {
    int player{};
    std::string name;
    double hero{}, pet{};
    int latestSkill{};
    bool local{};
    void Credit(SourceKind kind, int skill, double amount) {
        if (kind == SourceKind::Hero) hero += amount;
        if (kind == SourceKind::Pet) pet += amount;
        if (skill > 0) latestSkill = skill;
        total += amount;
        ++hits;
    }
    double total{};
    unsigned hits{};
    std::map<LiveSource, LiveDetail> sources;
};

inline constexpr std::size_t kDamageBins = 40;
inline constexpr auto kIdleTimeout = std::chrono::seconds(15);
// Include the last hit in the last bin. Use the same boundaries for live data and replays.
inline std::size_t DamageBin(std::uint64_t offset, std::uint64_t duration) {
    return (std::min)(static_cast<std::size_t>(double(offset) * kDamageBins / double(duration)), kDamageBins - 1);
}
struct Fight {
    unsigned number{};
    double seconds{}, total{};
    std::vector<LiveRow> rows;
    std::int64_t started{};
    std::array<std::uint64_t,kDamageBins> curve{};
    bool from_archive{};
    int map{};
    std::chrono::steady_clock::time_point lastDamage{};
    // Three players, each with up to three heroes and three companions.
    // Keep owner identity even when the same hero appears on both teams.
    struct Portrait {
        SourceKind kind{};
        int config{};
        bool linked{};
        unsigned form{};
        KiboColors colors;
        int player{};
    };
    std::array<Portrait,18> lineup{};
    bool VisibleOnMeter(std::chrono::steady_clock::time_point now) const {
        return !from_archive && now - lastDamage < kIdleTimeout;
    }
};
using Fights = std::vector<std::shared_ptr<const Fight>>;
struct LiveHit {
    std::int64_t time;
    int player, skill;
    std::string actor, target;
    double amount;
    SourceKind kind{};
    std::string playerName;
    std::uint64_t targetId{};
    std::uint64_t observedExecution{};
};
struct Participant {
    int player{};
    std::string name;
    SourceKind kind{};
    auto operator<=>(const Participant&) const = default;
};
struct StatusEffect {
    int id{}, stacks{};
    std::string name;
    Participant from;
};
using ActiveEffects = std::map<std::uint64_t, StatusEffect>;
struct Observation {
    enum Type { Baseline, Add, Change, Remove, Action, Stop } type;
    std::int64_t time{};
    Participant actor;
    std::uint64_t instance{};
    StatusEffect effect;
    int skill{};
};
struct PetBuild {
    struct Aptitude { std::uint32_t attribute, level, initial; std::int32_t value; };
    struct Skill { std::uint32_t id, level, slot; };
    std::vector<Aptitude> aptitudes;
    std::vector<std::uint32_t> talents;
    std::vector<Skill> genes, skills;
    std::optional<std::uint32_t> rank, grade;
    std::optional<int> special;
    bool identified{};
    KiboColors colors;
};
struct UnitDescription {
    std::int64_t time{};
    Participant actor;
    int level{}, config{};
    std::vector<std::pair<std::string, std::int64_t>> attributes;
    PetBuild pet;
};
struct Recording {
    std::vector<LiveHit> hits;
    std::string reason;
    int map{};
    std::map<std::uint64_t, std::string> targetLabels;
    std::vector<Observation> observations;
    std::map<int, std::string> names;
    std::vector<UnitDescription> units;
    int local_player_id{};
    // A pair is a simultaneous observation, never a claim about a slot number.
    std::map<Participant, Participant> partners;
};

class Meter {
public:
    using Clock = std::chrono::steady_clock;
    void Scene(int id) {
        if (world != id) {
            Finish("map_change");
            world = id;
        }
    }
    void Record(Clock::time_point now, int player, const std::string& actor, int skill, double damage,
                const std::string& target = {}, SourceKind kind = SourceKind::Unknown,
                const std::string& playerName = {}, std::uint64_t targetId = 0, bool local = false) {
        // The archive stores whole points per hit. Use the same unit for
        // rankings, source totals and the live graph before aggregating.
        if (player <= 0 || !std::isfinite(damage) || damage < 0 || damage > 1e12) return;
        damage = std::round(damage);
        Expire(now);
        if (players.empty()) {
            if (!damage) return;
            first = now;
            ++number;
            started = std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count();
        }
        // Entity labels can arrive after the first hit and several monsters
        // can have the same name. Keep identity separate from display text.
        if (targetId) {
            auto& label = targets[targetId];
            if (!label.ordinal) label.ordinal = targets.size();
            if (label.name.empty() && !target.empty()) {
                label.name = target;
                ++targetCounts[target];
            }
        }
        const auto fallback = targetId ? std::string{} : target;
        hits.push_back({started + std::chrono::duration_cast<std::chrono::nanoseconds>(now - first).count(),
                        player, skill, actor, fallback, damage, kind, playerName, targetId});
        // A fully absorbed hit belongs in the event log, but cannot open or
        // prolong an encounter, contribute damage or count as a scoring hit.
        if (!damage) return;
        if (skill > 0) {
            const auto it = states.find({player,actor,kind});
            if (it != states.end() && it->second.sampleTime == hits.back().time && it->second.skill == skill)
                hits.back().observedExecution = it->second.execution;
        }
        last = now;
        auto& row = players[player];
        row.player = player;
        row.local |= local;
        if (!playerName.empty()) row.name = playerName;
        row.Credit(kind, skill, damage);
        auto& detail = row.sources[{actor, skill, fallback, kind, targetId}];
        detail.damage += damage;
        ++detail.hits;
    }
    bool Active() const { return !hits.empty(); }
    unsigned Number() const { return number; }
    void Battle(bool active, Clock::time_point = Clock::now()) {
        if (!Active()) return;
        if (active) {
            wasInBattle = true;
            // A persistent battle flag is not damage and must not keep the HUD alive.
        }
        else if (wasInBattle) Finish("battle_end");
    }
    void Pair(const Participant& hero, const Participant& pet) {
        if (hero.kind!=SourceKind::Hero || pet.kind!=SourceKind::Pet || hero.player!=pet.player ||
            hero.name.empty() || pet.name.empty() || !players.contains(hero.player)) return;
        // A swap or ambiguous identity invalidates the link for this encounter.
        for (const auto& [a,b]:{std::pair{hero,pet},std::pair{pet,hero}}) {
            auto [it,inserted]=partners.try_emplace(a,b);
            if (!inserted && it->second!=b) it->second={};
        }
    }
    void Describe(Clock::time_point now, const Participant& actor, int level, int config,
                  std::vector<std::pair<std::string, std::int64_t>> attributes = {}, PetBuild pet = {}) {
        if (!Active() || !players.contains(actor.player) || actor.kind == SourceKind::Unknown || level <= 0 || config <= 0) return;
        auto& previous = states[actor];
        if (previous.config!=config) { previous.form=0; previous.colors={}; }
        const bool hasForm=pet.identified && pet.special && *pet.special>=0 && *pet.special<=5;
        if (hasForm) {
            previous.form=static_cast<unsigned>(*pet.special);
            previous.colors=KiboColors::From(previous.form,pet.colors.alternate,pet.colors.material);
        }
        if (previous.level == level && previous.config == config) {
            if (pet.identified) for (auto it=units.rbegin(); it!=units.rend(); ++it) {
                if (it->actor != actor || it->config != config) continue;
                if (!it->pet.identified) it->pet=std::move(pet);
                else if (hasForm) {
                    it->pet.special=pet.special;
                    it->pet.colors=previous.colors;
                }
                break;
            }
            return;
        }
        previous.level = level;
        previous.config = config;
        units.push_back({started + std::chrono::duration_cast<std::chrono::nanoseconds>(now - first).count(),
                         actor, level, config, std::move(attributes), std::move(pet)});
    }
    void Observe(Clock::time_point now, const Participant& actor, const ActiveEffects* effects, int skill, int frame) {
        if (!Active() || !players.contains(actor.player)) return;
        const auto time = started + std::chrono::duration_cast<std::chrono::nanoseconds>(now - first).count();
        auto& previous = states[actor];
        if (skill >= 0) {
            if (previous.skill != skill || (skill && frame < previous.frame)) {
                if (previous.skill > 0)
                    observations.push_back({Observation::Stop, time, actor, previous.execution, {}, previous.skill});
                if (skill > 0) {
                    previous.execution = ++execution;
                    observations.push_back({Observation::Action, time, actor, previous.execution, {}, skill});
                }
            }
            previous.skill = skill;
            previous.frame = frame;
            previous.sampleTime = time;
            // A matching live skill sample is weaker than an explicit cast
            // reference. Never attach delayed hits to the last cached cast.
            if (skill > 0) {
                for (auto hit = hits.rbegin(); hit != hits.rend() && hit->time == time; ++hit) {
                    if (hit->amount > 0 && hit->skill == skill && hit->player == actor.player &&
                        hit->kind == actor.kind && hit->actor == actor.name)
                        hit->observedExecution = previous.execution;
                }
            }
        }
        // Missing metadata is not an empty buff list. Leave the interval open.
        if (!effects) return;
        for (const auto& [instance, old] : previous.effects) {
            const auto next = effects->find(instance);
            if (next == effects->end() || next->second.id != old.id)
                observations.push_back({Observation::Remove, time, actor, instance, old});
        }
        for (const auto& [instance, effect] : *effects) {
            const auto prior = previous.effects.find(instance);
            if (prior == previous.effects.end() || prior->second.id != effect.id)
                observations.push_back({previous.observed ? Observation::Add : Observation::Baseline,
                                        time, actor, instance, effect});
            else if (prior->second.stacks != effect.stacks ||
                     (!effect.from.name.empty() && prior->second.from != effect.from))
                observations.push_back({Observation::Change, time, actor, instance, effect});
        }
        previous.effects = *effects;
        previous.observed = true;
    }
    void ResolveName(int id, const std::string& name, bool local) {
        if (auto it = players.find(id); it != players.end()) {
            if (!name.empty()) it->second.name = name;
            it->second.local |= local;
        }
    }
    std::vector<LiveRow> Snapshot() const {
        std::vector<LiveRow> rows;
        for (const auto& pair : players) {
            auto& row = rows.emplace_back(pair.second);
            for (auto& [key, detail] : row.sources)
                detail.target = key.targetId ? TargetLabel(key.targetId) : key.target;
        }
        std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) {
            return a.total != b.total ? a.total > b.total : a.player < b.player;
        });
        return rows;
    }
    Fights History() const {
        auto result = history;
        if (!players.empty()) result.push_back(Current());
        return result;
    }
private:
    std::string TargetLabel(std::uint64_t id) const {
        const auto& label = targets.at(id);
        if (label.name.empty()) return "#" + std::to_string(label.ordinal);
        if (targetCounts.at(label.name) == 1) return label.name;
        return label.name + " #" + std::to_string(label.ordinal);
    }
    void CopyParticipants(Recording& recording) const {
        int local{};
        for (const auto& [id, row] : players) {
            if (!row.name.empty()) recording.names.emplace(id, row.name);
            // A conflicting local flag cannot identify the recording player.
            if (row.local) local = local ? -1 : id;
        }
        if (local > 0) recording.local_player_id = local;
        for (const auto& [pet,hero]:partners)
            if (pet.kind==SourceKind::Pet && hero.kind==SourceKind::Hero && partners.at(hero)==pet)
                recording.partners.emplace(pet,hero);
    }
    std::shared_ptr<const Fight> Current() const {
        // Keep DPS and the curve aligned with the log, independently of the HUD timeout.
        const auto duration=hits.empty() ? 0 : hits.back().time-started;
        Fight fight{number, static_cast<double>(duration) / 1e9, 0, Snapshot()};
        fight.started = started;
        fight.map = world;
        fight.lastDamage = last;
        std::size_t slot{};
        const auto append=[&](const Participant& actor,const auto& state,bool linked=false) {
            if (state.config && slot<fight.lineup.size())
                fight.lineup[slot++]={actor.kind,state.config,linked,state.form,state.colors,actor.player};
        };
        for (const auto& [actor,state] : states) {
            if (actor.kind!=SourceKind::Hero || !state.config) continue;
            append(actor,state);
            auto it=partners.find(actor);
            if (it==partners.end() || it->second.kind!=SourceKind::Pet || partners.at(it->second)!=actor) continue;
            if (auto pet=states.find(it->second);pet!=states.end()) append(pet->first,pet->second,true);
        }
        for (const auto& [actor,state] : states) {
            if (actor.kind!=SourceKind::Pet) continue;
            auto it=partners.find(actor);
            if (it==partners.end() || it->second.kind!=SourceKind::Hero || partners.at(it->second)!=actor ||
                !states.contains(it->second) || !states.at(it->second).config) append(actor,state);
        }
        if (duration > 0) {
            // Hits arrive in clock order. As duration grows each bin's right edge
            // can only move forward. Start at the later of its cached prefix and
            // the preceding bin's new prefix, so a cold snapshot needs just one pass.
            CurvePrefix previous{};
            for (std::size_t bin = 0; bin < kDamageBins; ++bin) {
                auto& edge = curvePrefixes[bin];
                if (edge.count < previous.count) edge = previous;
                while (edge.count < hits.size() && DamageBin(hits[edge.count].time - started, duration) <= bin) {
                    edge.damage += static_cast<std::uint64_t>(hits[edge.count].amount);
                    ++edge.count;
                }
                fight.curve[bin] = edge.damage - previous.damage;
                previous = edge;
            }
        }
        for (const auto& row : fight.rows) fight.total += row.total;
        return std::make_shared<const Fight>(std::move(fight));
    }
public:
    void Expire(Clock::time_point now) {
        if (!players.empty() && now - last >= kIdleTimeout) Finish("timeout");
    }
    std::vector<Recording> Take() { return std::exchange(completed, {}); }
    // Only requested by an open report. The HUD keeps using the lightweight Fight.
    std::shared_ptr<const Recording> Preview(std::int64_t start) const {
        if (!Active() || started != start) return {};
        auto view = std::make_shared<Recording>();
        view->map = world;
        view->hits = hits;
        for (const auto& [id, _] : targets) view->targetLabels.emplace(id, TargetLabel(id));
        CopyParticipants(*view);
        for (const auto& event : observations)
            if (event.time <= hits.back().time) view->observations.push_back(event);
        for (const auto& unit : units)
            if (unit.time <= hits.back().time) view->units.push_back(unit);
        return view;
    }
    bool Forget(std::int64_t start) {
        return std::erase_if(history, [start](const auto& fight) { return fight->started == start; }) != 0;
    }
    bool DiscardExpired(std::chrono::system_clock::time_point now) {
        const auto cutoff = std::chrono::duration_cast<std::chrono::nanoseconds>(
            (now - std::chrono::hours(24)).time_since_epoch()).count();
        return std::erase_if(history, [&](const auto& fight) {
            return fight->started + static_cast<std::int64_t>(fight->seconds * 1e9) <= cutoff;
        }) != 0;
    }
    void Finish(const char* reason) {
        if (players.empty()) return;
        if (history.size() == 32) history.erase(history.begin());
        history.push_back(Current());
        // Resolve each name once. The archive worker joins it to the hits.
        auto& recording = completed.emplace_back(Recording{std::exchange(hits, {}), reason, world, {}});
        curvePrefixes = {};
        for (const auto& entry : targets)
            recording.targetLabels.emplace(entry.first, TargetLabel(entry.first));
        CopyParticipants(recording);
        for (auto& event : observations)
            if (event.time <= recording.hits.back().time) recording.observations.push_back(std::move(event));
        for (auto& unit : units)
            if (unit.time <= recording.hits.back().time) recording.units.push_back(std::move(unit));
        units.clear();
        observations.clear();
        states.clear();
        partners.clear();
        execution = 0;
        wasInBattle = false;
        players.clear();
        targets.clear();
        targetCounts.clear();
    }
private:
    std::int64_t started{};
    std::vector<LiveHit> hits;
    struct CurvePrefix { std::size_t count{}; std::uint64_t damage{}; };
    mutable std::array<CurvePrefix, kDamageBins> curvePrefixes{};
    struct UnitState {
        int skill{}, frame{};
        int level{}, config{};
        unsigned form{}; KiboColors colors;
        std::int64_t sampleTime{};
        std::uint64_t execution{};
        ActiveEffects effects;
        bool observed{};
    };
    std::map<Participant, UnitState> states;
    std::map<Participant, Participant> partners;
    std::vector<Observation> observations;
    std::vector<UnitDescription> units;
    bool wasInBattle{};
    std::uint64_t execution{};
    std::vector<Recording> completed;
    unsigned number{};
    Clock::time_point first{};
    Fights history;
    int world{};
    Clock::time_point last{};
    std::map<int, LiveRow> players;
    struct Target { std::string name; std::size_t ordinal{}; };
    std::map<std::uint64_t, Target> targets;
    std::map<std::string, std::size_t> targetCounts;
};
} // namespace damage_stats
