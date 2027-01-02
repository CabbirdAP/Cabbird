#pragma once

// JP egg_affix labels differ even when their in-game descriptions coincide.
// Do not treat a triggered effect as the entire set of original modifiers.
std::string ModifierName(Context& c, int bit) {
    switch (bit) {
        case 0: return c.text.Text("egg.apt_up", "Higher aptitude chance");
        case 1: return c.text.Text("egg.apt_fixed", "Higher aptitude guaranteed");
        case 2: return c.text.Text("egg.alt_up", "Color chance up");
        case 3: return c.text.Text("egg.alt_fixed", "Color guaranteed");
        case 4: return c.text.Text("egg.flash_up", "Flash chance up");
        case 5: return c.text.Text("egg.flash_fixed", "Flash guaranteed");
        case 6: return c.text.Text("egg.star_up", "Star chance up");
        case 7: return c.text.Text("egg.star_fixed", "Star guaranteed");
        case 8: return c.text.Text("egg.rare_alt_up", "Rare color chance up");
        case 9: return c.text.Text("egg.rare_alt_fixed", "Rare color guaranteed");
        case 10: return c.text.Text("egg.rare_star_up", "Rare star chance up");
        case 11: return c.text.Text("egg.rare_star_fixed", "Rare star guaranteed");
        default: return {};
    }
}

std::string Modifiers(Context& c, int mask) {
    if (mask == -2) return c.text.Text("egg.every", "All modifier sets");
    if (mask == -1) return c.text.Text("egg.unread", "Modifiers not read");
    if (!mask) return c.text.Text("egg.none", "No modifiers");
    std::string names;
    for (int i{}; i < 12; ++i) {
        if (!(mask & (1 << i))) continue;
        if (!names.empty()) names += " + ";
        names += ModifierName(c, i);
    }
    return names;
}

std::string EggTitle(Context& c, int id, const std::string& name) {
    if (id == -2) return c.text.Text("source.egg", "Likely hatched");
    if (id <= 0) return c.text.Text("egg.missing", "Confirmed hatch · egg unmatched");
    const auto code = std::to_string(id);
    const auto text = name.empty() ? c.text.Text("egg.unnamed", "Egg") : name;
    const std::string_view args[]{text, code};
    return c.text.Format("egg.title", "{0} #{1}", args);
}

void DrawEntryOrigin(const CabbirdUiServiceV1* ui, Context& c, const CaptureEntry& entry,
                     const EntryOrigin& origin) {
    if (!origin.known) {
        DailyLine(ui, StringView(c.text.Text("peer.no_origin", "No source details in this record.")));
        return;
    }
    const auto& egg = origin.egg;
    const auto place = origin.place;
    const auto& name = origin.eggName;
    const auto source = CaptureSource(entry);
    if (source == AcquisitionSource::ConfirmedHatch) {
        DailyLine(ui, StringView(EggTitle(c, egg.id, name)));
        if (egg.id) DailyLine(ui, StringView(Modifiers(c, egg.mask)));
    } else if (skd_share::Caught(static_cast<int>(source))) {
        DailyLine(ui, StringView(place == skd_share::Place::World ? c.text.Text("field.world", "Overworld") :
            place == skd_share::Place::Instance ? c.text.Text("field.outside", "Outside the overworld · excluded") :
                c.text.Text("field.unknown", "Location unverified · excluded from overworld counts")));
    }
}

struct HatchView {
    struct Row {
        std::string name;
        CaptureStats measurements;
        FactorGroup factors;
        std::array<int, 6> variants{};
        int count{};
        void Add(const skd_share::Group& group, const skd_share::Counts& values, int filter) {
            count += values.amount;
            variants[group.special] += values.amount;
            if (filter != -1 && group.special != filter) return;
            measurements.Add(values, group.source == 6);
            if (skd_share::Flash(group.special)) factors.Add(values);
        }
    };
    std::map<int, Row> eggs, species;
    std::map<int, std::string> factors;
    std::map<int, int> combinations, local;
    std::string selected;
    Row sample;
    int matched{}, missing{}, likely{};
    bool ready{};

