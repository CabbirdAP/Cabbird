#pragma once

// Gacha history kept by GachaTracker: plain values only, shared by every domain. Records of one
// gacha type are kept newest first; the cache file and the exports are built from them.
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <ctime>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

namespace gachatracker {
using Json = nlohmann::json;

// Reward item types that are pulls: a character and an anima. Anything else in a record is a
// bonus that comes with a pull.
constexpr std::uint32_t kHero = 1;
constexpr std::uint32_t kSoul = 9;
inline bool IsPull(std::uint32_t type) { return type == kHero || type == kSoul; }
// Table rarity of characters and animas: 4 SSR, 3 SR, 2 R.
constexpr int kSsr = 4;
constexpr int kSr = 3;

struct Item {
    std::uint32_t type{}, id{}, num{};
    bool operator==(const Item&) const = default;
};
struct Record {
    std::uint32_t gachaType{};
    std::uint64_t recordId{};
    std::uint32_t poolId{};
    std::uint64_t time{};
    std::vector<Item> items;
    bool operator==(const Record&) const = default;
};
using Records = std::vector<Record>;   // one gacha type, newest first
using Store = std::map<std::uint32_t, std::shared_ptr<const Records>>;

inline bool Newer(const Record& a, const Record& b) {
    return std::tie(a.time, a.recordId) > std::tie(b.time, b.recordId);
}

// Adds the records not yet kept; returns how many were new. `known` tells whether any of them
// was already there, which ends an incremental sync.
inline std::size_t Merge(Store& store, std::uint32_t type, const Records& incoming, bool* known = nullptr,
                         bool fromGame = false) {
    auto& slot = store[type];
    Records merged = slot ? *slot : Records{};
    std::map<std::uint64_t, std::size_t> ids;
    for (std::size_t i{}; i < merged.size(); ++i) ids.emplace(merged[i].recordId, i);
    bool corrected{};
    std::set<std::uint64_t> incomingIds;
    std::size_t added{};
    for (const auto& record : incoming) {
        if (const auto it = ids.find(record.recordId); it != ids.end()) {
            if (known) *known = true;
            if (fromGame && merged[it->second] != record) {
                merged[it->second] = record;
                corrected = true;
            }
            continue;
        }
        // Only a record kept before this page ends incremental sync. A duplicate within
        // the reply is still deduplicated, but must not hide the remaining history.
        if (!incomingIds.insert(record.recordId).second) continue;
        merged.push_back(record);
        ++added;
    }
    if (added || corrected) {
        std::stable_sort(merged.begin(), merged.end(), Newer);
        slot = std::make_shared<const Records>(std::move(merged));
    }
    return added;
}

inline Json ToJson(const Store& store) {
    Json records = Json::array();
    for (const auto& [type, list] : store) {
        if (!list) continue;
        for (const auto& record : *list) {
            Json items = Json::array();
            for (const auto& item : record.items) items.push_back({item.type, item.id, item.num});
            records.push_back({{"type", type}, {"id", record.recordId}, {"pool", record.poolId},
                {"time", record.time}, {"items", std::move(items)}});
        }
    }
    return {{"schemaVersion", 1}, {"records", std::move(records)}};
}

// A file that does not parse yields nothing; a record with a missing field is skipped.
inline Store FromJson(const Json& document) {
    Store store;
    if (!document.is_object() || document.value("schemaVersion", 0) != 1) return store;
    const auto found = document.find("records");
    if (found == document.end() || !found->is_array()) return store;
    std::map<std::uint32_t, Records> byType;
    for (const auto& value : *found) {
        try {
            Record record;
            record.gachaType = value.at("type").get<std::uint32_t>();
            record.recordId = value.at("id").get<std::uint64_t>();
            record.poolId = value.at("pool").get<std::uint32_t>();
            record.time = value.at("time").get<std::uint64_t>();
            for (const auto& item : value.at("items"))
                record.items.push_back({item.at(0).get<std::uint32_t>(), item.at(1).get<std::uint32_t>(), item.at(2).get<std::uint32_t>()});
            byType[record.gachaType].push_back(std::move(record));
        } catch (...) {}
    }
    for (auto& [type, list] : byType) {
        Records unique;
        std::set<std::uint64_t> ids;
        for (auto& record : list) if (ids.insert(record.recordId).second) unique.push_back(std::move(record));
        std::stable_sort(unique.begin(), unique.end(), Newer);
        store[type] = std::make_shared<const Records>(std::move(unique));
    }
    return store;
}

// Checkpoints belong only to the plugin's own client/character cache.
// FromJson deliberately ignores these fields on all manual imports.
struct VerifiedHistory {
    Store rows;
    std::set<std::uint32_t> finished;
};

inline std::string CacheJson(const Store& store, const VerifiedHistory& verified) {
    auto doc = ToJson(store);
    if (!verified.finished.empty()) {
        doc["completeTypes"] = verified.finished;
        std::set<std::pair<std::uint32_t, std::uint64_t>> seen;
        for (const auto& [type, rows] : verified.rows)
            if (rows) for (const auto& row : *rows) seen.emplace(type, row.recordId);
        for (auto& entry : doc["records"])
            if (seen.contains({entry.at("type").get<std::uint32_t>(), entry.at("id").get<std::uint64_t>()}))
                entry["fromGame"] = true;
    }
    return doc.dump();
}

inline VerifiedHistory ReadVerified(const Json& doc) {
    VerifiedHistory verified;
    try {
        if (!doc.contains("completeTypes")) return {};
        verified.finished = doc.at("completeTypes").get<std::set<std::uint32_t>>();
        Json original{{"schemaVersion", 1}, {"records", Json::array()}};
        for (const auto& row : doc.at("records"))
            if (row.value("fromGame", false) && verified.finished.contains(row.at("type").get<std::uint32_t>()))
                original["records"].push_back(row);
        verified.rows = FromJson(original);
        std::size_t count{};
        for (const auto& [type, rows] : verified.rows) count += rows->size();
        if (count != original["records"].size()) return {};
    } catch (...) { return {}; }
    return verified;
}

// The server sends seconds; a value that large can only be milliseconds.
inline std::time_t Seconds(std::uint64_t time) {
    return static_cast<std::time_t>(time > 100000000000ULL ? time / 1000 : time);
}
inline std::string TimeText(std::uint64_t time, int zone = 99) {
    auto seconds = Seconds(time);
    if (seconds <= 0 || seconds >= 253402214400LL) return {};
    std::tm local{};
    if (zone >= -12 && zone <= 14) {
        seconds += zone * 3600LL;
        if (gmtime_s(&local, &seconds) != 0) return {};
    } else if (localtime_s(&local, &seconds) != 0) return {};
    char text[32]{};
    std::strftime(text, sizeof(text), "%Y-%m-%d %H:%M:%S", &local);
    return text;
}

// What the game tables say about the ids in the history, resolved in the Game domain.
struct ItemInfo {
    std::string name;
    int rarity{};
};
struct PoolInfo {
    std::string name;
    std::uint32_t gachaType{};
    std::set<std::uint64_t> up;   // Key(type, id) of the pool's rate-up SSR
    std::int32_t timeId{};
    std::uint64_t start{}, end{}; // UTC seconds from the active game's common times. 0 = absent.
};
struct GuaranteeInfo {
    std::string desc;
    int count{}, kind{};
};
inline std::uint64_t Key(std::uint32_t type, std::uint32_t id) { return (static_cast<std::uint64_t>(type) << 32) | id; }
struct Infos {
    std::unordered_map<std::uint64_t, ItemInfo> items;
    std::unordered_map<std::uint32_t, PoolInfo> pools;
    std::map<std::uint32_t, std::string> types;   // every gacha type the client knows, by id
    std::unordered_map<std::uint32_t, GuaranteeInfo> guarantees;
    int zone{99}; // Server time zone, unknown until sync.
    std::uint64_t scheduleRevision{};
};

// Names in another language, keyed by game id; anything missing keeps the client's own text.
// assets/gacha-names.json: {"zh-CN"|"zh-TW": {"hero"|"soul"|"pool"|"type"|"pity": {id: text}}}.
struct NameBook {
    enum Section { Hero, Soul, Pool, Type, Pity, Count };
    std::array<std::unordered_map<std::uint32_t, std::string>, Count> sections;
    bool Empty() const {
        return std::all_of(sections.begin(), sections.end(), [](const auto& s) { return s.empty(); });
    }
};
inline NameBook ReadNames(const Json& document, std::string_view language) {
    NameBook book;
    const auto found = document.is_object() ? document.find(language) : document.end();
    if (found == document.end() || !found->is_object()) return book;
    constexpr std::array<const char*, NameBook::Count> fields{"hero", "soul", "pool", "type", "pity"};
    for (std::size_t section{}; section < fields.size(); ++section) {
        const auto entries = found->find(fields[section]);
        if (entries == found->end() || !entries->is_object()) continue;
        for (const auto& [id, text] : entries->items()) {
            std::uint32_t key{};
            const auto [end, error] = std::from_chars(id.data(), id.data() + id.size(), key);
            if (error == std::errc{} && end == id.data() + id.size() && text.is_string())
                book.sections[section][key] = text.get<std::string>();
        }
    }
    return book;
}
// A copy of `infos` with every name the book has replaced.
inline Infos Localized(const Infos& infos, const NameBook& book) {
    Infos result = infos;
    const auto apply = [&](NameBook::Section section, std::uint32_t id, std::string& text) {
        const auto& names = book.sections[section];
        if (const auto found = names.find(id); found != names.end()) text = found->second;
    };
    for (auto& [key, item] : result.items) {
        const auto type = static_cast<std::uint32_t>(key >> 32);
        if (type == kHero || type == kSoul) apply(type == kHero ? NameBook::Hero : NameBook::Soul, static_cast<std::uint32_t>(key), item.name);
    }
    for (auto& [id, pool] : result.pools) apply(NameBook::Pool, id, pool.name);
    for (auto& [id, name] : result.types) apply(NameBook::Type, id, name);
    for (auto& [id, guarantee] : result.guarantees) apply(NameBook::Pity, id, guarantee.desc);
    return result;
}

// The pity text is the game's rich text with the pull count as {0}: tags are dropped, the count
// filled in.
inline std::string PityText(std::string_view desc, int count) {
    std::string text;
    for (std::size_t i{}; i < desc.size();) {
        if (desc[i] == '<') {
            const auto close = desc.find('>', i);
            if (close != std::string_view::npos) { i = close + 1; continue; }
        }
        if (desc.substr(i, 3) == "{0}") { text += std::to_string(count); i += 3; continue; }
        text += desc[i++];
    }
    return text;
}

// One pull in time order, with what it says about the pity.
struct Pull {
    const Record* record{};
    Item item;
    int rarity{};
    int gap{};            // pulls since the previous SSR, this one included (SSR only)
    bool lost{};          // an SSR that is not the pool's rate-up (pools with a rate-up only)
};
struct Stats {
    std::vector<Pull> pulls;   // oldest first
    int total{}, ssr{}, sr{};
    int sinceSsr{}, sinceSr{};
    int upPools{};         // SSR pulled in pools that have a rate-up
    int lost{};
    double perSsr{};       // pulls per SSR up to the last one
};

inline Stats Compute(const Records& newestFirst, const Infos& infos) {
    Stats s;
    int sinceSsr{}, sinceSr{}, upToLast{};
    for (auto record = newestFirst.rbegin(); record != newestFirst.rend(); ++record) {
        for (const auto& item : record->items) {
            if (!IsPull(item.type)) continue;
            Pull pull{&*record, item};
            if (const auto found = infos.items.find(Key(item.type, item.id)); found != infos.items.end())
                pull.rarity = found->second.rarity;
            ++s.total;
            ++sinceSsr;
            ++sinceSr;
            if (pull.rarity >= kSsr) {
                ++s.ssr;
                pull.gap = sinceSsr;
                sinceSsr = 0;
                sinceSr = 0;
                upToLast = s.total;
                if (const auto pool = infos.pools.find(record->poolId); pool != infos.pools.end() && !pool->second.up.empty()) {
                    ++s.upPools;
                    pull.lost = !pool->second.up.contains(Key(item.type, item.id));
                    if (pull.lost) ++s.lost;
                }
            } else if (pull.rarity == kSr) {
                ++s.sr;
                sinceSr = 0;
            }
            s.pulls.push_back(pull);
        }
    }
    s.sinceSsr = sinceSsr;
    s.sinceSr = sinceSr;
    s.perSsr = s.ssr ? static_cast<double>(upToLast) / s.ssr : 0.0;
    return s;
}

inline std::string CsvField(std::string value) {
    if (value.find_first_of(",\"\r\n") == std::string::npos) return value;
    std::string quoted = "\"";
    for (const char c : value) { if (c == '"') quoted += '"'; quoted += c; }
    return quoted + '"';
}
// One line per item, oldest first, so a spreadsheet reads it in pull order.
inline std::string ToCsv(const Store& store, const Infos& infos) {
    std::string csv = "\xEF\xBB\xBFgachaType,typeName,recordId,time,poolId,poolName,itemType,itemId,itemNum,itemName,rarity\r\n";
    for (const auto& [type, list] : store) {
        if (!list) continue;
        const auto typeName = infos.types.contains(type) ? infos.types.at(type) : std::string{};
        for (auto record = list->rbegin(); record != list->rend(); ++record) {
            const auto pool = infos.pools.find(record->poolId);
            const auto poolName = pool == infos.pools.end() ? std::string{} : pool->second.name;
            for (const auto& item : record->items) {
                const auto info = infos.items.find(Key(item.type, item.id));
                csv += std::to_string(type) + ',' + CsvField(typeName) + ',' + std::to_string(record->recordId) + ',' +
                    TimeText(record->time, infos.zone) + ',' + std::to_string(record->poolId) + ',' + CsvField(poolName) + ',' +
                    std::to_string(item.type) + ',' + std::to_string(item.id) + ',' + std::to_string(item.num) + ',' +
                    CsvField(info == infos.items.end() ? std::string{} : info->second.name) + ',' +
                    std::to_string(info == infos.items.end() ? 0 : info->second.rarity) + "\r\n";
            }
        }
    }
    return csv;
}
} // namespace gachatracker
