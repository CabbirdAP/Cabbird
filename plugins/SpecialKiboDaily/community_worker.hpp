#pragma once

// Included with the plugin's private Context. State transitions that touch
// player data hold its mutex. Only scheduled Worker callbacks perform I/O.
bool QueueSettings(Context& c) {
    nlohmann::json state{{"labor", c.selectedLabor}};
    if (c.queryDays != 7) state["queryDays"] = c.queryDays;
    if (c.querySource != 3) state["querySource"] = c.querySource;
    if (c.memoryDays != -1) state["memoryDays"] = c.memoryDays;
    if (c.historyDays != 7) state["historyDays"] = c.historyDays;
    if (c.historySection) state["historySection"] = c.historySection;
    if (c.historyKind != -1) state["historyKind"] = c.historyKind;
    if (c.historySource) state["historySource"] = c.historySource;
    if (c.historySort) state["historySort"] = c.historySort;
    if (c.factorFilter) state["factorFilter"] = c.factorFilter;
    if (c.factorSpecies) state["factorSpecies"] = c.factorSpecies;
    if (c.factorQuery[0]) state["factorQuery"] = c.factorQuery.data();
    if (c.aptitudeFilter != -1) state["aptitudeFilter"] = c.aptitudeFilter;
    if (c.aptitudeQuery[0]) state["aptitudeQuery"] = c.aptitudeQuery.data();
    if (c.hatchEgg) state["hatchEgg"] = c.hatchEgg;
    if (c.hatchMask != -2) state["hatchMask"] = c.hatchMask;
    if (c.hatchSpecial != -1) state["hatchSpecial"] = c.hatchSpecial;
    if (c.eggQuery[0]) state["eggQuery"] = c.eggQuery.data();
    if (c.hatchQuery[0]) state["hatchQuery"] = c.hatchQuery.data();
    if (!c.declined.empty()) state["declined"] = c.declined;
    if (!c.grants.empty() || !c.drawGrants.empty()) {
        state["sharingScope"] = 3;
        state["destination"] = skd_share::Origin;
        state["sharing"] = c.grants;
        if (!c.drawGrants.empty()) state["shareDraws"] = c.drawGrants;
    }
    c.settingsError = !c.settings.Queue(state.dump());
    return !c.settingsError;
}

bool InventoryKnown(const DailyRecords& c) {
    return c.ledger.baseline && c.normalBaseline && !c.importedBaseline;
}

bool SessionReady(const Context& c) {
    return c.running.load() && !c.waiting && !c.account.empty() &&
        c.readyUntil > std::chrono::steady_clock::now() && c.ledger.date == c.clock.Day();
}

bool ShareReady(const Context& c) { return c.clock.Synced() && InventoryKnown(c) && SessionReady(c); }

bool ShareDraws(const Context& c) {
    return !c.account.empty() && c.drawGrants.contains(PlayerKey(c, c.account));
}

bool Sharing(const Context& c) {
    return skd_share::Configured && skd_share::KnownClient(c.client) &&
        !c.declined.contains(PlayerKey(c, c.account)) && c.grants.contains(PlayerKey(c, c.account)) &&
        c.community.origin == skd_share::Origin &&
        !c.community.joined.empty() && !c.community.unreadable;
}

// Explicit read-only queries have separate handles, rate limits and cache.
// Uploads may be disabled without making the public numbers unavailable.
bool SummaryAllowed(const Context& c) {
    return skd_share::Configured && skd_share::KnownClient(c.client) && c.clock.Synced() &&
        SessionReady(c) && (Sharing(c) || c.declined.contains(PlayerKey(c, c.account)) ||
            (!c.community.origin.empty() && c.community.joined.empty()));
}

void CABBIRD_CALL SummaryTask(void* raw, CabbirdGenerationHandleV1 task) noexcept;

bool ScheduleSummary(Context& c, std::uint32_t delay) {
    CabbirdGenerationHandleV1 scheduled{};
    if (!c.running || !Succeeded(c.scheduler->schedule(c.scheduler->user, delay, SummaryTask, &c, &scheduled)) ||
        !scheduled.id) return false;
    c.query.task = scheduled;
    return true;
}

void RequestSummary(Context& c, const skd_share::SummaryKey& selected, std::uint64_t epoch) {
    std::scoped_lock lock(c.mutex);
    auto& query = c.query;
    const auto now = GetTickCount64();
    if (!SummaryAllowed(c) || query.epoch != epoch || query.pending || !selected.Valid() ||
        selected.region != c.client || selected.today != c.ledger.date) return;
    std::erase_if(query.cache, [&](const auto& item) {
        return item.second.expires <= now || item.first.today != selected.today;
    });
    if (query.cache.contains(selected) || now < query.retry) return;
    query.armed = epoch;
    query.pending = selected;
    query.failed.reset();
    query.retry = now + 3000;
    if (!ScheduleSummary(c, 0)) query.failed = std::exchange(query.pending, {});
}

