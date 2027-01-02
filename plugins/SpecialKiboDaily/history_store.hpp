#pragma once

// Numeric observations use the same units as the permanent panel.
inline skd_share::Comparisons::Six MeasuredSix(const CaptureEntry& entry){
    skd_share::Comparisons::Six values;
    if(!entry.hasSix)return values;
    for(std::size_t i=0;i<entry.six.size();++i){
        const auto [base,extra]=entry.six[i];
        if(!std::isfinite(base)||!std::isfinite(extra)||std::abs(base)>10000000.f||std::abs(extra)>10000000.f)return {};
        const auto multiplier=i==3?1.0:10000.0;
        values.push_back({std::llround(base*multiplier),std::llround(extra*multiplier)});
    }
    if(!skd_share::Comparisons::ValidSix(values))values.clear();
    return values;
}

// Never include the active account, inventory, encounters or object identifiers
// in a closed-day detail file. Row numbers are local to this one list.
void RememberNames(DailyRecords& day, const CaptureEntry& entry) {
    if (entry.talentNames.size() == entry.talentIds.size()) {
        for (std::size_t i{}; i < entry.talentIds.size(); ++i)
            if (skd_share::TalentId(entry.talentIds[i]) && !entry.talentNames[i].empty())
                day.talentLabels.try_emplace(entry.talentIds[i], entry.talentNames[i]);
    }
    if (entry.configId > 0 && !entry.speciesName.empty())
        day.speciesNames[entry.configId] = entry.speciesName;
    if (entry.initialFactor && *entry.initialFactor && !entry.initialFactorName.empty())
        day.factorNames[*entry.initialFactor] = entry.initialFactorName;
}

void SealDay(Context& c, const std::string& today, bool online) {
    const auto& date = c.ledger.date;
    auto& book = c.community;
    const bool baseline = c.ledger.baseline && c.normalBaseline && !c.importedBaseline;
    const bool details = !c.ledger.captures.empty() || !c.normalCaptures.empty() ||
        !c.eggCaptures.empty() || !c.unknownCaptures.empty();
    const bool recorded = !c.memories.empty() || (baseline && !c.clearSerial) || details || !book.totals.empty() ||
        c.ledger.total || c.ledger.normalKills || c.ledger.eliteKills || c.ledger.bossKills;
    const bool seal = recorded && skd_share::EligibleDay(date, today) && !c.history.days.contains(date);
    if (seal) {
        const bool verified = baseline && !c.LocalOnly(date) && c.dayZone != 99 &&
            skd_share::KnownClient(c.client) && !book.unreadable;
        book.Refresh(date, c.clock.Now(), verified ? c.dayZone : 99, true);
        if (const auto* early = book.Early(date); early && early->earlyOrigin != skd_share::Origin)
            book.reports.at(date).rejected = true;
        if (!verified && book.reports.contains(date)) book.reports.at(date).zone = 99;
    }
    skd_share::Comparisons comparisons;
    if (seal && baseline && !c.clearSerial && !book.unreadable) {
        skd_share::Comparisons::Genes genes;
        skd_share::Comparisons::Measurements measurements;
        std::map<std::uint64_t,int> levels;
        for(auto* list:{&c.ledger.captures,&c.normalCaptures,&c.eggCaptures}){
            for(const auto& item:*list){
                if(!item.initialSnapshot||!item.guid)continue;
                const auto it=book.observations.find(item.guid);
                if(it==book.observations.end()||it->second.group.species!=item.configId||
                   static_cast<unsigned>(it->second.group.special)!=item.special||
                   it->second.aptitude.levels!=item.initialAptitude.levels)continue;
                if(!item.initialGenes.empty())genes.emplace(item.guid,item.initialGenes);
                if(item.lv>0&&item.lv<=999)levels.emplace(item.guid,item.lv);
                if(auto values=MeasuredSix(item);!values.empty())measurements.emplace(item.guid,std::move(values));
            }
        }
        comparisons=skd_share::Comparisons::Freeze(book,genes,measurements,levels);
    }
    const auto excluded = book.excludedCounts;
    book.Roll(today, date, c.clock.Now(), online);
    auto closed = book.reports.extract(date);
    c.openings.Plan(skd_share::RewardSource::Memories, today);
    if (!seal) { c.memories.clear(); c.batches={}; return; }

    auto summary = std::make_shared<skd_share::DaySummary>();
    summary->comparisons = std::move(comparisons);
    summary->memories.swap(c.memories);
    summary->batches = std::exchange(c.batches, {});
    summary->excluded = excluded;
    summary->baseline = baseline;
    summary->exact = c.ledger.exact;
    summary->ordinary = {c.normalCaptures.size(), c.eggCaptures.size(), c.unknownCaptures.size()};
    summary->kills = {c.ledger.normalKills, c.ledger.eliteKills, c.ledger.bossKills};
    if (!closed.empty()) summary->report = std::move(closed.mapped());
    // Keep an empty personal day local. Login alone is not a wild sample.
    if (summary->report.totals.empty() && summary->report.draws.empty() &&
        !summary->report.sent) summary->report.zone = 99;
    summary->details = details;
    if (details) {
        auto snapshot = std::make_shared<DailyRecords>();
        snapshot->ledger.date = snapshot->normalDate = snapshot->eggDate = date;
        snapshot->ledger.exact = c.ledger.exact;
        snapshot->ledger.total = c.ledger.total;
        snapshot->ledger.captures.swap(c.ledger.captures);
        snapshot->normalCaptures.swap(c.normalCaptures);
        snapshot->eggCaptures.swap(c.eggCaptures);
        snapshot->unknownCaptures.swap(c.unknownCaptures);
        std::uint64_t number{};
        for (auto* list : {&snapshot->ledger.captures, &snapshot->normalCaptures,
                           &snapshot->eggCaptures, &snapshot->unknownCaptures})
            for (auto& entry : *list) {
                entry.guid = ++number;
                RememberNames(c, entry);
            }
        c.closing.emplace(date, std::move(snapshot));
    }
    c.history.Add(date, std::move(summary));
}