    explicit HatchView(Context& c) {
        std::scoped_lock lock(c.mutex);
        if (!InventoryKnown(c) || !SessionReady(c)) return;
        ready = true;
        if (auto it = c.eggNames.find(c.hatchEgg); it != c.eggNames.end()) selected = it->second;
        for (const auto& [group, counts] : c.community.totals) {
            if (!skd_share::Hatched(group.source)) continue;
            const auto id = group.source == 2 ? -2 : group.egg.id ? group.egg.id : -1;
            (id > 0 ? matched : id == -1 ? missing : likely) += counts.amount;
            if (!c.hatchEgg) {
                auto name = c.eggNames.find(id);
                const auto title = name == c.eggNames.end() ? std::string_view{} : std::string_view{name->second};
                if (c.eggQuery[0] && (id <= 0 || !MatchSpecies(c.eggQuery.data(), title, id))) continue;
                auto& egg = eggs[id];
                egg.name = title;
                egg.Add(group, counts, -1);
                continue;
            }
            if (c.hatchEgg != id) continue;
            combinations[group.egg.mask] += counts.amount;
            if (id > 0 && c.hatchMask != -2 && c.hatchMask != group.egg.mask) continue;
            sample.Add(group, counts, c.hatchSpecial);
            local[group.species] += counts.amount;
            auto name = c.speciesNames.find(group.species);
            const auto title = name == c.speciesNames.end() ? std::string_view{} : std::string_view{name->second};
            if (!MatchSpecies(c.hatchQuery.data(), title, group.species)) continue;
            if (c.hatchSpecial != -1 && c.hatchSpecial != group.special) continue;
            auto& row = species[group.species];
            row.name = title;
            row.Add(group, counts, c.hatchSpecial);
        }
        if (sample.factors.total) for (const auto& pet : c.ledger.captures)
            if (pet.initialFactor && *pet.initialFactor && !pet.initialFactorName.empty())
                factors[*pet.initialFactor] = pet.initialFactorName;
    }
};

