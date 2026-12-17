// SPDX-License-Identifier: AGPL-3.0-only
#include "encounter.hpp"
#include "live_meter.hpp"

#include <miniz.h>
#include <nlohmann/json.hpp>
#include <Windows.h>
#include <io.h>
#include <share.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <fcntl.h>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <string_view>
#include <tuple>
#include <utility>

namespace damage_stats {
namespace {
using Json = nlohmann::json;
constexpr std::uint64_t kMaximumFile = 256ULL * 1024 * 1024;
constexpr std::uint64_t kMaximumRecord = 16ULL * 1024 * 1024;
constexpr std::size_t kMaximumRows = 1'000'000;

struct Reader {
    Cancelled cancelled;
    const void* user;
    void Check() const {
        if (cancelled && cancelled(user)) throw Error::Cancelled;
    }
};

const Json& Field(const Json& row, std::string_view key) {
    static const Json missing;
    if (const auto it = row.find(key); it != row.end()) return *it;
    return missing;
}

std::string Text(const Json& value) {
    if (value.is_string()) return value.get<std::string>();
    if (value.is_number_integer()) return value.dump();
    return {};
}

std::string Text(const Json& row, std::string_view key) { return Text(Field(row, key)); }

std::optional<std::uint64_t> Number(const Json& row, std::string_view key) {
    const auto& value = Field(row, key);
    if (value.is_number_unsigned()) return value.get<std::uint64_t>();
    if (value.is_number_integer()) {
        const auto number = value.get<std::int64_t>();
        if (number >= 0) return static_cast<std::uint64_t>(number);
    }
    if (const auto* str = value.get_ptr<const std::string*>(); str && !str->empty()) {
        std::uint64_t number{};
        const auto end = str->data() + str->size();
        const auto result = std::from_chars(str->data(), end, number);
        if (result.ec == std::errc{} && result.ptr == end) return number;
    }
    return {};
}

std::string First(const Json& row, std::initializer_list<std::string_view> keys) {
    for (const auto key : keys) if (auto value = Text(row, key); !value.empty()) return value;
    return {};
}

using RawAttributes = std::map<std::uint32_t, double>;

void ReadAttributes(RawAttributes& values, const Json& attrs) {
    const auto& rows = Field(attrs, "attrs");
    if (!rows.is_array()) return;
    for (const auto& row : rows) {
        const auto id = Number(row, "attr_id").value_or(0);
        if (!id || id > UINT32_MAX) continue;
        const auto text = Text(row, "attr_val");
        double value{};
        const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
        if (parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size() && std::isfinite(value))
            values[static_cast<std::uint32_t>(id)] += value;
    }
}

BuildAttribute Attribute(std::uint32_t id, double raw) {
    // Display units from the Azur Fight build-labels catalog, independent of client memory layouts.
    switch (id) {
        case 1: case 3: case 5: case 229: case 230: return {id, raw / 10000, false, false};
        case 6: case 107: case 110: case 2001: case 2003: case 2005: case 2229: return {id, raw, false, false};
        case 7: case 8: case 21: case 22: case 23: case 24: case 29: case 105: case 115:
        case 118: case 222: case 228: case 231: case 1001: case 1003: case 1005: case 1229:
            return {id, raw / 10000, true, false};
        default:
            if (id >= 51 && id <= 60) return {id, raw / 10000, true, false};
            return {id, raw, false, true};
    }
}

std::vector<BuildAttribute> AttributeRows(const RawAttributes& values, bool totals = false, bool companion = false) {
    std::vector<BuildAttribute> rows;
    for (const auto& [id, raw] : values) {
        if (!std::isfinite(raw)) continue;
        auto row = Attribute(id, raw);
        if (totals && (id == 1001 || id == 1003 || id == 1005 || id == 1229 ||
                       id == 2001 || id == 2003 || id == 2005 || id == 2229)) continue;
        rows.push_back(row);
    }
    if (!totals) return rows;
    for (const auto id : {1U, 3U, 5U, 229U}) {
        const auto base = values.find(id), ratio = values.find(id + 1000), flat = values.find(id + 2000);
        if (base == values.end() && flat == values.end()) continue;
        double value = (base != values.end() ? base->second / 10000 : 0) *
            (1 + (ratio != values.end() ? ratio->second / 10000 : 0)) + (flat != values.end() ? flat->second : 0);
        if (!std::isfinite(value)) continue;
        if (!companion && id != 229) value = std::floor(value);
        const auto found = std::lower_bound(rows.begin(), rows.end(), id,
            [](const auto& row, auto key) { return row.id < key; });
        if (found != rows.end() && found->id == id) found->value = value;
        else rows.insert(found, {id, value});
    }
    return rows;
}

std::vector<BuildAttribute> AttributeRows(const Json& field) {
    RawAttributes values;
    ReadAttributes(values, field);
    return AttributeRows(values);
}

std::vector<std::string> Values(const Json& value) {
    std::vector<std::string> result;
    if (value.is_array()) {
        for (const auto& item : value) if (auto entry = Text(item); !entry.empty()) result.push_back(std::move(entry));
    } else if (auto entry = Text(value); !entry.empty()) result.push_back(std::move(entry));
    return result;
}

void ReadSkills(std::vector<BuildSkill>& skills, const Json& source, std::string_view id_key) {
    if (!source.is_array()) return;
    for (const auto& skill : source) {
        auto id = Text(skill, id_key);
        if (id.empty() || id == "0") continue;
        auto name = First(skill, {"name", "label"});
        auto level = First(skill, {"skill_lv", "skill_level", "gene_lv"});
        const auto position = Number(skill, "pos").value_or(0);
        BuildSkill item{std::move(id), std::move(name), std::move(level),
                        position <= UINT32_MAX ? static_cast<std::uint32_t>(position) : 0};
        // The same gene may occupy different positions. Preserve each slot.
        if (id_key == "gene_id") {
            skills.push_back(std::move(item));
            continue;
        }
        const auto found = std::find_if(skills.begin(), skills.end(), [&](const auto& entry) { return entry.id == item.id; });
        if (found == skills.end()) skills.push_back(std::move(item));
        else *found = std::move(item);
    }
}

// A level signature uses whole flat values and raw percentage values. Only
// the base submodule participates, never the bonuses from the other modules.
std::string EssenceSignature(const Json& modules, const Json& catalog) {
    std::map<std::string, std::uint64_t> values;
    for (const auto& module : modules) {
        if (Text(module, "sub_module_id") != "0") continue;
        for (const auto& attr : Field(Field(module, "attrs"), "attrs")) {
            auto id = Text(attr, "attr_id");
            const auto value = Number(attr, "attr_val").value_or(0);
            const auto divisor = Number(Field(catalog, "divisors"), id).value_or(1);
            if (id.empty() || !value || !divisor || value % divisor || !values.emplace(id, value / divisor).second)
                return {};
        }
    }
    std::string signature;
    for (const auto& [id, value] : values) {
        if (!signature.empty()) signature += "|";
        signature += id + "#" + std::to_string(value);
    }
    return signature;
}

void ReadEssence(BuildUnit& unit, const Json& row, const Json& modules, const Json& catalog) {
    const auto& owned = Field(row, "soul_essence");
    const auto& brief = Field(row, "winfo");
    const auto& related = Field(modules, "1");
    BuildGear item;
    item.instance = Text(row, "wguid");
    if (item.instance == "0") {
        unit.empty_slots[0] = true;
        return;
    }
    RawAttributes stats;
    std::set<std::pair<std::string, std::string>> skills;
    const auto gather = [&](const Json& group) {
        for (const auto& row : Field(Field(group, "skills"), "skills")) {
            auto skill = Text(row, "skill_id");
            if (!skill.empty() && skill != "0") skills.emplace(std::move(skill), Text(row, "skill_lv"));
        }
    };
    gather(brief);
    for (const auto& module : related) {
        gather(module);
        ReadAttributes(stats, Field(module, "attrs"));
    }
    if (item.instance.empty() && owned.empty() && brief.empty() && skills.empty() && stats.empty()) return;
    item.id = Text(owned, "id");
    if (item.id.empty() || item.id == "0") item.id = Text(brief, "wid");
    item.name = Text(owned, "name");
    item.rank = Text(owned, "rank");
    if (item.rank.empty()) item.rank = Text(brief, "rank");
    item.level = Text(owned, "lv");
    if (item.level.empty()) item.level = Text(brief, "level");
    item.grade = Text(owned, "advance");
    if (item.grade.empty()) item.grade = Text(brief, "advance");
    const auto match = [&](const Json& lookup, bool withLevel) {
        std::string result;
        for (const auto& [skill, level] : skills) {
            auto found = Text(lookup, withLevel ? skill + ":" + level : skill);
            if (found.empty()) continue;
            if (!result.empty() && result != found) return std::string{};
            result = std::move(found);
        }
        return result;
    };
    if (item.id.empty() || item.id == "0") item.id = match(Field(catalog, "essence_skills"), false);
    if (item.level.empty()) {
        const auto group = Text(Field(catalog, "essence_level_groups"), item.id);
        if (!group.empty()) {
            item.level = Text(Field(Field(catalog, "essence_levels"), group), EssenceSignature(related, catalog));
            item.inferred_level = !item.level.empty();
        }
    }
    if (item.grade.empty()) {
        item.grade = match(Field(Field(catalog, "essence_grades"), item.id), true);
        item.inferred_grade = !item.grade.empty();
    }
    item.rarity = Number(Field(catalog, "essence_rarity"), item.id).value_or(0);
    for (const auto& [id, level] : skills) item.skills.push_back({id, {}, level});
    item.main = AttributeRows(Field(brief, "attrs"));
    if (item.main.empty() && !stats.empty()) {
        item.main = AttributeRows(stats);
        item.origin = GearOrigin::Module;
    }
    unit.equipment.push_back(std::move(item));
}

void CatalogStats(BuildGear& item, const Json& definition, const Json& catalog, const std::string& quality) {
    const auto bonus = Number(Field(catalog, "quality_bonus"), quality);
    const bool exact = !item.level.empty() && (quality == "0" || bonus);
    item.origin = exact ? GearOrigin::Catalog : GearOrigin::Base;
    for (const auto key : {"main_group", "element_group"}) {
        const auto& levels = Field(Field(catalog, "stats"), Text(definition, key));
        const auto& values = Field(levels, item.level.empty() ? "0" : item.level);
        if (!values.is_object()) continue;
        for (const auto& [attr, raw] : values.items()) {
            const auto& percent = Field(Field(catalog, "stat_percent"), attr);
            if (!percent.is_boolean() || !raw.is_number_unsigned()) continue;
            std::uint32_t id{};
            if (std::from_chars(attr.data(), attr.data() + attr.size(), id).ec != std::errc{}) continue;
            const auto scaled = raw.get<std::uint64_t>() * (10000 + bonus.value_or(0));
            const bool ratio = percent.get<bool>();
            const double amount = ratio ? static_cast<double>(scaled / 100000) / 1000. :
                                          static_cast<double>(scaled / 10000);
            item.main.push_back({id, amount, ratio});
        }
    }
}

void ReadGear(BuildUnit& unit, const Json& row, const Json& modules, const Json& catalog) {
    ReadEssence(unit, row, modules, catalog);
    // Nulls in the instance list are positional. Removing one shifts every later slot.
    std::array<std::string, 5> guids;
    const auto& instances = Field(row, "oguid");
    if (instances.is_array())
        for (std::size_t i = 0; i < (std::min)(instances.size(), guids.size()); ++i)
            guids[i] = Text(instances[i]);
    const auto& equipment = Field(row, "equipment");
    const auto& items = equipment.is_array() && !equipment.empty() ? equipment : Field(row, "oinfo");
    std::map<std::uint32_t, std::vector<BuildAttribute>> recorded;
    for (const auto& module : Field(modules, "2")) {
        const auto part = Number(module, "sub_module_id");
        if (part && (*part < 5 || *part == 6))
            recorded[static_cast<std::uint32_t>(*part)] = AttributeRows(Field(module, "attrs"));
    }
    unit.set_bonus = AttributeRows(Field(Field(row, "suitSkills"), "attrs"));
    if (unit.set_bonus.empty() && recorded.contains(6)) unit.set_bonus = std::move(recorded.at(6));
    std::map<std::uint32_t, BuildGear> slots;
    if (items.is_array()) for (const auto& item : items) {
        const auto guid = Text(item, "guid");
        const auto id = Text(item, "id");
        const auto& definition = Field(Field(catalog, "items"), id);
        auto slot = Number(item, "slot").value_or(0);
        const auto found = std::find(guids.begin(), guids.end(), guid);
        if (!slot && !guid.empty() && guid != "0" && found != guids.end()) slot = (found - guids.begin()) + 1;
        if (!slot) slot = Number(definition, "slot").value_or(0);
        const auto position = slot && slot < UINT32_MAX ? static_cast<std::uint32_t>(slot) : UINT32_MAX;
        BuildGear gear{position, id, Text(item, "name"), Text(item, "lv"), Text(item, "grade"), guid,
                       AttributeRows(Field(item, "main_attrs")), AttributeRows(Field(item, "attrs"))};
        if (gear.name.empty()) gear.name = Text(definition, "name");
        gear.rarity = Number(definition, "stars").value_or(0);
        if (gear.main.empty() && position <= 5 && recorded.contains(position - 1)) {
            gear.main = recorded.at(position - 1);
            gear.origin = GearOrigin::Module;
        }
        if (gear.main.empty() && definition.is_object()) CatalogStats(gear, definition, catalog, Text(item, "quality"));
        if (position <= 5) slots[position] = std::move(gear);
        else unit.equipment.push_back(std::move(gear));
    }
    for (std::uint32_t i = 0; i < 5; ++i) {
        if (slots.contains(i + 1)) continue;
        const auto& guid = guids[i];
        auto& stats = recorded[i];
        if ((guid.empty() || guid == "0") && stats.empty()) {
            unit.empty_slots[i + 1] = guid == "0";
            continue;
        }
        auto& item = slots[i + 1];
        item.slot = i + 1;
        if (guid != "0") item.instance = guid;
        item.main = std::move(stats);
        item.origin = GearOrigin::Module;
    }
    for (auto& [slot, gear] : slots) unit.equipment.push_back(std::move(gear));
    std::stable_sort(unit.equipment.begin(), unit.equipment.end(), [](const auto& a, const auto& b) { return a.slot < b.slot; });
}

BuildUnit ReadBuildUnit(const Json& row, std::size_t index, bool companion, const Json& names) {
    const auto& catalog = Field(names, "build_rules");
    BuildUnit unit;
    unit.slot = index;
    unit.companion = companion;
    if (companion) unit.name = Text(row, "name");
    unit.config_id = companion ? First(row, {"config_id", "pet_id"}) : First(row, {"conf_id", "hero_conf_id", "hero_id", "config_id"});
    unit.level = companion ? First(row, {"lv", "level"}) : First(row, {"hero_lv", "hero_level", "lv", "level"});
    unit.rank = companion ? Text(row, "rank") : First(row, {"hero_rank", "rank"});
    unit.attunement = companion ? std::string{} : Text(row, "hero_grade");
    const auto& modules = Field(row, "attribute_modules");
    const auto& complete = Field(row, "attribute_modules_complete");
    const auto modulePresent = [&](const char* key) { return Field(modules, key).is_array(); };
    const std::array hero_modules{"0", "1", "2", "3", "8", "9", "10", "11", "12"};
    const std::array kibo_modules{"4", "5", "6"};
    const bool has_complete_modules = complete != false && (companion ?
        std::all_of(kibo_modules.begin(), kibo_modules.end(), modulePresent) :
        std::all_of(hero_modules.begin(), hero_modules.end(), modulePresent));
    RawAttributes totals;
    ReadAttributes(totals, Field(row, "attrs"));
    const bool combine = totals.empty() && has_complete_modules;
    unit.combined_attributes = combine;
    const auto& elements = Field(Field(catalog, companion ? "kibo_elements" : "hero_elements"), unit.config_id);
    if (elements.is_array()) unit.elements = elements.get<std::vector<unsigned>>();
    if (!companion) unit.rarity = Number(Field(catalog, "hero_rarity"), unit.config_id).value_or(0);
    if (modules.is_object()) for (const auto& [key, group] : modules.items()) {
        std::uint32_t module{};
        const auto parsed = std::from_chars(key.data(), key.data() + key.size(), module);
        if (parsed.ec != std::errc{} || parsed.ptr != key.data() + key.size() || !group.is_array()) continue;
        RawAttributes values;
        for (const auto& contribution : group) {
            ReadAttributes(values, Field(contribution, "attrs"));
            if (!companion && module == 0) ReadSkills(unit.skills, Field(Field(contribution, "skills"), "skills"), "skill_id");
        }
        if (combine && module != 7) for (const auto& [id, value] : values) totals[id] += value;
        if (!values.empty()) unit.contributions.push_back({module, AttributeRows(values)});
    }
    unit.attributes = AttributeRows(totals, true, companion);
    if (companion) {
        unit.talents = Values(Field(row, "talent_id"));
        if (unit.talents.empty()) unit.talents = Values(Field(row, "talent_ids"));
        unit.grade = Text(row, "grade");
        if (auto special=Number(row,"special"); special && *special<=5) {
            const auto form=static_cast<unsigned>(*special);
            unit.special=form;
            auto material=Number(row,"color_mat_id");
            if (!material) material=Number(row,"colorMatId");
            unit.colors=KiboColors::From(form,Number(row,"color").value_or(0),material.value_or(0));
        }
        const auto& forms=Field(names,"unique_forms");
        unit.unique_form=std::find(forms.begin(),forms.end(),unit.config_id)!=forms.end();
        const auto base=Text(Field(names,"species_portraits"),unit.config_id);
        if (!base.empty()) unit.species=Text(Field(names,"pet"),base);
        for (auto& id : unit.talents) {
            auto label=Text(Field(names,"talent"),id);
            if (label.empty()) {
                if (id.find_first_not_of("0123456789")==std::string::npos) id.clear();
                continue;
            }
            auto level=Text(Field(names,"talent_level"),id);
            id=level.empty() ? label : label+"  Lv."+level;
        }
        std::erase(unit.talents,std::string{});
        // The game can reorder these entries. Missing axes are not a score of zero.
        const auto& axes=Field(row,"comprehension");
        if (axes.is_array()) for (auto id : {1u,3u,5u,7u,229u,230u}) {
            const auto found=std::find_if(axes.begin(),axes.end(),[&](const auto& axis){
                return Number(axis,"attr_id")==id;
            });
            if (found==axes.end()) continue;
            const auto rank=[&](const char* key) {
                auto level=Text(*found,key);
                if (level.empty() || level=="0") return std::string{};
                auto letter=Text(Field(names,"aptitudes"),level);
                return letter.empty() ? level : letter;
            };
            unit.aptitudes.push_back({id,rank("level"),rank("init_level"),Text(*found,"value")});
        }
        ReadSkills(unit.genes, Field(row, "gene_infos"), "gene_id");
        ReadSkills(unit.skills, Field(row, "inherent_skills"), "skill_id");
        ReadSkills(unit.skills, Field(row, "skills"), "skill_id");
        std::erase_if(unit.skills, [&](const auto& skill) {
            return std::any_of(unit.genes.begin(), unit.genes.end(), [&](const auto& gene) { return gene.id == skill.id; });
        });
    } else {
        unit.gifts = Values(Field(row, "rune_ids"));
        if (unit.gifts.empty()) unit.gifts = Values(Field(row, "star_gifts"));
        ReadSkills(unit.skills, Field(Field(row, "skills"), "skills"), "skill_id");
        if (unit.skills.empty()) for (auto& level : Values(Field(row, "system_skill_levels")))
            unit.skills.push_back({{}, {}, std::move(level), static_cast<std::uint32_t>(unit.skills.size() + 1)});
        ReadGear(unit, row, modules, catalog);
    }
    for (auto& gene : unit.genes) {
        if (auto label=Text(Field(names,"genes"),gene.id);!label.empty()) gene.name=std::move(label);
        if (gene.name.empty()) gene.name = Text(Field(names, "skill"), gene.id);
        gene.rarity = Number(Field(catalog, "gene_rarity"), gene.id).value_or(0);
    }
    std::set<std::string> presented;
    std::erase_if(unit.skills,[&](const auto& skill) {
        const auto group=Text(Field(names,"skill_groups"),skill.id);
        if (group.empty()) return false;
        return !presented.insert(group).second;
    });
    for (auto& skill : unit.skills) {
        if (auto title=Text(Field(names,"skill"),skill.id);!title.empty()) skill.name=std::move(title);
    }
    for (auto& gift : unit.gifts)
        if (auto title = Text(Field(names, "gifts"), gift); !title.empty()) gift = std::move(title);
    for (auto& item : unit.equipment) {
        if (!item.slot && item.name.empty()) item.name = Text(Field(names, "essence"), item.id);
        for (auto& skill : item.skills) skill.name = Text(Field(names, "skill"), skill.id);
    }
    return unit;
}

struct Zip {
    mz_zip_archive value{};
    ~Zip() { if (value.m_pState) mz_zip_reader_end(&value); }