std::string HistoryPath(const std::string& key, const std::string& date = {}, bool details = false) {
    return "history-" + key + (date.empty() ? "" : "-" + date) + (details ? "-individuals.json" : ".json");
}


void ClearToday(DailyRecords& day) {
    auto& book = day.community;
    for (const auto& entry : day.unknownCaptures) day.normalSeen.insert(entry.guid);
    for (const auto& [guid, source] : day.pendingSources) day.normalSeen.insert(guid);
    day.memories.clear();
    day.batches={};
    day.pendingSources.clear();
    day.pendingEggs.clear();
    day.pendingHatchTimes.clear();
    day.pendingPlaces.clear();
    day.carried.clear();
    day.ledger.captures.clear();
    day.normalCaptures.clear();
    day.eggCaptures.clear();
    day.unknownCaptures.clear();
    day.ledger.total = day.ledger.normalKills = day.ledger.eliteKills = day.ledger.bossKills = 0;
    day.ledger.exact.fill(0);
    day.baselineCount = day.ledger.seen.size();
    book.observations.clear();
    book.ClearTimes();
    book.matchedCaptures = 0;
    book.totals.clear();
    book.ignoredWild = book.wild.size();
    book.ignoredDefeats = book.defeats.size();
    book.excluded.reset();
    book.excludedCounts = {};
    book.survey = {};
    if (book.Early(day.ledger.date)) {
        auto& report = book.reports.at(day.ledger.date);
        report.earlyCleared = report.rejected = true;
        report.totals.clear();
        report.field.reset();
        report.timing = {};
        report.draws.clear();
        report.focus.clear();
        report.pairs.clear();
    } else book.reports.erase(day.ledger.date);
    ++day.clearSerial;
}