void DrawHatchStudy(const CabbirdUiServiceV1* ui, Context& c) {
    const auto line = [&](const std::string& value) { DailyLine(ui, StringView(value)); };
    const auto changed = [&] {
        c.hatchPage = c.hatchSpeciesPage = c.hatchMaskPage = 0;
        c.hatchSpecies = 0;
        std::scoped_lock lock(c.mutex);
        QueueSettings(c);
    };
    const auto search = [&](auto& term, const std::string& label) {
        if (HAS_UI_FIELD(ui, input_text) && ui->input_text(ui->user,
            StringView(label), term.data(), term.size(), 0)) changed();
        if (term[0] && DailyButton(ui, c.text.Text("factor.clear", "Clear search") + "##skd-egg-clear", false)) {
            term.fill(0);
            changed();
        }
    };
    const auto select = [&](int id) {
        c.hatchEgg = id;
        c.hatchMask = -2;
        c.hatchSpecial = -1;
        c.hatchQuery.fill(0);
        c.chooseMask = false;
        changed();
    };
    if (!c.hatchEgg) search(c.eggQuery, c.text.Text("egg.search", "Egg name or ID") + "###skd-egg-search");
    const HatchView view(c);
    if (!view.ready) return line(c.text.Text("status.login", "Log in and let the inventory load to see your daily journal."));
    const auto variants = [&](const HatchView::Row& row) {
        std::string result;
        JournalRow measured(ui);
        for (unsigned i{}; i < row.variants.size(); ++i) {
            if (!row.variants[i]) continue;
            const auto type = i ? SpecialTypeText(c.text, i) : c.text.Text("apt.ordinary", "Ordinary");
            const auto amount = SourceShare(c, row.variants[i], row.count);
            const std::string_view args[]{type, amount};
            const auto item = c.text.Format("apt.pair", "{0} {1}", args);
            if (!measured.Fits(item, false)) {
                line(result);
                result.clear();
            }
            if (!result.empty()) result += " · ";
            result += item;
        }
        line(result);
    };
    if (!c.hatchEgg) {
        const auto paired = std::to_string(view.matched), missing = std::to_string(view.missing), likely = std::to_string(view.likely);
        const std::string_view args[]{paired, missing, likely};
        line(c.text.Format("egg.coverage", "Matched {0} · egg unknown {1} · likely hatched {2}", args));
        if (!view.matched && !view.missing && !view.likely)
            return line(c.text.Text("egg.empty", "No hatches recorded today."));
        if (view.eggs.empty()) return line(c.text.Text("egg.no_match", "No matches. Clear the search or change the filter."));
        constexpr std::size_t perPage = 6;
        if (cabbird::plugins::DrawPageControls(ui, c.text, view.eggs.size(), perPage, c.hatchPage)) return;
        std::vector<int> order;
        for (const auto& [id, row] : view.eggs) order.push_back(id);
        std::ranges::sort(order, {}, [&](int id) { return std::tuple{id <= 0, -view.eggs.at(id).count, id}; });
        std::size_t index{};
        for (const int id : order) {
            if (index++ / perPage != c.hatchPage) continue;
            const auto& row = view.eggs.at(id);
            const auto title = EggTitle(c, id, row.name), count = std::to_string(row.count);
            const std::string_view fields[]{title, count};
            if (DailyButton(ui, c.text.Format("egg.row", "{0} · {1} hatched", fields) +
                            "###skd-egg-" + std::to_string(id), false)) return select(id);
            variants(row);
        }
        return;
    }
    if (DailyButton(ui, c.text.Text("egg.back", "All eggs") + "##skd-egg-back", false)) return select(0);
    const auto title = EggTitle(c, c.hatchEgg, view.selected), total = std::to_string(view.sample.count);
    const std::string_view selected[]{title, total};
    line(c.text.Format("egg.row", "{0} · {1} hatched", selected));
    if (c.hatchEgg > 0) {
        const auto text = Modifiers(c, c.hatchMask);
        if (DailyButton(ui, text + "###skd-egg-modifiers", c.chooseMask)) c.chooseMask = !c.chooseMask;
        if (c.chooseMask) {
            const auto pick = [&](int mask) {
                c.hatchMask = mask;
                c.chooseMask = false;
                changed();
            };
            if (DailyButton(ui, Modifiers(c, -2) + "##skd-egg-reset", c.hatchMask == -2)) return pick(-2);
            constexpr std::size_t perPage = 8;
            if (cabbird::plugins::DrawPageControls(ui,c.text,view.combinations.size(),perPage,c.hatchMaskPage)) return;
            std::size_t index{};
            for (const auto& [mask, amount] : view.combinations) {
                if (index++ / perPage != c.hatchMaskPage) continue;
                const auto label = Modifiers(c, mask), count = std::to_string(amount);
                const std::string_view args[]{label, count};
                if (DailyButton(ui, c.text.Format("egg.row", "{0} · {1} hatched", args) +
                                "###skd-mask-" + std::to_string(mask), mask == c.hatchMask)) return pick(mask);
            }
            return;
        }
    }
    if (!view.sample.count) return line(c.text.Text("egg.no_match", "No matches. Clear the search or change the filter."));
    variants(view.sample);
    if (view.sample.count < 10) {
        const auto n = std::to_string(view.sample.count);
        const std::string_view args[]{n};
        line(c.text.Format("egg.small_sample",
            "Only {0} hatches recorded; these percentages are not stable yet", args));
    }
    line(c.text.Text("egg.sample", "Species and variant shares use all hatches in this group. They are observed results, not game odds."));
    if (c.hatchEgg > 0) DrawEggPeers(ui, c, c.hatchEgg, c.hatchMask, 0, &view.local, view.sample.count);
    if (JournalVariant(ui, c, c.hatchSpecial, c.text.Text("egg.all", "All types"))) return changed();
    search(c.hatchQuery, c.text.Text("factor.search", "Name or ID") + "###skd-hatch-query");
    if (view.species.empty()) return line(c.text.Text("egg.no_match", "No matches. Clear the search or change the filter."));
    constexpr std::size_t pageSize = 8;
    if (cabbird::plugins::DrawPageControls(ui, c.text, view.species.size(), pageSize, c.hatchSpeciesPage)) return;
    std::size_t index{};
    for (const auto& [id, row] : view.species) {
        if (index++ / pageSize != c.hatchSpeciesPage) continue;
        const auto name = SpeciesTitle(c, id, row.name), amount = SourceShare(c, row.count, view.sample.count);
        const std::string_view args[]{name, amount};
        if (DailyButton(ui, c.text.Format("apt.pair", "{0} {1}", args) + "###skd-hatch-species-" + std::to_string(id),
                        c.hatchSpecies == id)) c.hatchSpecies = c.hatchSpecies == id ? 0 : id;
        if (c.hatchSpecies != id && view.species.size() > 1) continue;
        DrawDistributions(ui, c, row.measurements);
        if (row.factors.total) {
            const auto flash = std::to_string(row.factors.total), read = std::to_string(row.factors.classified);
            const std::string_view details[]{flash, read};
            line(c.text.Format("egg.factors", "Flash hatches {0} · rainbow factors checked {1}", details));
            DrawFactorBins(ui, c, row.factors, view.factors);
        }
    }
}

