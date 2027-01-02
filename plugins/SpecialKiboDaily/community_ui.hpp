#pragma once

struct CommunityView {
    std::uint64_t epoch{}, historyRevision{};
    std::size_t remaining{};
    bool showRanks{}, ready{}, joined{}, busy{}, damaged{}, unsaved{}, conflict{}, overflow{};
    bool synced{}, correctZone{};
    bool early{}, earlySent{}, earlyCleared{}, earlyConflict{}, earlyLimit{}, earlySiteChanged{};
    bool earlyBusy{}, earlyBlocked{}, localOnly{};
    unsigned earlyStatus{};
    std::string today, character;
    std::int64_t earlyAt{}, earlyRetry{};
    int pending{}, zone{}, matchedCaptures{};
    std::size_t deferredCases{};
    std::int64_t now{}, next{};
    std::array<std::array<int, 2>, 10> counts{};
    std::array<std::uint64_t, 2> excluded{};
    std::array<int, 2> graded{}, crowned{}, axes{}, hatchGrades{}, hatchCrowns{}, hatchAxes{};
    std::string lastDay;
    std::int64_t lastAt{}, limitedUntil{};
    unsigned status{};
};

CommunityView ReadCommunity(Context& c) {
    std::scoped_lock lock(c.mutex);
    CommunityView view;
    view.epoch = c.shareEpoch.load();
    view.historyRevision = c.history.revision;
    view.remaining = c.history.remaining;
    view.ready = SessionReady(c) && InventoryKnown(c);
    view.showRanks = view.ready && c.ranks.open && c.ranks.owner==PlayerKey(c,c.account);
    view.joined = !c.waiting && !c.account.empty() && Sharing(c);
    view.synced = c.clock.Synced();
    view.correctZone = c.dayZone == c.clock.zone;
    view.zone = c.clock.zone;
    view.now = c.clock.Now();
    view.today = c.ledger.date;
    if (view.ready) {
        const auto pos=c.account.find_last_of('-');
        const auto uid=c.account.substr(pos==std::string::npos ? 0 : pos+1);
        view.character="UID ···"+uid.substr(uid.size()>4 ? uid.size()-4 : 0);
    }
    if (!view.ready) return view;
    const auto& book = c.community;
    if (view.synced && !c.notices.unreadable) {
        const auto p=c.notices.data.profiles.find(PlayerKey(c,c.account));
        const auto today=skd_share::Date(c.clock.CivilDay());
        if (today && p!=c.notices.data.profiles.end() && p->second.informed && (p->second.notices || view.joined))
            for (const auto& entry:p->second.cases)
                if (DeferredNotice(entry,*today)) ++view.deferredCases;
    }
    view.damaged = book.unreadable.has_value();
    view.matchedCaptures = book.matchedCaptures;
    view.excluded = book.excludedCounts;
    view.unsaved = c.storageError || c.settingsError;
    view.busy = c.sending || c.manual || c.earlyRequested || c.rewardRequest.has_value();
    view.earlyBusy = c.earlyRequested || (c.sending && !c.rewardPost && c.post && !c.post->earlyId.empty());
    view.localOnly = c.LocalOnly(view.today);
    view.earlyBlocked = view.localOnly || c.deleteStatus == 1 || book.totals.empty() ||
        c.history.days.contains(view.today) || c.history.sentDates.contains(view.today) ||
        !skd_share::ValidTotals(book.totals);
    view.earlyRetry = book.limitedUntil;
    if (const auto* report = book.Early(view.today); report && !book.HasNewActivity(*report)) {
        view.early = true;
        view.earlySent = report->sent;
        view.earlyCleared = report->earlyCleared;
        view.earlyLimit = report->tooLarge;
        view.earlyConflict = report->conflict;
        view.earlyAt = report->earlyAt;
        view.earlyStatus = report->earlyStatus;
        view.earlySiteChanged = report->earlyOrigin != skd_share::Origin;
        if (report->earlyStatus == 429) view.earlyRetry = (std::max)(view.earlyRetry, report->next);
    }
    for (const auto& [group, total] : book.totals) {
        view.counts[group.source][group.special != 0] += total.amount;
        const bool special = group.special != 0;
        const bool hatch = skd_share::Hatched(group.source);
        for (const int n : total.grades) (hatch ? view.hatchGrades : view.graded)[special] += n;
        for (const int n : total.crowns) (hatch ? view.hatchCrowns : view.crowned)[special] += n;
        for (const int n : total.axes.front()) (hatch ? view.hatchAxes : view.axes)[special] += n;
    }
    view.overflow = !skd_share::ValidTotals(book.totals);
    if (book.origin == skd_share::Origin) {
        view.status = book.lastStatus;
        view.lastDay = book.lastDay;
        view.lastAt = book.lastAt;
        view.limitedUntil = book.limitedUntil;
    }
    for (const auto& [day, report] : c.history.deliveries) {
        view.conflict |= report.conflict;
        view.overflow |= report.tooLarge;
        if (!Pending(c, day, report)) continue;
        if (!view.pending || (!c.history.batch.empty() && c.history.batch.front() == day))
            view.next = report.next;
        ++view.pending;
    }
    return view;
}

