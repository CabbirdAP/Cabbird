#pragma once

// Historical entries must use the observation from the archive being viewed.
struct EntryOrigin {
    skd_share::Place place{};
    skd_share::Egg egg;
    std::string eggName;
    bool known{};
};

EntryOrigin OriginOf(const DailyRecords& records, const CaptureEntry& entry) {
    const auto it = records.community.observations.find(entry.guid);
    if (it == records.community.observations.end() || it->second.group.species != entry.configId) return {};
    const auto& value = it->second;
    EntryOrigin result{value.place, value.group.egg, {}, true};
    if (auto p = records.eggNames.find(result.egg.id); p != records.eggNames.end()) result.eggName = p->second;
    return result;
}

std::string PeerSource(Context& c, int source) {
    if (source == 1) return c.text.Text("source.wild", "Inferred capture");
    if (source == 5) return c.text.Text("source.caught", "Confirmed capture");
    if (source == -4) return c.text.Text("peer.ordinary", "Unmarked catches");
    return SummarySource(c, source);
}

// Fetch only after an explicit click. No local score, acquired Kibo identifier,
// timestamp, account key or result is passed to the server.
std::shared_ptr<const skd_share::Comparison> DrawPeers(const CabbirdUiServiceV1* ui, Context& c,
                                                       skd_share::PeerKey& key, std::uint64_t guid) {
    auto& pane = c.peerPane;
    std::shared_ptr<const skd_share::Comparison> answer;
    const auto now = GetTickCount64();
    std::uint64_t epoch{}, retry{};
    bool waiting{}, busy{}, failed{};
    {
        std::scoped_lock lock(c.mutex);
        if (!SummaryAllowed(c)) return {};
        key.region = c.client;
        key.today = c.ledger.date;
        key.period = pane.period;
        if (!key.Valid()) return {};
        const auto& query = c.query;
        epoch = query.epoch.load();
        waiting = query.peer == key;
        busy = query.pending.has_value();
        failed = query.peerFailed == key;
        retry = query.peerRetry;
        auto found = query.comparisons.find(key);
        if (found != query.comparisons.end() && found->second->expires > now) answer = found->second;
    }
    const auto line = [&](const std::string& s) { DailyLine(ui, StringView(s)); };
    const auto button = [&](const std::string& label, const std::string& id, bool active = false) {
        return DailyButton(ui, label + "###skd-peer-" + id, active);
    };
    const auto same = pane.selected == key && pane.guid == guid && pane.epoch == epoch;
    if (!same) {
        const auto label = key.species ? c.text.Text("peer.compare", "Compare with the same Kibo")
                                       : c.text.Text("peer.egg", "Compare hatches from this egg");
        if (button(label, guid && key.egg ? "open-origin" : "open")) {
            pane.selected = key;
            pane.guid = guid;
            pane.epoch = epoch;
            pane.page = 0;
            pane.all = false;
            pane.requested = !answer;
        }
        return {};
    }
    const auto back = c.text.Text("peer.close", "Close comparison");
    JournalRow actions(ui);
    actions.Next(back, true);
    if (button(back, "close", true)) {
        pane.selected.reset();
        return {};
    }
    for (const auto period : skd_share::Periods) {
        const auto label = SummaryPeriod(c, period);
        actions.Next(label, false);
        if (button(label, std::to_string(period), period == pane.period) && period != pane.period) {
            pane.period = key.period = period;
            pane.selected = key;
            pane.page = 0;
            pane.requested = true;
            return {};
        }
    }
    // Quickly switching between periods must not show the previous reply or
    // require a second click while the shared HTTP slot drains.
    if (answer || waiting) pane.requested = false;
    if (!answer) {
        if (pane.requested && !busy && retry <= now) {
            pane.requested = false;
            RequestComparison(c, key, epoch);
            return {};
        }
        if (waiting || busy)
            line(c.text.Text("peer.busy", "Loading community data…"));
        else {
            if (failed) line(c.text.Text("peer.error", "No verified response. The local record is unchanged."));
            if (retry > now && pane.requested && retry - now <= 1200)
                line(c.text.Text("peer.busy", "Loading community data…"));
            else if (retry > now) {
                pane.requested = false;
                const auto seconds = std::to_string((retry - now + 999) / 1000);
                const std::string_view args[]{seconds};
                line(c.text.Format("read.wait", "Try again in {0}s", args));
            } else if (button(c.text.Text("peer.refresh", "Get sample"), "refresh"))
                RequestComparison(c, key, epoch);
        }
        return {};
    }
    const auto realm = ClientCaption(c), source = PeerSource(c, key.source);
    const std::string_view args[]{realm, source, answer->through};
    line(c.text.Format("peer.scope", "{0} · {1} · through {2}", args));
    if (answer->incomplete || answer->more)
        line(c.text.Text("peer.full", "More results on the website. Counts use the full sample."));
    if (!answer->published) line(c.text.Text("peer.none", "No matching public sample yet."));
    return answer;
}