void CABBIRD_CALL SummaryTask(void* raw, CabbirdGenerationHandleV1 task) noexcept {
    auto& c = *static_cast<Context*>(raw);
    auto& query = c.query;
    std::optional<skd_share::Summary> result;
    try {
        bool start{};
        {
            std::scoped_lock lock(c.mutex);
            if (task.id != query.task.id || task.generation != query.task.generation || !query.pending) return;
            if (query.armed != query.epoch || !SummaryAllowed(c) ||
                query.pending->today != c.ledger.date) query.completed = 0;
            else if (!query.request) {
                query.request = std::make_unique<skd_share::Exchange>(query.armed);
                start = true;
            }
        }
        if (!query.completed) {
            if (start) {
                const auto path = query.pending->Path();
                if (path.empty() || !query.request->Fetch(path, query.epoch)) query.completed = 0;
            } else query.completed = query.request->Poll();
        }
    } catch (...) { query.completed = 0; }
    try {
        const bool done = query.completed && (!query.request || query.request->Close(0));
        if (done && *query.completed == 200 && query.request)
            result = skd_share::ParseSummary(*query.pending, query.request->Reply());
        std::scoped_lock lock(c.mutex);
        query.task = {};
        if (!done) {
            ScheduleSummary(c, 50);
            return;
        }
        if (query.armed == query.epoch && SummaryAllowed(c) && query.pending->today == c.ledger.date) {
            if (result) query.cache.insert_or_assign(*query.pending, std::move(*result));
            else {
                query.failed = query.pending;
                const auto delay = *query.completed == 429 && query.request ?
                    std::clamp(query.request->retryAfter, 10u, 86400u) : 5u;
                query.retry = GetTickCount64() + 1000ull * delay;
            }
        }
        query.request.reset();
        query.completed.reset();
        query.pending.reset();
    } catch (...) {}
}

void PauseSharing(Context& c) {
    c.community.survey.Tick(GetTickCount64(), false);
    ++c.shareEpoch;
    ++c.query.epoch;
    c.readyUntil = {};
    c.manual = false;
    c.rewardRequest.reset();
    c.earlyRequested = false;
}

// A manual snapshot does not change the player's automatic sharing setting.
// The live journal keeps accepting events while a snapshot is being sent.
const skd_share::Report* EarlyReady(const Context& c) {
    if (!c.earlyRequested || !ShareReady(c) || c.dayZone != c.clock.zone || c.storageError ||
        c.community.unreadable || c.community.limitedUntil > c.clock.Now()) return nullptr;
    const auto* report = c.community.Early(c.ledger.date);
    if (!report || (!report->draws.empty() && !ShareDraws(c)) || !report->durable || report->earlyCleared || report->earlyOrigin != skd_share::Origin ||
        report->sent || report->conflict || report->tooLarge || report->zone != c.clock.zone ||
        (report->earlyStatus == 429 && report->next > c.clock.Now())) return nullptr;
    return report;
}

// Called with the player lock. A death callback can precede the next scan,
// so refresh the exact final rows now and wait for a successful disk write.
bool RequestEarly(Context& c, const std::string& today, std::uint64_t epoch, bool retry) {
    if constexpr (!skd_share::Configured) return false;
    if (!skd_share::KnownClient(c.client) || epoch != c.shareEpoch ||
        !ShareReady(c) || c.ledger.date != today || c.dayZone != c.clock.zone ||
        c.earlyRequested || c.manual || c.sending || c.storageError || c.deleteStatus == 1 ||
        c.LocalOnly(today) || c.community.unreadable || c.history.days.contains(today) || c.history.sentDates.contains(today) ||
        c.community.limitedUntil > c.clock.Now()) return false;
    auto& book = c.community;
    const auto* previous = book.Early(today);
    const bool same = previous && !book.HasNewActivity(*previous);
    if (same) {
        if (!retry || previous->earlyCleared || previous->sent || previous->conflict || previous->tooLarge ||
            previous->earlyOrigin != skd_share::Origin || previous->zone != c.clock.zone ||
            (previous->earlyStatus == 429 && previous->next > c.clock.Now())) return false;
    } else {
        if (retry || book.totals.empty() || !skd_share::ValidTotals(book.totals)) return false;
        book.Refresh(today, c.clock.Now(), c.dayZone, true);
        const auto found = book.reports.find(today);
        if (found == book.reports.end() || found->second.sent || found->second.zone != c.clock.zone ||
            found->second.totals != book.totals || found->second.conflict || found->second.rejected) return false;
        auto& report = found->second;
        report.earlyOrigin = skd_share::Origin;
        report.revisable = true;
        report.durable = false;
        ++c.todayRevision;
        ++c.history.revision;
    }
    c.earlyRequested = true;
    SavePlayer(c);
    return true;
}