void ChangeSharing(Context& c, const CommunityView& view, bool join) {
    if constexpr (skd_share::Configured) {
        std::scoped_lock lock(c.mutex);
        if (view.epoch != c.shareEpoch || c.account.empty() || c.waiting ||
            !skd_share::KnownClient(c.client) || c.community.unreadable) return;
        if (join && (!view.ready || !view.synced || view.remaining || !ShareReady(c) ||
            c.history.remaining || view.historyRevision != c.history.revision)) return;
        const auto key = PlayerKey(c, c.account);
        ++c.shareEpoch;
        DismissBrowser(c);
        c.ranks.Reset();
        c.manual = false;
        c.earlyRequested = false;
        c.rewardRequest.reset();
        if (join) {
            c.grants.insert(key);
            const bool wasOff = c.declined.erase(key) != 0;
            if (!QueueSettings(c)) {
                c.grants.erase(key);
                if (wasOff) c.declined.insert(key);
                return;
            }
            c.community.Join(c.ledger.date);
            ResumeSharing(c);
            ResumeNotices(c,key);
            if (c.clock.Synced() && c.dayZone == c.clock.zone)
                c.community.Refresh(c.ledger.date, c.clock.Now(), c.dayZone);
        } else {
            c.grants.erase(key);
            c.declined.insert(key);
            CancelNotices(c,key);
            ++c.notices.watch.epoch;
            c.notices.overlay.reset();
            c.notices.previewUntil=0; c.notices.drillExpiry=0;
            c.notices.testState=0;
            c.community.Leave(c.ledger.date);
            QueueSettings(c);
        }
        SavePlayer(c);
    }
}

std::string ClientCaption(Context& c) {
    return c.client == "jp" ? c.text.Text("share.jp", "Japanese client") :
           c.client == "cn" ? c.text.Text("share.cn", "Mainland China client") :
                              c.text.Text("share.global", "Global client");
}

#include "community_summary.hpp"
#include "notice_ui.hpp"

std::string ShareTime(std::int64_t seconds, int zone) {
    const std::time_t time = seconds + zone * 3600;
    std::tm local{};
    char value[32]{};
    if (gmtime_s(&local, &time) == 0)
        std::strftime(value, sizeof(value), "%m-%d %H:%M", &local);
    return value;
}