bool DeleteHistory(Context& c, const std::string& player, const std::set<std::string>& dates) {
    std::scoped_lock lock(c.mutex);
    if (player.empty() || player != c.account || c.waiting || c.deleteStatus == 1 || c.history.remaining ||
        dates.empty() || !c.storage->remove || c.community.unreadable ||
        c.ledger.date != c.clock.Day()) return false;
    auto& history = c.history;
    for (const auto& date : dates) {
        if (date == c.ledger.date) continue;
        if (!history.days.contains(date) || !skd_share::EligibleDay(date, c.ledger.date)) return false;
    }
    if (std::ranges::any_of(history.batch, [&](const auto& d) { return dates.contains(d); })) {
        // The request may already be on the wire. Its old response must not
        // restore any deleted date. Surviving days keep their original keys.
        ++c.shareEpoch;
        c.manual = false;
        history.batch.clear();
        history.reserved = false;
        history.limit = skd_share::MaxDays;
    }
    for (const auto& date : dates) {
        history.drawExcluded.insert(date);
        c.pulls.days.erase(date);
        c.openings.days.erase(date);
        c.rewardRequest.reset();
        if (date == c.ledger.date) {
            if (const auto* early = c.community.Early(date)) {
                if (early->sent) history.sentDates.insert(date);
                ++c.shareEpoch;
                c.earlyRequested = false;
            }
            ClearToday(c);
            // A scan may already have seen an item while reading its
            // detailed attributes outside the lock. Keep that baseline too.
            for (const auto& [guid, special] : c.lastInventory)
                (special ? c.ledger.seen : c.normalSeen).insert(guid);
            c.hatching = {};
            history.clearDate = date;
            history.clearSerial = c.clearSerial;
            ++c.todayRevision;
            continue;
        }
        if (history.deliveries.at(date).sent) history.sentDates.insert(date);
        history.removing.insert(date);
        history.days.erase(date);
        history.deliveries.erase(date);
        history.additions.erase(date);
        c.closing.erase(date);
        c.community.reports.erase(date);
        if (c.detailDate == date) {
            c.detailDate.clear();
            c.detailRows.reset();
        }
    }
    ++history.revision;
    c.deleteStatus = 1;
    c.selectedCapture = c.selectedNormal = c.selectedEgg = 0;
    c.recordPage.fill(0);
    SavePlayer(c, 0);
    return true;
}

// All following operations run in Worker, or Lifecycle after it has drained.
// A little-endian length before the zlib stream bounds allocations even when
// a partial file or an unrelated payload is placed in plugin-state.
// Limit allocation even for a truncated payload claiming a plausible length.
bool ValidArchiveSize(std::size_t expanded, std::size_t packed) {
    return expanded && expanded <= kHistoryLimit && packed &&
        expanded <= 64u * 1024u + 512ull * packed;
}

std::string ArchiveBytes(std::string plain, int level = 9) {
    if (plain.empty() || plain.size() > kHistoryLimit) throw std::length_error("Daily history size");
    if (plain.size() <= 8) return plain;
    std::string bytes(plain.size(), '\0');
    bytes.replace(0, 4, "SKDZ");
    for (unsigned i = 0; i < 4; ++i) bytes[i + 4] = static_cast<char>(plain.size() >> (8 * i));
    mz_ulong size = static_cast<mz_ulong>(bytes.size() - 8);
    if (mz_compress2(reinterpret_cast<unsigned char*>(bytes.data() + 8), &size,
                    reinterpret_cast<const unsigned char*>(plain.data()),
                    static_cast<mz_ulong>(plain.size()), level) != MZ_OK) return plain;
    if (!ValidArchiveSize(plain.size(), size)) return plain;
    bytes.resize(size + 8);
    return bytes;
}