void PeerLink(const CabbirdUiServiceV1* ui, Context& c, const skd_share::PeerKey& key, int kind = 6) {
    if (!key.Valid() || !skd_share::ValidOrigin(skd_share::Origin)) return;
    auto url = std::string(skd_share::Origin) + (key.Hatch() ? "/hatch" : "/wild") + key.Params() +
               "&lang=" + SiteLocale(c.text.Locale());
    if (kind < 6 && key.source != -4) url += "&apt=" + std::to_string(kind ? kind : 6);
    url += key.species ? "#grades" : "#species";
    if (HAS_UI_FIELD(ui, text_link))
        ui->text_link(ui->user, StringView(c.text.Text("peer.site", "Open this sample on the website")),
                      StringView(url));
    else
        DailyLine(ui, StringView(url));
}

void DrawEggPeers(const CabbirdUiServiceV1* ui, Context& c, int egg, int affix, std::uint64_t guid,
                  const std::map<int, int>* local = nullptr, int today = 0) {
    skd_share::PeerKey key;
    key.source = -5;
    key.egg = egg;
    key.affix = affix;
    const auto answer = DrawPeers(ui, c, key, guid);
    if (!answer) return;
    if (answer->published) {
        const auto line = [&](const std::string& value) { DailyLine(ui, StringView(value)); };
        const auto count = skd_share::MeasuredCount(answer->counts);
        const auto own = std::to_string(today);
        const auto total = std::to_string(count);
        const auto rare = SourceShare(c, count - answer->counts[0], count);
        const std::string_view args[]{own, total, rare};
        if (local) {
            line(c.text.Format("peer.hatch", "All variants · today {0} here · {1} in sample · {2} special", args));
        } else {
            const std::string_view numbers[]{total, rare};
            line(c.text.Format("peer.from_egg", "Same egg · {0} in sample · {1} special", numbers));
        }
        auto& page = c.peerPane.page;
        constexpr std::size_t size = 6;
        if (cabbird::plugins::DrawPageControls(ui, c.text, answer->outcomes.size(), size, page, "peer-egg")) return;
        const auto locale = c.text.Locale();
        for (auto i = page * size; i < (std::min)((page + 1) * size, answer->outcomes.size()); ++i) {
            const auto& row = answer->outcomes[i];
            const auto& label = row.labels[locale == "ja-JP" ? 2 : locale == "zh-TW" ? 1 : 0];
            const auto name = SpeciesTitle(c, row.species, label);
            const auto sample = SourceShare(c, skd_share::MeasuredCount(row.counts), count);
            if (!local) {
                line(name + "   " + sample);
                continue;
            }
            const auto found = local->find(row.species);
            const auto here = std::to_string(found == local->end() ? 0 : found->second);
            const std::string_view values[]{name, here, sample};
            line(c.text.Format("peer.outcome", "{0} · here {1} · community {2}", values));
        }
        if (count < 10) line(c.text.Text("peer.small", "Some groups have fewer than 10 readings."));
        if (!local) line(c.text.Text("peer.observed", "Observed results only. These are not official hatch rates."));
    }
    PeerLink(ui, c, key);
}

