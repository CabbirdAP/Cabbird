// release_assist.cpp -- the rules of the release assistant.

#include "release_assist.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <map>
#include <unordered_map>
#include <unordered_set>

namespace cabbird::plugins::kibo_release {
namespace {

// The work of the home, by the first four digits of the talent.
const std::map<int, int> kLaborOfTalentPrefix = {
    {1001, 5},  // tilling
    {1002, 6},  // watering
    {2001, 3},  // logging
    {2003, 7},  // mining
    {2004, 9},  // feeding and hunting
    {2005, 4},  // element at the altar
    {3003, 1},  // fire at the forge
    {3004, 2},  // work of leather
    {3005, 4},  // element at the stone oven
    {3006, 2},  // work of weaving
    {3007, 2},  // work of the mill
    {8008, 11}, // smithing
};

// The talents that do a work of their own and are no sign of a work that
// suits the pet.
// The name of the talent is the data of the game, so it is written as
// the numbers of its characters and not as the characters themselves.
const std::map<int, std::string> kFunctionTalents = {
    {5001, "\u4fc3\u8fdb\u5b75\u5316"}};

template <class T>
const T* Find(const std::vector<std::pair<T, T>>& table, T key) {
    for (const auto& row : table)
        if (row.first == key) return &row.second;
    return nullptr;
}

template <class T>
const std::string* FindName(const std::vector<std::pair<T, std::string>>& table, T key) {
    for (const auto& row : table)
        if (row.first == key) return &row.second;
    return nullptr;
}

// The words of gold of the pet: the words that are not of the first place,
// for the first place is the one the pet was born with.
std::vector<std::pair<int, int>> GoldGenes(const Pet& pet, const Tables& tables) {
    std::vector<std::pair<int, int>> gold;
    for (const auto& gene : pet.genes) {
        if (gene.second == 1) continue;
        const auto* rarity = Find(tables.geneRarity, gene.first);
        if (rarity && *rarity >= 5) gold.push_back(gene);
    }
    return gold;
}

// Whether the house of the pet is one whose pets are never given away.
bool ExemptHouse(const std::string& name, const Config& config) {
    if (name.empty()) return false;
    if (!config.exemptBoxes.empty()) {
        for (const auto& box : config.exemptBoxes)
            if (box == name) return true;
        return false;
    }
    if (!config.exemptByKeyword) return false;
    for (const auto& keyword : config.exemptKeywords)
        if (!keyword.empty() && name.find(keyword) != std::string::npos) return true;
    return false;
}

// The mark of the best of the warehouse for every work.
std::map<int, int> LaborThresholds(const std::vector<Pet>& pets, int topN) {
    std::map<int, std::vector<int>> marks;
    for (const auto& pet : pets)
        for (const auto& row : pet.laborInfo) marks[row.first].push_back(row.second);
    std::map<int, int> thresholds;
    for (auto& entry : marks) {
        auto& list = entry.second;
        std::sort(list.begin(), list.end(), std::greater<int>());
        const auto count = std::max(1, topN);
        const auto at = std::min(static_cast<int>(list.size()), count) - 1;
        thresholds[entry.first] = list[static_cast<std::size_t>(at)];
    }
    return thresholds;
}

// The fastest mount of every species.
std::map<int, const Pet*> FastestMounts(const std::vector<Pet>& pets) {
    std::map<int, const Pet*> fastest;
    for (const auto& pet : pets) {
        if (pet.mountSpeed <= 0) continue;
        const auto found = fastest.find(pet.petId);
        if (found == fastest.end() || pet.mountSpeed > found->second->mountSpeed ||
            (pet.mountSpeed == found->second->mountSpeed && pet.grade > found->second->grade))
            fastest[pet.petId] = &pet;
    }
    return fastest;
}

// The forms of the first pets of the game.
//
// The first pets are the seeds of the lines of the evolution, and the whole
// line of a seed is kept.  The lines are the ones of the wiki of the game,
// and the forms of a line are one after the other.
//
// The list is a constant of the program and not a thing that is made the
// first time it is asked for, for the program is made without the guard of
// the threads and a thing that is made then is made twice at once.
constexpr std::array<int, 14> kStarterForms = {
    500020, 500021, 500022,   // the little snow wolf
    500244, 500245, 500246,   // the fire ox
    500258, 500259, 500260,   // the sprout fox
    500261, 500262, 500263,   // the beaver
    500072,                   // the wolf, which has no line of its own
    500356,                   // the wolf that came down, which has none either
};

// The pets a hero or the story gives: the rewards of the bond with a hero in
// the table char_kibo, the wolf a hero brings in the story, which is the pet
// of that hero in the same table, and the same wolf when the wolf god comes
// down, which a step of the main story gives (task 106022, drop 11026).
// There is only one of each, none of them can be caught or hatched, and
// nothing gives it again, so they are never given away.
constexpr std::array<int, 15> kBondGiftForms = {
    500091, 500296, 500309, 500490, 500544, 500747, 500748,
    500750, 500751, 500752, 500753, 500754, 500755, 500072, 500356,
};

bool IsBondGift(const Pet& pet) {
    return std::find(kBondGiftForms.begin(), kBondGiftForms.end(), pet.petId) != kBondGiftForms.end();
}

// Whether the pet is of a line of the first pets of the game.
bool IsStarter(const Pet& pet) {
    for (const auto form : kStarterForms)
        if (form == pet.petId) return true;
    return false;
}

// Which one of a species is the one to keep.
bool Better(const Pet& left, const Pet& right) {
    if (left.petTalentId != right.petTalentId) return left.petTalentId > right.petTalentId;
    if (left.grade != right.grade) return left.grade > right.grade;
    return left.lv > right.lv;
}

}  // namespace

std::string_view TierKey(Tier tier) {
    switch (tier) {
        case Tier::HardProtect: return "release.tier.hard_protect";
        case Tier::ValueProtect: return "release.tier.value_protect";
        case Tier::FodderOptional: return "release.tier.fodder_optional";
        case Tier::SafeRelease: return "release.tier.safe_release";
    }
    return "release.tier.safe_release";
}

std::string_view TierName(Tier tier) {
    switch (tier) {
        case Tier::HardProtect: return "hard_protect";
        case Tier::ValueProtect: return "value_protect";
        case Tier::FodderOptional: return "fodder_optional";
        case Tier::SafeRelease: return "safe_release";
    }
    return "safe_release";
}

int LaborOfTalent(int talentId) {
    const auto found = kLaborOfTalentPrefix.find(talentId / 10000);
    return found == kLaborOfTalentPrefix.end() ? 0 : found->second;
}

std::string GradeLetter(const Tables& tables, int rank) {
    const auto* name = FindName(tables.rankNames, rank);
    if (name && !name->empty()) return *name;
    static constexpr std::array<const char*, 9> kLetters{"F", "E", "D", "C", "B", "A", "S", "SS", "SSS"};
    if (rank >= 1) return kLetters[static_cast<std::size_t>(rank - 1) % kLetters.size()];
    return "?";
}

const int kStarterIds[] = {500258, 500244, 500261, 500020, 500072, 500356};
const std::size_t kStarterCount = sizeof(kStarterIds) / sizeof(kStarterIds[0]);

std::string Config::to_json() const {
    nlohmann::json document;
    document["exemptBoxes"] = exemptBoxes;
    document["exemptByKeyword"] = exemptByKeyword;
    document["exemptKeywords"] = exemptKeywords;
    document["protectStarters"] = protectStarters;
    document["protectEggExclusive"] = protectEggExclusive;
    document["protectMinGrade"] = protectMinGrade;
    document["minGradeRank"] = minGradeRank;
    document["protectSOrAbove"] = protectSOrAbove;
    document["protectGoldGenes"] = protectGoldGenes;
    document["minNonInnateGoldGenes"] = minNonInnateGoldGenes;
    document["protectLaborTop"] = protectLaborTop;
    document["laborTopN"] = laborTopN;
    document["protectLaborScore"] = protectLaborScore;
    document["minLaborScore"] = minLaborScore;
    document["protectMatchedLv3Talent"] = protectMatchedLv3Talent;
    document["protectMountSpeed"] = protectMountSpeed;
    document["minMountSpeed"] = minMountSpeed;
    document["protectFastestPerMount"] = protectFastestPerMount;
    document["keepOnePerSpecies"] = keepOnePerSpecies;
    document["whitelistSpeciesIds"] = whitelistSpeciesIds;
    document["protectedPetIds"] = protectedPetIds;
    document["safetyOnly"] = safetyOnly;
    document["customRules"] = nlohmann::json::array();
    for (const auto& rule : customRules) {
        document["customRules"].push_back({
            {"label", rule.label},
            {"enabled", rule.enabled},
            {"speciesIds", rule.speciesIds},
            {"minAptitudeRank", rule.minAptitudeRank},
            {"talentIds", rule.talentIds},
            {"geneIds", rule.geneIds},
            {"genesAll", rule.genesAll},
            {"minLaborScore", rule.minLaborScore},
        });
    }
    return document.dump();
}

void Config::from_json(const std::string& text) {
    // The document is small and of a known shape, so a document that is not
    // of that shape leaves the rules as they are.
    nlohmann::json document;
    try {
        document = nlohmann::json::parse(text);
    } catch (...) {
        return;
    }
    if (!document.is_object()) return;
    const auto readList = [&document](const char* key, auto& out) {
        const auto found = document.find(key);
        if (found == document.end() || !found->is_array()) return;
        out.clear();
        for (const auto& item : *found) {
            if (item.is_string()) out.push_back(item.get<std::string>());
            else if (item.is_number_integer()) out.push_back(std::to_string(item.get<int>()));
        }
    };
    const auto readNumbers = [&document](const char* key, auto& out) {
        const auto found = document.find(key);
        if (found == document.end() || !found->is_array()) return;
        out.clear();
        for (const auto& item : *found) {
            if (!item.is_number_integer()) continue;
            if (item.is_number_unsigned()) {
                const auto value = item.get<std::uint64_t>();
                if (value > 0 && value <= 0x7fffffffULL) out.push_back(static_cast<int>(value));
            } else {
                const auto value = item.get<std::int64_t>();
                if (value > 0 && value <= 0x7fffffffLL) out.push_back(static_cast<int>(value));
            }
        }
    };
    const auto readNumber = [&document](const char* key, int& out, int minimum, int maximum) {
        const auto found = document.find(key);
        if (found == document.end() || !found->is_number_integer()) return;
        if (found->is_number_unsigned())
            out = static_cast<int>(std::clamp(found->get<std::uint64_t>(),
                static_cast<std::uint64_t>(minimum), static_cast<std::uint64_t>(maximum)));
        else
            out = static_cast<int>(std::clamp(found->get<std::int64_t>(),
                static_cast<std::int64_t>(minimum), static_cast<std::int64_t>(maximum)));
    };
    const auto readBool = [&document](const char* key, bool& out) {
        const auto found = document.find(key);
        if (found == document.end() || !found->is_boolean()) return;
        out = found->get<bool>();
    };
    readList("exemptBoxes", exemptBoxes);
    readBool("exemptByKeyword", exemptByKeyword);
    readList("exemptKeywords", exemptKeywords);
    readBool("protectStarters", protectStarters);
    readBool("protectEggExclusive", protectEggExclusive);
    readBool("protectMinGrade", protectMinGrade);
    readNumber("minGradeRank", minGradeRank, 1, 9);
    // The switch replaces the SS/SSS switch and the two-S switch.  A saved
    // setting keeps the aptitude rule on when either old switch was on, and
    // the new name wins when both names are present.
    bool legacySSDim = protectSOrAbove;
    bool legacyDoubleS = protectSOrAbove;
    readBool("protectSSDim", legacySSDim);
    readBool("protectDoubleS", legacyDoubleS);
    protectSOrAbove = legacySSDim || legacyDoubleS;
    readBool("protectSOrAbove", protectSOrAbove);
    readBool("protectGoldGenes", protectGoldGenes);
    readNumber("minNonInnateGoldGenes", minNonInnateGoldGenes, 1, 50);
    readBool("protectLaborTop", protectLaborTop);
    readNumber("laborTopN", laborTopN, 1, 50);
    // Files written before the mark became adjustable used the old switch
    // name.  Read it first so the new name wins when both are present.
    readBool("protectLaborScore80", protectLaborScore);
    readBool("protectLaborScore", protectLaborScore);
    readNumber("minLaborScore", minLaborScore, 1, 999);
    readBool("protectMatchedLv3Talent", protectMatchedLv3Talent);
    readBool("protectMountSpeed", protectMountSpeed);
    // The old value counted hundredths of a percent rather than the speed
    // shown for the pet, so it cannot be carried over to the new mark.
    readNumber("minMountSpeed", minMountSpeed, 1, 20000);
    readBool("protectFastestPerMount", protectFastestPerMount);
    readBool("keepOnePerSpecies", keepOnePerSpecies);
    readNumbers("whitelistSpeciesIds", whitelistSpeciesIds);
    readNumbers("protectedPetIds", protectedPetIds);
    readBool("safetyOnly", safetyOnly);
    const auto rulesFound = document.find("customRules");
    if (rulesFound != document.end() && rulesFound->is_array()) {
        customRules.clear();
        const auto readRuleNumbers = [](const nlohmann::json& item, const char* key,
                                        std::vector<int>& out) {
            const auto found = item.find(key);
            if (found == item.end() || !found->is_array()) return;
            out.clear();
            for (const auto& value : *found) {
                if (!value.is_number_integer()) continue;
                if (value.is_number_unsigned()) {
                    const auto raw = value.get<std::uint64_t>();
                    if (raw > 0 && raw <= static_cast<std::uint64_t>(0x7fffffff)) out.push_back(static_cast<int>(raw));
                } else {
                    const auto raw = value.get<std::int64_t>();
                    if (raw > 0 && raw <= 0x7fffffff) out.push_back(static_cast<int>(raw));
                }
            }
            std::sort(out.begin(), out.end());
            out.erase(std::unique(out.begin(), out.end()), out.end());
        };
        for (const auto& item : *rulesFound) {
            if (customRules.size() >= 32) break;
            if (!item.is_object()) continue;
            CustomRule rule;
            if (const auto found = item.find("label"); found != item.end() && found->is_string()) {
                rule.label = found->get<std::string>();
                if (rule.label.size() > 60) {
                    std::size_t length = 60;
                    while (length > 0 && (static_cast<unsigned char>(rule.label[length]) & 0xC0) == 0x80) --length;
                    rule.label.resize(length);
                }
            }
            if (const auto found = item.find("enabled"); found != item.end() && found->is_boolean())
                rule.enabled = found->get<bool>();
            if (const auto found = item.find("genesAll"); found != item.end() && found->is_boolean())
                rule.genesAll = found->get<bool>();
            if (const auto found = item.find("minAptitudeRank");
                found != item.end() && found->is_number_integer()) {
                if (found->is_number_unsigned())
                    rule.minAptitudeRank = static_cast<int>(std::min<std::uint64_t>(found->get<std::uint64_t>(), 9));
                else
                    rule.minAptitudeRank = static_cast<int>(std::clamp<std::int64_t>(found->get<std::int64_t>(), 0, 9));
            }
            if (const auto found = item.find("minLaborScore");
                found != item.end() && found->is_number_integer()) {
                if (found->is_number_unsigned())
                    rule.minLaborScore = static_cast<int>(std::min<std::uint64_t>(found->get<std::uint64_t>(), 999));
                else
                    rule.minLaborScore = static_cast<int>(std::clamp<std::int64_t>(found->get<std::int64_t>(), 0, 999));
            }
            readRuleNumbers(item, "speciesIds", rule.speciesIds);
            readRuleNumbers(item, "talentIds", rule.talentIds);
            readRuleNumbers(item, "geneIds", rule.geneIds);
            customRules.push_back(std::move(rule));
        }
    }
}

namespace {

bool CustomRuleMatches(const CustomRule& rule, const Pet& pet) {
    if (rule.speciesIds.empty() && rule.talentIds.empty() && rule.geneIds.empty() &&
        rule.minAptitudeRank <= 0 && rule.minLaborScore <= 0) return false;
    if (!rule.speciesIds.empty() &&
        std::find(rule.speciesIds.begin(), rule.speciesIds.end(), pet.petId) == rule.speciesIds.end())
        return false;
    // minAptitudeRank is the letter grade F to SSS of the whole pet, the
    // same rank that minGradeRank and the grade column of the list use,
    // not one of the six comprehension levels.
    if (rule.minAptitudeRank > 0 && pet.gradeRank < rule.minAptitudeRank) return false;
    if (!rule.talentIds.empty()) {
        bool holds = false;
        for (const auto id : rule.talentIds)
            if (std::find(pet.talentIds.begin(), pet.talentIds.end(), id) != pet.talentIds.end()) {
                holds = true;
                break;
            }
        if (!holds) return false;
    }
    if (!rule.geneIds.empty()) {
        if (rule.genesAll) {
            for (const auto id : rule.geneIds) {
                const auto holds = std::any_of(pet.genes.begin(), pet.genes.end(),
                    [id](const auto& gene) { return gene.first == id; });
                if (!holds) return false;
            }
        } else {
            const auto holds = std::any_of(rule.geneIds.begin(), rule.geneIds.end(), [&pet](int id) {
                return std::any_of(pet.genes.begin(), pet.genes.end(),
                    [id](const auto& gene) { return gene.first == id; });
            });
            if (!holds) return false;
        }
    }
    if (rule.minLaborScore > 0 && !HasLaborScore(pet, rule.minLaborScore)) return false;
    return true;
}

Verdict JudgeOne(const Config& config, const Tables& tables, const Pet& pet,
                 const std::map<int, int>& topLabor, const std::map<int, const Pet*>& fastest,
                 const std::unordered_set<int>& whitelist) {
    Verdict verdict;
    // The lock is not a reason of the worth of a pet.  It is told apart, and
    // the pet is judged as if it were not locked.
    verdict.locked = pet.isLock;
    std::vector<Reason> reasons;
    bool hard = false;
    const auto alreadyKept = [&](Reason reason) {
        reasons.push_back(std::move(reason));
        hard = true;
    };

    // The first level: the pet is already kept by the game state, or a
    // configurable rule recommends keeping it.
    if (ExemptHouse(pet.boxName, config)) alreadyKept({"release.reason.exempt_box", {}});
    if (pet.ranchBlockId > 0) alreadyKept({"release.reason.ranch", {}});
    if (pet.inHomeHub || pet.workBuildId > 0) alreadyKept({"release.reason.home", {}});
    if (pet.showBuildGuid > 0) alreadyKept({"release.reason.show", {}});
    if (pet.heroId != 0) alreadyKept({"release.reason.hero", {}});
    if (pet.mountRoulettePos > 0) alreadyKept({"release.reason.roulette", {}});
    if (pet.special > 0 || pet.isColor || pet.isFlash || pet.isSpecial)
        alreadyKept({"release.reason.special", {}});
    // A pet that was caught in the wild and grew has a rank of its own, and
    // the rank does not prove that the player has put anything into it.
    if (pet.favorLv >= 2) alreadyKept({"release.reason.favor", {std::to_string(pet.favorLv)}});
    for (const auto fed : pet.comprehensionFed)
        if (fed) { alreadyKept({"release.reason.fed", {}}); break; }
    if ((pet.catchLv > 0 && pet.lv - pet.catchLv >= 10) || (pet.catchLv == 0 && pet.lv >= 30)) {
        alreadyKept({"release.reason.raised", {}});
    }
    // The game itself says that the pet cannot be given away, and the game
    // is the one who knows.
    if (pet.canNotRelease) alreadyKept({"release.reason.game_says_no", {}});
    // Something about the pet could not be read.  A pet that may be in use
    // or may be of a rare kind is not given away, for the game is the one
    // that lets a rare kind go and nothing brings it back.
    if (pet.uncertain) alreadyKept({"release.reason.uncertain", {}});
    // The forms that come exclusively from Kibo eggs.  The number of the form
    // is the one that tells, for the name of a pet of the game is written with
    // the mark of its quality before it, and the same form is the same
    // number whatever quality it is of.
    if (config.protectEggExclusive &&
        std::find(config.protectedPetIds.begin(), config.protectedPetIds.end(), pet.petId) !=
        config.protectedPetIds.end())
        reasons.push_back({"release.reason.egg_exclusive", {}});
    if (config.protectStarters && IsStarter(pet))
        reasons.push_back({"release.reason.starter", {}});
    if (whitelist.count(pet.petId)) reasons.push_back({"release.reason.whitelist", {}});
    for (const auto& rule : config.customRules) {
        if (rule.enabled && CustomRuleMatches(rule, pet))
            reasons.push_back({"release.reason.custom", {rule.label}});
    }
    if (IsBondGift(pet)) alreadyKept({"release.reason.gift", {}});
    // The worth of an already kept pet is still told, after the reasons
    // that put it in that tier.

    // The second level: the pet is worth keeping.
    if (config.protectMinGrade && pet.gradeRank >= config.minGradeRank)
        reasons.push_back({"release.reason.grade", {GradeLetter(tables, pet.gradeRank)}});
    int good = 0;
    for (const auto level : pet.comprehensionLevels) {
        if (level >= 7) ++good;
    }
    if (config.protectSOrAbove && good > 0) reasons.push_back({"release.reason.one_s", {}});
    const auto gold = GoldGenes(pet, tables);
    if (config.protectGoldGenes && static_cast<int>(gold.size()) >= config.minNonInnateGoldGenes)
        reasons.push_back({"release.reason.gold", {std::to_string(gold.size())}});
    if (config.protectLaborTop) {
        for (const auto& row : pet.laborInfo) {
            const auto found = topLabor.find(row.first);
            if (found == topLabor.end()) continue;
            if (row.second < found->second) continue;
            const auto* name = FindName(tables.laborNames, row.first);
            reasons.push_back({"release.reason.labor",
                               {name && !name->empty() ? *name : std::to_string(row.first),
                                std::to_string(config.laborTopN), std::to_string(row.second)}});
        }
    }
    if (config.protectLaborScore) {
        for (const auto& row : pet.laborInfo) {
            if (row.second < config.minLaborScore) continue;
            const auto* name = FindName(tables.laborNames, row.first);
            reasons.push_back({"release.reason.labor_score",
                               {name && !name->empty() ? *name : std::to_string(row.first),
                                std::to_string(row.second)}});
        }
    }
    // The talents that suit the work of the pet.  The ones that do not are
    // not a reason to keep the pet, and they are kept for the third level.
    std::vector<Reason> optional;
    for (const auto talentId : pet.talentIds) {
        const auto* level = Find(tables.talentLevel, talentId);
        if (!level || *level < 3) continue;
        const auto* name = FindName(tables.talentNames, talentId);
        const auto label = name && !name->empty() ? *name : std::to_string(talentId);
        const auto function = kFunctionTalents.find(talentId / 10000);
        if (function != kFunctionTalents.end()) {
            optional.push_back({"release.reason.talent_function", {label}});
            continue;
        }
        const auto laborId = LaborOfTalent(talentId);
        if (laborId == 0) continue;
        if (config.protectMatchedLv3Talent)
            reasons.push_back({"release.reason.talent", {label}});
    }
    if (pet.mountSpeed > 0) {
        if (config.protectMountSpeed && pet.mountSpeed >= config.minMountSpeed)
            reasons.push_back({"release.reason.mount_speed", {std::to_string(pet.mountSpeed)}});
        if (config.protectFastestPerMount) {
            const auto found = fastest.find(pet.petId);
            if (found != fastest.end() && found->second->guid == pet.guid)
                reasons.push_back({"release.reason.fastest", {}});
        }
    }
    if (hard) {
        verdict.evaluation = Tier::HardProtect;
        verdict.tier = verdict.locked ? Tier::HardProtect : verdict.evaluation;
        verdict.reasons = std::move(reasons);
        return verdict;
    }

    if (!reasons.empty()) {
        // The third level: any keeping recommendation, however small, keeps
        // the pet out of the fodder tier.  The aptitude rule is one of the
        // keeping rules, so it never lowers a pet to fodder either.
        verdict.evaluation = Tier::ValueProtect;
        verdict.tier = verdict.locked ? Tier::HardProtect : verdict.evaluation;
        verdict.reasons = std::move(reasons);
        return verdict;
    }

    // The fourth level: a pet that no rule recommends keeping is a fodder
    // candidate when it has an aptitude of S or better.  The aptitude is the
    // only reason shown, so the player can see why it is a fodder candidate.
    if (good > 0) {
        reasons.push_back({"release.reason.one_s", {}});
        for (const auto& text : optional) reasons.emplace_back(text);
        verdict.evaluation = Tier::FodderOptional;
        verdict.tier = verdict.locked ? Tier::HardProtect : verdict.evaluation;
        verdict.reasons = std::move(reasons);
        return verdict;
    }

    // The last level: the pet is of no use and may be given away.
    //
    // A pet with a single gold word is of no use, for the words that are
    // worth keeping come in more than one, and one is not worth keeping.
    // The note of it is kept, for the player is to see why the pet is here.
    if (gold.size() == 1) reasons.push_back({"release.reason.one_gold", {}});
    for (const auto& text : optional) reasons.emplace_back(text);
    verdict.evaluation = Tier::SafeRelease;
    verdict.tier = verdict.locked ? Tier::HardProtect : verdict.evaluation;
    verdict.reasons = std::move(reasons);
    return verdict;
}

}  // namespace

std::vector<Verdict> JudgeAll(const Config& config, const Tables& tables,
                              const std::vector<Pet>& pets) {
    const auto topLabor = LaborThresholds(pets, config.laborTopN);
    const auto fastest = FastestMounts(pets);
    std::unordered_set<int> whitelist;
    for (const auto id : config.whitelistSpeciesIds) whitelist.insert(id);
    std::vector<Verdict> verdicts;
    verdicts.reserve(pets.size());
    for (const auto& pet : pets) {
        auto verdict = JudgeOne(config, tables, pet, topLabor, fastest, whitelist);
        // A locked pet is never put in a release tier.  Its lock is checked
        // again before any request reaches the game, and this keeps it out of
        // the lists and bulk choices as well.
        verdict.tier = verdict.locked ? Tier::HardProtect : verdict.evaluation;
        verdicts.push_back(std::move(verdict));
    }

    if (config.keepOnePerSpecies && !config.safetyOnly) {
        std::map<int, std::vector<std::size_t>> bySpecies;
        for (std::size_t index = 0; index < pets.size(); ++index)
            bySpecies[pets[index].petId].push_back(index);
        for (const auto& group : bySpecies) {
            bool kept = false;
            bool locked = false;
            for (const auto index : group.second) {
                if (verdicts[index].evaluation == Tier::HardProtect ||
                    verdicts[index].evaluation == Tier::ValueProtect) kept = true;
                if (verdicts[index].locked) locked = true;
            }
            if (kept) continue;
            // The best one of the species is the one that is kept, so the
            // one that is better than the one that is kept takes its place.
            std::size_t best = group.second.front();
            for (const auto index : group.second)
                if (Better(pets[index], pets[best])) best = index;
            // A locked pet keeps its species already.  Only when the best one
            // is that locked pet is it marked as the last of the species, so
            // no pet that is not locked is kept for it.  Its tier stays
            // HardProtect, and its evaluation tells the player it is worth
            // keeping once the lock is off.
            if (locked && !verdicts[best].locked) continue;
            verdicts[best].evaluation = Tier::ValueProtect;
            verdicts[best].tier = verdicts[best].locked ? Tier::HardProtect : Tier::ValueProtect;
            verdicts[best].reasons.insert(verdicts[best].reasons.begin(), {"release.reason.last_of_species", {}});
        }
    }
    if (config.safetyOnly) {
        // Pure protection mode lists every pet as hard protected.  The
        // evaluation is left as the worth of the pet itself, so the unlock
        // warning counts only the pets that the rules recommend keeping.
        for (auto& verdict : verdicts) {
            verdict.tier = Tier::HardProtect;
            verdict.reasons.insert(verdict.reasons.begin(), {"release.reason.safety_only", {}});
        }
    }
    return verdicts;
}

std::vector<std::uint64_t> LeaveOnePerSpecies(
    const std::vector<Pet>& pets,
    const std::vector<std::pair<std::uint64_t, int>>& warehouse,
    const std::vector<std::uint64_t>& chosen) {
    const std::unordered_set<std::uint64_t> leaving(chosen.begin(), chosen.end());
    std::unordered_map<std::uint64_t, const Pet*> scanned;
    std::unordered_set<std::uint64_t> lockedGuids;
    for (const auto& pet : pets) {
        scanned.emplace(pet.guid, &pet);
        if (pet.isLock) lockedGuids.insert(pet.guid);
    }
    std::unordered_set<int> stays;
    std::unordered_map<std::uint64_t, int> species;
    for (const auto& [guid, id] : warehouse) {
        if (leaving.count(guid)) species.emplace(guid, id);
        else stays.insert(id);
    }
    // The best one of every species that nothing stays of.
    const Pet unknown;
    const auto look = [&](std::uint64_t guid) -> const Pet& {
        const auto found = scanned.find(guid);
        return found == scanned.end() ? unknown : *found->second;
    };
    std::unordered_map<int, std::uint64_t> keep;
    for (const auto guid : chosen) {
        const auto found = species.find(guid);
        if (found == species.end() || stays.count(found->second)) continue;
        const auto [kept, fresh] = keep.emplace(found->second, guid);
        if (!fresh && Better(look(guid), look(kept->second))) kept->second = guid;
    }
    std::vector<std::uint64_t> result;
    for (const auto guid : chosen) {
        // A locked pet never leaves, even if it was asked for by mistake.
        if (lockedGuids.count(guid)) continue;
        const auto found = species.find(guid);
        if (found != species.end()) {
            const auto kept = keep.find(found->second);
            if (kept != keep.end() && kept->second == guid) continue;
        }
        result.push_back(guid);
    }
    return result;
}

}  // namespace cabbird::plugins::kibo_release