nlohmann::json ArchiveDocument(std::string_view bytes) {
    if (!bytes.starts_with("SKDZ")) return nlohmann::json::parse(bytes);
    if (bytes.size() < 9 || bytes.size() > kHistoryLimit) throw std::length_error("Daily history header");
    mz_ulong size{};
    for (unsigned i = 0; i < 4; ++i)
        size |= static_cast<mz_ulong>(static_cast<unsigned char>(bytes[i + 4])) << (8 * i);
    if (!ValidArchiveSize(size, bytes.size() - 8)) throw std::length_error("Daily history content");
    std::string plain(size, '\0');
    if (mz_uncompress(reinterpret_cast<unsigned char*>(plain.data()), &size,
                      reinterpret_cast<const unsigned char*>(bytes.data() + 8),
                      static_cast<mz_ulong>(bytes.size() - 8)) != MZ_OK || size != plain.size())
        throw std::runtime_error("Unreadable daily history");
    return nlohmann::json::parse(plain);
}

CabbirdStatusV1 RemoveArchive(Context& c, const std::string& path) {
    if (!c.storage->remove) return MakeStatus(CABBIRD_STATUS_V1_UNAVAILABLE);
    const auto erase = [&](const auto& file) {
        const auto status = c.storage->remove(c.storage->user, StringView(file));
        return status.code == CABBIRD_STATUS_V1_NOT_FOUND ? Ok() : status;
    };
    std::string head;
    const auto state = ReadState(c.storage, path, head);
    if (state == StateRead::Missing) return Ok();
    if (state == StateRead::Failed) return MakeStatus(CABBIRD_STATUS_V1_FAILED);
    if (head.starts_with('{') && head.size() < 256) {
        auto meta = nlohmann::json::parse(head, nullptr, false);
        if (meta.is_object() && meta.value("version", 0) == 2) {
            const auto size = meta.at("bytes").get<std::uint64_t>();
            const auto slot = meta.at("slot").get<unsigned>();
            if (size <= kStatePage || size > kHistoryLimit || slot > 1) return MakeStatus(CABBIRD_STATUS_V1_FAILED);
            for (std::size_t i{}; i < size; i += kStatePage) {
                const auto status = erase(SegmentPath(path, slot, i));
                if (!Succeeded(status)) return status;
            }
        }
    }
    return erase(path);
}

struct HistoryWrite {
    skd_share::History snapshot;
    DailyRecords::Segments indexParts{};
    std::map<std::string, std::shared_ptr<const DailyRecords>> details;
    bool published{};

    bool Take(AccountRecords& records, std::string_view scope) {
        auto& live = records.history;
        if (live.revision == live.saved) return true;
        if (!live.Prepare(scope)) return false;
        snapshot.revision = live.revision;
        snapshot.deliveries = live.deliveries;
        snapshot.batch = live.batch;
        snapshot.removing = live.removing;
        snapshot.sentDates = live.sentDates;
        snapshot.drawExcluded = live.drawExcluded;
        snapshot.clearDate = live.clearDate;
        snapshot.clearSerial = live.clearSerial;
        snapshot.limit = live.limit;
        indexParts = records.indexParts;
        for (const auto& date : live.additions) snapshot.days.emplace(date, live.days.at(date));
        details = records.closing;
        return true;
    }

    CabbirdStatusV1 Save(Context& c, const std::string& key, DailyRecords& journal) {
        if (!snapshot.revision) return Ok();
        for (const auto& [date, rows] : details) {
            DailyRecords::Segments parts{};
            auto bytes = nlohmann::json{{"version", 1}, {"day", date}, {"ledger", SerializeLedger(rows->ledger)},
                {"normal", SerializeCaptures(rows->normalCaptures, false, date)},
                {"unknown", SerializeCaptures(rows->unknownCaptures, false, date)},
                {"eggs", SerializeCaptures(rows->eggCaptures, true, date)}}.dump();
            const auto status = WritePlayer(c, HistoryPath(key, date, true), parts, ArchiveBytes(std::move(bytes)));
            if (!Succeeded(status)) return status;
        }
        for (const auto& [date, day] : snapshot.days) {
            DailyRecords::Segments parts{};
            const auto status = WritePlayer(c, HistoryPath(key, date), parts, ArchiveBytes(skd_share::SerializeDay(date, *day)));
            if (!Succeeded(status)) return status;
        }
        journal.archiveIndex = std::make_shared<const std::string>(snapshot.Index(c.client, journal.community));
        const auto status = WritePlayer(c, HistoryPath(key), indexParts, *journal.archiveIndex);
        published = Succeeded(status);
        return status;
    }

