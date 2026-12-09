#include "home_data.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <map>
#include <set>

namespace home_kibo {
namespace {
// Slot layout of the homestead buildings. Labor ids are the game's own
// (1 fire, 2 craft, 3 logging, 4 element, 5 farming, 6 watering, 7 mining,
// 9 tending, 11 forging). Names come from the game template, never from here.
const std::vector<BuildSpec>& BuildSpecs() {
    static const std::vector<BuildSpec> specs = {
        {10000, {{"station", 2, Field::Time}}},
        {20041, {{"station", 1, Field::Time}}},
        {20051, {{"station", 11, Field::Time}}},
        {20071, {{"station", 2, Field::Time}}},
        {20081, {{"station", 2, Field::Time}}},
        {20091, {{"station", 4, Field::Time}}},
        {20101, {{"station", 2, Field::Time}}},
        {20141, {{"station", 2, Field::Time}}},
        {20171,
         {{"plant", 5, Field::SeedRecycle}, {"water", 6, Field::Water}, {"harvest", 5, Field::SeedHarvest}}},
        // Hatch work uses EggTimeReduct and the fixed seconds from 促进孵化.
        {30231, {{"hatch", 9, Field::Hatch}}},
        {20201, {{"station", 1, Field::Time}}},
        {20211, {{"station", 2, Field::Time}}},
        {20221, {{"station", 2, Field::Time}}},
        {20231, {{"station", 2, Field::Time}}},
        {20241, {{"station", 11, Field::Time}}},
        {20251, {{"station", 2, Field::Time}}},
        {20271, {{"station", 1, Field::Time}}},
        {90011, {{"station", 4, Field::Time}}},
        {100011, {{"station", 1, Field::Time}}},
        {110011, {{"station", 4, Field::Time}}},
        {130011, {{"collect", 3, Field::Gather}}},
        {130021, {{"collect", 7, Field::Gather}}},
        {130031, {{"collect", 7, Field::Gather}}},
        {130041, {{"collect", 4, Field::Gather}}},
        {130051, {{"collect", 9, Field::Gather}}},
        {130111, {{"collect", 7, Field::Gather}}},
        {130121, {{"collect", 7, Field::Gather}}},
        {130131, {{"collect", 7, Field::Gather}}},
    };
    return specs;
}

const BuildSpec* FindSpec(int buildId) {
    const auto& specs = BuildSpecs();
    const auto it = std::find_if(specs.begin(), specs.end(),
                                 [buildId](const BuildSpec& spec) { return spec.buildId == buildId; });
    return it == specs.end() ? nullptr : &*it;
}

int GradeOf(const Pet& pet, int labor) {
    for (const auto& entry : pet.labor) {
        if (entry.id == labor) return entry.grade;
    }
    return 0;
}

int FieldValue(const ScoreRow& row, Field field) {
    switch (field) {
        case Field::Time: return row.time;
        case Field::Gather: return row.gather;
        case Field::Water: return row.water;
        case Field::SeedRecycle: return row.seedRecycle;
        case Field::SeedHarvest: return row.seedHarvest;
        case Field::Pasture: return row.pasture;
        case Field::Hatch: return row.eggTime;
    }
    return 0;
}

std::string TalentProduct(std::string_view name) {
    for (const std::string_view suffix : {"\u5929\u6027", "\u5148\u950b", "\u80fd\u624b", "\u76f4\u89c9"}) {
        if (name.size() > suffix.size() && name.substr(name.size() - suffix.size()) == suffix)
            return std::string(name.substr(0, name.size() - suffix.size()));
    }
    return {};
}

bool TalentMatchesBuild(const TalentEffect& effect, const Build* build, int buildId) {
    if (!build) return false;
    const auto product = TalentProduct(effect.name);
    if (product.empty()) return false;
    if (effect.buff == 2001 || effect.buff == 2004) {
        if (product == "\u72e9\u730e") return buildId == 130051;
        if (product == "\u91c7\u4f10" || product == "\u4f10\u6728") return buildId == 130011;
        if (product == "\u91c7\u77ff")
            return buildId == 130021 || buildId == 130031 || buildId == 130111 ||
                   buildId == 130121 || buildId == 130131;
        if (product.find("\u5143\u7d20") != std::string::npos) return buildId == 130041;
        return false;
    }
    if (effect.buff != 2011 && effect.buff != 2013) return false;
    const std::string_view name(build->name);
    if (product == "\u78e8\u5236") return name.find("\u78e8\u574a") != std::string_view::npos;
    if (product == "\u7194\u70bc")
        return name.find("\u7194\u7089") != std::string_view::npos ||
               name.find("\u7194\u70bc\u94fa") != std::string_view::npos;
    if (product == "\u5236\u9769") return name.find("\u5236\u9769") != std::string_view::npos;
    if (product == "\u7eba\u7ec7")
        return name.find("\u7eba\u7ec7") != std::string_view::npos ||
               name.find("\u7eba\u8f66") != std::string_view::npos;
    if (product == "\u63d0\u70bc" || product == "\u5143\u7d20")
        return name.find("\u5143\u7d20\u77f3\u7089") != std::string_view::npos;
    if (product == "\u953b\u9020") return name.find("\u953b\u9020\u94fa") != std::string_view::npos;
    return false;
}

bool TalentApplies(const TalentEffect& effect, Field field, const Build* build, int buildId) {
    // This is a runtime talent name used as game data for identifying the ranch-wide effect.
    if (field == Field::Pasture &&
        (effect.name.find("\u7267\u573a\u4ea7\u51fa\u6548\u7387") != std::string::npos ||
         effect.description.find("\u7267\u573a\u4ea7\u51fa\u6548\u7387") != std::string::npos))
        return true;
    switch (effect.buff) {
        case 1013: return field == Field::SeedRecycle;
        case 1023: return field == Field::Water;
        case 1037: return field == Field::SeedHarvest;
        case 2001:
        case 2004: return field == Field::Gather && TalentMatchesBuild(effect, build, buildId);
        case 2011: return field == Field::Time && TalentMatchesBuild(effect, build, buildId);
        case 4001:
        case 4002: return field == Field::Hatch;
        default: return false;
    }
}

double RefundPercent(const Snapshot& snapshot, const Pet& pet, Field field, const Build* build,
                     int buildId) {
    if (field != Field::Time) return 0.0;
    double percent = 0.0;
    for (int id : pet.talents) {
        const auto talent = snapshot.talents.find(id);
        if (talent != snapshot.talents.end() && talent->second.buff == 2013 &&
            TalentMatchesBuild(talent->second, build, buildId))
            percent = std::max(percent, talent->second.percent);
    }
    return percent;
}

// A live efficiency row is a reduction in cycle time, so the corresponding
// throughput is its reciprocal. Facility talents are applied only when their
// runtime talent name matches that facility.
double EfficiencyOf(const Snapshot& snapshot, const Pet& pet, int grade, Field field,
                    const Build* build = nullptr, int buildId = 0) {
    if (grade <= 0 || snapshot.scores.empty()) return 0.0;
    auto it = snapshot.scores.find(grade);
    if (it == snapshot.scores.end()) {
        it = snapshot.scores.upper_bound(grade);
        if (it == snapshot.scores.begin()) return 0.0;
        --it;
    }
    const double base = static_cast<double>(FieldValue(it->second, field)) / 10000.0;
    if (field == Field::SeedRecycle || field == Field::SeedHarvest || field == Field::Water) {
        double remainingTime = 1.0 - base;
        for (const int id : pet.talents) {
            const auto talent = snapshot.talents.find(id);
            if (talent == snapshot.talents.end() ||
                !TalentApplies(talent->second, field, build, buildId)) continue;
            remainingTime *= 1.0 - talent->second.percent / 100.0;
        }
        return remainingTime <= 0.0 ? 99.0 : 1.0 / remainingTime - 1.0;
    }

    double timeRatio = 1.0 - base;
    double extraOutput = 1.0;
    for (const int id : pet.talents) {
        const auto talent = snapshot.talents.find(id);
        if (talent == snapshot.talents.end() ||
            !TalentApplies(talent->second, field, build, buildId)) continue;
        const double fraction = talent->second.percent / 100.0;
        if (talent->second.buff == 2011 || talent->second.buff == 2001 ||
            talent->second.buff == 4002) {
            timeRatio *= 1.0 - fraction;
        } else if (talent->second.buff == 2004) {
            const bool elementalAltar =
                buildId == 130041 &&
                TalentProduct(talent->second.name).find("\u5143\u7d20") != std::string::npos;
            // The altar produces all nine elemental particles. A named
            // elemental doubling talent affects only that element, so its
            // contribution is one ninth of the station's total output.
            extraOutput *= 1.0 + fraction * (elementalAltar ? 1.0 / 9.0 : 1.0);
        } else if (talent->second.buff == 4001) {
            timeRatio -= talent->second.seconds / 18000.0;
        } else if (field == Field::Pasture &&
                   (talent->second.name.find("\u7267\u573a\u4ea7\u51fa\u6548\u7387") != std::string::npos ||
                    talent->second.description.find("\u7267\u573a\u4ea7\u51fa\u6548\u7387") != std::string::npos)) {
            const double grazingSlots = static_cast<double>(std::max(snapshot.pastureLimit, 1));
            extraOutput *= 1.0 + grazingSlots * talent->second.percent / 100.0;
        }
    }
    if (timeRatio <= 0.0) return 99.0;
    return extraOutput / timeRatio - 1.0;
}

const Pet* FindPet(const Snapshot& snapshot, const std::string& guid) {
    for (const auto& pet : snapshot.pets) {
        if (pet.guid == guid) return &pet;
    }
    return nullptr;
}

std::string FarmProductKey(const Pet& pet) {
    auto products = pet.farmProducts;
    std::sort(products.begin(), products.end());
    products.erase(std::unique(products.begin(), products.end()), products.end());
    std::string key;
    for (const auto& product : products) {
        if (!key.empty()) key.push_back('|');
        key += product;
    }
    return key;
}

std::vector<std::string> FarmProductIds(const Pet& pet) {
    auto products = pet.farmProducts;
    std::sort(products.begin(), products.end());
    products.erase(std::unique(products.begin(), products.end()), products.end());
    return products;
}

// The Kibo currently serving a slot. The four placement channels are kept apart:
// each field slot has its own field, a production building may list its
// occupant, and the pet side answers which building it works in.
const Pet* CurrentPetOf(const Snapshot& snapshot, const Build& build, const SlotSpec& slot) {
    const std::string_view key(slot.key);
    const std::string* direct = nullptr;
    if (key == "plant") direct = &build.plant;
    else if (key == "water") direct = &build.water;
    else if (key == "harvest") direct = &build.harvest;
    else if (key == "collect") direct = &build.collect;
    if (direct && !direct->empty()) {
        if (const auto* found = FindPet(snapshot, *direct);
            found && GradeOf(*found, slot.labor) > 0)
            return found;
    }
    if (key == "plant" || key == "water" || key == "harvest") return nullptr;
    for (const auto& guid : build.pets) {
        if (const auto* found = FindPet(snapshot, guid); found && GradeOf(*found, slot.labor) > 0)
            return found;
    }
    if (!build.guid.empty()) {
        for (const auto& candidate : snapshot.pets) {
            if (candidate.buildGuid == build.guid && GradeOf(candidate, slot.labor) > 0)
                return &candidate;
        }
    }
    return nullptr;
}

// A facility template lists the home sizes it accepts; the server refuses a
// placement of any other size, so such a Kibo is never a candidate. A building
// whose scan carried no size list is left unrestricted rather than emptied.
bool PetSizeAllowed(const Build& build, const Pet& pet) {
    if (build.petSizes.empty()) return true;
    return std::find(build.petSizes.begin(), build.petSizes.end(), pet.sizeType) !=
           build.petSizes.end();
}

std::string ApplicableSpecialty(const Snapshot& snapshot, const Pet& pet, Field field,
                                const Build* build, int buildId) {
    for (const int id : pet.talents) {
        const auto talent = snapshot.talents.find(id);
        if (talent == snapshot.talents.end() ||
            !TalentApplies(talent->second, field, build, buildId)) continue;
        return TalentProduct(talent->second.name);
    }
    return {};
}

// Building guids are 32-bit in the game's request surface; the scan reports them
// as decimal text because the same field can carry a 64-bit value elsewhere.
unsigned GuidValue(const std::string& text) {
    unsigned value{};
    const auto end = text.data() + text.size();
    const auto parsed = std::from_chars(text.data(), end, value);
    return parsed.ec == std::errc{} && parsed.ptr == end ? value : 0;
}

// Maximum-weight one-to-one assignment by the Hungarian method. `weight` is
// [slots][pets]; a negative entry marks a pair that must not be used. The greedy
// pass this replaces handed each station the best Kibo still free, which can
// leave a station with the Kibo another one needed more; solving the whole board
// at once maximises the total efficiency instead.
std::vector<int> BestMatching(const std::vector<std::vector<double>>& weight) {
    const std::size_t rows = weight.size();
    if (rows == 0) return {};
    const std::size_t cols = weight.front().size();
    if (cols == 0) return std::vector<int>(rows, -1);
    const bool transposed = rows > cols;
    const std::size_t n = transposed ? cols : rows;
    const std::size_t m = transposed ? rows : cols;
    const auto at = [&](std::size_t i, std::size_t j) {
        return transposed ? weight[j][i] : weight[i][j];
    };
    const double kInf = 1e18;
    std::vector<double> u(n + 1, 0.0), v(m + 1, 0.0);
    std::vector<int> p(m + 1, 0), way(m + 1, 0);
    for (std::size_t i = 1; i <= n; ++i) {
        p[0] = static_cast<int>(i);
        std::size_t j0 = 0;
        std::vector<double> minv(m + 1, kInf);
        std::vector<char> used(m + 1, 0);
        do {
            used[j0] = 1;
            const auto i0 = static_cast<std::size_t>(p[j0]);
            std::size_t j1 = 0;
            double delta = kInf;
            for (std::size_t j = 1; j <= m; ++j) {
                if (used[j]) continue;
                const double cur = -at(i0 - 1, j - 1) - u[i0] - v[j];
                if (cur < minv[j]) {
                    minv[j] = cur;
                    way[j] = static_cast<int>(j0);
                }
                if (minv[j] < delta) {
                    delta = minv[j];
                    j1 = j;
                }
            }
            for (std::size_t j = 0; j <= m; ++j) {
                if (used[j]) {
                    u[p[j]] += delta;
                    v[j] -= delta;
                } else {
                    minv[j] -= delta;
                }
            }
            j0 = j1;
        } while (p[j0] != 0);
        do {
            const auto j1 = static_cast<std::size_t>(way[j0]);
            p[j0] = p[j1];
            j0 = j1;
        } while (j0 != 0);
    }
    std::vector<int> matched(n, -1);
    for (std::size_t j = 1; j <= m; ++j)
        if (p[j] > 0) matched[static_cast<std::size_t>(p[j]) - 1] = static_cast<int>(j) - 1;
    if (!transposed) return matched;
    std::vector<int> mapped(rows, -1);
    for (std::size_t i = 0; i < n; ++i)
        if (matched[i] >= 0) mapped[static_cast<std::size_t>(matched[i])] = static_cast<int>(i);
    return mapped;
}
}  // namespace

Snapshot Parse(const std::string& text) {
    Snapshot snapshot;
    try {
        const auto document = nlohmann::json::parse(text);
        snapshot.ok = document.value("ok", false);
        if (!snapshot.ok) {
            snapshot.error = document.value("error", std::string("unknown"));
            if (const auto detail = document.find("detail");
                detail != document.end() && detail->is_string())
                snapshot.error = detail->get<std::string>();
            return snapshot;
        }
        if (const auto it = document.find("pets"); it != document.end() && it->is_array()) {
            for (const auto& item : *it) {
                Pet pet;
                pet.guid = item.value("g", std::string{});
                pet.petId = item.value("id", 0);
                pet.name = item.value("n", std::string{});
                pet.lv = item.value("lv", 0);
                pet.status = item.value("st", -1);
                pet.satiety = item.value("sat", 0);
                pet.buildGuid = item.value("b", std::string{});
                pet.sizeType = item.value("sz", 0);
                if (const auto products = item.find("fp");
                    products != item.end() && products->is_string()) {
                    const auto productList = products->get<std::string>();
                    std::size_t begin = 0;
                    while (begin < productList.size()) {
                        const auto end = productList.find('|', begin);
                        const auto length = end == std::string::npos
                            ? std::string::npos : end - begin;
                        if (length > 0) pet.farmProducts.push_back(productList.substr(begin, length));
                        if (end == std::string::npos) break;
                        begin = end + 1;
                    }
                }
                if (const auto labor = item.find("l"); labor != item.end() && labor->is_array()) {
                    for (const auto& entry : *labor) {
                        pet.labor.push_back({entry.value("i", 0), entry.value("g", 0)});
                    }
                }
                if (const auto talents = item.find("t"); talents != item.end() && talents->is_array()) {
                    for (const auto& entry : *talents) {
                        if (entry.is_number_integer()) pet.talents.push_back(entry.get<int>());
                    }
                }
                if (pet.petId > 0) snapshot.pets.push_back(std::move(pet));
            }
        }
        if (const auto it = document.find("builds"); it != document.end() && it->is_array()) {
            for (const auto& item : *it) {
                Build build;
                build.guid = item.value("g", std::string{});
                build.buildId = item.value("b", 0);
                build.name = item.value("n", std::string{});
                build.vacant = item.value("vacant", false);
                build.plant = item.value("ap", std::string{});
                build.water = item.value("aw", std::string{});
                build.harvest = item.value("ah", std::string{});
                if (const auto known = item.find("ak"); known != item.end() && known->is_array() &&
                    known->size() == 3) {
                    build.plantKnown = known->at(0).is_boolean() && known->at(0).get<bool>();
                    build.waterKnown = known->at(1).is_boolean() && known->at(1).get<bool>();
                    build.harvestKnown = known->at(2).is_boolean() && known->at(2).get<bool>();
                }
                for (auto* slot : {&build.plant, &build.water, &build.harvest})
                    if (*slot == "0") slot->clear();
                build.collect = item.value("collect", std::string{});
                build.buildType = item.value("bt", 0);
                build.ranchHarvest = item.value("rh", std::string{});
                // The probed template columns come back as text, so the type is
                // read by hand: value() with an int default throws on a string.
                if (const auto type = item.find("pt"); type != item.end()) {
                    if (type->is_number()) {
                        build.productType = type->get<int>();
                    } else if (type->is_string()) {
                        try {
                            build.productType = std::stoi(type->get<std::string>());
                        } catch (...) {
                        }
                    }
                }
                // The template reports the accepted home sizes as "1|2".
                if (const auto sizes = item.find("ps");
                    sizes != item.end() && sizes->is_string()) {
                    const std::string sizeList = sizes->get<std::string>();
                    std::size_t start = 0;
                    while (start < sizeList.size()) {
                        const auto end = sizeList.find('|', start);
                        const auto piece =
                            sizeList.substr(start, end == std::string::npos ? std::string::npos
                                                                        : end - start);
                        try {
                            if (!piece.empty()) build.petSizes.push_back(std::stoi(piece));
                        } catch (...) {
                        }
                        if (end == std::string::npos) break;
                        start = end + 1;
                    }
                }
                if (const auto products = item.find("rp");
                    products != item.end() && products->is_array()) {
                    for (const auto& entry : *products) {
                        if (entry.is_string()) build.ranchProducts.push_back(entry.get<std::string>());
                    }
                }
                if (const auto pets = item.find("p"); pets != item.end() && pets->is_array()) {
                    for (const auto& guid : *pets) {
                        if (guid.is_string()) build.pets.push_back(guid.get<std::string>());
                    }
                }
                // Keep every building object, including ones whose buildId did
                // not resolve; Plan only matches known facility ids.
                snapshot.builds.push_back(std::move(build));
            }
        }
        if (const auto it = document.find("scores"); it != document.end() && it->is_object()) {
            for (const auto& [key, value] : it->items()) {
                int grade{};
                try {
                    grade = std::stoi(key);
                } catch (...) {
                    continue;
                }
                if (grade <= 0 || !value.is_object()) continue;
                ScoreRow row;
                row.time = value.value("t", 0);
                row.gather = value.value("g", 0);
                row.water = value.value("w", 0);
                row.seedRecycle = value.value("sr", 0);
                row.seedHarvest = value.value("sh", 0);
                row.pasture = value.value("p", 0);
                row.eggTime = value.value("egg", 0);
                snapshot.scores.emplace(grade, row);
            }
        }
        if (const auto it = document.find("talents"); it != document.end() && it->is_object()) {
            for (const auto& [key, value] : it->items()) {
                int id{};
                try {
                    id = std::stoi(key);
                } catch (...) {
                    continue;
                }
                if (id <= 0 || !value.is_object()) continue;
                TalentEffect effect;
                effect.buff = value.value("b", 0);
                effect.param = value.value("p", 0);
                effect.level = value.value("lv", 0);
                effect.name = value.value("n", std::string{});
                effect.description = value.value("d", std::string{});
                effect.buffId = value.value("b", 0);
                effect.percent = value.value("pct", 0.0);
                effect.seconds = value.value("seconds", 0.0);
                if (effect.buffId == 4001 && effect.seconds <= 0.0) {
                    const auto unit = effect.description.find("\u79d2"); // i18n-data: parse older scan records
                    if (unit != std::string::npos) {
                        auto begin = unit;
                        while (begin > 0 && ((effect.description[begin - 1] >= '0' &&
                                              effect.description[begin - 1] <= '9') ||
                                             effect.description[begin - 1] == '.')) --begin;
                        if (begin < unit) {
                            try {
                                effect.seconds = std::stod(effect.description.substr(begin, unit - begin));
                            } catch (...) {
                            }
                        }
                    }
                }
                snapshot.talents.emplace(id, effect);
            }
        }
        if (const auto it = document.find("ranches"); it != document.end() && it->is_array()) {
            for (const auto& item : *it) {
                Ranch ranch;
                ranch.block = item.value("block", 0);
                ranch.slotsKnown = item.value("slotsKnown", false);
                ranch.harvest = item.value("harvest", std::string{});
                if (const auto products = item.find("products");
                    products != item.end() && products->is_array()) {
                    for (const auto& entry : *products)
                        if (entry.is_string()) ranch.products.push_back(entry.get<std::string>());
                }
                if (const auto slots = item.find("slots"); slots != item.end() && slots->is_array()) {
                    for (const auto& entry : *slots) {
                        RanchSlot slot;
                        slot.index = entry.value("i", 0);
                        slot.pet = entry.value("pet", std::string{});
                        if (slot.index > 0) ranch.slots.push_back(std::move(slot));
                    }
                }
                snapshot.ranches.push_back(std::move(ranch));
            }
        }
        snapshot.ranchesKnown = document.value("ranchesKnown", false);
        if (const auto it = document.find("hubMembers"); it != document.end() && it->is_array())
            snapshot.hubMembers = it->get<std::vector<std::string>>();
        snapshot.stationed = document.value("stationed", -1);
        snapshot.limit = document.value("limit", 0);
        snapshot.pastureLimit = document.value("pastureLimit", 0);
    } catch (const std::exception&) {
        snapshot.ok = false;
        snapshot.error = "parse";
    }
    return snapshot;
}

void Plan(Snapshot& snapshot, PlanOptions options) {
    snapshot.rows.clear();
    snapshot.withdrawals.clear();
    snapshot.matchedBuilds = 0;
    struct SlotRef {
        const Build* build;
        const Ranch* ranch;
        const SlotSpec* slot;
        const Pet* current;
        // 0 for a ranch manager slot, the grazing slot number otherwise.
        int ranchSlot;
        bool Vacant() const {
            if (current) return false;
            if (ranch)
                return ranchSlot > 0 ? (ranch->slotsKnown || ranch->products.empty())
                                     : ranch->harvest == "0";
            const std::string_view key(slot->key);
            if (build && key == "plant")
                return build->plantKnown && (build->plant.empty() || build->plant == "0");
            if (build && key == "water")
                return build->waterKnown && (build->water.empty() || build->water == "0");
            if (build && key == "harvest")
                return build->harvestKnown && (build->harvest.empty() || build->harvest == "0");
            return build && build->vacant;
        }
    };
    struct GrazingSlotRef {
        const Ranch* ranch;
        const Pet* current;
        int ranchSlot;
    };
    std::vector<SlotRef> slots;
    std::vector<std::vector<double>> value;
    std::vector<std::vector<int>> refunds;
    double maxEfficiency = 0.0;
    std::vector<GrazingSlotRef> grazingSlots;
    constexpr double kImpossible = -1e12;
    const auto assignable = [](int status) {
        return status == 0 || status == 1 || status == 2 || status == 5 ||
               status == 6 || status == 7;
    };
    const auto addSlot = [&](const Build* build, const Ranch* ranch, const SlotSpec& slot,
                             const Pet* current, int ranchSlot = 0) {
        if (ranch && ranchSlot > 0) {
            grazingSlots.push_back({ranch, current, ranchSlot});
            return;
        }
        slots.push_back({build, ranch, &slot, current, ranchSlot});
        std::vector<double> row(snapshot.pets.size(), kImpossible);
        std::vector<int> refundRow(snapshot.pets.size());
        for (std::size_t petIndex = 0; petIndex < snapshot.pets.size(); ++petIndex) {
            const auto& pet = snapshot.pets[petIndex];
            if (pet.guid.empty() || !assignable(pet.status) ||
                (build && !PetSizeAllowed(*build, pet)))
                continue;
            const int grade = GradeOf(pet, slot.labor);
            if (grade <= 0) continue;
            const int buildId = build ? build->buildId : 0;
            const double efficiency = EfficiencyOf(snapshot, pet, grade, slot.field, build, buildId);
            const int refund = options.preferRefund ? static_cast<int>(std::round(
                RefundPercent(snapshot, pet, slot.field, build, buildId) * 100.0)) : 0;
            if (efficiency <= 0.0 && refund == 0) continue;
            row[petIndex] = efficiency;
            refundRow[petIndex] = refund;
            maxEfficiency = std::max(maxEfficiency, efficiency);
        }
        value.push_back(std::move(row));
        refunds.push_back(std::move(refundRow));
    };

    // The ranch is two different jobs: one manager slot that harvests, and one
    // grazing slot per Kibo. Both take the tending labour, and only a free
    // grazing slot is planned - re-sending a Kibo to a slot it already holds is
    // the game's own release path, not a placement.
    const SlotSpec ranchManagerSlot{"ranch-manager", 9, Field::Pasture};
    const SlotSpec pastureSlot{"pasture", 9, Field::Pasture};
    int hatchSlots = 0;
    for (const auto& build : snapshot.builds) {
        if (build.buildType == 53) {
            // Prefer the ranch store when available so the same ranch is not
            // counted once as a building and again as a ranch block.
            if (!snapshot.ranches.empty()) continue;
            const Pet* manager = nullptr;
            if (!build.ranchHarvest.empty() && build.ranchHarvest != "0")
                manager = FindPet(snapshot, build.ranchHarvest);
            addSlot(&build, nullptr, ranchManagerSlot, manager);
        } else {
            const auto* spec = FindSpec(build.buildId);
            if (!spec) continue;
            for (const auto& slot : spec->slots) {
                const auto* current = CurrentPetOf(snapshot, build, slot);
                const std::string_view key(slot.key);
                const bool keep = !options.lean || HasGatherPlacement(build.buildId) ||
                    build.buildId == 130051 || build.buildId == 20171 ||
                    (options.mill && build.productType == 19) ||
                    (options.hatch && key == "hatch" && hatchSlots++ < 3);
                if (keep) {
                    addSlot(&build, nullptr, slot, current);
                } else if (current) {
                    snapshot.withdrawals.push_back(
                        {current->guid, build.guid, GuidValue(build.guid), slot.key});
                }
            }
        }
        ++snapshot.matchedBuilds;
    }
    for (const auto& ranch : snapshot.ranches) {
        const Pet* manager = nullptr;
        if (!ranch.harvest.empty() && ranch.harvest != "0")
            manager = FindPet(snapshot, ranch.harvest);
        addSlot(nullptr, &ranch, ranchManagerSlot, manager);
        const int grazingSlotCount = snapshot.pastureLimit > 0
                                     ? snapshot.pastureLimit
                                     : static_cast<int>(ranch.slots.size());
        const bool slotMapComplete = ranch.slotsKnown || ranch.products.empty();
        if (slotMapComplete) {
            for (int index = 1; index <= grazingSlotCount; ++index) {
                const auto occupant = std::find_if(ranch.slots.begin(), ranch.slots.end(),
                    [index](const RanchSlot& slot) { return slot.index == index; });
                const Pet* current = occupant == ranch.slots.end() || occupant->pet == "0"
                    ? nullptr : FindPet(snapshot, occupant->pet);
                addSlot(nullptr, &ranch, pastureSlot, current, index);
            }
        }
        ++snapshot.matchedBuilds;
    }
    // Every recognized job competes in one assignment. Dummy columns represent
    // leaving a slot unused, so the objective is the sum of effective efficiency.
    std::vector<int> matched(slots.size(), -1);
    if (!slots.empty()) {
        std::vector<std::vector<double>> weight(
            slots.size(), std::vector<double>(snapshot.pets.size() + slots.size(), 0.0));
        for (std::size_t row = 0; row < slots.size(); ++row)
            std::copy(value[row].begin(), value[row].end(), weight[row].begin());
        const auto match = [&] {
            auto result = BestMatching(weight);
            for (std::size_t row = 0; row < result.size(); ++row) {
                const int pet = result[row];
                if (pet < 0 || static_cast<std::size_t>(pet) >= snapshot.pets.size() ||
                    weight[row][static_cast<std::size_t>(pet)] <= 0.0)
                    result[row] = -1;
            }
            return result;
        };
        matched = match();
        if (options.preferRefund) {
            // Reserve the efficiency plan's logging, mining, feeding and crop assignments
            // before giving refund talents priority on the remaining jobs.
            std::vector<bool> efficiencyOnly(slots.size());
            std::vector<bool> reserved(snapshot.pets.size());
            for (std::size_t row = 0; row < slots.size(); ++row) {
                if (const auto* build = slots[row].build) {
                    efficiencyOnly[row] = HasGatherPlacement(build->buildId) ||
                        build->buildId == 130051 || build->buildId == 20171;
                    if (efficiencyOnly[row] && matched[row] >= 0)
                        reserved[static_cast<std::size_t>(matched[row])] = true;
                }
            }
            // Each basis point of refund outranks the remaining throughput differences.
            const double refundWeight = maxEfficiency * slots.size() + 1.0;
            for (std::size_t row = 0; row < slots.size(); ++row) {
                for (std::size_t pet = 0; pet < snapshot.pets.size(); ++pet) {
                    weight[row][pet] = efficiencyOnly[row] || reserved[pet]
                        ? kImpossible : value[row][pet] + refunds[row][pet] * refundWeight;
                }
            }
            const auto refundMatching = match();
            for (std::size_t row = 0; row < slots.size(); ++row) {
                if (!efficiencyOnly[row]) matched[row] = refundMatching[row];
            }
        }
    }
    std::vector<bool> assigned(snapshot.pets.size(), false);
    for (const int petIndex : matched)
        if (petIndex >= 0 && static_cast<std::size_t>(petIndex) < assigned.size())
            assigned[static_cast<std::size_t>(petIndex)] = true;
    for (std::size_t slotIndex = 0; slotIndex < slots.size(); ++slotIndex) {
        const int petIndex = matched[slotIndex];
        if (petIndex < 0) continue;
        const auto& ref = slots[slotIndex];
        const auto& slot = *ref.slot;
        const auto& pet = snapshot.pets[static_cast<std::size_t>(petIndex)];
        PlanRow row;
        if (ref.build) {
            row.buildId = ref.build->buildId;
            row.buildName = ref.build->name;
            row.buildGuid = ref.build->guid;
            row.buildGuidValue = GuidValue(ref.build->guid);
        }
        if (ref.ranch) {
            row.block = ref.ranch->block;
            row.ranchSlot = ref.ranchSlot;
        }
        row.vacancyConfirmed = ref.Vacant();
        if (row.vacancyConfirmed) {
            row.fillGuid = pet.guid;
            row.fillName = pet.name;
        }
        row.slot = slot.key;
        row.labor = slot.labor;
        row.bestName = pet.name;
        row.bestGuid = pet.guid;
        if (ref.ranch && ref.ranchSlot > 0)
            row.bestFarmProducts = FarmProductKey(pet);
        const int buildId = ref.build ? ref.build->buildId : 0;
        const bool ranchProducer = ref.ranch && ref.ranchSlot > 0;
        row.bestEfficiency = ranchProducer ? 0.0 :
            EfficiencyOf(snapshot, pet, GradeOf(pet, slot.labor), slot.field, ref.build, buildId);
        row.bestScore = ranchProducer ? 0.0 : value[slotIndex][static_cast<std::size_t>(petIndex)];
        row.refundPriority = options.preferRefund && slot.field == Field::Time;
        row.bestRefundPercent = RefundPercent(snapshot, pet, slot.field, ref.build, buildId);
        row.specialty = ApplicableSpecialty(snapshot, pet, slot.field, ref.build, buildId);
        row.product = row.specialty;
        const Pet* current = ref.current;
        if (current) {
            row.currentNames = current->name;
            row.currentGuid = current->guid;
            row.currentRefundPercent = RefundPercent(snapshot, *current, slot.field, ref.build, buildId);
            if (ref.ranch && ref.ranchSlot > 0)
                row.currentFarmProducts = FarmProductKey(*current);
            row.currentEfficiency = ranchProducer ? 0.0 :
                EfficiencyOf(snapshot, *current, GradeOf(*current, slot.labor),
                             slot.field, ref.build, buildId);
        }
        snapshot.rows.push_back(std::move(row));
    }
    struct PastureCandidate {
        std::size_t petIndex;
        int currentSlot;
        std::vector<std::string> products;
    };
    std::vector<PastureCandidate> pastureCandidates;
    for (std::size_t petIndex = 0; petIndex < snapshot.pets.size(); ++petIndex) {
        const auto& pet = snapshot.pets[petIndex];
        if (assigned[petIndex] || pet.farmProducts.empty()) continue;
        int currentSlot = -1;
        for (std::size_t slotIndex = 0; slotIndex < grazingSlots.size(); ++slotIndex) {
            if (grazingSlots[slotIndex].current == &pet) {
                currentSlot = static_cast<int>(slotIndex);
                break;
            }
        }
        if (pet.status != 0 && pet.status != 7 &&
            !(pet.status == 6 && currentSlot >= 0)) continue;
        pastureCandidates.push_back({petIndex, currentSlot, FarmProductIds(pet)});
    }

    std::vector<std::size_t> selectedCandidates;
    std::vector<bool> selected(pastureCandidates.size(), false);
    std::map<std::string, int> productCounts;
    const auto desiredCount = std::min(grazingSlots.size(), pastureCandidates.size());
    while (selectedCandidates.size() < desiredCount) {
        int bestCandidate = -1;
        double bestGain = -1.0;
        int bestPreference = 3;
        for (std::size_t candidateIndex = 0; candidateIndex < pastureCandidates.size();
             ++candidateIndex) {
            if (selected[candidateIndex]) continue;
            double gain = 0.0;
            for (const auto& product : pastureCandidates[candidateIndex].products)
                gain += 1.0 / (1.0 + productCounts[product]);
            const auto& pet = snapshot.pets[pastureCandidates[candidateIndex].petIndex];
            const int preference = pastureCandidates[candidateIndex].currentSlot >= 0 ? 0
                                   : pet.status == 7 ? 1 : 2;
            if (gain < bestGain || (gain == bestGain && preference >= bestPreference)) continue;
            bestCandidate = static_cast<int>(candidateIndex);
            bestGain = gain;
            bestPreference = preference;
        }
        if (bestCandidate < 0) break;
        const auto chosen = static_cast<std::size_t>(bestCandidate);
        selected[chosen] = true;
        selectedCandidates.push_back(chosen);
        const auto& candidate = pastureCandidates[chosen];
        assigned[candidate.petIndex] = true;
        for (const auto& product : candidate.products) ++productCounts[product];
    }

    std::vector<int> selectedAtSlot(grazingSlots.size(), -1);
    std::vector<std::size_t> newWorkers;
    for (const auto candidateIndex : selectedCandidates) {
        const auto& candidate = pastureCandidates[candidateIndex];
        if (candidate.currentSlot >= 0)
            selectedAtSlot[static_cast<std::size_t>(candidate.currentSlot)] =
                static_cast<int>(candidate.petIndex);
        else
            newWorkers.push_back(candidate.petIndex);
    }
    std::size_t nextWorker = 0;
    for (std::size_t slotIndex = 0; slotIndex < grazingSlots.size(); ++slotIndex) {
        const auto& ref = grazingSlots[slotIndex];
        int selectedPet = selectedAtSlot[slotIndex];
        if (selectedPet < 0 && nextWorker < newWorkers.size())
            selectedPet = static_cast<int>(newWorkers[nextWorker++]);
        if (selectedPet < 0) continue;
        const auto& pet = snapshot.pets[static_cast<std::size_t>(selectedPet)];
        PlanRow row;
        row.block = ref.ranch->block;
        row.ranchSlot = ref.ranchSlot;
        row.vacancyConfirmed = ref.current == nullptr &&
                               (ref.ranch->slotsKnown || ref.ranch->products.empty());
        if (row.vacancyConfirmed) {
            row.fillGuid = pet.guid;
            row.fillName = pet.name;
        }
        row.slot = "pasture";
        row.labor = 9;
        row.bestName = pet.name;
        row.bestGuid = pet.guid;
        row.bestFarmProducts = FarmProductKey(pet);
        if (ref.current) {
            row.currentNames = ref.current->name;
            row.currentGuid = ref.current->guid;
            row.currentFarmProducts = FarmProductKey(*ref.current);
        }
        snapshot.rows.push_back(std::move(row));
    }
    std::sort(snapshot.rows.begin(), snapshot.rows.end(),
              [](const PlanRow& left, const PlanRow& right) {
                  if (left.buildId != right.buildId) return left.buildId < right.buildId;
                  return left.slot < right.slot;
              });
}
}  // namespace home_kibo