    std::string Entry(const char* name, std::uint64_t limit) {
        const int index = mz_zip_reader_locate_file(&value, name, nullptr, MZ_ZIP_FLAG_CASE_SENSITIVE);
        mz_zip_archive_file_stat info{};
        if (index < 0 || !mz_zip_reader_file_stat(&value, static_cast<mz_uint>(index), &info))
            throw Error::Invalid;
        if (info.m_uncomp_size > limit) throw Error::TooLarge;
        std::string bytes(static_cast<std::size_t>(info.m_uncomp_size), '\0');
        if (!mz_zip_reader_extract_to_mem(&value, static_cast<mz_uint>(index), bytes.data(), bytes.size(), 0))
            throw Error::Invalid;
        return bytes;
    }
};

struct Archive {
    Json manifest;
    std::string events;
    std::string builds;
};

enum class RowMode { Archive, Journal, JournalMetadata };

template<typename Consume>
void Rows(const Reader& reader, std::string_view bytes, Consume consume, RowMode mode = RowMode::Archive) {
    if (bytes.starts_with("\xef\xbb\xbf")) bytes.remove_prefix(3);
    std::size_t rows{};
    bool haveHeader = false;
    while (!bytes.empty()) {
        reader.Check();
        const auto split = bytes.find('\n');
        const auto line = bytes.substr(0, split);
        if (line.size() > kMaximumRecord || ++rows > kMaximumRows) throw Error::TooLarge;
        // A journal can update its header in later summaries. Skip unrelated
        // rows for the history list, but allow JSON escapes in "summary".
        const bool needed = mode != RowMode::JournalMetadata || !haveHeader ||
            line.find("\"summary\"") != std::string_view::npos || line.find("\\u") != std::string_view::npos;
        if (needed && line.find_first_not_of(" \t\r") != std::string_view::npos) {
            auto row = Json::parse(line, nullptr, false);
            if (!row.is_object()) {
                if (mode != RowMode::Archive && split == std::string_view::npos) break;
                throw Error::Invalid;
            }
            consume(row, line);
            haveHeader = true;
        }
        if (split == std::string_view::npos) break;
        bytes.remove_prefix(split + 1);
    }
}

void ValidateManifest(const Json& manifest) {
    const auto key = Text(manifest, "id");
    if (Number(manifest, "version") != 1 || key.size() != 32 ||
        key.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos) throw Error::Invalid;
}

Archive ReadArchive(const Reader& reader, const std::filesystem::path& path, bool metadataOnly = false) {
    reader.Check();
    std::error_code ec;
    const auto size = std::filesystem::file_size(path, ec);
    if (ec) throw Error::File;
    if (size > kMaximumFile) throw Error::TooLarge;
    const std::unique_ptr<std::FILE, decltype(&std::fclose)> file(
        _wfsopen(path.c_str(), L"rb", _SH_DENYNO), std::fclose);
    if (!file) throw Error::File;
    Archive result;
    if (_wcsicmp(path.extension().c_str(), L".partial") == 0) {
        std::string bytes(static_cast<std::size_t>(size), '\0');
        if (std::fread(bytes.data(), 1, bytes.size(), file.get()) != bytes.size()) throw Error::File;
        Rows(reader, bytes, [&](const Json& row, std::string_view line) {
            const auto kind = Text(row, "kind");
            if (result.manifest.is_null()) {
                if (kind != "header") throw Error::Invalid;
                ValidateManifest(row);
                result.manifest = row;
            } else if (kind == "summary") {
                if (Text(row, "id") != Text(result.manifest, "id")) throw Error::Invalid;
                result.manifest.update(row);
            } else if (!metadataOnly) {
                auto& destination = kind == "build" ? result.builds : result.events;
                destination.append(line);
                destination.push_back('\n');
            }
        }, metadataOnly ? RowMode::JournalMetadata : RowMode::Journal);
        if (!result.manifest.is_object()) throw Error::Invalid;
        result.manifest.erase("kind");
        result.manifest["partial"] = true;
    } else {
        Zip zip;
        if (!mz_zip_reader_init_cfile(&zip.value, file.get(), size, 0)) throw Error::Invalid;
        result.manifest = Json::parse(zip.Entry("manifest.json", kMaximumRecord), nullptr, false);
        if (!result.manifest.is_object()) throw Error::Invalid;
        ValidateManifest(result.manifest);
        if (metadataOnly) return result;
        result.events = zip.Entry("events.jsonl", kMaximumFile);
        reader.Check();
        result.builds = zip.Entry("builds.jsonl", kMaximumFile);
    }
    return result;
}

// Only identities explicitly present in the saved archive are attributed.
std::string Owner(const Json& actors, std::string id) {
    std::set<std::string> visited;
    while (!id.empty() && id != "0" && visited.insert(id).second) {
        const auto& actor = Field(actors, id);
        auto owner = Text(actor, "player");
        if (!owner.empty() && owner != "0") return owner;
        auto canonical = Text(actor, "canonical_id");
        if (!canonical.empty() && canonical != "0" && canonical != id) id = std::move(canonical);
        else id = Text(actor, "summoner_id");
    }
    return {};
}

std::string Actor(const Json& actors, const std::string& id, std::string_view alias = {}) {
    if (id.empty() || id == "0") return {};
    const auto& actor = Field(actors, id);
    auto name = Text(actor, "custom_name");
    if (name.empty() && !alias.empty() && alias != id) name = Text(Field(actors, alias), "custom_name");
    if (name.empty()) name = Text(actor, "name");
    if (name.empty() && !alias.empty() && alias != id) name = Text(Field(actors, alias), "name");
    return name.empty() ? id : name;
}

std::string CanonicalUnit(const Json& actors, std::string id) {
    std::set<std::string> visited;
    while (!id.empty() && id != "0" && visited.insert(id).second) {
        auto canonical = Text(Field(actors, id), "canonical_id");
        if (canonical.empty() || canonical == "0" || canonical == id) return id;
        id = std::move(canonical);
    }
    return {};
}

void Add(Total& dest, std::uint64_t value) {
    if (value > (std::numeric_limits<std::uint64_t>::max)() - dest.damage) throw Error::Invalid;
    dest.damage += value;
    ++dest.hits;
}

std::optional<double> RelativeTime(const Json& row, std::uint64_t start) {
    const auto time = Number(row, "time_ns").value_or(0);
    if (!start || time < start) return {};
    return static_cast<double>(time - start) / 1e9;
}

std::string Skill(const Json& row) {
    auto skill = Text(row, "execution_label");
    if (skill.empty()) skill = Text(row, "label");
    if (skill.empty()) skill = Text(row, "execution_skill");
    if (skill.empty() || skill == "0") skill = Text(row, "skill");
    if (skill.empty() || skill == "0") skill = Text(row, "buff_id");
    return skill == "0" ? std::string{} : skill;
}

struct ActionGroup {
    Action summary;
    std::map<std::string, Total> linked_hits;
    std::set<std::string> observed_executions;
    std::optional<std::uint64_t> first_execution, last_execution;
    std::size_t timed_executions{};