    bool Deleting() const { return !snapshot.removing.empty() || !snapshot.clearDate.empty(); }

    CabbirdStatusV1 Purge(Context& c, const std::string& key, const skd_share::Book& book) {
        if (!Deleting()) return Ok();
        for (const auto& date : snapshot.removing) {
            for (const bool detail : {false, true}) {
                const auto status = RemoveArchive(c, HistoryPath(key, date, detail));
                if (!Succeeded(status)) return status;
            }
        }
        // The old active file is no longer visible. Drop the transient
        // deletion intent, retaining only previously acknowledged dates.
        auto removing = std::exchange(snapshot.removing, {});
        auto clear = std::exchange(snapshot.clearDate, {});
        const auto serial = std::exchange(snapshot.clearSerial, 0u);
        const auto status = WritePlayer(c, HistoryPath(key), indexParts, snapshot.Index(c.client, book));
        snapshot.removing = std::move(removing);
        snapshot.clearDate = std::move(clear);
        snapshot.clearSerial = serial;
        return status;
    }

    void Done(AccountRecords& records, bool success) const {
        if (published) records.indexParts = indexParts;
        auto& live = records.history;
        if (Deleting() && live.removing == snapshot.removing && live.clearDate == snapshot.clearDate &&
            live.clearSerial == snapshot.clearSerial) {
            records.deleteStatus = success ? 2 : -1;
            if (success) {
                live.removing.clear();
                live.clearDate.clear();
                live.clearSerial = 0;
            }
        }
        if (!published || !success) return;
        live.saved = snapshot.revision;
        for (const auto& [date, day] : snapshot.days) {
            live.additions.erase(date);
            records.closing.erase(date);
        }
        if (live.saved == live.revision)
            for (auto& [date, delivery] : live.deliveries) delivery.durable = true;
    }
};

bool ReadHistory(Context& c, const std::string& key, AccountRecords& records) {
    auto& history = records.history;
    auto& book = records.community;
    std::string buffer;
    const auto path = HistoryPath(key);
    const auto state = ReadState(c.storage, path, buffer);
    if (state == StateRead::Failed) return false;
    const bool recover = state == StateRead::Missing && records.archiveIndex;
    if (state == StateRead::Present || recover) {
        // The separately published index always wins, including pending
        // deletions. A missing index can be rebuilt from the last journal.
        DailyRecords page;
        auto index = nlohmann::json::parse(recover ? *records.archiveIndex : buffer);
        if (!ReadSegments(c, path, page, index) || index.at("version") != 1 ||
            index.at("client") != c.client || !index.at("dates").is_object()) return false;
        records.indexParts = page.segments;
        for (const auto& [date, receipt] : index.at("dates").items())
            if (!skd_share::Date(date) || !history.RestoreDelivery(date, receipt)) return false;
        index.at("batch").get_to(history.batch);
        index.at("limit").get_to(history.limit);
        if (!history.limit || history.limit > skd_share::MaxDays || history.batch.size() > skd_share::MaxDays)
            return false;
        for (const auto& date : history.batch) if (!history.days.contains(date)) return false;
        if (skd_share::StoredOrigin(index.at("origin").get_ref<const std::string&>()) == book.origin) {
            index.at("lastDay").get_to(book.lastDay);
            index.at("lastAt").get_to(book.lastAt);
            index.at("lastStatus").get_to(book.lastStatus);
            index.at("limitedUntil").get_to(book.limitedUntil);
        }
        history.saved = history.revision = 1;
        if (recover) ++history.revision;
        else records.archiveIndex = std::make_shared<const std::string>(index.dump());
        if (index.contains("drawExcluded")) index.at("drawExcluded").get_to(history.drawExcluded);
        if (index.contains("sentDates")) index.at("sentDates").get_to(history.sentDates);
        if (index.contains("removing")) index.at("removing").get_to(history.removing);
        for (const auto& date : history.removing)
            if (!skd_share::Date(date) || history.days.contains(date)) return false;
        history.clearDate = index.value("clearDate", "");
        history.clearSerial = index.value("clearSerial", 0u);
        if (!history.removing.empty() || !history.clearDate.empty()) {
            if (history.clearDate == records.ledger.date && history.clearSerial > records.clearSerial)
                ClearToday(records);
            records.deleteStatus = 1;
            ++history.revision;
        }
    }
    // The earlier v2 prototype stored yesterday beside the active day.
    // Never discard a receipt or mint a new key when adopting that file.
    while (!book.reports.empty() && book.reports.begin()->first < records.ledger.date) {
        auto item = book.reports.extract(book.reports.begin());
        auto day = std::make_shared<skd_share::DaySummary>();
        day->report = std::move(item.mapped());
        day->baseline = day->report.zone != 99;
        history.Add(item.key(), std::move(day));
    }
    return true;
}

