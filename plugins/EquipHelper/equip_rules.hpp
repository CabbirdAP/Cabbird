#pragma once

// Pure selection rules for accessories and soul essences. No SDK or game access lives here, so
// the same functions judge the panel's list and recheck each live item right before a request.
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

namespace equiphelper {

enum class Kind : int { Accessory = 0, Soul = 1 };

// One owned item as the game describes it. Accessory rarity, slot and set come from the
// accessory table by config id; soul essence rarity and the decompose reward come from the
// soul essence table, because the cached soul item never fills its own rarity.
struct Item {
    std::int32_t guid{};
    int config{};
    int rarity{};       // accessory 0..4 (4 gold), soul essence 2..4 (4 SSR)
    int slot{};         // accessory type 1..5
    int set{};          // accessory set id, 0 without a set
    int quality{};      // accessory 1..5 (5 legend)
    int score{};        // accessory sync score
    int star{};         // accessory grade, soul essence star (1 is the starting star)
    int level{};        // accessory enhance level from 0, soul essence level from 1
    int exp{};          // soul essence experience; above 0 once it was fed, even before level 2
    bool equipped{};
    bool locked{};
    bool known{};       // the table row of the config id was found
    bool decomposable{true}; // soul essence: the table names a decompose reward
};

// Empty lists mean "any". Accessory rules use every field; soul essence rules use rarities
// and configs only.
struct Rule {
    std::vector<int> rarities, slots, sets, qualities, configs;
    int scoreMin{0};
    int scoreMax{999};
    bool operator==(const Rule&) const = default;
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Rule, rarities, slots, sets, qualities, configs, scoreMin, scoreMax)

// Accessory smelt protections the player may lift. Equipped, locked and unknown items are
// always protected; soul essences always keep the game's own decompose conditions.
struct Guards {
    int enhanced{1};
    int starred{1};
    int gold{1};
    int legend{1};
    bool operator==(const Guards&) const = default;
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Guards, enhanced, starred, gold, legend)

enum class Block : int {
    None = 0,
    Unknown,
    Equipped,
    Locked,
    KeepRule,
    Enhanced,
    Starred,
    Gold,
    Legend,
    NoReward,
};

inline bool Contains(const std::vector<int>& values, int value) {
    return values.empty() || std::find(values.begin(), values.end(), value) != values.end();
}

inline bool Matches(const Item& item, const Rule& rule, Kind kind) {
    if (!item.known || !Contains(rule.rarities, item.rarity) || !Contains(rule.configs, item.config)) return false;
    if (kind == Kind::Soul) return true;
    return Contains(rule.slots, item.slot) && Contains(rule.sets, item.set) && Contains(rule.qualities, item.quality) &&
        item.score >= rule.scoreMin && item.score <= rule.scoreMax;
}

// Why an item must not be smelted or decomposed; None means it may be. An item the lock rule
// matches is kept even when the smelt rule matches it too.
inline Block SmeltBlock(const Item& item, Kind kind, const Rule& keep, const Guards& guards) {
    if (!item.known) return Block::Unknown;
    if (item.equipped) return Block::Equipped;
    if (item.locked) return Block::Locked;
    if (Matches(item, keep, kind)) return Block::KeepRule;
    if (kind == Kind::Soul) {
        // The game's own decompose page lists only these: level 1, first star, below SSR. Fed
        // experience is protected too. Rank is not checked there either: a breakthrough needs the
        // soul at its level cap, so the level check covers it.
        if (item.level > 1 || item.exp > 0) return Block::Enhanced;
        if (item.star > 1) return Block::Starred;
        if (item.rarity >= 4) return Block::Gold;
        if (!item.decomposable) return Block::NoReward;
        return Block::None;
    }
    if (guards.enhanced && item.level > 0) return Block::Enhanced;
    if (guards.starred && item.star > 0) return Block::Starred;
    if (guards.gold && item.rarity >= 4) return Block::Gold;
    if (guards.legend && item.quality >= 5) return Block::Legend;
    return Block::None;
}

// ---------------------------------------------------------------- Enhance / piggy cost model
//
// The offline asset assets/equip-costs.json (generated offline from the game accessory and accessory_level tables)
// gives, per accessory config, the material consumed to raise each internal level and the
// decompose return at each internal level. The plugin never derives costs from the game at
// runtime; it only reads live balances to check affordability and to reconcile after a request.

constexpr int kEssenceFirst = 1600031;   // 普通の霊精 (white)
constexpr int kEssenceLast = 1600035;    // 幻彩の霊精 (gold)
constexpr int kParticleFirst = 700;      // element particle currency ids 700..708
constexpr int kParticleLast = 708;
constexpr int kUniCurrency = 2;          // ユニ
constexpr int kEssenceCount = kEssenceLast - kEssenceFirst + 1;    // 5
constexpr int kParticleCount = kParticleLast - kParticleFirst + 1; // 9
constexpr int kEnhancePlus3 = 3;         // "+3": the game shows the internal level as +N
constexpr int kEnhanceMax = 5;           // "+5": green accessory cap

inline bool IsEssence(int id) { return id >= kEssenceFirst && id <= kEssenceLast; }
inline bool IsParticle(int id) { return id >= kParticleFirst && id <= kParticleLast; }
inline int InternalTarget(int target) { return target; }   // targets are stored as +N, which is the internal level

// One cost line is {resType, id, count}: resType 3 is a bag item (essence or material),
// resType 10 is a currency (particle or uni).
using CostItem = std::array<int, 3>;
using CostRow = std::vector<CostItem>;
struct AccessoryCost {
    int rarity{};
    int particle{};                  // the single 700..708 id this accessory stores
    std::vector<CostRow> cost;       // cost[k]: raise internal level k -> k+1; len(cost) == max level
    std::vector<CostRow> ret;        // ret[k]: decompose return at internal level k; ret[0] is empty
};

// Loads and holds the offline cost asset. No game or SDK access; safe to unit test.
class Costs final {
public:
    bool Load(const std::filesystem::path& file) {
        map_.clear(); source_.clear(); error_.clear(); loaded_ = false;
        std::ifstream input(file, std::ios::binary);
        if (!input) { error_ = "file could not be opened"; return false; }
        const auto document = nlohmann::json::parse(input, nullptr, false);
        if (document.is_discarded() || !document.is_object()) { error_ = "invalid json"; return false; }
        const auto source = document.find("source");
        if (source != document.end() && source->is_string()) source_ = source->get<std::string>();
        const auto accessory = document.find("accessory");
        if (accessory == document.end() || !accessory->is_object()) { error_ = "missing accessory table"; return false; }
        for (const auto& [key, entry] : accessory->items()) {
            int id{};
            if (const auto parsed = std::from_chars(key.data(), key.data() + key.size(), id);
                parsed.ec != std::errc{} || parsed.ptr != key.data() + key.size()) { error_ = "bad accessory id"; return false; }
            if (!entry.is_object()) { error_ = "bad accessory entry"; return false; }
            AccessoryCost info;
            info.rarity = entry.value("r", 0);
            info.particle = entry.value("p", 0);
            if (!ReadRows(entry, "cost", info.cost) || !ReadRows(entry, "ret", info.ret)) { error_ = "bad cost rows"; return false; }
            map_.emplace(id, std::move(info));
        }
        loaded_ = true;
        return true;
    }
    bool Loaded() const { return loaded_; }
    const std::string& Source() const { return source_; }
    const std::string& Error() const { return error_; }
    const AccessoryCost* Find(int config) const {
        const auto found = map_.find(config);
        return found == map_.end() ? nullptr : &found->second;
    }
    const std::unordered_map<int, AccessoryCost>& All() const { return map_; }

private:
    static bool ReadRows(const nlohmann::json& entry, const char* field, std::vector<CostRow>& rows) {
        const auto found = entry.find(field);
        if (found == entry.end() || !found->is_array()) return false;
        for (const auto& row : *found) {
            if (!row.is_array()) return false;
            CostRow parsed;
            for (const auto& item : row) {
                if (!item.is_array() || item.size() != 3 || !item[0].is_number_integer() ||
                    !item[1].is_number_integer() || !item[2].is_number_integer()) return false;
                parsed.push_back({item[0].get<int>(), item[1].get<int>(), item[2].get<int>()});
            }
            rows.push_back(std::move(parsed));
        }
        return true;
    }
    std::unordered_map<int, AccessoryCost> map_;
    std::string source_, error_;
    bool loaded_{};
};

// Which essences a target level may spend. +3 -> {1600031}; +5 -> {1600031, 1600032}.
// 1600033/34/35 are never allowed.
struct Bottles {
    std::array<bool, kEssenceCount> ok{};
};
inline Bottles AllowedBottles(int target) {
    Bottles bottles;
    bottles.ok[0] = true;                                      // 1600031
    if (target >= kEnhanceMax) bottles.ok[1] = true;     // 1600032
    return bottles;
}
inline bool BottleAllowed(const Bottles& bottles, int id) {
    if (!IsEssence(id)) return true;
    return bottles.ok[static_cast<std::size_t>(id - kEssenceFirst)];
}
// A cost row may be sent only when it exists, is non-empty (not max level) and every essence it
// uses is whitelisted. Anything else means "do not send; this item is blocked".
inline bool StepAllowed(const CostRow& row, const Bottles& allowed) {
    if (row.empty()) return false;
    for (const auto& item : row)
        if (item[0] == 3 && IsEssence(item[1]) && !BottleAllowed(allowed, item[1])) return false;
    return true;
}

// Live balances snapshot, filled from the game (essences and materials are bag items, particles
// and uni are currencies). A particle cap <= 0 means the game did not report one.
struct Balances {
    std::array<long long, kEssenceCount> essence{};
    std::array<long long, kParticleCount> particle{};
    std::array<long long, kParticleCount> particleCap{};
    long long uni{};
    std::map<int, long long> material;
    long long Material(int id) const {
        const auto found = material.find(id);
        return found == material.end() ? 0 : found->second;
    }
};

struct EnhanceSettings {
    int target{kEnhancePlus3};
    std::array<bool, kParticleCount> particles{};
    std::array<long long, kParticleCount> particleFloor{};
    long long whiteReserve{};   // 1600031 floor
    long long greenReserve{};   // 1600032 floor
    long long uniReserve{};
    bool operator==(const EnhanceSettings&) const = default;
};

enum class EnhanceBlock : int {
    None = 0,
    EssenceForbidden,   // a step would spend a non-whitelisted essence
    EssenceReserve,     // essence balance minus need below its reserve
    ParticleFloor,      // particle balance minus need below its floor
    Material,           // not enough material
    UniReserve,         // uni balance minus need below its reserve
    MaxLevel,           // no cost row for the current level
};

struct EnhanceStep {
    std::int32_t guid{};
    int config{};
    int fromLevel{};    // internal level before this step
};
struct EnhanceBlockInfo {
    std::int32_t guid{};
    int config{};
    EnhanceBlock reason{};
    int atLevel{};      // internal level the item stopped at
};
struct EnhancePlan {
    std::vector<EnhanceStep> steps;
    std::array<long long, kParticleCount> particleTotal{};
    std::array<long long, kEssenceCount> essenceTotal{};
    long long uniTotal{};
    std::map<int, long long> materialTotal;
    int itemCount{};    // distinct items that get at least one step
    std::vector<EnhanceBlockInfo> blocked;
};

inline long long EssenceReserveFor(const EnhanceSettings& s, int id) {
    if (id == kEssenceFirst) return s.whiteReserve;
    if (id == kEssenceFirst + 1) return s.greenReserve;
    return 0;
}

// Greedy enhance plan. Candidates are white and green (rarity 0-1) accessories, not locked or worn, below the
// internal target, in the cost table, whose particle is selected. Half-done items first (higher
// internal level), then by guid. Every step is checked against running balances (§0.5); when a
// step cannot be afforded the item stops at its current level and the next item is tried.
inline EnhancePlan BuildEnhancePlan(const std::vector<Item>& items, const Balances& balances,
                                    const EnhanceSettings& s, const Costs& costs) {
    EnhancePlan plan;
    const int internalTarget = InternalTarget(s.target);
    const auto allowed = AllowedBottles(s.target);
    auto essence = balances.essence;
    auto particle = balances.particle;
    long long uni = balances.uni;
    std::map<int, long long> materialUsed;

    std::vector<std::size_t> candidates;
    for (std::size_t i = 0; i < items.size(); ++i) {
        const auto& item = items[i];
        if (!item.known || item.rarity < 0 || item.rarity > 1 || item.locked || item.equipped) continue;
        if (item.level >= internalTarget) continue;
        const auto* cost = costs.Find(item.config);
        if (!cost) continue;
        const int particleIndex = cost->particle - kParticleFirst;
        if (particleIndex < 0 || particleIndex >= kParticleCount || !s.particles[static_cast<std::size_t>(particleIndex)]) continue;
        candidates.push_back(i);
    }
    std::stable_sort(candidates.begin(), candidates.end(), [&](std::size_t a, std::size_t b) {
        if (items[a].level != items[b].level) return items[a].level > items[b].level;
        return items[a].guid < items[b].guid;
    });

    for (const auto index : candidates) {
        const auto& item = items[index];
        const auto* cost = costs.Find(item.config);
        int level = item.level;
        bool gotStep = false;
        EnhanceBlock reason = EnhanceBlock::None;
        for (; level < internalTarget; ++level) {
            if (level < 0 || level >= static_cast<int>(cost->cost.size())) { reason = EnhanceBlock::MaxLevel; break; }
            const auto& row = cost->cost[static_cast<std::size_t>(level)];
            if (!StepAllowed(row, allowed)) { reason = EnhanceBlock::EssenceForbidden; break; }
            EnhanceBlock fail = EnhanceBlock::None;
            for (const auto& ci : row) {
                const int type = ci[0], id = ci[1];
                const long long need = ci[2];
                if (type == 3 && IsEssence(id)) {
                    if (essence[static_cast<std::size_t>(id - kEssenceFirst)] - need < EssenceReserveFor(s, id)) {
                        fail = EnhanceBlock::EssenceReserve; break;
                    }
                } else if (type == 3) {
                    if (balances.Material(id) - (materialUsed[id] + need) < 0) { fail = EnhanceBlock::Material; break; }
                } else if (type == 10 && IsParticle(id)) {
                    if (particle[static_cast<std::size_t>(id - kParticleFirst)] - need < s.particleFloor[static_cast<std::size_t>(id - kParticleFirst)]) {
                        fail = EnhanceBlock::ParticleFloor; break;
                    }
                } else if (type == 10 && id == kUniCurrency) {
                    if (uni - need < s.uniReserve) { fail = EnhanceBlock::UniReserve; break; }
                }
            }
            if (fail != EnhanceBlock::None) { reason = fail; break; }
            for (const auto& ci : row) {
                const int type = ci[0], id = ci[1];
                const long long need = ci[2];
                if (type == 3 && IsEssence(id)) { essence[static_cast<std::size_t>(id - kEssenceFirst)] -= need; plan.essenceTotal[static_cast<std::size_t>(id - kEssenceFirst)] += need; }
                else if (type == 3) { materialUsed[id] += need; plan.materialTotal[id] += need; }
                else if (type == 10 && IsParticle(id)) { particle[static_cast<std::size_t>(id - kParticleFirst)] -= need; plan.particleTotal[static_cast<std::size_t>(id - kParticleFirst)] += need; }
                else if (type == 10 && id == kUniCurrency) { uni -= need; plan.uniTotal += need; }
            }
            plan.steps.push_back({item.guid, item.config, level});
            gotStep = true;
        }
        if (gotStep) ++plan.itemCount;
        if (level < internalTarget && reason != EnhanceBlock::None)
            plan.blocked.push_back({item.guid, item.config, reason, level});
    }
    return plan;
}

enum class VerifyResult : int { Ok = 0, Mismatch, Fatal };
// Compares essence snapshots (1600031..35) taken before and after one upgrade request against the
// cost row that was sent. Any non-whitelisted essence that dropped is Fatal; a whitelisted essence
// whose drop is not exactly the table value is a Mismatch. (The level +1 check lives in the runner.)
inline VerifyResult Verify(const std::array<long long, kEssenceCount>& before,
                           const std::array<long long, kEssenceCount>& after,
                           const CostRow& row, const Bottles& allowed) {
    std::array<long long, kEssenceCount> expect{};
    for (const auto& ci : row)
        if (ci[0] == 3 && IsEssence(ci[1])) expect[static_cast<std::size_t>(ci[1] - kEssenceFirst)] += ci[2];
    for (std::size_t i = 0; i < kEssenceCount; ++i)
        if (!allowed.ok[i] && before[i] - after[i] > 0) return VerifyResult::Fatal;
    for (std::size_t i = 0; i < kEssenceCount; ++i)
        if (allowed.ok[i] && before[i] - after[i] != expect[i]) return VerifyResult::Mismatch;
    return VerifyResult::Ok;
}

struct PiggyEntry {
    std::int32_t guid{};
    int config{};
    int level{};
    long long ret{};    // particles returned when this item is smelted
};
struct PiggyPlan {
    std::vector<PiggyEntry> selected;   // fit under the cap and will be smelted
    std::vector<PiggyEntry> overflow;   // would push the particle over its cap
    long long retTotal{};
    long long resultBalance{};          // current + retTotal
};
// Candidates are white or green accessories, internal level > 0, not locked or worn, in the cost
// table, that store the given particle. Smallest return first; greedily add while current plus the
// running return stays within the cap. An unknown cap (<= 0) selects nothing. The piggy smelt
// bypasses the enhanced guard only (it targets enhanced items); every other protection still holds,
// so an item the lock rule matches or that a live guard (starred/gold/legend) protects is excluded.
inline PiggyPlan BuildPiggyPlan(const std::vector<Item>& items, int particleId,
                                long long current, long long cap, const Costs& costs,
                                const Rule& keep, const Guards& guards) {
    PiggyPlan plan;
    plan.resultBalance = current;
    if (cap <= 0) return plan;
    Guards piggyGuards = guards;
    piggyGuards.enhanced = 0;   // the only protection the piggy smelt lifts
    std::vector<PiggyEntry> candidates;
    for (const auto& item : items) {
        if (!item.known || item.rarity > 1 || item.level <= 0 || item.locked || item.equipped) continue;
        if (SmeltBlock(item, Kind::Accessory, keep, piggyGuards) != Block::None) continue;
        const auto* cost = costs.Find(item.config);
        if (!cost || cost->particle != particleId) continue;
        if (item.level >= static_cast<int>(cost->ret.size())) continue;
        long long ret = 0;
        for (const auto& ci : cost->ret[static_cast<std::size_t>(item.level)])
            if (ci[0] == 10 && ci[1] == particleId) ret += ci[2];
        if (ret <= 0) continue;
        candidates.push_back({item.guid, item.config, item.level, ret});
    }
    std::stable_sort(candidates.begin(), candidates.end(), [](const PiggyEntry& a, const PiggyEntry& b) {
        if (a.ret != b.ret) return a.ret < b.ret;
        return a.guid < b.guid;
    });
    long long running = current;
    for (auto& entry : candidates) {
        if (running + entry.ret <= cap) { running += entry.ret; plan.retTotal += entry.ret; plan.selected.push_back(entry); }
        else plan.overflow.push_back(entry);
    }
    plan.resultBalance = running;
    return plan;
}

} // namespace equiphelper