// A reply can race with 04:00 or a character switch. Only update an
// existing unchanged token. Never recreate a cleared day from its reply.
void FinishEarly(Context& c, const skd_share::Exchange& request, unsigned status) {
    const auto now = c.clock.Now();
    const auto revision = std::exchange(c.earlyRevision, 0);
    const auto apply = [&](AccountRecords& owner, const std::string& key) {
        auto& book = owner.community;
        if (auto it = book.reports.find(request.day); it != book.reports.end() &&
            it->second.id == request.earlyId && !it->second.earlyCleared) {
            auto& report = it->second;
            book.Finish(request.day, report, revision, status, now, request.retryAfter);
            report.earlyStatus = status;
            report.earlyAt = now;
            report.durable = false;
            if (&owner == &c) ++c.todayRevision;
        } else {
            const auto found = owner.history.deliveries.find(request.day);
            if (found == owner.history.deliveries.end() || found->second.id != request.earlyId) return false;
            auto& delivery = found->second;
            book.Finish(request.day, delivery, revision, status, now, request.retryAfter);
        }
        ++owner.history.revision;
        std::scoped_lock lock(c.persistMutex);
        c.savePlayers.insert(key);
        SchedulePersistLocked(c, 0);
        return true;
    };
    if (!apply(c, c.account))
        for (auto& [key, owner] : c.inactive) if (apply(owner, key)) break;
}

bool Pending(const Context& c, std::string_view day, const skd_share::Delivery& report) {
    if (const auto it = c.history.days.find(std::string(day)); it != c.history.days.end() &&
        it->second && ((it->second->report.totals.empty() && it->second->report.draws.empty()) ||
        (!it->second->report.draws.empty() && !ShareDraws(c)))) return false;
    return c.clock.Synced() && !report.unreadable && report.zone == c.clock.zone && !report.sent && !report.conflict &&
        !report.rejected && !report.tooLarge && skd_share::EligibleDay(day, c.ledger.date);
}

using DeliveryItem = std::pair<const std::string, skd_share::Delivery>;
const DeliveryItem* NextReport(const Context& c) {
    if (!Sharing(c) || !ShareReady(c) || c.storageError || c.history.remaining || c.history.saved != c.history.revision) return nullptr;
    const auto& book = c.community;
    const auto now = c.clock.Now();
    if (now < book.limitedUntil || (!c.manual && now < book.lastAt + 60)) return nullptr;
    const auto& history = c.history;
    for (const auto& item : history.deliveries) {
        const auto& [day, report] = item;
        if (!history.batch.empty() && day != history.batch.front()) continue;
        if (!report.durable || !Pending(c, day, report)) continue;
        if (!history.reserved && !c.manual && now < report.next) return nullptr;
        return &item;
    }
    return nullptr;
}

std::vector<skd_share::OutgoingDay> PickBatch(const Context& c) {
    std::vector<skd_share::OutgoingDay> entries;
    const auto& history = c.history;
    if (!history.batch.empty()) {
        for (const auto& date : history.batch) {
            const auto& receipt = history.deliveries.at(date);
            if (!receipt.durable || !Pending(c, date, receipt)) return {};
            entries.push_back({date, history.days.at(date), receipt});
        }
    } else {
        for (const auto& [date, receipt] : history.deliveries) {
            if (!receipt.durable || !Pending(c, date, receipt)) continue;
            entries.push_back({date, history.days.at(date), receipt});
            if (entries.size() >= history.limit) break;
        }
    }
    return entries;
}

using RewardSource = skd_share::RewardSource;

bool RewardAllowed(const Context& c, RewardSource source) {
    if (!ShareReady(c) || !skd_share::KnownClient(c.client) || c.dayZone != c.clock.zone ||
        c.settingsError || c.storageError || c.deleteStatus == 1 || c.community.unreadable || c.history.remaining ||
        c.community.limitedUntil > c.clock.Now()) return false;
    return c.rewardRequest ? *c.rewardRequest == source :
        Sharing(c) && ShareDraws(c) && c.clock.Now() >= c.community.lastAt + 60;
}

