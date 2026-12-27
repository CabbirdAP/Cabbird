#pragma once

std::string SummarySource(Context& c, int source) {
    switch (source) {
        case 3: return c.text.Text("read.seen", "Special sightings");
        case -2: return c.text.Text("read.caught", "Special captures");
        case 10: return c.text.Text("read.deaths", "Witnessed defeats");
        case -5: return c.text.Text("read.matched", "Matched hatches");
        case 8: return c.text.Text("read.first", "Initial sightings");
        case 9: return c.text.Text("read.renewed", "Confirmed respawns");
        case 11: return c.text.Text("read.other", "Unknown spawn time");
        case -6: return c.text.Text("read.unmatched", "Unmatched hatches");
        default: return c.text.Text("read.likely", "Likely hatches");
    }
}

std::string SummaryPeriod(Context& c, int days) {
    return days == 1 ? c.text.Text("read.one", "1 day") :
        days == 7 ? c.text.Text("read.week", "7 days") : c.text.Text("read.month", "30 days");
}

void DrawSummaryNumbers(const CabbirdUiServiceV1* ui, Context& c, const skd_share::SummaryKey& key,
                        const skd_share::Summary& answer) {
    const auto line = [&](const std::string& message) { DailyLine(ui, StringView(message)); };
    if (!answer.published) {
        line(c.text.Text("read.hidden", "Not enough public reports for this selection."));
        return;
    }
    const auto reports = std::to_string(answer.reports), active = std::to_string(answer.active);
    const std::string_view samples[]{answer.through, reports, active};
    line(c.text.Format("read.reports", "Through {0} · {1} reports · {2} with results", samples));
    std::uint64_t rare{};
    for (std::size_t i = 1; i < answer.counts.size(); ++i) rare += answer.counts[i];
    const auto special = std::to_string(rare), ordinary = std::to_string(answer.counts.front());
    if (key.HasOrdinary()) {
        const std::string_view totals[]{special, ordinary};
        line(c.text.Format("read.both", "Special {0} · ordinary {1}", totals));
    } else {
        const std::string_view totals[]{special};
        line(c.text.Format("read.total", "Special {0}", totals));
    }
    if (!rare) return;
    JournalRow row(ui);
    for (unsigned i = 1; i < answer.counts.size(); ++i) {
        const auto label = SpecialTypeText(c.text, i), amount = SourceShare(c, answer.counts[i], rare);
        const std::string_view args[]{label, amount};
        const auto text = c.text.Format("read.kind", "{0} · {1}", args);
        if (row.Fits(text, false) && i > 1 && HAS_UI_FIELD(ui, same_line)) ui->same_line(ui->user, 0, -1);
        line(text);
    }
    if (key.HasOrdinary()) line(c.text.Text("read.ratio", "Percentages use special Kibos only."));
}

// Render can choose filters, read an immutable result or post an explicit
// request. Neither opening the journal nor changing a filter starts a GET.
bool DrawSummary(const CabbirdUiServiceV1* ui, Context& c) {
    CommunityView sharing;
    skd_share::SummaryKey key;
    std::optional<skd_share::Summary> answer;
    const auto now = GetTickCount64();
    std::uint64_t epoch{}, retry{};
    bool busy{}, failed{};
    {
        std::scoped_lock lock(c.mutex);
        if (!SummaryAllowed(c)) {
            c.queryOpen = c.chooseSource = false;
            return false;
        }
        key = {c.client, c.ledger.date, c.queryDays, c.querySource};
        sharing.joined = Sharing(c);
        sharing.epoch = c.shareEpoch.load();
        auto& query = c.query;
        epoch = query.epoch.load();
        busy = query.pending.has_value();
        failed = query.failed == key;
        retry = query.retry;
        const auto hit = query.cache.find(key);
        if (hit != query.cache.end() && hit->second.expires > now) answer = hit->second;
    }
    const auto button = [&](const std::string& text, const std::string& id, bool active = false) {
        return DailyButton(ui, text + "###skd-read-" + id, active);
    };
    const auto line = [&](const std::string& text) { DailyLine(ui, StringView(text)); };
    const auto category = SummarySource(c, key.source);
    if (!c.queryOpen) {
        const auto period = SummaryPeriod(c, key.period);
        const std::string_view args[]{period, category};
        if (button(c.text.Format("read.open", "View · {0} · {1}", args), "open")) {
            c.queryOpen = true;
            c.chooseSource = false;
            RequestSummary(c, key, epoch);
            return true;
        }
        return false;
    }
    const auto client = ClientCaption(c);
    const std::string_view title[]{client};
    const auto back = c.text.Format("read.back", "{0} · Back to sharing", title);
    if (button(back, "back")) {
        c.queryOpen = c.chooseSource = false;
        if (busy) ++c.query.epoch;
        return true;
    }
    JournalRow row(ui);
    if (sharing.joined) {
        const auto leave = c.text.Text("share.leave", "Stop sharing");
        row.Next(back, true);
        row.Next(leave, false);
        if (DailyButton(ui, leave + "##skd-leave", false)) {
            ChangeSharing(c, sharing, false);
            c.queryOpen = c.chooseSource = false;
            return true;
        }
    }
    if (busy) {
        const std::string_view args[]{category};
        line(c.text.Format("read.loading", "Loading {0}…", args));
        if (button(c.text.Text("read.cancel", "Cancel"), "cancel")) ++c.query.epoch;
        return true;
    }
    for (const int days : skd_share::Periods) {
        const auto caption = SummaryPeriod(c, days);
        row.Next(caption, days == 1);
        if (button(caption, "days-" + std::to_string(days), days == key.period)) {
            std::scoped_lock lock(c.mutex);
            c.queryDays = days;
            QueueSettings(c);
            return true;
        }
    }
    const std::string_view args[]{category};
    if (button(c.text.Format("read.category", "Category · {0}", args), "category", c.chooseSource))
        c.chooseSource = !c.chooseSource;
    if (c.chooseSource) {
        for (const int source : skd_share::Sources) {
            const auto label = SummarySource(c, source);
            row.Next(label, source == skd_share::Sources.front());
            if (button(label, "source-" + std::to_string(source), source == key.source)) {
                c.chooseSource = false;
                std::scoped_lock lock(c.mutex);
                c.querySource = source;
                QueueSettings(c);
                return true;
            }
        }
        return true;
    }
    if (answer) {
        DrawSummaryNumbers(ui, c, key, *answer);
        const auto minutes = std::to_string((answer->expires - now + 59999) / 60000);
        const std::string_view reuse[]{minutes};
        line(c.text.Format("read.cache", "New request available in {0} min", reuse));
    } else {
        if (failed) line(c.text.Text("read.failed", "Could not read community data. Your journal is unchanged."));
        if (retry > now) {
            const auto seconds = std::to_string((retry - now + 999) / 1000);
            const std::string_view wait[]{seconds};
            line(c.text.Format("read.wait", "Try again in {0} s", wait));
        } else if (button(c.text.Text("read.fetch", "View numbers"), "fetch", true))
            RequestSummary(c, key, epoch);
    }
    return true;
}