    void Record(const Timeline& row) {
        const auto& execution = row.execution;
        const auto timestamp = row.timestamp;
        summary.sampled |= row.sampled;
        if (row.kind == "hit") {
            const auto damage = row.amount.value_or(0);
            Add(summary, damage);
            if (!row.on_field) summary.unknown_field += damage;
            else if (*row.on_field) summary.on_field += damage;
            else summary.off_field += damage;
            if (!execution.empty()) Add(linked_hits[execution], damage);
            return;
        }

        ++summary.executions;
        if (row.seconds) {
            if (!summary.first_cast || *row.seconds < *summary.first_cast) summary.first_cast=row.seconds;
            if (!summary.last_cast || *row.seconds > *summary.last_cast) summary.last_cast=row.seconds;
        }
        if (!execution.empty()) observed_executions.insert(execution);
        if (!timestamp) return;
        if (!first_execution || timestamp < *first_execution) first_execution = timestamp;
        if (!last_execution || timestamp > *last_execution) last_execution = timestamp;
        ++timed_executions;
    }

    Action Finish() {
        Total total;
        for (const auto& execution : observed_executions) {
            const auto linked = linked_hits.find(execution);
            if (linked != linked_hits.end()) Add(total, linked->second.damage);
        }
        if (total.hits)
            summary.damage_per_execution = static_cast<double>(total.damage) / static_cast<double>(total.hits);
        if (timed_executions > 1)
            summary.mean_interval = static_cast<double>(*last_execution - *first_execution) /
                                    (1e9 * static_cast<double>(timed_executions - 1));
        return std::move(summary);
    }
};

BuffOp Operation(const Json& row, std::string_view kind) {
    if (kind == "buff_baseline") return BuffOp::Baseline;
    const auto op = Text(row, "op");
    if (op == "BuffOpe_Del" || op == "BuffOpe_RemoteDel" || op == "2" || op == "12") return BuffOp::Remove;
    if (op == "BuffOpe_Add" || op == "BuffOpe_RemoteAdd" || op == "1" || op == "10") return BuffOp::Add;
    if (op == "BuffOpe_Chg" || op == "BuffOpe_Combine" || op == "3" || op == "7") return BuffOp::Change;
    return BuffOp::Unknown;
}

struct BuffEvent {
    std::uint64_t time{};
    BuffOp op{};
    std::string target, source, id, instance;
    std::uint64_t stacks{};
};

void ReadBuffEvent(std::vector<BuffEvent>& events, const Json& row, std::string_view kind,
                   std::uint64_t time, bool decoded, BuffOp operation) {
    if (!time) return;
    if (kind == "gap") { events.push_back({time, BuffOp::Gap}); return; }
    const auto route = Number(row, "route").value_or(0);
    if (!decoded && (kind == "buff_baseline" || route == 10705 || route == 10706)) return;
    if (operation == BuffOp::Unknown) return;
    auto target = Text(row, "target"), instance = Text(row, "instance");
    if (target.empty() || target == "0" || instance.empty() || instance == "0") return;
    events.push_back({time, operation, std::move(target), Text(row, "source"), Text(row, "buff_id"),
                      std::move(instance), (std::max)(1ULL, Number(row, "stacks").value_or(1))});
}

using BuffKey = std::tuple<std::string, std::string, std::string>;
struct BuffInterval {
    std::uint64_t start{}, end{}, stacks{};
    bool start_unknown{}, end_unknown{}, active_at_end{};
};

std::map<BuffKey, std::vector<BuffInterval>> BuffIntervals(
    const Reader& reader, std::vector<BuffEvent>& events, std::uint64_t start, std::uint64_t end) {
    std::map<std::pair<std::string, std::string>, BuffEvent> active;
    std::map<BuffKey, std::vector<BuffInterval>> ranges;
    std::stable_sort(events.begin(), events.end(), [](const auto& a, const auto& b) { return a.time < b.time; });
    const auto close = [&](const BuffEvent& event, std::uint64_t timestamp, bool open, bool active_at_end = false) {
        const auto left = (std::max)(event.time, start), right = (std::min)(timestamp, end);
        // A stack update at the recording cutoff still applies to hits at
        // that timestamp. Keep the point without inventing any duration.
        if (right < left || (right == left && !active_at_end)) return;
        ranges[{event.target, event.source, event.id}].push_back(
            {left, right, event.stacks, event.op == BuffOp::Baseline || event.op == BuffOp::Change, open, active_at_end});
    };
    for (auto& event : events) {
        reader.Check();
        if (event.time > end) break;
        if (event.op == BuffOp::Gap) {
            for (const auto& [key, effect] : active) close(effect, event.time, true);
            active.clear();
            continue;
        }
        const auto key = std::pair{event.target, event.instance};
        if (const auto found = active.find(key); found != active.end()) {
            const auto& previous = found->second;
            if (event.id.empty() && event.op == BuffOp::Change) event.id = previous.id;
            if (event.source.empty() && event.op == BuffOp::Change) event.source = previous.source;
            close(previous, event.time, false);
            if (event.op == BuffOp::Change && event.id == previous.id) event.op = previous.op;
            active.erase(found);
        }
        if (event.op != BuffOp::Remove && !event.id.empty() && event.id != "0") active.emplace(key, std::move(event));
    }
    for (const auto& [key, effect] : active) close(effect, end, true, true);
    return ranges;
}

// Local recordings have always marked summary.incomplete because their scope
// is observational. Keep that archive flag distinct from actual interruption.
bool Interrupted(const Json& manifest, bool local) {
    const auto reason = Text(manifest, "reason");
    const auto& summary = Field(manifest, "summary");
    if (reason.empty() || Field(manifest, "partial") == true ||
        Number(summary, "dropped_frames").value_or(0) || Number(summary, "malformed_damage_records").value_or(0) ||
        !Text(summary, "capture_error").empty()) return true;
    if (!local) return Field(summary, "incomplete") == true;
    return reason != "timeout" && reason != "map_change" && reason != "battle_end";
}

bool LogOnly(std::string_view kind) {
    return kind == "confirmation" || kind == "official" || kind == "batch_estimate" ||
           kind == "zero_hit" || kind == "action_echo" || kind == "stop_echo";
}

void AttachBuildCombat(Encounter& result, const Json& actors) {
    if (result.builds.empty()) return;
    using Identity = std::tuple<std::string, bool, std::string>;
    std::map<Identity, BuildCombat> totals;
    // A legacy source ID may represent both a hero and a pet. Match each
    // action by its skill, and leave conflicting attributions unresolved.
    using ActionKey = std::pair<std::string_view, std::string_view>;
    std::map<ActionKey, const Timeline*> sources;
    for (const auto& event : result.timeline) {
        if ((event.kind != "action" && event.kind != "hit") || event.preparation ||
            (event.kind == "hit" && !event.amount.value_or(0))) continue;
        const auto [it, inserted] = sources.emplace(ActionKey{event.source_id, event.DisplaySkill()}, &event);
        if (!inserted && it->second && (it->second->player != event.player ||
            it->second->actor_kind != event.actor_kind)) it->second = nullptr;
    }
    for (std::size_t i = 0; i < result.actions.size(); ++i) {
        const auto& action = result.actions[i];
        const auto it = sources.find({action.source_id, action.skill_id});
        if (it == sources.end() || !it->second || action.player.empty() || action.source_id.empty()) continue;
        const auto& kind = it->second->actor_kind;
        if (kind != "hero" && kind != "pet") continue;
        auto& total = totals[{action.player, kind == "pet", action.source_id}];
        total.damage += action.damage;
        total.hits += action.hits;
        total.actions += action.executions;
        if (!action.skill_id.empty() && action.skill_id != "0") ++total.skills;
        total.action_indices.push_back(i);
    }
    std::map<Identity, std::set<std::string_view>> effects;
    for (std::size_t i = 0; i < result.buffs.size(); ++i) {
        const auto& buff = result.buffs[i];
        const auto kind = Text(Field(actors, buff.target_id), "kind");
        const auto player = Owner(actors, buff.target_id);
        if (player.empty() || (kind != "hero" && kind != "pet")) continue;
        const Identity key{player, kind == "pet", buff.target_id};
        auto& total = totals[key];
        if (effects[key].insert(buff.id).second) ++total.buffs;
        total.buff_indices.push_back(i);
    }
    // An older local recorder could collapse two same-name units into a
    // single actor ID. Its combined damage does not belong on either card.
    std::map<Identity, std::string_view> configs;
    for (const auto& build : result.builds) if (build.observed_units) {
        for (const auto& unit : build.units) {
            if (unit.id.empty() || unit.config_id.empty()) continue;
            const Identity key{build.player_id, unit.companion, unit.id};
            const auto [it, first] = configs.emplace(key, unit.config_id);
            if (!first && it->second != unit.config_id) totals.erase(key);
        }
    }
    for (auto& build : result.builds) for (auto& unit : build.units) {
        const auto id = CanonicalUnit(actors, unit.id);
        const auto it = totals.find({build.player_id, unit.companion, id});
        if (it != totals.end()) unit.combat = it->second;
    }
}

Encounter Analyze(const Reader& reader, const Json& manifest, const std::string& events,
                  const std::string& builds, const Json& names) {
    Encounter result;
    result.map_id=Text(manifest,"map_id");
    const auto& partial = Field(manifest, "partial");
    const bool unfinished = Text(manifest, "reason").empty() || (partial.is_boolean() && partial.get<bool>());
    const auto& incomplete = Field(Field(manifest, "summary"), "incomplete");
    result.partial = unfinished || (incomplete.is_boolean() && incomplete.get<bool>());
    const bool target_policy = Text(manifest, "damage_policy") == "server_per_target";
    result.local_observation = Text(manifest, "damage_policy") == "local_observation";
    result.manual_export = manifest.contains("manual_export");
    result.interrupted = Interrupted(manifest, result.local_observation);
    const auto start = Number(manifest, "start_ns").value_or(0);
    const auto archived_end = Number(manifest, "end_ns").value_or(0);
    std::uint64_t latest = start;
    auto actors = Field(manifest, "actors");
    if (!actors.is_object()) actors = Json::object();
    std::set<std::string> server_targets;
    bool invalid_hit_time{};
    Rows(reader, events, [&](const Json& row, std::string_view) {
        const auto kind = Text(row, "kind");
        latest = (std::max)(latest, Number(row, "time_ns").value_or(0));
        if (kind == "actors" && unfinished) {
            const auto& patch = Field(row, "actors");
            if (patch.is_object()) actors.update(patch);
        } else if (kind == "hit" && Number(row, "route") == 11115) {
            server_targets.insert(Text(row, "target"));
        }
    });
    const auto end = archived_end > start ? archived_end : latest;
    for (auto& actor : actors) {
        auto kind = Text(actor, "kind");
        // Early local recordings kept the owner's ID and unit name but no type.
        // Never infer the type of a target, a colliding name or an external actor.
        if (result.local_observation && kind.empty()) {
            const auto player = Text(actor, "player");
            if (!player.empty() && player != "0")
                kind = Text(Field(names, "local_actor_kind"), Text(actor, "name"));
            if (!kind.empty()) actor["kind"] = kind;
        }
        if (kind.empty() && result.local_observation && Text(actor,"player").empty()) kind="enemy";
        if (kind != "hero" && kind != "pet" && kind != "enemy") continue;
        auto localized = GameName(names,kind,Text(actor,"name"),Text(actor,"config_id"));
        if (!localized.empty()) actor["name"] = std::move(localized);
    }
    const auto elapsed = start && end > start ? end - start : 0;
    if (elapsed) result.damage_curve.resize(kDamageBins);
    std::vector<BuffEvent> buff_events;
    std::set<std::string> statusActors;
    const auto& decoded_buffs = Field(manifest, "buff_ids_decoded");
    const bool buffs_decoded = decoded_buffs.is_boolean() && decoded_buffs.get<bool>();
    std::map<std::pair<bool, std::string>, Player> players;
    std::map<std::tuple<bool, std::string, std::string, std::string, std::string>, Detail> details;
    std::map<std::tuple<std::string, std::string, std::string>, Official> records;
    std::map<std::string, Settlement> settlements;
    std::map<std::string, std::string> player_names;
    using FormationRank = std::tuple<std::size_t, std::size_t, std::uint64_t>;
    std::map<std::string, std::pair<FormationRank, Formation>> formations;
    struct SlotIdentity { std::string player, kind, name; };
    std::map<std::string, SlotIdentity> slot_identities;
    const auto& summary_actor_rows = Field(Field(manifest, "summary"), "actors");
    if (summary_actor_rows.is_array()) {
        for (const auto& row : summary_actor_rows) {
            const auto id = Text(row, "source_id");
            auto name = Text(row, "name");
            if (!id.empty() && id != "0") {
                if (auto amount = Number(row, "damage")) settlements[id].observed = amount;
            }
            if (!id.empty() && id != "0" && !name.empty())
                player_names.insert_or_assign(id, std::move(name));
        }
    }
    Rows(reader, builds, [&](const Json& row, std::string_view) {
        if (Text(row, "kind") != "build") return;
        const auto& snapshots = Field(row, "players");
        const auto seconds = RelativeTime(row, start);
        if (!snapshots.is_object()) return;
        for (const auto& [player, build] : snapshots.items()) {
            reader.Check();
            auto name = Text(build, "name");
            if (!name.empty()) player_names.insert_or_assign(player, std::move(name));
            auto& snapshot = result.builds.emplace_back(Build{seconds, player, build.dump(2), player, {}});
            const auto& slots = Field(build, "slots");
            const auto& observed = Field(build, "observed_units");
            if (result.local_observation && observed.is_array() && !slots.is_array()) {
                snapshot.observed_units = true;
                for (const auto& item : observed) {
                    const auto kind = Text(item, "kind");
                    if (kind != "hero" && kind != "pet") continue;
                    auto& unit = snapshot.units.emplace_back(ReadBuildUnit(item, 0, kind == "pet", names));
                    unit.id = Text(item, "actor_id");
                    unit.name = GameName(names,kind,Text(item,"name"),unit.config_id);
                    const auto& attributes = Field(item, "attributes");
                    if (attributes.is_array()) for (const auto& attr : attributes) {
                        const auto& key = Field(attr, "key");
                        const auto& value = Field(attr, "value");
                        if (!key.is_string() || key == "" || !value.is_number_integer() ||
                            (value.is_number_unsigned() && value.get<std::uint64_t>() > INT64_MAX)) continue;
                        unit.observed_attributes.emplace_back(key.get<std::string>(), value.get<std::int64_t>());
                    }
                }
                continue;
            }
            if (player.empty() || player == "0" || !slots.is_array() || slots.empty()) continue;
            Formation formation;
            formation.player_id = player;
            std::set<std::string> ids;
            const auto count = (std::min)(slots.size(), formation.units.size() / 2);
            for (std::size_t i = 0; i < count * 2; ++i) {
                const auto& slot = slots[i / 2];
                const bool pet = i % 2 != 0;
                const auto& record = Field(slot, pet ? "kibo" : "character");
                auto prepared = ReadBuildUnit(record, i / 2, pet, names);
                prepared.id = Text(slot, pet ? "kibo_id" : "character_id");
                if (prepared.id == "0" && record.empty()) continue;
                const auto kind = prepared.companion ? "pet" : "hero";
                auto id = CanonicalUnit(actors, prepared.id);
                if (!prepared.name.empty()) prepared.name=GameName(names,kind,prepared.name);
                if (prepared.name.empty()) prepared.name = Text(Field(actors, id), "custom_name");
                if (prepared.name.empty()) prepared.name = Text(Field(names, kind), prepared.config_id);
                const auto resolved_name = prepared.name;
                if (prepared.name.empty()) prepared.name = GameName(names,kind,Text(slot,prepared.companion ? "kibo_name" : "character_name"));
                if (!prepared.companion && prepared.name.empty()) prepared.name = Text(record, "name");
                auto& unit = formation.units[i];
                unit.name = prepared.name;
                if (record.is_object() || (!prepared.id.empty() && prepared.id != "0") || !prepared.name.empty())
                    snapshot.units.push_back(std::move(prepared));
                const auto owner = Owner(actors, id);
                if (id.empty() || (!owner.empty() && owner != player)) continue;
                const auto [identity, inserted] = slot_identities.try_emplace(id, SlotIdentity{player, kind, resolved_name});
                if (!inserted) {
                    if (identity->second.player != player || identity->second.kind != kind) identity->second = {};
                    else if (!resolved_name.empty()) identity->second.name = resolved_name;
                }
                if (!ids.insert(id).second) continue;
                unit.id = std::move(id);
                if (unit.name.empty()) unit.name = Actor(actors, unit.id);
            }
            const FormationRank rank{ids.size(), count, Number(row, "time_ns").value_or(0)};
            auto& best = formations[player];
            if (rank > best.first) best = {rank, std::move(formation)};
        }
    });
    // Original archives can carry only an alias and a generic unit label.
    // A slot can refine its name and type only for one matching owner.
    if (!slot_identities.empty()) for (auto& [source, actor] : actors.items()) {
        if (!actor.is_object()) continue;
        const auto unit = CanonicalUnit(actors, source);
        const auto slot = slot_identities.find(unit);
        if (slot == slot_identities.end() || slot->second.kind.empty() ||
            slot->second.player != Owner(actors, source)) continue;
        const auto kind = Text(actor, "kind");
        const auto explicit_kind = Text(Field(actors, unit), "kind");
        if ((!kind.empty() && kind != slot->second.kind) ||
            (!explicit_kind.empty() && explicit_kind != slot->second.kind)) continue;
        if (kind.empty()) actor["kind"] = slot->second.kind;
        if (!slot->second.name.empty()) actor["name"] = slot->second.name;
    }
    const auto player_name = [&](const std::string& id) -> const std::string& {
        const auto found = player_names.find(id);
        return found == player_names.end() ? id : found->second;
    };
    // Keep every raw snapshot for the range boundary. Compare only the fields
    // used by the archive viewer to distinguish a formation or gear change.
    const auto buildOrder = [](const Build& a, const Build& b) {
        return a.player_id != b.player_id ? a.player_id < b.player_id : a.seconds < b.seconds;
    };
    std::stable_sort(result.builds.begin(), result.builds.end(), buildOrder);
    const Build* previous{};
    for (auto& row : result.builds) {
        reader.Check();
        row.player = player_name(row.player_id);
        if (previous && previous->player_id == row.player_id) {
            row.same_as_previous = previous->data == row.data;
            if (!row.same_as_previous) {
                const auto a = Json::parse(previous->data);
                const auto b = Json::parse(row.data);
                row.same_as_previous = Text(a, "name") == Text(b, "name") &&
                    Field(a, "formation_observed") == Field(b, "formation_observed") &&
                    Field(a, "party_confirmed") == Field(b, "party_confirmed") &&
                    Field(a, "observed_units") == Field(b, "observed_units") &&
                    Field(a, "slots") == Field(b, "slots");
            }
        }
        previous = &row;
    }
    for (auto& [id, best] : formations) {
        best.second.name = player_name(id);
        result.formations.push_back(std::move(best.second));
    }

    const auto skill_key = [&](const Json& row, std::string_view kind) {
        auto key = Text(row, "execution_skill");
        if (!key.empty() && key != "0") return key;
        key = Text(row, "skill");
        if (kind == "pet" && Number(row, "route") == 11115) {
            if (auto mapped = Text(Field(names, "effects"), key); !mapped.empty()) return mapped;
        }
        return key;
    };
    result.participant_names = player_names;
    const auto record_event = [&](const Json& row, std::string kind, const std::string& source,
                                  const std::string& target, std::optional<std::uint64_t> amount = {}) {
        Timeline event;
        event.actor_kind = Text(Field(actors, source), "kind");
        event.seconds = RelativeTime(row, start);
        event.kind = std::move(kind);
        event.source_id = CanonicalUnit(actors, source);
        event.target_id = CanonicalUnit(actors, target);
        const auto sender = Owner(actors, source), recipient = Owner(actors, target);
        if (event.actor_kind.empty() && source != event.source_id && !sender.empty() &&
            sender == Owner(actors, event.source_id))
            event.actor_kind = Text(Field(actors, event.source_id), "kind");
        event.source = Actor(actors, event.source_id, source);
        event.target = Actor(actors, event.target_id, target);
        if (event.kind == "buff" || event.kind == "buff_baseline") {
            // execution_skill identifies the cast that applied the effect, not the effect itself.
            event.skill_id = Text(row, "buff_id");
            event.label = Text(Field(names, "buffs"), event.skill_id);
            if (event.label.empty()) event.label = GameName(names,"buffs",Text(row,"buff_name"));
            const auto effect=Text(Field(names,"buff_descriptions"),event.skill_id);
            if (!event.label.empty() && !effect.empty() && effect!=event.label && effect.size()<=54 &&
                effect.find_first_of("{}<>\r\n")==std::string::npos) event.label+=" · "+effect;
        } else {
            event.skill_id = skill_key(row, event.actor_kind);
            event.skill_group = Text(Field(names,"skill_groups"),event.skill_id);
            event.label = event.kind == "gap" ? Text(row, "issue") : Text(Field(names, "skill"), event.skill_id);
            if (event.label.empty()) event.label = Skill(row);
            if (!event.label.empty() && event.label.find_first_not_of("0123456789")==std::string::npos)
                event.label=Text(Field(names,"messages"),"value.unknown");
        }
        event.execution = Text(row, "execution");
        if (result.local_observation && event.execution.empty()) {
            if (const auto sample = Number(row, "observed_execution"); sample && *sample) {
                event.execution = "sample:" + std::to_string(*sample);
                event.sampled = true;
            }
        }
        event.timestamp = Number(row, "time_ns").value_or(0);
        event.preparation = event.kind == "action" && Field(names, "preparation").contains(event.skill_id);
        if (event.kind == "hit" && !event.target_id.empty())
            result.targets.try_emplace(event.target_id, event.target);
        // The old recorder could combine a hero and a same-named pet under
        // one source ID. Resolve only this hit, never the entire source.
        if (result.local_observation && event.kind == "hit" && event.actor_kind.empty() && !sender.empty()) {
            const auto& choices = Field(Field(names, "shared_name_skills"), event.source);
            if (choices.is_object()) {
                const auto matches = [&](const char* kind) {
                    const auto& ids = Field(choices, kind);
                    return std::any_of(ids.begin(), ids.end(), [&](const Json& id) { return Text(id) == event.skill_id; });
                };
                const bool hero = matches("hero"), pet = matches("pet");
                if (hero != pet) event.actor_kind = hero ? "hero" : "pet";
            }
        }
        if (event.skill_id.empty() || event.skill_id == "0") event.skill_id = Text(row, "buff_id");
        event.player = sender.empty() && event.kind != "hit" ? recipient : sender;
        if (event.kind == "hit" && sender.empty()) event.unowned_source = source;
        event.player_name = player_name(event.player);
        if (!sender.empty() && !recipient.empty() && recipient != sender) {
            event.other_player = recipient;
            event.player_name += " \u2192 " + player_name(recipient);
        }
        event.amount = amount;
        event.sequence = Number(row, "sequence");
        event.direction = Number(row, "direction");
        event.route = Number(row, "route");
        const auto& active = Field(row, "on_field");
        if (active.is_boolean()) event.on_field = active.get<bool>();
        if (event.kind == "official") {
            event.player = Text(row, "player_id");
            event.player_name = player_name(event.player);
        } else if (event.kind == "buff" || event.kind == "buff_baseline") {
            if (!event.skill_id.empty() && !event.label.empty() && event.label != event.skill_id)
                result.buff_names.try_emplace(event.skill_id, event.label);
            event.operation = Operation(row, event.kind);
            event.stacks = Number(row, "stacks");
        }
        auto& list = LogOnly(event.kind) ? result.notices : result.timeline;
        list.push_back(std::move(event));
    };
    Rows(reader, events, [&](const Json& row, std::string_view) {
        const auto kind = Text(row, "kind");
        const auto timestamp = Number(row, "time_ns").value_or(0);
        const auto source = Text(row, "source");
        const auto target = Text(row, "target");
        if (kind == "gap") {
            ++result.gaps;
            result.interrupted = true;
        }
        if (kind == "hit") {
            const auto route = Number(row, "route").value_or(0);
            const bool estimate = route == 10705 || route == 10706;
            const bool confirmed_target = estimate && server_targets.contains(target);
            if (confirmed_target && target_policy) {
                record_event(row, "batch_estimate", source, target, Number(row, "damage"));
                return;
            }
            const auto& interrupted = Field(row, "break");
            if (interrupted.is_boolean() && interrupted.get<bool>()) record_event(row, "break", source, target);
            record_event(row, kind, source, target, Number(row, "damage"));
            const auto value = Number(row, "damage").value_or(0);
            if (!value) return;
            if (confirmed_target) result.legacy_mixed_damage = true;
            if (estimate) ++result.estimated_hits;
            const auto& hit = result.timeline.back();
            auto player = hit.player;
            const bool attributed = !player.empty();
            if (!attributed) player = source;
            auto& totals = players[{attributed, player}];
            totals.id = player;
            totals.name = attributed ? player_name(player) : hit.source;
            totals.attributed = attributed;
            if (hit.actor_kind == "hero") totals.hero += value;
            if (hit.actor_kind == "pet") totals.pet += value;
            auto& detail = details[{attributed, player, hit.source_id,
                                    Detail::SkillKey(hit.DisplaySkill(), hit.label), hit.target_id}];
            if (!detail.hits) {
                detail.player = player;
                detail.player_name = totals.name;
                detail.actor_kind = hit.actor_kind;
                detail.attributed = attributed;
                detail.source = hit.source;
                detail.target = hit.target;
                detail.source_id = hit.source_id;
                detail.target_id = hit.target_id;
                detail.skill = hit.label;
                if (hit.skill_id != "0") detail.skill_id = hit.DisplaySkill();
            }
            Add(totals, value);
            Add(detail, value);
            Add(result, value);
            if (!timestamp || timestamp < start || timestamp > end) invalid_hit_time = true;
            else if (elapsed) result.damage_curve[DamageBin(timestamp - start, elapsed)] += value;
        } else if (kind == "official") {
            const auto player = Text(row, "player_id");
            if (player.empty()) return;
            const auto total = Number(row, "sum_dmg");
            const auto boss = Number(row, "boss_dmg");
            record_event(row, kind, source, target, total);
            auto& summary = settlements[player];
            if (total || boss) {
                auto& record = records[{player, {}, {}}];
                record.player = player_name(player);
                record.damage = summary.damage = total;
                record.boss_damage = summary.boss = boss;
                summary.sequence = Number(row, "sequence");
            }
            const auto& units = Field(row, "units");
            if (!units.is_array()) return;
            // A later roster supersedes earlier unit rows for this player.
            auto it = records.upper_bound({player, {}, {}});
            while (it != records.end() && std::get<0>(it->first) == player) it = records.erase(it);
            for (const auto& slot : units) {
                for (const auto key_name : {"hero_info", "kibo_info"}) {
                    const auto& unit = Field(slot, key_name);
                    if (!unit.is_object()) continue;
                    auto id = Text(unit, "guid");
                    if (id.empty() || id == "0") id = Text(unit, "config_id");
                    if (id.empty() || id == "0") continue;
                    auto name = Text(Field(names, std::string_view(key_name) == "kibo_info" ? "pet" : "hero"), Text(unit, "config_id"));
                    if (name.empty()) name = Text(unit, "name");
                    if (name.empty()) name = id;
                    records[{player, key_name, id}] = {player_name(player), std::move(name), Number(unit, "dmg"),
                        Number(unit, "boss_dmg"), Number(unit, "heal"), Number(unit, "take_dmg")};
                }
            }
        } else if (LogOnly(kind)) {
            record_event(row, kind, source, target, Number(row, "damage"));
        } else if (kind == "heal") {
            record_event(row, kind, source, target, Number(row, "healing"));
        } else if (kind == "action" || kind == "action_stop" || kind == "release" ||
                   kind == "swap" || kind == "death" || kind == "clear" || kind == "gap" ||
                   kind == "buff" || kind == "buff_baseline") {
            // Local status snapshots also contain controller feedback, empty
            // markers and other internal elements. Only display effects in
            // the game's buff_info table. Keep support-only actors on the roster.
            if (result.local_observation && (kind=="buff" || kind=="buff_baseline") &&
                !Field(names,"buffs").empty() && !Field(names,"buffs").contains(Text(row,"buff_id"))) {
                statusActors.insert(CanonicalUnit(actors,source));
                statusActors.insert(CanonicalUnit(actors,target));
                return;
            }
            record_event(row, kind, source, target);
            if (kind == "buff" || kind == "buff_baseline" || kind == "gap")
                ReadBuffEvent(buff_events, row, kind, timestamp, buffs_decoded, result.timeline.back().operation);
        }
    });
    reader.Check();
    result.actions = SummarizeActions(result, {});
    if (invalid_hit_time) result.damage_curve.clear();
    else if (elapsed) result.seconds = static_cast<double>(elapsed) / 1e9;
    if (elapsed) {
        result.duration = static_cast<double>(elapsed) / 1e9;
        for (auto& [key, items] : BuffIntervals(reader, buff_events, start, end)) {
            reader.Check();
            const auto& [target, source, id] = key;
            const auto sender = Owner(actors, source), recipient = Owner(actors, target);
            const auto unit = CanonicalUnit(actors, target);
            const auto caster = CanonicalUnit(actors, source);
            Buff summary{id, {}, Actor(actors, unit, target), Actor(actors, caster, source)};
            summary.source_id = caster;
            if (const auto name = result.buff_names.find(id); name != result.buff_names.end()) summary.name = name->second;
            summary.target_id = unit;
            summary.source_player_id = sender;
            summary.target_player_id = recipient;
            summary.player_id = sender.empty() ? recipient : sender;
            summary.player = player_name(summary.player_id);
            if (!sender.empty() && !recipient.empty() && sender != recipient) {
                summary.other_player = recipient;
                summary.player += " \u2192 " + player_name(recipient);
            }
            for (const auto& item : items) {
                result.buff_ranges.push_back({unit, id, summary.target, summary.source,
                    static_cast<double>(item.start - start) / 1e9, static_cast<double>(item.end - start) / 1e9,
                    item.stacks, item.start_unknown || item.end_unknown, result.buffs.size(),
                    item.start_unknown, item.end_unknown, item.active_at_end});
            }
            result.buffs.push_back(std::move(summary));
        }
    }

    if (result.local_observation && !result.manual_export) {
        const auto local = Text(manifest, "local_player_id");
        if (players.contains({true, local})) result.local_player_id = local;
    }
    for (auto& [id, row] : players) {
        if (row.attributed) {
            auto& summary = settlements[row.id];
            if (!summary.observed) summary.observed = row.damage;
            const auto official = records.find({row.id, {}, {}});
            if (official != records.end()) {
                row.official_damage = official->second.damage;
                row.official_boss_damage = official->second.boss_damage;
            }
        }
        result.players.push_back(std::move(row));
    }
    for (auto& [id, row] : details) result.details.push_back(std::move(row));
    for (auto& [id, row] : records) {
        if (!std::get<1>(id).empty()) settlements.at(std::get<0>(id)).units.push_back(result.official.size());
        result.official.push_back(std::move(row));
    }
    if (!result.official.empty()) {
        for (auto& [id, summary] : settlements) {
            summary.player = player_name(id);
            summary.owner_id = id;
            result.settlements.push_back(std::move(summary));
        }
    }
    const auto descending = [](const Total& a, const Total& b) { return a.damage > b.damage; };
    std::stable_sort(result.players.begin(), result.players.end(), descending);
    PrepareDetails(result.details);
    std::stable_sort(result.timeline.begin(), result.timeline.end(), Timeline::Earlier);
    // Only close a cast on its own recorded stop. A hit, another actor using
    // the same skill, or the end of a recording cannot establish its duration.
    {
        std::map<std::pair<std::string_view,std::string_view>,Timeline*> active;
        for (auto& event:result.timeline) {
            if (event.kind=="gap") { active.clear(); continue; }
            if (!event.seconds || event.source_id.empty() || event.execution.empty()) continue;
            const auto key=std::pair<std::string_view,std::string_view>{event.source_id,event.execution};
            if (event.kind=="action") active[key]=&event;
            else if (event.kind=="action_stop") {
                const auto it=active.find(key);
                if (it==active.end()) continue;
                auto& startEvent=*it->second;
                if (event.skill_id.empty() || event.skill_id==startEvent.skill_id)
                    startEvent.cast_end=event.seconds;
                active.erase(it);
            }
        }
    }
    std::stable_sort(result.notices.begin(), result.notices.end(), Timeline::Earlier);
    std::stable_sort(result.buff_ranges.begin(), result.buff_ranges.end(), [](const auto& a, const auto& b) {
        return a.from < b.from;
    });
    result.buffs = BuffCoverage(result, 0, result.duration);
    // Local observations have no roster. Preserve encounter order without
    // implying a party slot or pairing a companion with an arbitrary hero.
    if (result.local_observation && result.formations.empty()) {
        std::map<std::string, std::size_t> current;
        std::set<std::string> seen;
        std::map<std::string, Build> identities;
        using Identity = std::tuple<std::string, bool, std::string>;
        std::set<Identity> identified, unresolved;
        // Link old snapshots without IDs only to a unique actor of the
        // same player and unit kind. Display names alone are not identities.
        std::map<Identity, std::string> byName;
        for (const auto& [id, actor] : actors.items()) {
            const auto kind = Text(actor, "kind");
            if (kind != "hero" && kind != "pet") continue;
            const auto canonical = CanonicalUnit(actors, id);
            const Identity key{Owner(actors, id), kind == "pet", Actor(actors, canonical, id)};
            const auto [it, inserted] = byName.emplace(key, canonical);
            if (!inserted && it->second != canonical) it->second.clear();
        }
        for (auto& build : result.builds) if (build.observed_units) {
            for (auto& unit : build.units) {
                const Identity key{build.player_id, unit.companion, unit.name};
                if (unit.id.empty() && !unit.name.empty()) {
                    if (const auto it = byName.find(key); it != byName.end()) unit.id = it->second;
                }
                if (unit.id.empty()) unresolved.insert(key);
                else identified.emplace(build.player_id, unit.companion, unit.id);
            }
        }
        const auto addUnit = [&](const std::string& player, const std::string& id,
                                 const std::string& name, const std::string& kind) {
            if (player.empty() || player == "0" || id.empty() || id == "0") return;
            // Older recordings have no snapshots. Show only confirmed identities,
            // without attributing a level, stats or a snapshot time to them.
            if ((kind == "hero" || kind == "pet") &&
                !unresolved.contains({player, kind == "pet", name}) &&
                identified.emplace(player, kind == "pet", id).second) {
                auto& unit = identities[player].units.emplace_back();
                unit.id = id;
                unit.name = name;
                unit.companion = kind == "pet";
            }
            if (!seen.insert(id).second) return;
            auto& index = current[player];
            if (!index || !result.formations[index - 1].units.back().id.empty()) {
                result.formations.push_back({player, player_name(player), {}, true});
                index = result.formations.size();
            }
            auto& slots = result.formations[index - 1].units;
            auto& slot = *std::find_if(slots.begin(), slots.end(), [](const auto& u) { return u.id.empty(); });
            slot.id = id;
            slot.name = name.empty() ? id : name;
        };
        for (const auto& event : result.timeline) {
            if (event.kind == "hit" || event.kind == "action" || event.kind == "action_stop" ||
                event.kind == "release" || event.kind == "swap")
                addUnit(event.player, event.source_id, event.source, event.actor_kind);
        }
        for (const auto& buff : result.buffs) {
            statusActors.insert(buff.source_id);
            statusActors.insert(buff.target_id);
        }
        for (const auto& id:statusActors) {
            if (seen.contains(id)) continue;
            const auto kind=Text(Field(actors,id),"kind");
            if (kind=="hero" || kind=="pet") addUnit(Owner(actors,id),id,Actor(actors,id),kind);
        }
        // An observed unit can have a snapshot but no casts or hits. Old
        // archives with no actor ID need a local lane key, never a guessed ID.
        std::map<std::pair<Identity, std::string>, std::string> snapshotLanes;
        for (const auto& build : result.builds) if (build.observed_units) {
            for (const auto& unit : build.units) {
                auto id = unit.id;
                if (id.empty()) {
                    const Identity key{build.player_id, unit.companion, unit.name};
                    if (byName.contains(key) || (unit.config_id.empty() && unit.name.empty())) continue;
                    auto& lane = snapshotLanes[{key, unit.config_id}];
                    if (lane.empty()) lane = "snapshot:" + std::to_string(snapshotLanes.size());
                    id = lane;
                }
                addUnit(build.player_id, id, unit.name, {});
            }
        }
        for (auto& [player, build] : identities) {
            build.player_id = player;
            build.player = player_name(player);
            build.observed_units = true;
            result.builds.push_back(std::move(build));
        }
        if (!identities.empty()) std::stable_sort(result.builds.begin(), result.builds.end(), buildOrder);
    }
    AttachBuildCombat(result, actors);
    // Observed rosters are cumulative. A pet joining does not imply a new
    // sample of its owner's combat stats. Keep the original snapshot time.
    using UnitKey=std::tuple<std::string_view,bool,std::string_view,std::string_view,std::string_view>;
    std::map<UnitKey, std::size_t> latestUnit;
    for (std::size_t i=0;i<result.builds.size();++i) {
        auto& build=result.builds[i];
        for (std::size_t j=0;j<build.units.size();++j) {
            auto& unit=build.units[j];
            if (build.observed_units && unit.PortraitId().empty() && !unit.id.empty()) {
                const auto& actor=Field(actors,unit.id);
                if (Text(actor,"kind")== (unit.companion ? "pet" : "hero") &&
                    Owner(actors,unit.id)==build.player_id) unit.portrait_fallback=Text(actor,"config_id");
            }
            const UnitKey key{build.player_id,unit.companion,unit.id,unit.config_id,unit.name};
            const auto [it, first] = latestUnit.try_emplace(key, result.roster_cards.size());
            if (first) result.roster_cards.emplace_back(i,j);
            auto& card = result.roster_cards[it->second];
            if (build.observed_units) {
                const auto& prior = result.builds[card.first].units[card.second];
                if (!first && prior.level==unit.level && prior.observed_attributes==unit.observed_attributes &&
                    prior.aptitudes==unit.aptitudes && prior.talents==unit.talents && prior.grade==unit.grade &&
                    prior.special==unit.special && prior.colors==unit.colors && prior.rank==unit.rank) {
                    unit.observed_at=prior.observed_at;
                    continue;
                }
                unit.observed_at=build.seconds;
            }
            card = {i,j};
            if (!build.same_as_previous) result.unit_cards.emplace_back(i,j);
        }
    }
    result.unique_units=latestUnit.size();
    // Arrange the roster and observed tracks from the same evidence. Equipped
    // slots take precedence. Never zip together two lists sorted by hit time.
    using ActorKey=std::pair<std::string,std::string>;
    std::map<ActorKey,std::size_t> heroes;
    std::map<ActorKey,std::size_t> order;
    for (auto [bi,ui]:result.roster_cards) {
        const auto& build=result.builds[bi];
        const auto& u=build.units[ui];
        if (!u.companion && !u.id.empty() && u.id!="0")
            heroes.try_emplace(ActorKey{build.player_id,u.id},heroes.size());
    }
    for (auto [bi,ui]:result.roster_cards) {
        auto& b=result.builds[bi];
        auto& u=b.units[ui];
        if (!u.companion) continue;
        if (b.observed_units) {
            const auto& pet=Field(actors,u.id);
            const auto hero=Text(pet,"paired_hero_id");
            if (!hero.empty() && Owner(actors,u.id)==b.player_id && Owner(actors,hero)==b.player_id &&
                Text(pet,"kind")=="pet" && Text(Field(actors,hero),"kind")=="hero" &&
                heroes.contains({b.player_id,hero})) u.pairedHero=hero;
        } else {
            for (const auto& h:b.units) if (!h.companion && h.slot==u.slot && !h.id.empty() && h.id!="0")
                u.pairedHero=h.id;
        }
    }
    const auto rosterOrder = [&](const auto& card) {
        const auto& b=result.builds[card.first];
        const auto& u=b.units[card.second];
        const auto hero=heroes.find({b.player_id,u.companion?u.pairedHero:u.id});
        const auto slot=b.observed_units ? (hero==heroes.end()?heroes.size():hero->second) : u.slot;
        return std::tuple{std::string_view(b.player_id),slot,u.companion};
    };
    std::stable_sort(result.roster_cards.begin(),result.roster_cards.end(),
        [&](const auto& a,const auto& b){return rosterOrder(a)<rosterOrder(b);});
    for (auto [bi,ui]:result.roster_cards) {
        const auto& b=result.builds[bi];
        order.try_emplace(ActorKey{b.player_id,b.units[ui].id},order.size());
    }
    for (auto& f:result.formations) if (f.observed) {
        const auto rank=[&](const auto& u) {
            if (u.id.empty()) return order.size()+1;
            const auto it=order.find({f.player_id,u.id});
            return it==order.end()?order.size():it->second;
        };
        std::stable_sort(f.units.begin(),f.units.end(),[&](const auto& a,const auto& b){return rank(a)<rank(b);});
    }
    std::map<std::string, UnitTrack*> tracks;
    for (auto& formation : result.formations) {
        for (auto& unit : formation.units) {
            if (unit.id.empty()) continue;
            const auto [it, inserted] = tracks.emplace(unit.id, &unit);
            if (!inserted) it->second = &result.unassigned;
        }
    }
    const auto track = [&](const std::string& id) -> UnitTrack& {
        const auto found = tracks.find(id);
        return found == tracks.end() ? result.unassigned : *found->second;
    };
    for (std::size_t i = 0; i < result.timeline.size(); ++i) {
        reader.Check();
        const auto& event = result.timeline[i];
        const auto& id = event.kind == "buff" || event.kind == "buff_baseline" ? event.target_id : event.source_id;
        track(event.kind == "gap" || event.kind == "clear" ? std::string{} : id).events.push_back(i);
    }
    for (std::size_t i = 0; i < result.buff_ranges.size(); ++i) {
        reader.Check();
        track(result.buff_ranges[i].target_id).buff_ranges.push_back(i);
    }
    return result;
}
} // namespace

ComparisonData Compare(const Encounter& current, const Encounter& other, TimeAnchor anchor,
                       std::optional<std::pair<double, double>> range) {
    ComparisonData data;
    std::map<std::string_view, std::size_t> participants;
    const auto collect = [&](const Encounter& e, bool primary) {
        using Key = std::pair<bool, std::string_view>;
        std::map<Key, std::uint64_t> totals;
        const auto offset = range ? AnchorOffset(e.timeline, anchor, e.duration) : 0.;
        const double from = range ? (std::max)(range->first + offset, 0.) : 0.;
        const double end = range ? (std::min)(range->second + offset, e.duration) : e.duration;
        const bool whole = !range || (from <= 0 && end >= e.duration);
        if (!whole && (!e.seconds || from >= end)) return;
        (primary ? data.current_seconds : data.other_seconds) =
            whole ? e.seconds.value_or(0.) : end - from;
        if (!whole) {
            for (const auto& row : e.timeline) {
                if (row.kind != "hit" || !row.amount || !row.seconds || *row.seconds < from || *row.seconds > end) continue;
                const bool known = !row.player.empty();
                totals[{known, known ? row.player : row.unowned_source}] += *row.amount;
            }
        }
        for (const auto& p : e.players) {
            const auto amount = whole ? p.damage : totals[{p.attributed, p.id}];
            // An archive-local entity ID is never a cross-fight player identity.
            if (!primary && p.attributed) {
                if (const auto it = participants.find(p.id); it != participants.end()) {
                    data.rows[it->second].other = amount;
                    continue;
                }
            }
            if (primary && p.attributed) participants.emplace(p.id, data.rows.size());
            auto& row = data.rows.emplace_back();
            row.name = p.name;
            if (p.attributed) row.player_id=p.id;
            (primary ? row.current : row.other) = amount;
        }
    };
    collect(current, true);
    collect(other, false);
    return data;
}

void PrepareDetails(std::vector<Detail>& details) {
    std::stable_sort(details.begin(), details.end(), [](const auto& a, const auto& b) {
        return a.damage > b.damage;
    });
}

void EventScope::Select(const Encounter& encounter, double begin, double end, std::string selected) {
    from = begin;
    to = end;
    target = std::move(selected);
    duration = encounter.duration;
    executions.clear();
    if (target.empty()) return;
    for (const auto& row : encounter.timeline) {
        if (row.kind == "hit" && row.target_id == target && !row.execution.empty() && Includes(row))
            executions.emplace(row.source_id, row.execution);
    }
}

bool EventScope::Includes(const Timeline& row) const {
    if (row.seconds ? *row.seconds < from : from > 0) return false;
    if (row.seconds && to > 0 && *row.seconds > to &&
        (to < duration || !LogOnly(row.kind))) return false;
    if (target.empty() || row.target_id == target || row.kind == "gap") return true;
    // An area hit may share a cast with other targets. Include the cast
    // itself, never the other targets' damage.
    return (row.kind == "action" || row.kind == "action_stop" || row.kind == "release" ||
            row.kind == "action_echo" || row.kind == "stop_echo") &&
           !row.execution.empty() && executions.contains({row.source_id, row.execution});
}

std::vector<Action> SummarizeActions(const Encounter& e, const EventScope& scope) {
    std::map<std::pair<std::string, std::string>, ActionGroup> groups;
    for (const auto& row : e.timeline) {
        if ((row.kind != "action" && row.kind != "hit") || row.preparation || !scope.Includes(row)) continue;
        if (row.kind == "hit" && !row.amount.value_or(0)) continue;
        auto& group = groups[{row.source_id, row.DisplaySkill()}];
        auto& action = group.summary;
        if (!action.hits && !action.executions) {
            action.source_id = row.source_id;
            action.source = row.source;
            action.skill_id = row.DisplaySkill();
            action.skill = row.label;
            action.player = row.player;
            action.player_name = row.player_name;
            if (auto it = e.participant_names.find(action.player); it != e.participant_names.end())
                action.player_name = it->second;
        }
        group.Record(row);
    }
    std::vector<Action> result;
    result.reserve(groups.size());
    for (auto& [key, group] : groups) result.push_back(group.Finish());
    std::stable_sort(result.begin(), result.end(), [](const Action& a, const Action& b) { return a.damage > b.damage; });
    return result;
}

std::vector<Buff> BuffCoverage(const Encounter& e, double from, double to, std::string_view target) {
    if (to <= from) return {};
    auto rows = e.buffs;
    std::vector<double> cursor(rows.size(), from);
    std::vector<bool> final_counted(rows.size());
    for (auto& row : rows) {
        row.seconds = row.percent = 0;
        row.stacks = row.dealt = row.taken = 0;
        row.open_boundary = row.start_unknown = row.end_unknown = false;
    }
    for (const auto& range : e.buff_ranges) {
        if (range.from > to) break;
        if (range.to <= from || (range.from == to && range.to > to) ||
            (!target.empty() && range.target_id != target)) continue;
        auto& row = rows.at(range.group);
        row.stacks = (std::max)(row.stacks, range.stacks);
        row.open_boundary |= range.open_boundary;
        row.start_unknown |= range.start_unknown;
        row.end_unknown |= range.end_unknown;
        auto& next = cursor[range.group];
        const double begin = (std::max)(next, range.from), end = (std::min)(range.to, to);
        // Only the recording cutoff includes its final hit. Explicit removals,
        // gaps and filter boundaries remain exclusive, even at the same time.
        const bool include_end = range.active_at_end && range.to == end && !final_counted[range.group];
        if (begin > end || (begin == end && !include_end)) continue;
        if (include_end) final_counted[range.group] = true;
        next = end;
        row.seconds += end - begin;
        row.percent = 100 * (row.seconds / (to - from));
        const auto first = std::lower_bound(e.timeline.begin(), e.timeline.end(), begin,
            [](const Timeline& event, double time) { return event.seconds && *event.seconds < time; });
        for (auto it = first; it != e.timeline.end() && it->seconds &&
             (*it->seconds < end || (include_end && *it->seconds == end)); ++it) {
            if (it->kind != "hit" || !it->amount || (!target.empty() && it->target_id != target)) continue;
            if (it->source_id == range.target_id) row.dealt += *it->amount;
            if (it->target_id == range.target_id) row.taken += *it->amount;
        }
    }
    if (!target.empty() || from > 0 || to < e.duration)
        std::erase_if(rows, [](const Buff& row) { return !row.seconds && !row.dealt && !row.taken; });
    return rows;
}

double AnchorOffset(std::span<const Timeline> events, TimeAnchor anchor, double duration) noexcept {
    if (anchor==TimeAnchor::End) return duration;
    if (anchor == TimeAnchor::FirstBreak) {
        for (const auto& event : events)
            if (event.kind == "break" && event.seconds) return *event.seconds;
    } else if (anchor == TimeAnchor::Clear) {
        for (auto event = events.rbegin(); event != events.rend(); ++event)
            if (event->kind == "clear" && event->seconds) return *event->seconds;
    }
    return 0;
}

std::string NewRecordingId() {
    std::random_device random;
    char id[33]{};
    for (int i = 0; i < 4; ++i) std::snprintf(id + i * 8, 9, "%08x", random());
    return id;
}
bool IsRecordingId(std::string_view id) {
    return id.size() == 32 && id.find_first_not_of("0123456789abcdef") == std::string_view::npos;
}
static bool OwnRecording(const std::filesystem::path& path, const Json& meta, std::string_view recorder) {
    if (path.extension() != L".azurfight" || Text(meta, "damage_policy") != "local_observation" ||
        meta.contains("manual_export") || meta.contains("partial") || Text(meta, "recorder") != recorder)
        return false;
    const auto start = Number(meta, "start_ns"), finish = Number(meta, "end_ns");
    const auto id = Text(meta, "id");
    if (!start || !finish || *finish < *start || !IsRecordingId(id) ||
        path.stem() != std::filesystem::path(std::to_string(*start) + "-" + id)) return false;
    std::error_code ec;
    return std::filesystem::is_regular_file(std::filesystem::symlink_status(path, ec)) && !ec;
}
HistoryLabel DescribeHistory(const std::filesystem::path& path, std::string_view recorder) {
    HistoryLabel result;
    try {
        const auto meta = ReadArchive({}, path, true).manifest;
        const auto start = Number(meta, "start_ns").value_or(0);
        const auto stamp = start ? start : Number(meta, "recorded_ns").value_or(0);
        const auto seconds = static_cast<std::time_t>(stamp / 1000000000);
        std::tm date{};
        char buffer[32]{};
        if (seconds && !localtime_s(&date, &seconds) &&
            std::strftime(buffer, sizeof(buffer), "%Y-%m-%d %H:%M:%S", &date)) result.date = buffer;
        result.map = Text(meta, "map_id");
        const auto& summary = Field(meta, "summary");
        result.partial = Field(meta, "partial") == true || Field(summary, "incomplete") == true;
        result.local_observation = Text(meta, "damage_policy") == "local_observation";
        if (result.local_observation) result.damage=Number(summary, "total_damage");
        result.can_remove = IsRecordingId(recorder) && OwnRecording(path, meta, recorder);
        result.interrupted = Interrupted(meta, result.local_observation);
        const auto append = [&](const std::string& name) {
            if (name.empty()) return;
            if (!result.players.empty()) result.players += ", ";
            result.players += name;
        };
        for (const auto& actor : Field(summary, "actors")) append(Text(actor, "name"));
        if (result.players.empty())
            for (const auto& actor : Field(meta, "actors"))
                if (!Text(actor, "player").empty()) append(Text(actor, "name"));
    } catch (Error) {} catch (const Json::exception&) {}
    return result;
}

bool CanRemoveRecording(const std::filesystem::path& folder, const std::filesystem::path& path,
                        std::string_view recorder) {
    if (!IsRecordingId(recorder) || folder.empty() || path != folder / path.filename()) return false;
    return DescribeHistory(path, recorder).can_remove;
}

HistoryResult ListHistory(const std::filesystem::path& root, Cancelled cancelled, const void* user) {
    namespace fs = std::filesystem;
    if (root.empty()) return {Error::File};
    try {
        const Reader reader{cancelled, user};
        reader.Check();
        std::error_code error;
        fs::directory_iterator file(root, error), end;
        if (error == std::errc::no_such_file_or_directory) return {};
        using TimedPath = std::pair<fs::file_time_type, fs::path>;
        std::vector<TimedPath> rows;
        const auto stem_less = [](const std::wstring& a, const std::wstring& b) {
            return _wcsicmp(a.c_str(), b.c_str()) < 0;
        };
        std::map<std::wstring, std::size_t, decltype(stem_less)> archived(stem_less);
        for (; !error && file != end; file.increment(error)) {
            reader.Check();
            auto path = file->path();
            const auto extension = path.extension();
            const bool archive = _wcsicmp(extension.c_str(), L".azurfight") == 0;
            if (!archive && _wcsicmp(extension.c_str(), L".partial") != 0) continue;
            if (!file->is_regular_file(error)) {
                if (error && error != std::errc::no_such_file_or_directory) break;
                error.clear();
                continue;
            }
            const auto time = file->last_write_time(error);
            if (error == std::errc::no_such_file_or_directory) { error.clear(); continue; }
            if (error) break;
            if (archive) archived.emplace(path.stem().native(), rows.size());
            rows.emplace_back(time, std::move(path));
        }
        if (error) return {Error::File};
        // A crash while finalizing can leave both files. Prefer a valid archive,
        // but don't hide its recoverable journal behind a truncated ZIP.
        const auto readable = [&](const fs::path& path) {
            try {
                ReadArchive(reader, path, true);
                return true;
            } catch (Error reason) {
                if (reason == Error::Cancelled) throw;
                return false;
            } catch (const Json::exception&) {
                return false;
            }
        };
        for (auto& [_, path] : rows) {
            if (_wcsicmp(path.extension().c_str(), L".partial") != 0) continue;
            const auto found = archived.find(path.stem().native());
            if (found == archived.end()) continue;
            auto& archive = rows[found->second].second;
            if (readable(archive) || !readable(path)) path.clear();
            else archive.clear();
        }
        std::sort(rows.begin(), rows.end(), [](const TimedPath& a, const TimedPath& b) {
            return a.first != b.first ? a.first > b.first : a.second < b.second;
        });
        HistoryResult result;
        for (auto& [_, path] : rows) {
            if (!path.empty()) result.entries.push_back(std::move(path));
        }
        return result;
    } catch (Error error) {
        return {error};
    } catch (const std::bad_alloc&) {
        return {Error::TooLarge};
    }
}

std::string MapLabel(const Json& names, const std::string& id) {
    if (id.empty()) return {};
    auto label=Text(Field(names,"map"),id);
    if (!label.empty()) return label;
    if (id.find_first_not_of("0123456789")!=std::string::npos) return id;
    return Text(Field(names,"messages"),"value.unknown");
}

std::string GameName(const Json& names, std::string_view kind, const std::string& recorded,
                     const std::string& config) {
    const auto& catalog=Field(names,kind);
    const auto exact=Text(catalog,config);
    if (!exact.empty()) return exact;
    // Translate known game strings only. Keep custom names and disambiguating
    // target ordinals intact, and never use a translation as an actor ID.
    auto end=recorded.rfind(" #");
    if (end!=recorded.npos && recorded.find_first_not_of("0123456789",end+2)!=recorded.npos) end=recorded.npos;
    const auto& localized=Field(Field(names,"translations"),kind);
    auto label=Text(localized,recorded.substr(0,end));
    if (label.empty()) return recorded;
    if (end!=recorded.npos) label+=recorded.substr(end);
    return label;
}

Json LoadNames(const std::filesystem::path& assets, std::string_view locale) {
    std::ifstream stream(assets / (locale == "ja-JP" ? "ja-JP.json" : "zh-CN.json"), std::ios::binary);
    if (!stream) return {};
    auto names = Json::parse(stream, nullptr, false);
    if (!names.is_object()) return {};
    std::ifstream uiFile(assets.parent_path() / "locales" / (locale=="ja-JP" ? "ja-JP.json" : "zh-CN.json"));
    if (uiFile) {
        const auto catalog=Json::parse(uiFile,nullptr,false);
        if (Text(catalog,"locale")==locale && Field(catalog,"messages").is_object())
            names["messages"]=Field(catalog,"messages");
    }
    std::ifstream rulesFile(assets / "build-rules.json", std::ios::binary);
    if (rulesFile) {
        auto rules = Json::parse(rulesFile, nullptr, false);
        if (rules.is_object() && Field(rules, "revision") == Field(names, "revision")) {
            for (auto& item : rules["items"])
                item["name"] = Text(Field(item, "name"), locale == "ja-JP" ? "ja-JP" : "zh-CN");
            names["build_rules"] = std::move(rules);
        }
    }
    std::ifstream combatFile(assets / "combat-catalog.json",std::ios::binary);
    if (combatFile) {
        auto combat=Json::parse(combatFile,nullptr,false);
        const auto& localized=Field(combat,locale=="ja-JP" ? "ja-JP" : "zh-CN");
        if (localized.is_object()) {
            for (const auto key : {"map","talent","attribute","outfit"}) names[key]=Field(localized,key);
            if (Field(localized,"hero").is_object()) names["hero"].update(Field(localized,"hero"));
            if (Field(localized,"skill").is_object()) names["skill"].update(Field(localized,"skill"));
            for (const auto key : {"species_portraits","aptitudes","talent_level","skill_aliases","unique_forms","skill_groups","hero_viewports","hero_full","kibo_cards","report_sprites","skill_sprites","buff_sprites"})
                names[key]=std::move(combat[key]);
        }
    }
    auto& kinds = names["local_actor_kind"] = Json::object();
    auto& portraits = names["portrait_candidates"] = {{"hero", Json::object()}, {"pet", Json::object()}};
    const auto index_kinds = [&](const Json& catalog) {
        for (const auto kind : {"hero", "pet"}) {
            for (const auto& [config,item] : Field(catalog, kind).items()) {
                const auto name = Text(item);
                if (name.empty()) continue;
                auto& ids=portraits[kind][name];
                if (std::find(ids.begin(),ids.end(),config)==ids.end()) ids.push_back(config);
                if (kinds.contains(name) && kinds.at(name) != kind) kinds[name] = nullptr;
                else kinds[name] = kind;
            }
        }
    };
    index_kinds(names);
    // Early local archives saved display names without type or configuration
    // IDs. Reading one in another UI language must not change damage ownership.
    std::ifstream alternate(assets / (locale == "ja-JP" ? "zh-CN.json" : "ja-JP.json"), std::ios::binary);
    if (alternate) {
        const auto other = Json::parse(alternate, nullptr, false);
        if (other.is_object() && names.contains("revision") && Field(other, "revision") == Field(names, "revision")) {
            index_kinds(other);
            for (const auto kind : {"hero","pet","enemy","buffs"}) {
                auto& translations=names["translations"][kind];
                for (const auto& [id,label] : Field(other,kind).items()) {
                    const auto original=Text(label), translated=Text(Field(names,kind),id);
                    if (original.empty() || translated.empty()) continue;
                    if (!translations.contains(original)) translations[original]=translated;
                    else if (translations.at(original)!=translated) translations[original]=nullptr;
                }
            }
            for (const auto& [name, skills] : Field(other, "shared_name_skills").items())
                if (!Field(names, "shared_name_skills").contains(name)) names["shared_name_skills"][name] = skills;
        }
    }
    // Clothing-only IDs are valid exact matches but not extra candidates
    // when an old archive has only the base character's name.
    if (Field(names,"outfit").is_object()) names["hero"].update(names.at("outfit"));
    return names;
}

Result ReadEncounter(const std::filesystem::path& path, Cancelled cancelled, const void* user, const Json* names) {
    try {
        const Reader reader{cancelled, user};
        const auto archive = ReadArchive(reader, path);
        const Json empty;
        return {Error::None, Analyze(reader, archive.manifest, archive.events, archive.builds, names ? *names : empty)};
    } catch (Error error) {
        return {error};
    } catch (const std::bad_alloc&) {
        return {Error::TooLarge};
    } catch (const Json::exception&) {
        return {Error::Invalid};
    }
}

static Error WriteArchive(Archive archive, const std::filesystem::path& output, const Reader& reader) {
    try {
        archive.manifest.erase("pid");
        const auto manifest = archive.manifest.dump();
        auto temporary = output;
        temporary += L"." + std::to_wstring(std::random_device{}()) + L".tmp";
        const auto handle = CreateFileW(temporary.c_str(), GENERIC_WRITE | GENERIC_READ, 0, nullptr,
                                       CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle == INVALID_HANDLE_VALUE) return Error::File;
        const struct RemoveTemp {
            const std::filesystem::path& path;
            ~RemoveTemp() { DeleteFileW(path.c_str()); }
        } remove{temporary};
        const int fd = _open_osfhandle(reinterpret_cast<intptr_t>(handle), _O_BINARY | _O_RDWR);
        if (fd < 0) { CloseHandle(handle); return Error::File; }
        std::unique_ptr<std::FILE, decltype(&std::fclose)> file(_fdopen(fd, "w+b"), std::fclose);
        if (!file) { _close(fd); return Error::File; }
        {
            struct ZipWriter {
                mz_zip_archive value{};
                ~ZipWriter() { if (value.m_pState) mz_zip_writer_end(&value); }
            } writer;
            if (!mz_zip_writer_init_cfile(&writer.value, file.get(), 0)) return Error::File;
            const auto add = [&](const char* name, const std::string& bytes) {
                reader.Check();
                return mz_zip_writer_add_mem(&writer.value, name, bytes.data(), bytes.size(), MZ_DEFAULT_LEVEL) != 0;
            };
            if (!add("manifest.json", manifest) || !add("events.jsonl", archive.events) ||
                !add("builds.jsonl", archive.builds) || !mz_zip_writer_finalize_archive(&writer.value)) return Error::File;
        }
        if (std::fflush(file.get()) != 0 || _commit(fd) != 0) return Error::File;
        // The file must close before an atomic same-directory rename on Windows.
        if (std::fclose(file.release()) != 0) return Error::File;
        reader.Check();
        if (!MoveFileExW(temporary.c_str(), output.c_str(), MOVEFILE_WRITE_THROUGH)) {
            const auto error = GetLastError();
            return error == ERROR_ALREADY_EXISTS || error == ERROR_FILE_EXISTS ? Error::Exists : Error::File;
        }
        return Error::None;
    } catch (Error error) {
        return error;
    } catch (const std::bad_alloc&) {
        return Error::TooLarge;
    } catch (const Json::exception&) {
        return Error::Invalid;
    } catch (...) {
        return Error::File;
    }
}

Error ExportEncounter(const std::filesystem::path& source, const std::filesystem::path& output,
                      Cancelled cancelled, const void* user) {
    try {
        if (_wcsicmp(output.extension().c_str(), L".azurfight") != 0) return Error::Invalid;
        const Reader reader{cancelled, user};
        auto archive = ReadArchive(reader, source);
        if (Text(archive.manifest, "damage_policy") == "local_observation") {
            archive.manifest["manual_export"] = true;
            archive.manifest.erase("recorder");
            archive.manifest.erase("local_player_id");
        }
        return WriteArchive(std::move(archive), output, reader);
    } catch (Error error) { return error; }
    catch (const std::bad_alloc&) { return Error::TooLarge; }
    catch (const Json::exception&) { return Error::Invalid; }
    catch (...) { return Error::File; }
}

std::size_t PruneRecordings(const std::filesystem::path& folder, std::chrono::system_clock::time_point now,
                            std::vector<std::filesystem::path>* removedPaths, std::string_view recorder) {
    namespace fs = std::filesystem;
    using namespace std::chrono;
    const auto cutoff = duration_cast<nanoseconds>((now - hours(24)).time_since_epoch()).count();
    if (folder.empty() || cutoff <= 0) return 0;
    const auto limit = static_cast<std::uint64_t>(cutoff);
    const auto threshold = std::to_wstring(limit);
    std::size_t removed{};
    std::error_code ec;
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        const auto& path = it->path();
        if (path.extension() != L".azurfight") continue;
        const auto stem = path.stem().wstring();
        if (stem.size() != 52 || stem[19] != L'-' || stem.compare(0, 19, threshold) > 0) continue;
        try {
            std::error_code status;
            if (!fs::is_regular_file(it->symlink_status(status))) continue;
            const auto meta = ReadArchive({}, path, true).manifest;
            if (!OwnRecording(path, meta, recorder) || *Number(meta, "end_ns") > limit) continue;
            std::error_code removeError;
            if (fs::remove(path, removeError) && !removeError) {
                ++removed;
                if (removedPaths) removedPaths->push_back(path);
            }
        } catch (Error) {} catch (const Json::exception&) {}
    }
    return removed;
}