std::optional<RewardSource> NextRewards(Context& c) {
    for (auto source : {RewardSource::Pulls, RewardSource::Memories}) {
        if (!RewardAllowed(c, source)) continue;
        const auto& queue = c.Queue(source);
        const auto now = c.clock.Now();
        for (const auto& [date, entry] : queue.days)
            if (date <= c.ledger.date && queue.Ready(entry, c.dayZone, now)) return source;
    }
    return {};
}

void FinishRewards(Context& c, unsigned status, unsigned retryAfter) {
    auto batch = std::move(*c.rewardPost);
    c.rewardPost.reset();
    auto key = std::exchange(c.rewardOwner, {});
    const auto old = c.inactive.find(key);
    if (key != c.account && old == c.inactive.end()) return;
    auto& owner = key == c.account ? static_cast<AccountRecords&>(c) : old->second;
    auto& queue = owner.Queue(batch.source);
    queue.Finish(owner.community, batch, status, c.clock.Now(), retryAfter, owner.ledger.date);
    if (key == c.account && c.rewardRequest == batch.source) {
        const bool more = std::ranges::any_of(queue.days, [](const auto& pair) {
            const auto& pending = pair.second;
            return pending.Pending() && pending.goal > pending.acknowledged;
        });
        if (status != 204 || !more) c.rewardRequest.reset();
    }
    std::scoped_lock lock(c.persistMutex);
    c.savePlayers.insert(key);
    SchedulePersistLocked(c, 0);
}

void CABBIRD_CALL NetworkTask(void* raw, CabbirdGenerationHandleV1 task) noexcept;

void WakeCommunity(Context& c) {
    if constexpr (skd_share::Configured) {
        // Only continue an already requested exchange if a scheduler slot
        // was temporarily unavailable. Never start a query from a scan.
        if (c.query.pending && !c.query.task.id) ScheduleSummary(c, 50);
        if (c.networkTask.id || !c.running.load()) return;
        if (!c.sending && (c.earlyRequested ? !EarlyReady(c) : !NextReport(c) && !NextRewards(c))) return;
        CabbirdGenerationHandleV1 task{};
        const auto status = c.scheduler->schedule(c.scheduler->user, c.sending ? 100u : 0u, NetworkTask, &c, &task);
        if (Succeeded(status) && task.id) c.networkTask = task;
        else LogPersistFailure(c, "daily totals", status.code, "schedule");
    }
}