void ShareFields(const CabbirdUiServiceV1* ui, Context& c, const CommunityView& view, bool early = false) {
    if (!early && !view.joined && !view.remaining && view.synced) {
        const auto count = std::to_string(view.pending);
        const std::string_view args[]{count};
        DailyLine(ui, StringView(c.text.Format("share.backlog", "Resuming includes {0} unsent completed Kibo days. Empty days are skipped.", args)));
        if (view.deferredCases) {
            const auto cases=std::to_string(view.deferredCases);
            const std::string_view totals[]{cases};
            DailyLine(ui,StringView(c.text.Format("case.resume",
                "Resuming includes {0} verified restrictions from the last 30 days under your current settings. Backfills never trigger alerts.",totals)));
        }
    }
    if (!early) DailyLine(ui, StringView(c.text.Text("share.scope", "Kibo reports are grouped at 04:00 server time. Only days with new records are sent.")));
    DailyLine(ui, StringView(c.text.Text("share.fields", "Daily codes are derived locally from the region, character, game day and category. Only grouped counts and times are shared, without character numbers, names or coordinates.")));
    DailyLine(ui, StringView(c.text.Text("share.overworld", "Overworld totals include special sightings, respawns, all Kibo defeats seen and observation intervals.")));
    DailyLine(ui, StringView(c.text.Text("share.measurements", "Shares initial grades, crowns, six aptitudes, rainbow factors, home talent IDs, job score distributions and verified egg details. Training changes and old journal lookups are excluded.")));
}

// A separate confirmation never changes the user's automatic sharing choice.
// It is bound to the open player, client and game day and expires on a switch.
bool DrawEarlyConfirm(const CabbirdUiServiceV1* ui, Context& c) {
    if (c.earlyPrompt.empty()) return false;
    const auto view = ReadCommunity(c);
    if (view.epoch != c.earlyPromptEpoch || view.today != c.earlyPrompt || view.early ||
        !view.ready || !view.synced || !view.correctZone || view.damaged || view.earlyBlocked) {
        c.earlyPrompt.clear();
        return false;
    }
    const auto line = [&](const std::string& label) { DailyLine(ui, StringView(label)); };
    const auto client = ClientCaption(c);
    const std::string_view args[]{client, view.today};
    line(c.text.Format("early.title", "Send current Kibo counts for {0} · {1}?", args));
    const auto seen = std::to_string(view.counts[8][1] + view.counts[3][1] + view.counts[9][1]);
    const auto caught = std::to_string(view.counts[5][1] + view.counts[1][1]);
    const auto defeated = std::to_string(view.counts[7][1]);
    const auto title = c.text.Text("field.special", "Overworld · special");
    const std::string_view activity[]{title, seen, caught, defeated};
    line(c.text.Format("status.day_totals", "{0} · seen {1} · captured {2} · seen defeated {3}", activity));
    const auto ordinary = std::to_string(view.counts[7][0]);
    const std::string_view ordinaryArgs[]{ordinary};
    line(c.text.Format("field.ordinary", "Ordinary defeats {0}", ordinaryArgs));
    DrawExcludedDeaths(ui, c, view.excluded);
    if (view.matchedCaptures) {
        const auto count = std::to_string(view.matchedCaptures);
        const std::string_view values[]{count};
        line(c.text.Format("early.matched", "{0} confirmed catches matched to map sightings. Check the count before sending.", values));
    }
    line(c.text.Text("early.freeze", "Counting continues. With automatic sharing on, new activity updates this report after 04:00."));
    line(c.text.Text("early.once", "Only the Kibo totals will be sent. This does not change automatic sharing."));
    line(std::string(skd_share::Origin));
    ShareFields(ui, c, view, true);
    if (DailyButton(ui, c.text.Text("early.cancel", "Cancel and keep counting") + "##skd-early-cancel", false))
        c.earlyPrompt.clear();
    else if (view.busy) line(c.text.Text("share.sending", "Sending summary…"));
    else if (view.unsaved) line(c.text.Text("share.unsaved", "Could not save changes. Check available disk space and write access."));
    else if (DailyButton(ui, c.text.Text("early.confirm", "Send current Kibo totals") + "##skd-early-confirm", false)) {
        std::scoped_lock lock(c.mutex);
        if (RequestEarly(c, view.today, view.epoch, false)) c.earlyPrompt.clear();
    }
    return true;
}

