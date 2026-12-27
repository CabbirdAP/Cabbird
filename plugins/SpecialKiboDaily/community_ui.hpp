#pragma once

struct CommunityView {
    std::uint64_t epoch{}, historyRevision{};
    std::size_t remaining{};
    bool ready{}, joined{}, busy{}, damaged{}, unsaved{}, conflict{}, overflow{};
    bool synced{}, correctZone{};
    bool early{}, earlySent{}, earlyCleared{}, earlyConflict{}, earlyLimit{}, earlySiteChanged{};
    bool earlyBusy{}, earlyBlocked{};
    unsigned earlyStatus{};
    std::string today;
    std::int64_t earlyAt{}, earlyRetry{};
    int pending{}, zone{}, matchedCaptures{};
    std::int64_t now{}, next{};
    std::array<std::array<int, 2>, 10> counts{};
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
    view.joined = !c.waiting && !c.account.empty() && Sharing(c);
    view.synced = c.clock.Synced();
    view.correctZone = c.dayZone == c.clock.zone;
    view.zone = c.clock.zone;
    view.now = c.clock.Now();
    view.today = c.ledger.date;
    if (!view.ready) return view;
    const auto& book = c.community;
    view.damaged = book.unreadable.has_value();
    view.matchedCaptures = book.matchedCaptures;
    view.unsaved = c.storageError || c.settingsError;
    view.busy = c.sending || c.manual || c.earlyRequested;
    view.earlyBusy = c.earlyRequested || (c.sending && c.post && !c.post->earlyId.empty());
    view.earlyBlocked = c.deleteStatus == 1 || (c.clearSerial && book.totals.empty()) ||
        c.history.days.contains(view.today) || c.history.sentDates.contains(view.today) ||
        !skd_share::ValidTotals(book.totals);
    view.earlyRetry = book.limitedUntil;
    if (const auto* report = book.Early(view.today)) {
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
        c.manual = false;
        c.earlyRequested = false;
        if (join) {
            c.grants.insert(key);
            const bool wasOff = c.declined.erase(key) != 0;
            if (!QueueSettings(c)) {
                c.grants.erase(key);
                if (wasOff) c.declined.insert(key);
                return;
            }
            c.community.Join(c.ledger.date);
            if (c.clock.Synced() && c.dayZone == c.clock.zone)
                c.community.Refresh(c.ledger.date, c.clock.Now(), c.dayZone);
        } else {
            c.grants.erase(key);
            c.declined.insert(key);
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
        DailyLine(ui, StringView(c.text.Format("share.backlog", "Confirming sends {0} unsent days.", args)));
    }
    if (!early) DailyLine(ui, StringView(c.text.Text("share.scope", "Automatic sharing only sends completed days, grouped after 04:00 server time.")));
    DailyLine(ui, StringView(c.text.Text("share.fields", "Sends day, client, random daily ID, revision and counts by species, source and variant. No account, nickname, Kibo ID or coordinates.")));
    DailyLine(ui, StringView(c.text.Text("share.overworld", "Overworld totals include special sightings, respawns, all Kibo defeats seen and observation intervals.")));
    DailyLine(ui, StringView(c.text.Text("share.measurements", "Captures and hatches include initial grades, crowns, six aptitudes and rainbow factors. Hatches can include egg type and modifiers.")));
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
    line(c.text.Format("early.title", "Close {0} · {1} early?", args));
    const auto seen = std::to_string(view.counts[8][1] + view.counts[3][1] + view.counts[9][1]);
    const auto caught = std::to_string(view.counts[5][1] + view.counts[1][1]);
    const auto defeated = std::to_string(view.counts[7][1]);
    const auto title = c.text.Text("field.special", "Overworld · special");
    const std::string_view activity[]{title, seen, caught, defeated};
    line(c.text.Format("status.day_totals", "{0} · seen {1} · captured {2} · seen defeated {3}", activity));
    const auto ordinary = std::to_string(view.counts[7][0]);
    const std::string_view ordinaryArgs[]{ordinary};
    line(c.text.Format("field.ordinary", "Ordinary defeats {0}", ordinaryArgs));
    if (view.matchedCaptures) {
        const auto count = std::to_string(view.matchedCaptures);
        const std::string_view values[]{count};
        line(c.text.Format("early.matched", "{0} confirmed catches matched to map sightings. Check the count before sending.", values));
    }
    line(c.text.Text("early.freeze", "Confirming stops today's count until 04:00. Later events cannot be added, even if you need to retry."));
    line(c.text.Text("early.once", "Send today's totals once. Your automatic sharing choice stays the same."));
    line(std::string(skd_share::Origin));
    ShareFields(ui, c, view, true);
    if (DailyButton(ui, c.text.Text("early.cancel", "Cancel and keep counting") + "##skd-early-cancel", false))
        c.earlyPrompt.clear();
    else if (view.busy) line(c.text.Text("share.sending", "Sending summary…"));
    else if (view.unsaved) line(c.text.Text("share.unsaved", "Could not save changes. Check available disk space and write access."));
    else if (DailyButton(ui, c.text.Text("early.confirm", "Confirm close and send today") + "##skd-early-confirm", false)) {
        std::scoped_lock lock(c.mutex);
        if (RequestEarly(c, view.today, view.epoch, false)) c.earlyPrompt.clear();
    }
    return true;
}

void DrawEarly(const CabbirdUiServiceV1* ui, Context& c, const CommunityView& view) {
    if (!view.synced || !view.correctZone) return;
    const auto line = [&](const std::string& label) { DailyLine(ui, StringView(label)); };
    if (view.earlyCleared) {
        line(c.text.Text("early.deleted", "Today's closed journal was deleted. Counting resumes at 04:00."));
        return;
    }
    if (view.earlySent) {
        const auto time = ShareTime(view.earlyAt, view.zone);
        const std::string_view args[]{view.today, time};
        line(c.text.Format("early.received", "Server confirmed {0} at {1}. Counting resumes at 04:00.", args));
        line(c.text.Text("early.public", "Only totals from at least 5 anonymous reports can be made public."));
        if (DailyButton(ui, c.text.Text("early.result", "View my results") + "##skd-early-result", false))
            c.skdPage = 0;
        return;
    }
    if (view.earlyBusy) {
        line(c.text.Text("early.wait", "Today's count is closed. Waiting for server confirmation…"));
        return;
    }
    if (view.earlyConflict || view.earlyLimit || view.earlySiteChanged) {
        line(view.earlyConflict ? c.text.Text("early.conflict", "A different report already exists. Today's count is closed.") :
            view.earlyLimit ? c.text.Text("early.large", "Today's report exceeds the upload limit. Kept locally.") :
                              c.text.Text("early.changed", "The site changed. Today's closed report stays local."));
        return;
    }
    if (view.early)
        line(view.earlyStatus == 422 ? c.text.Text("early.date", "The server declined this game day. Verify the date before retrying.") :
             c.text.Text("early.failed", "No receipt yet. Today's count is closed. Retry sends the same report."));
    if (view.busy || view.earlyBlocked || view.unsaved) return;
    if (view.earlyRetry > view.now) {
        const auto time = ShareTime(view.earlyRetry, view.zone);
        const std::string_view args[]{time};
        line(c.text.Format("share.retry", "Updates resume at {0}", args));
    } else if (!view.early) {
        if (DailyButton(ui, c.text.Text("early.open", "Close and send today early…") + "##skd-early", false)) {
            c.earlyPrompt = view.today;
            c.earlyPromptEpoch = view.epoch;
        }
    } else if (DailyButton(ui, c.text.Text("early.retry", "Retry today's report") + "##skd-early-retry", false)) {
        std::scoped_lock lock(c.mutex);
        RequestEarly(c, view.today, view.epoch, true);
    }
}

void DrawCommunity(const CabbirdUiServiceV1* ui, Context& c) {
    const auto view = ReadCommunity(c);
    const auto line = [&](const std::string& message) { DailyLine(ui, StringView(message)); };
    if constexpr (skd_share::Configured) {
        const auto url = std::string(skd_share::Origin) + (c.client.empty() ? "/" : "/?region=" + c.client);
        line(url);
        if (HAS_UI_FIELD(ui, text_link)) {
            ui->text_link(ui->user, StringView(c.text.Text("share.open", "Open community statistics")), StringView(url));
        }
    } else line(c.text.Text("share.no_site", "Local only. This build has no community website configured."));
    const auto leave = [&] {
        if (!view.joined || !DailyButton(ui, c.text.Text("share.leave", "Stop sharing") + "##skd-leave", false))
            return false;
        ChangeSharing(c, view, false);
        return true;
    };
    if (!view.ready) {
        if (leave()) return;
        line(c.text.Text("share.login", "Log in and let the inventory load before sharing."));
        return;
    }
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
        const auto client = ClientCaption(c);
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
        DrawEarly(ui, c, view);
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