void CABBIRD_CALL NetworkTask(void* raw, CabbirdGenerationHandleV1 task) noexcept {
    auto& c = *static_cast<Context*>(raw);
    try {
        std::vector<skd_share::OutgoingDay> pending;
        std::optional<skd_share::Report> early;
        std::optional<skd_share::RewardBatch> rewards;
        std::string today;
        std::uint64_t epoch{};
        {
            std::scoped_lock lock(c.mutex);
            if (c.networkTask.id != task.id || c.networkTask.generation != task.generation) return;
            if (!c.post) {
                if (const auto* frozen = EarlyReady(c)) early = *frozen;
                else if (!c.earlyRequested) {
                    if (!c.rewardRequest && NextReport(c)) pending = PickBatch(c);
                    else if (const auto source = NextRewards(c))
                        rewards = c.Queue(*source).Pick(*source, c.ledger.date, c.dayZone, c.clock.Now());
                }
                if (!early && !rewards && pending.empty()) {
                    c.networkTask = {};
                    return;
                }
                epoch = c.shareEpoch.load();
                today = c.ledger.date;
            } else if (c.rewardPost) {
                if (c.post->epoch != c.shareEpoch || c.rewardOwner != c.account) c.completed = 0;
            } else if (c.post->earlyId.empty() &&
                       (c.post->epoch != c.shareEpoch || !ShareReady(c) || !Sharing(c))) c.completed = 0;
        }
        if (rewards) {
            auto& batch = *rewards;
            const auto& first = batch.parts.front();
            std::string body;
            if (batch.today)
                body = skd_share::Payload(c.client, today, batch.days.front().summary->report, nullptr, false, true);
            else {
                auto envelope = skd_share::Pack(c.client, today, batch.days);
                if (!envelope.dates.empty()) batch.parts.resize(envelope.dates.size());
                body = std::move(envelope.body);
            }
            batch.days.clear();
            const bool saved = c.settings.Flush();
            {
                std::scoped_lock lock(c.mutex);
                if (!saved || epoch != c.shareEpoch || c.ledger.date != today || !RewardAllowed(c, batch.source)) {
                    if (!saved) c.settingsError = true;
                    c.rewardRequest.reset();
                    c.networkTask = {};
                    return;
                }
                c.post = std::make_unique<skd_share::Exchange>(epoch, batch.parts.back().date,
                    batch.today ? first.id : std::string{});
                c.rewardOwner = c.account;
                c.rewardPost = std::move(batch);
                c.sending = true;
            }
            if (body.empty()) c.completed = 413;
            else if (!c.post->Begin(std::move(body), c.shareEpoch)) c.completed = 0;
        } else if (early) {
            auto body = skd_share::Payload(c.client, today, *early, nullptr, false, early->revisable);
            {
                std::scoped_lock lock(c.mutex);
                const auto* live = EarlyReady(c);
                if (!live || c.shareEpoch != epoch || c.ledger.date != today || live->id != early->id) {
                    c.networkTask = {};
                    return;
                }
                c.post = std::make_unique<skd_share::Exchange>(epoch, today, early->id);
                c.earlyRevision = early->revision;
                c.earlyRequested = false;
                c.sending = true;
            }
            if (body.empty()) c.completed = 413;
            else if (!c.post->Begin(std::move(body), c.shareEpoch)) c.completed = 0;
        } else if (!pending.empty()) {
            auto upload = skd_share::Pack(c.client, today, pending);
            {
                std::scoped_lock lock(c.mutex);
                auto& history = c.history;
                if (upload.dates.empty() || epoch != c.shareEpoch || !NextReport(c) ||
                    (!history.batch.empty() && history.batch != upload.dates)) {
                    c.networkTask = {};
                    return;
                }
                if (!history.reserved) {
                    // Publish the exact group and retry deadline before
                    // submitting a byte. A lost reply reuses every day key.
                    history.batch = std::move(upload.dates);
                    const auto next = c.clock.Now() + 60 + pending.front().receipt.Spread(60);
                    for (const auto& day : history.batch) history.deliveries.at(day).next = next;
                    history.reserved = true;
                    ++history.revision;
                    c.networkTask = {};
                    SavePlayer(c);
                    return;
                }
                c.post = std::make_unique<skd_share::Exchange>(epoch, upload.dates.back());
                history.reserved = false;
                c.sending = true;
                c.manual = false;
            }
            if (upload.body.empty()) c.completed = 413;
            else if (!c.settings.Flush()) {
                std::scoped_lock lock(c.mutex);
                c.settingsError = true;
                c.completed = 0;
            } else {
                {
                    std::scoped_lock lock(c.mutex);
                    if (epoch != c.shareEpoch || !ShareReady(c) || !Sharing(c) ||
                        !skd_share::EligibleDay(c.post->day, c.clock.Day())) c.completed = 0;
                }
                if (!c.completed && !c.post->Begin(std::move(upload.body), c.shareEpoch)) c.completed = 0;
            }
        } else if (!c.completed) c.completed = c.post->Poll();
    } catch (...) { c.completed = 0; }
    try {
        const bool done = c.completed && c.post && c.post->Close(0);
        std::scoped_lock lock(c.mutex);
        c.networkTask = {};
        if (done) {
            auto finished = std::move(c.post);
            c.sending = false;
            const auto status = *std::exchange(c.completed, {});
            if (c.rewardPost) {
                FinishRewards(c, status, finished->retryAfter);
            } else if (!finished->earlyId.empty()) {
                FinishEarly(c, *finished, status);
            } else if (finished->epoch == c.shareEpoch && Sharing(c)) {
                c.history.Finish(c.community, status, c.clock.Now(), finished->retryAfter);
                if (status == 204) c.settingsError = false;
                SavePlayer(c);
            }
        }
        if (c.sending) WakeCommunity(c);
    } catch (...) {}
}

// Lifecycle has drained all scheduled callbacks. Cancel the outstanding
// request locally, without initiating a final upload or waiting for a server.
bool StopCommunity(Context& c) {
    c.earlyRequested = false;
    ++c.shareEpoch;
    ++c.query.epoch;
    const auto read = std::exchange(c.query.task, {});
    if (read.id) c.scheduler->cancel(c.scheduler->user, read);
    const bool drained = !c.query.request || c.query.request->Close(200);
    if (drained) {
        c.query.request.reset();
        c.query.completed.reset();
        c.query.pending.reset();
    }
    const auto task = std::exchange(c.networkTask, {});
    if (task.id) c.scheduler->cancel(c.scheduler->user, task);
    if (c.post && !c.post->Close(200)) return false;
    c.post.reset();
    c.completed.reset();
    c.sending = false;
    return drained;
}
