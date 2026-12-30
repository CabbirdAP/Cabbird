#pragma once

std::string ActivityName(Context& c,std::size_t i) {
    if (i <= 4096 && skd_notice::KnownSignal(static_cast<int>(i))) {
        const auto code = static_cast<int>(i);
        const auto id = skd_notice::ModuleId(code);
        const auto& endpoint = skd_notice::modules[id - 1].endpoint;
        auto name = c.text.Text("module." + std::to_string(id), endpoint.substr(0, endpoint.size() - 6));
        if (code % 32) name += " · " + c.text.Text("feature." + std::to_string(code),
                                                  "#" + std::to_string(code % 32));
        return name;
    }
    if (i > 11) return "?";
    const char* names[]{"Journal","Map","Kibos","Hatching","Draws","Home","Combat","Appearance",
        "Kibo Skill Auto","Skill Auto · capture","Skill Auto · evolution","Skill Auto · hatch"};
    return c.text.Text(("activity."+std::to_string(i)).c_str(),names[i]);
}

std::string SummarySource(Context& c, int source) {
    switch (source) {
        case 12: return c.text.Text("read.draws","Draws");
        case 13: return c.text.Text("read.openings","Memory openings");
        case 14: return c.text.Text("read.notices","Account restrictions");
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
    if (key.period == 30 && key.source != 14 && (answer.weeks[0].days || answer.weeks[1].days)) {
        // A report with no results still belongs in the denominator. A missing day does not.
        for (int i = 0; i < 2; ++i) {
            const auto& week = answer.weeks[i];
            const auto title = i ? c.text.Text("peer.prior", "Previous 7 days") :
                                   c.text.Text("peer.recent", "Last 7 days");
            if (!week.reports) {
                const std::string_view args[]{title};
                line(c.text.Format("peer.absent", "{0} · no reports", args));
                continue;
            }
            const auto days = std::to_string(week.days);
            const auto n = (week.estimated ? ">=" : "") + std::to_string(week.reports);
            const auto results = std::to_string(week.results);
            char mean[32]{};
            if (!week.estimated) {
                const auto avg = static_cast<double>(week.results) / static_cast<double>(week.reports);
                std::snprintf(mean, sizeof(mean), "%.2f", avg);
                if (avg > 0 && avg < 0.005) std::snprintf(mean, sizeof(mean), "<0.01");
            }
            const std::string_view args[]{title, days, n, results, week.estimated ? "—" : mean};
            line(c.text.Format("peer.week", "{0} · {1}/7 days · {3} results in {2} reports · {4} per report", args));
        }
    }
    const auto displayTalents = [&](const skd_share::TalentShare& group, bool plain) {
        if (!group.read || group.top.empty()) return;
        const auto total = std::to_string(group.read);
        const std::string_view args[]{total};
        line(plain ? c.text.Format("read.talents.plain", "Unmarked catches · talents read on {0}", args) :
                     c.text.Format("read.talents", "Most frequent talents · {0} complete reads", args));
        const auto locale = c.text.Locale();
        for (const auto& row : group.top) {
            const auto& label = row.names[locale == "ja-JP" ? 2 : locale == "zh-TW" ? 1 : 0];
            line((label.empty() ? "#" + std::to_string(row.id) : label) + "   " +
                 SourceShare(c, row.count, group.read));
        }
    };
    if (key.source == -2) {
        for (const auto& [id, count] : answer.weekly) {
            const auto name = id == 500313 ? c.text.Text("weekly.brinny", "Downy Brinny") :
                id == 500220 ? c.text.Text("weekly.io", "Nebula Io") : "#" + std::to_string(id);
            const auto n = std::to_string(count);
            const std::string_view args[]{name, n};
            line(c.text.Format("read.weekly", "Weekly species · {0} · {1} catches across all variants", args));
        }
    }
    displayTalents(answer.talents, false);
    displayTalents(answer.unmarked, true);
    if (!answer.labor.empty()) {
        line(c.text.Text("home.community", "Job scores at acquisition · per-job samples"));
        DrawLaborNumbers(ui, c, answer.labor);
    }
    if (!answer.unmarkedLabor.empty()) {
        line(c.text.Text("home.plain", "Unmarked catches · initial job scores"));
        DrawLaborNumbers(ui, c, answer.unmarkedLabor);
    }
    if (!answer.published) {
        line(c.text.Text("read.hidden", "Not enough public reports for this selection."));
        return;
    }
    const auto reports = (answer.lowerBound ? ">=" : "")+std::to_string(answer.reports), active = std::to_string(answer.active);
    if (key.period>1) {
        const auto n=std::to_string(key.period);
        const std::string_view interval[]{n};
        line(c.text.Format("read.timeline","{0} days · oldest first · — no report",interval));
        std::string trend;
        for (int i=key.period-1;i>=0;--i) {
            if (!trend.empty()) trend+="  ·  ";
            trend+=answer.trend[i] ? std::to_string(*answer.trend[i]) : "—";
            if (i==0 || i%7==0) { line(trend); trend.clear(); }
        }
    }
    if (key.source==14) {
        const std::string_view args[]{answer.through,reports};
        line(c.text.Format("read.cases","Through {0} · {1} reports",args));
        const auto grouped=[&](const auto& values,const std::string& label,const auto& name) {
            JournalRow row(ui);
            bool first=true;
            for (std::size_t i=0;i<values.size();++i) if (values[i]) {
                const auto text=(first ? label+"  " : "")+name(i)+" · "+std::to_string(values[i]);
                row.Next(text,first);
                line(text);
                first=false;
            }
        };
        grouped(answer.terms,c.text.Text("case.term","Duration"),[&](auto i) {
            const char* values[]{"Unknown","<=5min","5min–1h","1–24h","1–3d","3–7d","7–31d","31–366d","1–10y","10–20y","20y+","Permanent"};
            return c.text.Text(("term."+std::to_string(i)).c_str(),values[i]);
        });
        grouped(answer.reasons,c.text.Text("case.reason","Reason"),[&](auto i) {
            const char* values[]{"?","Rules","Trading","Chat","Security","Other"};
            return c.text.Text(("reason."+std::to_string(i)).c_str(),values[i]);
        });
        grouped(answer.contexts,c.text.Text("case.context","Observed"),[&](auto i) {
            return i==1 ? c.text.Text("case.game","In session") : i==2 ? c.text.Text("case.login","At login") : std::string("?");
        });
        const auto slot=[](auto i){return std::to_string(i*3)+"–"+std::to_string(i*3+3)+"h";};
        grouped(answer.received,c.text.Text("case.received","Notice"),slot);
        grouped(answer.starts,c.text.Text("case.start","Start"),[&](auto i){return i ? slot(i-1) : std::string("?");});
        if (answer.participation) {
            const auto amount=std::to_string(answer.participation);
            const std::string_view samples[]{amount};
            line(c.text.Format("case.opted","{0} voluntarily shared categories · enabled / used",samples));
            for (std::size_t i=0;i<8;++i) if (answer.enabled[i] || answer.used[i])
                line(ActivityName(c,i)+"   "+std::to_string(answer.enabled[i])+" / "+std::to_string(answer.used[i]));
        }
        if (answer.named) {
            const auto amount=std::to_string(answer.named);
            const std::string_view samples[]{amount};
            line(c.text.Format("case.modules_opted","{0} shared feature counts · enabled / used",samples));
            for (const auto& row:answer.features)
                line(ActivityName(c,static_cast<std::size_t>(row[0]))+"   "+std::to_string(row[1])+" / "+std::to_string(row[2]));
            if (answer.moreFeatures) line(c.text.Text("case.also","More on the website"));
        }
        line(c.text.Text("case.limit","Self-reported samples cannot establish cause or risk."));
        return;
    }
    if (key.source>=12) {
        std::uint64_t total{};
        for (auto n:answer.counts) total+=n;
        const auto count=std::to_string(total);
        const std::string_view args[]{answer.through,reports,count};
        line(c.text.Format("read.rewards","Through {0} · {1} reports · {2} results",args));
        JournalRow row(ui);
        bool first=true;
        for (int i=4;i>=0;--i) if (answer.counts[i]) {
            const char* rarity[]{"?","1★","3★ R","4★ SR","5★ SSR"};
            const auto value=std::string(rarity[i])+"  "+SourceShare(c,answer.counts[i],total);
            row.Next(value,first);
            first=false;
            line(value);
        }
        return;
    }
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
        if (query.civilDay!=c.clock.CivilDay()) query.cache.clear();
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
        if (HAS_UI_FIELD(ui,text_link) && skd_share::Configured) {
            JournalRow links(ui);
            const auto link = [&](const std::string& label, std::string_view section) {
                const auto url = SummaryUrl(key, c.text.Locale(), section);
                if (url.empty()) return;
                links.Next(label, section.empty());
                ui->text_link(ui->user, StringView(label), StringView(url));
            };
            link(c.text.Text("read.link","Open details on the website"), {});
            if (key.source == -2 || key.source <= -5) {
                link(c.text.Text("home.talents_link", "Home talents"), "talents");
                link(c.text.Text("home.labor_link", "Job scores"), "labor");
            }
        }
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