void DrawEarly(const CabbirdUiServiceV1* ui, Context& c, const CommunityView& view) {
    if (!view.synced || !view.correctZone) return;
    const auto line = [&](const std::string& label) { DailyLine(ui, StringView(label)); };
    if (view.earlyCleared) {
        line(c.text.Text("early.deleted", "This shared day was deleted locally. Counting resumes at 04:00."));
        return;
    }
    if (view.earlySent) {
        const auto time = ShareTime(view.earlyAt, view.zone);
        const std::string_view args[]{view.today, time};
        line(c.text.Format("early.received", "Kibo totals for {0} confirmed at {1}. Counting continues.", args));
        line(c.text.Text("early.public", "Received. Public totals update after 04:00 next game day."));
        if (DailyButton(ui, c.text.Text("early.result", "View local journal") + "##skd-early-result", false))
            c.skdPage = 0;
        return;
    }
    if (view.earlyBusy) {
        line(c.text.Text("early.wait", "Sending Kibo totals. Counting continues…"));
        return;
    }
    if (view.earlyConflict || view.earlyLimit || view.earlySiteChanged) {
        line(view.earlyConflict ? c.text.Text("early.conflict", "A different report already exists. New records stay local.") :
            view.earlyLimit ? c.text.Text("early.large", "Today's report exceeds the upload limit. Kept locally.") :
                              c.text.Text("early.changed", "The site changed. This report stays local."));
        return;
    }
    if (view.early)
        line(view.earlyStatus == 422 ? c.text.Text("early.date", "The server declined this game day. Verify the date before retrying.") :
             c.text.Text("early.failed", "No receipt yet. Retry without duplicating counts."));
    if (view.busy || view.earlyBlocked || view.unsaved) return;
    if (view.earlyRetry > view.now) {
        const auto time = ShareTime(view.earlyRetry, view.zone);
        const std::string_view args[]{time};
        line(c.text.Format("share.retry", "Updates resume at {0}", args));
    } else if (!view.early) {
        if (DailyButton(ui, c.text.Text("early.open", "Send current Kibo totals…") + "##skd-early", false)) {
            c.earlyPrompt = view.today;
            c.earlyPromptEpoch = view.epoch;
        }
    } else if (DailyButton(ui, c.text.Text("early.retry", "Retry today's report") + "##skd-early-retry", false)) {
        std::scoped_lock lock(c.mutex);
        RequestEarly(c, view.today, view.epoch, true);
    }
}

void DrawSharingToggle(const CabbirdUiServiceV1* ui, Context& c) {
    if constexpr (!skd_share::Configured) return;
    std::string account;
    int enabled{};
    bool joined{};
    {
        std::scoped_lock lock(c.mutex);
        if (!SessionReady(c) || !skd_share::KnownClient(c.client)) return;
        account = c.account;
        enabled = ShareDraws(c);
        joined = Sharing(c);
    }
    if (!ui->checkbox) return;
    const auto label = c.text.Text("sharing.draw", "Share draws and memory openings for this character");
    const bool changed = ui->checkbox(ui->user, StringView(label), &enabled);
    DailyLine(ui, StringView(c.text.Text("sharing.draw_scope",
        "First sync and resuming include verified unsent draws, even below 50. Later batches start at 50. Openings settle at midnight. Grouped times, rewards and SSR intervals only.")));
    if (enabled && !joined)
        DailyLine(ui, StringView(c.text.Text("sharing.draw_off", "Automatic uploads are paused in Community.")));
    if (!changed) return;

    std::scoped_lock lock(c.mutex);
    if (account != c.account || !SessionReady(c)) return;
    const auto key = PlayerKey(c, account);
    if (enabled) c.drawGrants.insert(key);
    else c.drawGrants.erase(key);
    if (!QueueSettings(c) && enabled) {
        c.drawGrants.erase(key);
        return;
    }
    if (enabled && Sharing(c)) ResumeSharing(c);
    if (!enabled) ReleaseRestrictedBatch(c);
    c.drawDay.clear();
    ++c.shareEpoch;
    DismissBrowser(c);
    c.ranks.Reset();
    c.earlyRequested = false;
    c.manual = false;
    c.rewardRequest.reset();
    SavePlayer(c);
}