static Archive RecordingArchive(const Recording& recording) {
    const auto start = std::to_string(recording.hits.front().time);
    Archive archive;
    auto actors = Json::object();
    std::map<std::tuple<int, std::string, SourceKind, std::uint64_t>, std::string> units;
    std::map<int, std::string> names;
    const auto unit = [&](int player, const std::string& name, SourceKind kind, std::uint64_t targetId = 0) {
        auto& key = units[{player, name, kind, targetId}];
        if (key.empty()) {
            key = std::to_string(units.size());
            actors[key] = {{"name", name}};
            if (kind != SourceKind::Unknown) actors[key]["kind"] = kind == SourceKind::Pet ? "pet" : "hero";
            if (player) actors[key]["player"] = std::to_string(player);
        }
        return key;
    };
    auto observed = recording.observations.begin();
    const auto writeObservation = [&](const Observation& value) {
        const auto& actor = value.actor;
        const auto key = unit(actor.player, actor.name, actor.kind);
        Json row{{"time_ns", std::to_string(value.time)}};
        if (value.type == Observation::Action || value.type == Observation::Stop) {
            row["kind"] = value.type == Observation::Action ? "action" : "action_stop";
            row["source"] = key;
            row["skill"] = std::to_string(value.skill);
            row["observed_execution"] = value.instance;
        } else {
            row["kind"] = value.type == Observation::Baseline ? "buff_baseline" : "buff";
            row["target"] = key;
            const auto& from = value.effect.from;
            if (!from.name.empty()) row["source"] = unit(from.player, from.name, from.kind);
            row["op"] = value.type == Observation::Remove ? 2 : value.type == Observation::Change ? 3 : 1;
            row["buff_id"] = std::to_string(value.effect.id);
            row["instance"] = std::to_string(value.instance);
            row["stacks"] = value.effect.stacks;
            if (!value.effect.name.empty()) row["buff_name"] = value.effect.name;
        }
        archive.events += row.dump() + '\n';
    };
    std::uint64_t total{};
    for (const auto& hit : recording.hits) {
        while (observed != recording.observations.end() && observed->time <= hit.time)
            writeObservation(*observed++);
        const auto damage = static_cast<std::uint64_t>(std::round(hit.amount));
        const auto source = unit(hit.player, hit.actor, hit.kind);
        if (!hit.playerName.empty()) names[hit.player] = hit.playerName;
        Json row{{"kind", damage ? "hit" : "zero_hit"}, {"time_ns", std::to_string(hit.time)}, {"source", source},
                 {"skill", std::to_string(hit.skill)}, {"damage", damage}};
        if (damage && hit.observedExecution) row["observed_execution"] = hit.observedExecution;
        if (hit.targetId || !hit.target.empty()) {
            const auto& label = hit.targetId ? recording.targetLabels.at(hit.targetId) : hit.target;
            row["target"] = unit(0, label, SourceKind::Unknown, hit.targetId);
        }
        archive.events += row.dump() + '\n';
        total += damage;
    }
    for (const auto& item:recording.units) {
        if (item.time>recording.hits.back().time) continue;
        const auto& actor=item.actor;
        unit(actor.player,actor.name,actor.kind);
    }
    for (const auto& [pet,hero]:recording.partners) {
        const auto a=units.find({pet.player,pet.name,pet.kind,0});
        const auto b=units.find({hero.player,hero.name,hero.kind,0});
        if (pet.player==hero.player && a!=units.end() && b!=units.end())
            actors[a->second]["paired_hero_id"]=b->second;
    }
    archive.manifest = {{"version", 1}, {"recorded_ns", start}, {"start_ns", start},
        {"end_ns", std::to_string(recording.hits.back().time)}, {"reason", recording.reason},
        {"actors", std::move(actors)}, {"damage_policy", "local_observation"},
        {"summary", {{"incomplete", true}, {"total_damage", total}}}};
    if (recording.map > 0) archive.manifest["map_id"] = std::to_string(recording.map);
    if (recording.local_player_id > 0)
        archive.manifest["local_player_id"] = std::to_string(recording.local_player_id);
    if (!recording.observations.empty()) archive.manifest["buff_ids_decoded"] = true;
    for (const auto& [player, name] : recording.names) names.insert_or_assign(player, name);
    for (const auto& [player, name] : names)
        archive.manifest["summary"]["actors"].push_back({{"source_id", std::to_string(player)}, {"name", name}});
    // Local observations do not identify party slots or equipment. Keep
    // only the actors seen by this instant, without manufacturing a team.
    std::map<int, std::map<Participant, Json>> seen;
    for (const auto& item : recording.units) {
        if (item.time > recording.hits.back().time) continue;
        const auto& actor = item.actor;
        auto& roster = seen[actor.player];
        auto& description = roster[actor];
        description = {{"kind", actor.kind == SourceKind::Pet ? "pet" : "hero"},
                       {"name", actor.name}, {"config_id", item.config}, {"level", item.level}};
        if (const auto found = units.find({actor.player, actor.name, actor.kind, 0}); found != units.end())
            description["actor_id"] = found->second;
        for (const auto& [key, value] : item.attributes)
            description["attributes"].push_back({{"key", key}, {"value", value}});
        if (actor.kind==SourceKind::Pet && item.pet.identified && actor.player==recording.local_player_id) {
            const auto& pet=item.pet;
            if (pet.rank) description["rank"]=*pet.rank;
            if (pet.grade) description["grade"]=*pet.grade;
            if (pet.special) {
                description["special"]=*pet.special;
                const auto form=static_cast<unsigned>(*pet.special);
                const auto colors=KiboColors::From(form,pet.colors.alternate,pet.colors.material);
                if (colors.alternate) description["color"]=colors.alternate;
                if (colors.material) description["color_mat_id"]=colors.material;
            }
            description["talent_id"]=pet.talents;
            for (const auto& axis:pet.aptitudes)
                description["comprehension"].push_back({{"attr_id",axis.attribute},{"level",axis.level},
                    {"init_level",axis.initial},{"value",axis.value}});
            for (const auto& gene:pet.genes)
                description["gene_infos"].push_back({{"gene_id",gene.id},{"gene_lv",gene.level},{"pos",gene.slot}});
            for (const auto& skill:pet.skills)
                description["inherent_skills"].push_back({{"skill_id",skill.id},{"skill_lv",skill.level},{"pos",skill.slot}});
        }
        auto build = Json::object();
        if (names.contains(actor.player)) build["name"] = names.at(actor.player);
        for (const auto& [_, observedUnit] : roster) build["observed_units"].push_back(observedUnit);
        Json row{{"kind", "build"}, {"time_ns", std::to_string(item.time)},
                 {"players", {{std::to_string(actor.player), std::move(build)}}}};
        archive.builds += row.dump() + '\n';
    }
    return archive;
}