// The active file and the lightweight receipt index are already available
// to Game. Read a bounded number of compressed summaries per Worker turn.
// A corrupt day stays individually deletable without blocking the rest.
void ReadHistorySummary(Context& c, const std::string& player, const std::string& date) {
    const auto records = [&]() -> AccountRecords& {
        return player == c.account ? static_cast<AccountRecords&>(c) : c.inactive.at(player);
    };
    skd_share::Delivery receipt;
    {
        std::scoped_lock lock(c.mutex);
        receipt = records().history.deliveries.at(date);
    }
    std::shared_ptr<const skd_share::DaySummary> restored;
    try {
        const auto path = HistoryPath(PlayerKey(c, player), date);
        std::string buffer;
        if (ReadState(c.storage, path, buffer) == StateRead::Present) {
            DailyRecords page;
            auto document = ArchiveDocument(buffer);
            if (ReadSegments(c, path, page, document))
                restored = skd_share::ParseDay(date, document, skd_share::Receipt(receipt));
        }
    } catch (...) {}
    if (!restored) {
        LogPersistFailure(c, "closed daily summary", CABBIRD_STATUS_V1_FAILED, "read");
        auto damaged = std::make_shared<skd_share::DaySummary>();
        damaged->unreadable = true;
        restored = std::move(damaged);
    }
    std::scoped_lock lock(c.mutex);
    auto& history = records().history;
    if (restored->unreadable) {
        history.deliveries.at(date).unreadable = true;
        std::erase(history.batch, date);
    }
    history.days.at(date) = std::move(restored);
    --history.remaining;
}

void ReadHistoryDetail(Context& c, const std::string& player, const std::string& date) {
    std::shared_ptr<DailyRecords> result;
    try {
        const auto path = HistoryPath(PlayerKey(c, player), date, true);
        std::string bytes;
        if (ReadState(c.storage, path, bytes) == StateRead::Present) {
            auto rows = std::make_shared<DailyRecords>();
            DailyRecords unverified;
            auto doc = ArchiveDocument(bytes);
            if (ReadSegments(c, path, *rows, doc) && doc.at("version") == 1 && doc.at("day") == date &&
                LoadLedger(*rows, doc.at("ledger").get_ref<const std::string&>()) &&
                LoadNormalCaptures(*rows, doc.at("normal").get_ref<const std::string&>()) &&
                LoadEggCaptures(*rows, doc.at("eggs").get_ref<const std::string&>()) &&
                LoadNormalCaptures(unverified, doc.at("unknown").get_ref<const std::string&>()) &&
                rows->ledger.date == date && rows->normalDate == date && rows->eggDate == date &&
                unverified.normalDate == date) {
                rows->unknownCaptures = std::move(unverified.normalCaptures);
                result = std::move(rows);
            }
        }
    } catch (...) {}
    std::scoped_lock lock(c.mutex);
    if (c.account == player && c.detailDate == date) {
        c.detailError = !result;
        c.detailRows = std::move(result);
    }
}