void DrawRewardUpload(const CabbirdUiServiceV1* ui, Context& c, RewardSource source) {
    if constexpr (!skd_share::Configured) return;
    const bool pulls = source == RewardSource::Pulls;
    std::uint64_t waiting{}, epoch{};
    bool started{}, busy{}, confirmed{}, error{}, sending{}, enabled{}, queued{};
    unsigned status{};
    {
        std::scoped_lock lock(c.mutex);
        if (!ShareReady(c) || !skd_share::KnownClient(c.client) || c.dayZone != c.clock.zone) return;
        const auto& queue = c.Queue(source);
        epoch = c.shareEpoch;
        waiting = queue.Waiting();
        queued = std::ranges::any_of(queue.days, [](const auto& pair) {
            const auto& entry=pair.second;
            return entry.Pending() && entry.goal>entry.acknowledged;
        });
        started = queue.started;
        enabled = Sharing(c) && ShareDraws(c);
        status = queue.lastStatus;
        busy = c.sending || c.earlyRequested || c.manual || c.rewardRequest || c.history.remaining ||
               c.settingsError || c.storageError || c.deleteStatus == 1 || c.community.limitedUntil > c.clock.Now();
        sending = c.rewardRequest == source || (c.rewardPost && c.rewardPost->source == source);
        error = std::ranges::any_of(queue.days, [](const auto& pair) {
            const auto& r = pair.second.receipt;
            return r.conflict || r.rejected || r.tooLarge;
        });
        confirmed = !waiting && started && !error;
    }
    const auto line = [&](const std::string& message) { DailyLine(ui, StringView(message)); };
    const auto value = std::to_string(waiting);
    const std::string_view args[]{value};
    if (!waiting && !started && !error) return;
    if (!enabled) line(pulls ?
        c.text.Format("reward.pull_manual", "Draws · {0} pending · automatic uploads off", args) :
        c.text.Format("reward.box_manual", "Memory openings · {0} pending · automatic uploads off", args));
    else if (pulls && queued) line(c.text.Format("reward.pull_queued", "Draws · {0} pending · upload queued", args));
    else if (pulls) line(started ?
        c.text.Format("reward.pull_count", "Draws · {0} new pulls · automatic batches from 50", args) :
        c.text.Format("reward.pull_first", "Draws · {0} verified pulls ready for the first upload", args));
    else line(c.text.Format("reward.box_count", "Memory openings · {0} pending · automatic after midnight", args));
    if (sending) return line(c.text.Text("share.sending", "Sending summary…"));
    if (error) line(c.text.Text("reward.error", "Some records were rejected and kept locally"));
    if (confirmed) return line(c.text.Text("reward.sent", "All synced results received"));
    if (!waiting || busy) return;
    if (status && status != 204) line(c.text.Text("reward.retry", "No confirmation yet. Retry uses the same report ID."));
    const auto button = pulls ? c.text.Text("reward.pull_send", "Upload pending draws now") :
                                c.text.Text("reward.box_send", "Upload pending memory openings now");
    if (DailyButton(ui, button + (pulls ? "##skd-pull-send" : "##skd-box-send"), false)) {
        std::scoped_lock lock(c.mutex);
        if (epoch != c.shareEpoch || !ShareReady(c) || c.sending || c.earlyRequested || c.rewardRequest) return;
        auto& queue = c.Queue(source);
        queue.Plan(source, c.ledger.date, true);
        for (auto& [_, entry] : queue.days)
            if (entry.Pending() && entry.receipt.failures && queue.lastStatus != 429)
                entry.receipt.next = 0;
        c.rewardRequest = source;
        SavePlayer(c);
    }
}

#include "rank_ui.hpp"

