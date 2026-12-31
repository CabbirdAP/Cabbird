// pet_names.hpp -- the names of the pets, the works and the talents in Chinese.
//
// The game writes its names in the language of the client, so the Japanese
// client shows Japanese names.  assets/names.json holds the names of the
// tables of the game in Chinese, and the Japanese names the client writes,
// for a name of the client is only put into Chinese when it is the name of
// the table: a pet the player named keeps its name, and a client of another
// language keeps its own names.
//
// assets/names.json, made by tools/gen_names.py from the tables of the game:
//   {"ja-JP"|"zh-CN"|"zh-TW": {"pet"|"pet_color"|"pet_sp"|"labor"|"talent": {id: name}}}
//
// DOMAIN: loaded once in Load and only read afterwards.

#pragma once

#include <nlohmann/json.hpp>

#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <unordered_map>

namespace cabbird::plugins::kibo_release {

// The language the names are shown in.
enum class NameLanguage { Game, Simplified, Traditional };

// The setting of the language: auto follows the language of the window.
inline NameLanguage ResolveNameLanguage(std::string_view setting, std::string_view locale) {
    if (setting == "game") return NameLanguage::Game;
    if (setting == "zh-CN") return NameLanguage::Simplified;
    if (setting == "zh-TW") return NameLanguage::Traditional;
    if (locale.starts_with("zh-TW") || locale.starts_with("zh-HK") || locale.starts_with("zh-Hant"))
        return NameLanguage::Traditional;
    if (locale.starts_with("zh")) return NameLanguage::Simplified;
    return NameLanguage::Game;
}

class PetNames final {
public:
    using Table = std::unordered_map<int, std::string>;
    enum Kind { Pet, PetColor, PetSp, Labor, Talent, KindCount };

    // Reads the file, and says whether it could be read.
    bool Load(const std::filesystem::path& path) {
        std::ifstream input(path, std::ios::binary);
        if (!input) return false;
        nlohmann::json document;
        try { document = nlohmann::json::parse(input); } catch (...) { return false; }
        if (!document.is_object()) return false;
        // A second read takes the place of the first one.
        for (auto* tables : {&japanese_, &chinese_[0], &chinese_[1]})
            for (auto& table : *tables) table.clear();
        Read(document, "ja-JP", japanese_);
        Read(document, "zh-CN", chinese_[0]);
        Read(document, "zh-TW", chinese_[1]);
        return !japanese_[Pet].empty() && !chinese_[0][Pet].empty();
    }

    // A name of a kind in the language, when the client wrote the Japanese
    // name of the table for it.
    const std::string* Translate(NameLanguage language, Kind kind, int id, std::string_view game) const {
        const auto* names = Of(language);
        if (!names) return nullptr;
        const auto japanese = japanese_[kind].find(id);
        if (japanese == japanese_[kind].end() || japanese->second != game) return nullptr;
        const auto found = (*names)[kind].find(id);
        return found == (*names)[kind].end() ? nullptr : &found->second;
    }

    // The name of a kind in the language, whatever the game wrote for it.
    // This is for lists that are chosen by the player, where the name of
    // the table is the only one there is.
    const std::string* Name(NameLanguage language, Kind kind, int id) const {
        const auto* names = Of(language);
        if (!names) return nullptr;
        const auto found = (*names)[kind].find(id);
        return found == (*names)[kind].end() ? nullptr : &found->second;
    }

    // The name of a pet in the language: the name of its colour, of its
    // kind, or its own.
    const std::string* PetName(NameLanguage language, int petId, std::string_view game) const {
        for (const auto kind : {PetSp, PetColor, Pet})
            if (const auto* name = Translate(language, kind, petId, game)) return name;
        return nullptr;
    }

private:
    using Tables = std::array<Table, KindCount>;

    static void Read(const nlohmann::json& document, const char* language, Tables& out) {
        static constexpr std::array<const char*, KindCount> kKinds{"pet", "pet_color", "pet_sp", "labor", "talent"};
        const auto found = document.find(language);
        if (found == document.end() || !found->is_object()) return;
        for (std::size_t kind = 0; kind < kKinds.size(); ++kind) {
            const auto rows = found->find(kKinds[kind]);
            if (rows == found->end() || !rows->is_object()) continue;
            for (const auto& [key, value] : rows->items()) {
                if (!value.is_string()) continue;
                const auto id = std::atoi(key.c_str());
                if (id > 0) out[kind].emplace(id, value.get<std::string>());
            }
        }
    }

    const Tables* Of(NameLanguage language) const {
        switch (language) {
            case NameLanguage::Simplified: return &chinese_[0];
            case NameLanguage::Traditional: return &chinese_[1];
            case NameLanguage::Game: break;
        }
        return nullptr;
    }

    Tables japanese_;
    std::array<Tables, 2> chinese_;
};

}  // namespace cabbird::plugins::kibo_release
