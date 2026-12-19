// Ported from AzurLua PartsHide (names_zh.lua / grouping.lua / universal.lua).
// Chinese literals here are data labels derived from game bone/mesh names, not UI copy.
#pragma once

#include "part_data.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <regex>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace partshide {

using namespace std::string_view_literals;

inline std::string LowerAscii(std::string_view text) {
    std::string out(text);
    for (auto& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

// PartGroups.hash (grouping.lua): 32-bit FNV-ish hash formatted as %08x.
inline std::string GroupHash(std::string_view text, std::string_view prefix = {}) {
    std::int64_t value = 17;
    for (unsigned char c : text) value = (value * 131 + c) % 2147483647;
    char buffer[16]{};
    std::snprintf(buffer, sizeof(buffer), "%s%08x", std::string(prefix).c_str(), static_cast<unsigned>(value));
    return buffer;
}

// PartGroups.bone: collapse numbered chains while keeping side/part names separate.
inline std::optional<std::string> BoneBranch(std::string_view name) {
    static constexpr std::string_view kTokens[] = {"hair", "ear", "tail", "ribbon", "skirt", "cape", "bow",
                                                   "belt", "sleeve", "accessory", "pendant", "wing", "hat"};
    const auto lower = LowerAscii(name);
    bool matched = false;
    for (auto token : kTokens) {
        if (lower.find(token) != std::string::npos) { matched = true; break; }
    }
    if (!matched) return std::nullopt;
    // gsub('[%.%-_]?%d+$',''):gsub('[%.%-_]$','')
    std::size_t end = name.size();
    std::size_t digits = end;
    while (digits > 0 && std::isdigit(static_cast<unsigned char>(name[digits - 1]))) --digits;
    if (digits < end) {
        end = digits;
        if (end > 0 && (name[end - 1] == '.' || name[end - 1] == '-' || name[end - 1] == '_')) --end;
    }
    if (end > 0 && (name[end - 1] == '.' || name[end - 1] == '-' || name[end - 1] == '_')) --end;
    return std::string(name.substr(0, end));
}

inline std::string DirectoryName(std::string_view path) {
    const auto slash = path.find_last_of('/');
    return std::string(slash == std::string_view::npos ? path : path.substr(0, slash));
}

// Path pairing identity used by PartGroups.merge_sides.
inline std::string PairPathKey(std::string_view path) {
    static const std::regex kUpper("([A-Z]+)([A-Z][a-z])");
    static const std::regex kWord("([a-z0-9])([A-Z])");
    static const std::regex kToken("[A-Za-z]+");
    std::string s = std::regex_replace(std::string(path), kUpper, "$1 $2");
    s = std::regex_replace(s, kWord, "$1 $2");
    s = LowerAscii(s);
    std::string out;
    std::size_t last = 0;
    for (auto it = std::sregex_iterator(s.begin(), s.end(), kToken); it != std::sregex_iterator(); ++it) {
        const auto& m = *it;
        out.append(s, last, static_cast<std::size_t>(m.position()) - last);
        auto token = m.str();
        if (token == "left" || token == "right" || token == "l" || token == "r") token = "side";
        out += token;
        last = static_cast<std::size_t>(m.position() + m.length());
    }
    out.append(s, last, s.size() - last);
    return out;
}

class PartNames {
public:
    static const std::string& Name(const std::string& raw) {
        // The plugin loader rejects images that declare static TLS, so keep the cache as a
        // plain static guarded by a mutex (references stay valid across insertions in std::map).
        static std::mutex mutex;
        static std::map<std::string, std::string> cache;
        std::lock_guard<std::mutex> lock(mutex);
        if (auto found = cache.find(raw); found != cache.end()) return found->second;
        return cache.emplace(raw, ComputeName(raw)).first->second;
    }

    // PartNames.label (names_zh.lua). Translates a raw bone/submesh descriptor to a Chinese label.
    static std::string Label(const std::string& raw) {
        bool hasAscii = false;
        for (unsigned char c : raw) if (std::isalpha(c) && c < 128) { hasAscii = true; break; }
        if (!hasAscii) return raw;

        bool translated = false;
        for (unsigned char c : raw) if (c >= 128) { translated = true; break; }
        static const std::regex kWord("[A-Za-z]+");
        for (auto it = std::sregex_iterator(raw.begin(), raw.end(), kWord); it != std::sregex_iterator(); ++it) {
            auto word = it->str();
            if (!(word.size() == 1 && std::isupper(static_cast<unsigned char>(word[0])))) { translated = false; break; }
        }
        if (translated) return raw;

        const bool overall = raw.find(data::kZhOverallSuffix) != std::string::npos;
        std::string base, rest;
        bool hasRest = false;
        const auto dot = raw.find(data::kZhDot);
        if (dot != std::string::npos) {
            base = raw.substr(0, dot);
            rest = raw.substr(dot + std::string_view(data::kZhDot).size());
            hasRest = true;
            for (unsigned char c : base) if (std::isalpha(c) && c < 128) { base.clear(); break; }
        }
        if (base.empty()) {
            const auto slash = raw.find('/');
            auto root = slash == std::string::npos ? raw : raw.substr(0, slash);
            const std::string_view overallSuffix = data::kZhOverallSuffix;
            const auto pos = root.find(overallSuffix);
            if (pos != std::string::npos) root.erase(pos, overallSuffix.size());
            base = Name(root);
        }
        if (overall) return base + data::kZhOverallSuffix;

        const auto slash = raw.find('/');
        if (slash != std::string::npos) {
            auto detail = raw.substr(slash + 1);
            while (!detail.empty() && std::isspace(static_cast<unsigned char>(detail.front()))) detail.erase(detail.begin());
            while (!detail.empty() && std::isspace(static_cast<unsigned char>(detail.back()))) detail.pop_back();
            return base + data::kZhDot + Name(detail);
        }
        if (hasRest) return base + data::kZhDot + data::kZhMain;
        return base;
    }

private:
    struct Seen {
        std::set<std::string> set;
        void Add(std::string& list, const std::string& text) {
            if (!text.empty() && set.insert(text).second) list += text;
        }
    };

    static const data::Word* Lookup(const data::Word* table, std::size_t count, const std::string& key) {
        for (std::size_t i = 0; i < count; ++i) if (table[i].key == key) return &table[i];
        return nullptr;
    }

    static std::string StableNumber(const std::string& text) {
        std::int64_t n = 7;
        for (unsigned char c : text) n = (n * 131 + c) % 100000;
        return std::to_string(n);
    }

    static std::string ComputeName(const std::string& raw) {
        static const std::regex kSplit1("([A-Z]+)([A-Z][a-z])");
        static const std::regex kSplit2("([a-z0-9])([A-Z])");
        static const std::regex kSplit3("([A-Za-z])([0-9])");
        static const std::regex kSplit4("([0-9])([A-Za-z])");
        static const std::regex kToken("[A-Za-z0-9]+");
        std::string split = std::regex_replace(raw, kSplit1, "$1 $2");
        split = std::regex_replace(split, kSplit2, "$1 $2");
        split = std::regex_replace(split, kSplit3, "$1 $2");
        split = std::regex_replace(split, kSplit4, "$1 $2");

        std::string positions, parts, numbers, seenKey;
        std::set<std::string> seen;
        bool unknown = false, whole = false;
        auto add = [&](std::string& list, const std::string& text) {
            if (!text.empty() && seen.insert(text).second) list += text;
        };
        auto token = [&](const std::string& word, const std::string& original) -> bool {
            if (auto d = Lookup(data::kDirections, std::size(data::kDirections), word)) { add(positions, std::string(d->zh)); return true; }
            if (auto n = Lookup(data::kNouns, std::size(data::kNouns), word)) { add(parts, std::string(n->zh)); return true; }
            if (word == "all" || word == "main" || word == "base") { whole = true; return true; }
            if (Lookup(data::kIgnored, std::size(data::kIgnored), word) || word == "end") return true;
            bool digits = !word.empty();
            for (unsigned char c : word) if (!std::isdigit(c)) { digits = false; break; }
            if (digits) {
                if (word.size() <= 3) add(numbers, std::to_string(std::stoi(word)));
                return true;
            }
            if (word.size() == 1 && original.size() == 1 && std::isupper(static_cast<unsigned char>(original[0]))) { add(numbers, original); return true; }
            return false;
        };

        for (auto it = std::sregex_iterator(split.begin(), split.end(), kToken); it != std::sregex_iterator(); ++it) {
            const auto original = it->str();
            std::string word = LowerAscii(original);
            if (!token(word, original)) {
                std::size_t at = 0; int count = 0;
                while (at < word.size()) {
                    // Find the literal word to feed token() (token keys by text).
                    const char* hit = nullptr;
                    for (const auto* known : data::kWords) {
                        const std::string_view k(known);
                        if (at + k.size() <= word.size() && std::string_view(word).substr(at, k.size()) == k) { hit = known; break; }
                    }
                    if (!hit) { unknown = true; break; }
                    const std::string piece(hit);
                    token(piece, piece); ++count; at += piece.size();
                }
                if (count == 0) unknown = true;
            }
        }
        std::string result = positions + parts;
        if (result.empty()) result = whole ? data::kZhMain : data::kZhOther;
        if (whole && !parts.empty()) result += data::kZhMain;
        if (!numbers.empty()) {
            result += ' ';
            for (std::size_t i = 0; i < numbers.size(); ++i) {
                if (i) result += '-';
                result += numbers[i];
            }
        }
        if (unknown) result += std::string(data::kZhNumberPrefix) + StableNumber(raw) + data::kZhCloseParen;
        return result;
    }
};

inline const std::string& LegacyLabel(std::string_view key) {
    static const std::map<std::string, std::string> table = [] {
        std::map<std::string, std::string> map;
        for (const auto& entry : data::kLegacyLabels) map.emplace(std::string(entry.key), std::string(entry.zh));
        return map;
    }();
    static const std::string empty;
    if (auto found = table.find(std::string(key)); found != table.end()) return found->second;
    return empty;
}

// Precise masks for the legacy outfit (mask_l1.txt / mask_l2.txt): triangle index intervals per group.
struct PreciseMask {
    int ntri{};
    std::map<std::string, std::vector<std::uint8_t>> groups;
};

inline const PreciseMask& ParseMask(std::string_view text) {
    static std::mutex mutex;
    static std::map<std::string, PreciseMask> cache;
    const std::string key(text);
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (auto found = cache.find(key); found != cache.end()) return found->second;
    }
    PreciseMask mask;
    std::size_t pos = 0;
    while (pos < text.size()) {
        auto end = text.find('\n', pos);
        if (end == std::string_view::npos) end = text.size();
        std::string_view line = text.substr(pos, end - pos);
        pos = end + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.remove_suffix(1);
        if (line.empty()) continue;
        if (line.starts_with("#tri")) {
            std::string number(line.substr(4));
            mask.ntri = std::atoi(number.c_str());
            continue;
        }
        const auto space = line.find(' ');
        std::string_view name = line.substr(0, space);
        std::string_view rest = space == std::string_view::npos ? std::string_view{} : line.substr(space + 1);
        std::vector<std::uint8_t> bits(static_cast<std::size_t>(std::max(mask.ntri, 0)));
        std::size_t p = 0;
        while (p < rest.size()) {
            auto comma = rest.find(',', p);
            if (comma == std::string_view::npos) comma = rest.size();
            const auto item = rest.substr(p, comma - p);
            p = comma + 1;
            const auto dash = item.find('-');
            if (dash == std::string_view::npos) continue;
            const int first = std::atoi(std::string(item.substr(0, dash)).c_str());
            const int last = std::atoi(std::string(item.substr(dash + 1)).c_str());
            for (int t = first; t <= last && t >= 0 && t < mask.ntri; ++t) bits[static_cast<std::size_t>(t)] = 1;
        }
        mask.groups.emplace(std::string(name), std::move(bits));
    }
    std::lock_guard<std::mutex> lock(mutex);
    return cache.emplace(key, std::move(mask)).first->second;
}

inline const PreciseMask& LegacyMaskForLayer(std::string_view layer, int ntri) {
    static const PreciseMask empty{};
    if (layer == "mesh_clothtrans") {
        const auto& m = ParseMask(data::kMaskL1);
        return m.ntri == ntri ? m : empty;
    }
    if (layer == "mesh_clothtrans01") {
        const auto& m = ParseMask(data::kMaskL2);
        return m.ntri == ntri ? m : empty;
    }
    return empty;
}

} // namespace partshide