void DrawEntryComparison(const CabbirdUiServiceV1* ui, Context& c, const CaptureEntry& entry,
                         const EntryOrigin& origin) {
    const auto source = CaptureSource(entry);
    if (!entry.guid || !skd_share::Measured(int(source)) || entry.special > 5) return;
    skd_share::PeerKey key;
    key.species = entry.configId;
    if (skd_share::Caught(int(source)))
        key.source = entry.special ? int(source) : -4;
    else if (source == AcquisitionSource::Hatch)
        key.source = -7;
    else if (origin.known)
        key.source = origin.egg.Valid() ? -5 : -6;
    else
        return;
    const auto answer = DrawPeers(ui, c, key, entry.guid);
    if (!answer) return;
    auto& pane = c.peerPane;
    const auto line = [&](const std::string& s) { DailyLine(ui, StringView(s)); };
    if (key.source != -4 && answer->published) {
        const auto variant =
            entry.special ? SpecialTypeText(c.text, entry.special) : c.text.Text("apt.ordinary", "Ordinary");
        const auto broader = key.Hatch() ? c.text.Text("peer.hatch_all", "All variants")
                                         : c.text.Text("peer.special_all", "All special variants");
        JournalRow row(ui);
        row.Next(variant, true);
        if (DailyButton(ui, variant + "##peer-exact", !pane.all)) pane.all = false;
        row.Next(broader, false);
        if (DailyButton(ui, broader + "##peer-all", pane.all)) pane.all = true;
    }
    const int kind = pane.all ? 6 : int(entry.special);
    if (answer->published) {
        const auto& g = answer->bands[kind];
        bool headings{}, shown{}, limitedSample{};
        auto relative = [&](std::string_view label, std::string_view own, const skd_share::Relative& r) {
            if (!r.sample) return;
            if (!headings) line(c.text.Text("peer.columns", "At acquisition · yours / higher / tied / measured"));
            headings = shown = true;
            limitedSample |= r.sample < 10;
            const auto high = std::to_string(r.higher), same = std::to_string(r.same), n = std::to_string(r.sample);
            const std::string_view values[]{label, own, high, same, n};
            line(c.text.Format("peer.row", "{0}  {1} · {2} higher · {3} tied · {4} measured", values));
        };
        auto grade = std::ranges::find(skd_share::Letters, entry.initialGrade);
        if (grade != skd_share::Letters.end())
            relative(c.text.Text("apt.grade", "Initial grade"), entry.initialGrade,
                     skd_share::CompareAt(g.grades, int(grade - skd_share::Letters.begin()) + 1));
        const auto& first = entry.initialAptitude;
        if (first.Complete()) {
            const auto names = StatNames(c.text);
            for (std::size_t i = 0; i < first.levels.size(); ++i) {
                const int level = first.levels[i];
                relative(names[i], skd_share::Letters[level - 1], skd_share::CompareAt(g.axes[i], level));
            }
        }
        if (entry.initialSnapshot)
            for (auto [job, score] : entry.laborGrades) {
                auto it = g.jobs.find(job);
                if (it != g.jobs.end())
                    relative(LaborName(c.text, job), std::to_string(score), skd_share::CompareJob(it->second, score));
            }
        auto match = [&](const std::string& name, std::uint64_t same, std::uint64_t n) {
            if (!n) return;
            const auto amount = std::to_string(same), sample = std::to_string(n);
            const std::string_view args[]{name, amount, sample};
            line(c.text.Format("peer.same", "{0} · same {1}/{2}", args));
            shown = true;
            limitedSample |= n < 10;
        };
        if (first.crown >= 1 && first.crown <= 6)
            match(CrownName(c.text, first.crown), g.crowns[first.crown - 1], skd_share::MeasuredCount(g.crowns));
        if (entry.initialSnapshot && g.reads)
            for (std::size_t i = 0; i < entry.talentIds.size(); ++i) {
                const auto id = entry.talentIds[i];
                if (!skd_share::TalentId(id)) continue;
                const auto name = i < entry.talentNames.size() && !entry.talentNames[i].empty()
                                      ? entry.talentNames[i]
                                      : "#" + std::to_string(id);
                const auto it = g.talents.find(id);
                match(name, it == g.talents.end() ? 0 : it->second, g.reads);
            }
        if (!shown)
            line(c.text.Text("peer.missing", "No matching measurements. Missing readings do not count as zero."));
        if (limitedSample) line(c.text.Text("peer.small", "Some groups have fewer than 10 readings."));
        if (shown)
            line(c.text.Text("peer.note", "Published samples may include your records. Unread values are excluded."));
    }
    PeerLink(ui, c, key, kind);
}