void DrawCommunity(const CabbirdUiServiceV1* ui, Context& c) {
    const auto view = ReadCommunity(c);
    const auto line = [&](const std::string& message) { DailyLine(ui, StringView(message)); };
    if constexpr (skd_share::Configured) {
        if (view.showRanks && DrawRanks(ui,c,view)) return;
        auto url = std::string(skd_share::Origin) + "/?lang=" + SiteLocale(c.text.Locale());
        if (skd_share::KnownClient(c.client)) url += "&region=" + c.client;
        if (HAS_UI_FIELD(ui, text_link)) {
            ui->text_link(ui->user, StringView(c.text.Text("share.open", "Open community statistics")), StringView(url));
        } else line(url);
    } else line(c.text.Text("share.no_site", "Local only. This build has no community website configured."));
    const auto leave = [&] {
        if (!view.joined || !DailyButton(ui, c.text.Text("share.leave", "Stop sharing") + "##skd-leave", false))
            return false;
        ChangeSharing(c, view, false);
        return true;
    };
    if (!view.ready) {
        if (DrawLoginIncident(ui,c)) return;
        if (leave()) return;
        line(c.text.Text("share.login", "Log in and let the inventory load before sharing."));
        return;
    }
    if constexpr (skd_share::Configured) {
        if (!view.showRanks && DrawRanks(ui,c,view)) return;
    } else {
        std::string owner;
        {
            std::scoped_lock lock(c.mutex);
            if(!SessionReady(c)||c.shareEpoch!=view.epoch)return;
            owner=PlayerKey(c,c.account);
            if(c.ranks.owner!=owner){c.ranks.Reset();c.ranks.owner=owner;}
        }
        if(DrawPanelPicker(ui,c,view,owner,false,false,RankMessage::Idle))return;
    }
    if (view.localOnly) DrawMissingJournal(ui, c);
    if (view.damaged) {
        line(c.text.Text("share.damaged", "Sharing paused. The saved summary could not be read. Your journal is intact."));
        return;
    }
    if (view.unsaved)
        line(c.text.Text("share.unsaved", "Could not save changes. Check available disk space and write access."));
    if (view.overflow)
        line(c.text.Text("share.limit", "A daily summary exceeds the sharing limit. Its counts stay local."));
    if (c.client.empty()) {
        if constexpr (skd_share::Configured)
            line(c.text.Text("share.no_client", "Sharing is off. The game client could not be verified."));
    } else if constexpr (skd_share::Configured) {
        const auto client = ClientCaption(c)+"  "+view.character;
        const std::string_view clientArgs[]{client};
        if (!view.synced)
            line(c.text.Text("share.unsynced", "Server time is unavailable. Uploads are paused."));
        else if (!view.correctZone)
            line(c.text.Text("share.clock", "Today's server day could not be verified. Its counts stay local."));
        if (view.remaining) {
            const auto count = std::to_string(view.remaining);
            const std::string_view pending[]{count};
            line(c.text.Format("past.reading", "Reading history · {0} days left", pending));
        }
        line(view.joined ? c.text.Format("share.on", "{0} · sharing for this character", clientArgs) :
                           c.text.Format("share.off", "{0} · sharing off for this character", clientArgs));
        if (leave()) return;
        if (DrawNoticeSettings(ui,c,view)) return;
        DrawEarly(ui, c, view);
        ui->separator(ui->user);
        DrawSharingToggle(ui, c);
        DrawRewardUpload(ui, c, RewardSource::Pulls);
        DrawRewardUpload(ui, c, RewardSource::Memories);
        ui->separator(ui->user);
        if (DrawSummary(ui, c)) return;
        if (view.joined) {
            line(c.text.Text("share.stop_info", "Pausing keeps your local journal. Resuming sends missed days. Received statistics remain online."));
        }
        if (view.lastAt != 0 && view.synced && (!view.early || view.lastDay != view.today)) {
            const auto when = ShareTime(view.lastAt, view.zone);
            const auto result = view.status == 204 ? c.text.Text("share.sent", "Updated") :
                view.status == 409 ? c.text.Text("share.blocked", "Version conflict") :
                view.status == 422 ? c.text.Text("share.rejected", "Report rejected, no more retries") :
                view.status == 429 ? c.text.Text("share.limited", "Rate limited") :
                                     c.text.Text("share.failed", "Failed");
            const std::string_view args[]{when, view.lastDay, result};
            line(c.text.Format("share.last", "Last attempt {0} · {1} report · {2}", args));
        }
        if (HAS_UI_FIELD(ui, text_link)) line(std::string(skd_share::Origin));
        if (view.joined && !view.remaining && view.synced) {
            const auto days = std::to_string(view.pending);
            const std::string_view args[]{days};
            line(c.text.Format("share.pending", "Completed days pending: {0}", args));
            if (view.conflict)
                line(c.text.Text("share.conflict", "A newer version may exist. The conflicting version will not be retried."));
            if (view.limitedUntil > view.now && view.synced && view.pending) {
                const auto time = ShareTime(view.limitedUntil, view.zone);
                const std::string_view retry[]{time};
                line(c.text.Format("share.retry", "Updates resume at {0}", retry));
            } else if (view.pending) {
                if (view.next > view.now && !view.busy) {
                    const auto eta = ShareTime(view.next, view.zone);
                    const std::string_view etaArgs[]{eta};
                    line(c.text.Format("share.schedule", "Scheduled for {0} server time", etaArgs));
                }
                if (view.busy) line(c.text.Text("share.sending", "Sending summary…"));
                else if (DailyButton(ui, c.text.Text("share.now", "Send now") + "##skd-send", false)) {
                    std::scoped_lock lock(c.mutex);
                    if (view.epoch == c.shareEpoch && Sharing(c) && ShareReady(c) && !c.sending) {
                        c.manual = true;
                        WakeCommunity(c);
                    }
                }
            }
            ShareFields(ui, c, view);
        } else if (!view.joined && !view.remaining && view.synced) {
            ShareFields(ui, c, view);
            if (DailyButton(ui, c.text.Text("share.join", "Agree and share") + "##skd-join", false)) {
                ChangeSharing(c, view, true);
                return;
            }
        }
    }
    ui->separator(ui->user);
    const std::array names{c.text.Text("source.unknown", "Unknown"), c.text.Text("source.wild", "Likely captured"),
        c.text.Text("source.egg", "Likely hatched"), c.text.Text("share.wild", "Unknown spawn time"),
        c.text.Text("source.other", "Other known source"), c.text.Text("source.caught", "Confirmed capture"),
        c.text.Text("source.hatched", "Confirmed hatch"), c.text.Text("share.defeats", "Seen defeated"),
        c.text.Text("share.first_wave", "Initial sightings"), c.text.Text("share.renewed", "Confirmed respawns")};
    for (const int source : {8, 9, 3, 5, 7, 6, 2, 4, 0}) {
        const auto ordinary = std::to_string(view.counts[source][0]), special = std::to_string(view.counts[source][1]);
        if (skd_share::Measured(source) || source == 7) {
            const std::string_view args[]{names[source], ordinary, special};
            line(c.text.Format("share.count", "{0} · {1} ordinary · {2} special", args));
        } else {
            const std::string_view args[]{names[source], special};
            line(c.text.Format("share.special", "{0} · {1} special", args));
        }
    }
    for (const int i : {1, 0}) {
        const auto graded = std::to_string(view.graded[i]), crowned = std::to_string(view.crowned[i]);
        const auto axes = std::to_string(view.axes[i]);
        const std::string_view args[]{graded, crowned, axes};
        line(i ? c.text.Format("share.graded", "Special captures · grade {0} · crown {1} · all six aptitudes {2}", args) :
                 c.text.Format("share.ordinary_graded", "Ordinary captures · grade {0} · crown {1} · all six aptitudes {2}", args));
    }
    for (const int i : {1, 0}) {
        const auto graded = std::to_string(view.hatchGrades[i]), crowned = std::to_string(view.hatchCrowns[i]);
        const auto axes = std::to_string(view.hatchAxes[i]);
        const std::string_view args[]{graded, crowned, axes};
        line(i ? c.text.Format("share.hatched", "Special hatches · grade {0} · crown {1} · all six aptitudes {2}", args) :
                 c.text.Format("share.ordinary_hatched", "Ordinary hatches · grade {0} · crown {1} · all six aptitudes {2}", args));
    }
    line(c.text.Text("share.note", "Defeats count witnessed deaths regardless of attacker. Releasing a Kibo does not remove its capture."));
}