Result AnalyzeRecording(const Recording& recording, const Json* names) {
    if (recording.hits.empty()) return {Error::Invalid};
    try {
        const auto archive = RecordingArchive(recording);
        const Json empty;
        auto encounter = Analyze({}, archive.manifest, archive.events, archive.builds, names ? *names : empty);
        // An active preview has no end reason yet.
        if (recording.reason.empty()) encounter.interrupted = false;
        return {Error::None, std::move(encounter)};
    } catch (Error error) {
        return {error};
    } catch (const std::bad_alloc&) {
        return {Error::TooLarge};
    } catch (const std::exception&) {
        return {Error::Invalid};
    }
}

Error SaveRecording(const Recording& recording, const std::filesystem::path& folder, std::filesystem::path* saved,
                    std::string_view recorder) {
    if (folder.empty() || recording.hits.empty()) return Error::Invalid;
    try {
        std::filesystem::create_directories(folder);
        const auto id = NewRecordingId();
        const auto start = std::to_string(recording.hits.front().time);
        auto archive = RecordingArchive(recording);
        archive.manifest["id"] = id;
        if (IsRecordingId(recorder)) archive.manifest["recorder"] = recorder;
        auto path = folder / (start + "-" + id + ".azurfight");
        const auto status = WriteArchive(std::move(archive), path, {});
        if (saved && status == Error::None) *saved = std::move(path);
        return status;
    } catch (...) { return Error::File; }
}

} // namespace damage_stats