// Count each carrier once per talent. A missing read contributes to neither
// the talent denominator nor the six-axis result. Older journals retain their
// verified name and level even when the numeric ID was not stored.
struct TalentStudy {
    std::map<std::string,int> names, initialNames;
    int read{};
    CaptureStats stats;
    explicit TalentStudy(const DailyRecords& day) {
        const auto add=[&](const CaptureEntry& entry) {
            skd_share::Counts values;
            const auto rank=std::ranges::find(skd_share::Letters,entry.initialGrade);
            values.Add(rank==skd_share::Letters.end() ? 0 : int(rank-skd_share::Letters.begin())+1,1,{},entry.initialAptitude);
            if (entry.initialSnapshot) {
                for (int id : skd_share::TalentSet(entry.talentIds)) ++values.talents[id];
                for (const auto& grade : skd_share::LaborSet(entry.laborGrades)) ++values.labor[grade];
                values.talentReads = !values.talents.empty();
                values.laborReads = !values.labor.empty();
            }
            stats.Add(values,CaptureSource(entry)==AcquisitionSource::ConfirmedHatch);
            if (!values.talentReads) {
                std::set<std::string_view> observed;
                for (const auto& label : entry.talentNames)
                    if (!label.empty() && observed.insert(label).second) ++names[label];
                if (!observed.empty()) ++read;
            } else for (const auto& [id, n] : values.talents) {
                const auto index = std::ranges::find(entry.talentIds, id) - entry.talentIds.begin();
                const auto i = static_cast<std::size_t>(index);
                const auto name = i < entry.talentNames.size() && !entry.talentNames[i].empty() ?
                    entry.talentNames[i] + " " : std::string{};
                initialNames[name + "#" + std::to_string(id)] += n;
            }
        };
        for (const auto& entry:day.eggCaptures) add(entry);
        for (const auto& entry:day.ledger.captures) if (Hatch(CaptureSource(entry))) add(entry);
    }
};

bool DrawHatchTalents(const CabbirdUiServiceV1* ui,Context& c,const DailyRecords* archived) {
    const auto label=c.talentOpen ? c.text.Text("egg.return","Back to hatches") :
        c.text.Text("egg.talents","Talents and initial aptitudes");
    if (DailyButton(ui,label+"##hatch-study",c.talentOpen)) {
        c.talentOpen=!c.talentOpen;
        c.talentPage=0;
    }
    if (!c.talentOpen) return false;
    const auto study=[&] {
        if (archived) return TalentStudy(*archived);
        std::scoped_lock lock(c.mutex);
        return TalentStudy(c);
    }();
    const auto known=std::to_string(study.stats.talentReads),all=std::to_string(study.stats.total);
    const std::string_view args[]{known,all};
    DailyLine(ui,StringView(c.text.Format("egg.carriers","Talents read · {0}/{1} hatches. Multiple talents per Kibo.",args)));
    std::vector<std::pair<std::string,int>> rows(study.initialNames.begin(),study.initialNames.end());
    std::stable_sort(rows.begin(),rows.end(),[](const auto& a,const auto& b){return a.second>b.second;});
    const auto initial = rows.size();
    rows.insert(rows.end(), study.names.begin(), study.names.end());
    constexpr std::size_t size=6;
    if (cabbird::plugins::DrawPageControls(ui,c.text,rows.size(),size,c.talentPage,"skd-hatch-talents")) return true;
    for (auto i=c.talentPage*size;i<(std::min)(rows.size(),(c.talentPage+1)*size);++i) {
        if (i < initial)
            DailyLine(ui,StringView(rows[i].first+"   "+SourceShare(c,rows[i].second,study.stats.talentReads)));
        else {
            if (study.read && (i == initial || i == c.talentPage * size))
                DailyLine(ui, StringView(c.text.Text("home.legacy", "Saved home details · acquisition time unverified")));
            DailyLine(ui, StringView(rows[i].first + " × " + std::to_string(rows[i].second)));
        }
    }
    DrawDistributions(ui,c,study.stats,false);
    return true;
}
