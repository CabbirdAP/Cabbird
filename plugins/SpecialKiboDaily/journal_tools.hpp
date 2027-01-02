#pragma once
// Stars426's #382 tools, adapted to the shared Azur Daily identity and live history.

inline std::vector<std::string> WishTokens(std::string text) {
    for (const auto* sep : {"\uFF0C", "\u3001", "\uFF1B"}) {
        const auto n = std::strlen(sep);
        for (auto at=text.find(sep); at!=text.npos; at=text.find(sep,at+1)) text.replace(at,n,",");
    }
    std::vector<std::string> result;
    constexpr std::string_view separators = ",;\t\r\n ";
    auto pos = text.find_first_not_of(separators);
    while (pos != text.npos) {
        const auto end = text.find_first_of(separators, pos);
        auto token = text.substr(pos,end-pos);
        if (std::ranges::find(result,token)==result.end()) result.emplace_back(std::move(token));
        if (end==text.npos) break;
        pos = text.find_first_not_of(separators,end);
    }
    return result;
}

inline void DrawWishes(const CabbirdUiServiceV1* ui, Context& c, const EncounterStats& stats) {
    DailyLine(ui, StringView(c.text.Text("summary.wish_label", "Species names or IDs, separated by commas")));
    auto save = [&] {
        c.wishPage = 0;
        std::scoped_lock lock(c.mutex);
        QueueSettings(c);
    };
    if (HAS_UI_FIELD(ui, input_text) &&
        ui->input_text(ui->user, StringView("##skd-summary-wishlist"), c.wishlistText.data(), c.wishlistText.size(), 0))
        save();
    if (c.wishlistText[0] && DailyButton(ui,c.text.Text("summary.wish_clear","Clear wishlist"),false)) {
        c.wishlistText.fill(0);
        save();
    }
    if (!c.wishlistText[0]) return;
    const auto terms = WishTokens(c.wishlistText.data());
    std::set<int> unique;
    std::vector<std::pair<int,std::string>> list;
    {
        std::scoped_lock lock(c.mutex);
        for (const auto& term : terms) {
            int id{};
            const auto [end, ec] = std::from_chars(term.data(),term.data()+term.size(),id);
            if (ec!=std::errc{} || end!=term.data()+term.size() || id<=0) {
                id = 0;
                for (const auto& [key,name] : c.speciesNames)
                    if (name.size()==term.size() && MatchSpecies(term,name,0)) { id=key; break; }
            }
            if (id && !unique.insert(id).second) continue;
            const auto it=c.speciesNames.find(id);
            list.emplace_back(id, it==c.speciesNames.end() ? term : it->second);
        }
    }
    constexpr std::size_t size = 10;
    if (cabbird::plugins::DrawPageControls(ui,c.text,list.size(),size,c.wishPage,"skd-wish")) return;
    const auto first = c.wishPage*size;
    for (auto i=first; i < (std::min)(list.size(),first+size); ++i) {
        const auto& [id,name] = list[i];
        const auto found=stats.species.find(id);
        const auto state=!id ? c.text.Text("summary.wish_unknown","Name not recognized. Try the species ID.") :
            found!=stats.species.end() && found->second.amounts[1] ? c.text.Text("summary.wish_caught","Caught today") :
            found!=stats.species.end() && found->second.amounts[0] ? c.text.Text("summary.wish_seen","Seen today") :
            c.text.Text("summary.wish_missing","Not seen today");
        const std::string_view args[]{name,state};
        DailyLine(ui,StringView(c.text.Format("summary.wish_line","{0} · {1}",args)));
    }
}

// Acquisition times use the local ledger's server-clock stamp. Discovery or
// hatch observations must never masquerade as a spawn time.
inline void ReadHighlights(Context& c) {
    auto& cache=c.highlights;
    using Kind=std::pair<int,unsigned>;
    std::map<Kind,std::string> today;
    std::vector<std::shared_ptr<const skd_share::DaySummary>> previous;
    {
        std::scoped_lock lock(c.mutex);
        if (cache.ready && cache.owner==c.account && cache.day==c.ledger.date &&
            cache.revision==c.todayRevision && cache.historyVersion==c.history.revision &&
            cache.entries==c.history.days.size()) return;
        cache = {};
        cache.owner=c.account;
        cache.day=c.ledger.date;
        cache.revision=c.todayRevision;
        cache.historyVersion=c.history.revision;
        cache.entries=c.history.days.size();
        for (const auto& entry : c.ledger.captures) {
            if (!entry.special || entry.special>5 || entry.configId<=0) continue;
            const auto& ts=entry.caughtAt;
            int hour{};
            if (ts.size()>=5 && ts[2]==':' && ts[0]>='0' && ts[0]<='2' && ts[1]>='0' && ts[1]<='9') {
                hour=(ts[0]-'0')*10+ts[1]-'0';
                if (hour<24) ++cache.times[hour/3];
            }
            today.try_emplace(Kind{entry.configId,entry.special},entry.speciesName);
        }
        for (const auto& [date,summary] : c.history.days) {
            if (date>=cache.day) continue;
            if (!summary || summary->unreadable) return;
            previous.push_back(summary);
        }
    }
    for (const auto& summary : previous) {
        if (today.empty()) break;
        for (const auto& [group,counts] : summary->report.totals)
            if (group.special && counts.amount>0 && !skd_share::EncounterSource(group.source) &&
                !skd_share::DefeatSource(group.source))
                today.erase({group.species,static_cast<unsigned>(group.special)});
    }
    for (const auto& [kind,name] : today)
        cache.first.push_back(SpeciesTitle(c,kind.first,name)+" · "+SpecialTypeText(c.text,kind.second));
    cache.ready=true;
}

inline void DrawHighlights(const CabbirdUiServiceV1* ui, Context& c, const EncounterStats& stats) {
    ReadHighlights(c);
    const auto& info=c.highlights;
    const auto line=[&](const std::string& text){ DailyLine(ui,StringView(text)); };
    const auto list=[&](const auto& values,const auto& label) {
        std::string names;
        for (const auto& value : values) {
            if (!names.empty()) names+=" · ";
            names+=value;
        }
        const auto count=std::to_string(values.size());
        label(count,names);
    };
    if (info.ready) list(info.first,[&](const auto& n,const auto& names) {
        const std::string_view args[]{n,names};
        line(c.text.Format("summary.first_today","New in local history · {0} · {1}",args));
    });
    else line(c.text.Text("summary.first_unavailable","Local history is incomplete. First records cannot be checked."));
    std::vector<std::string> missing;
    for (const auto& [id,row] : stats.species)
        if (id>0 && row.amounts[0]>row.amounts[1]) missing.push_back(SpeciesTitle(c,id,row.name));
    list(missing,[&](const auto& n,const auto& names) {
        const std::string_view args[]{n,names};
        line(c.text.Format("summary.missed","More sightings than catches · {0} species · {1}",args));
    });
    const auto peak=*std::ranges::max_element(info.times);
    if (!peak) return;
    ui->separator(ui->user);
    line(c.text.Text("status.hours_title","Special acquisitions by server time · 3-hour groups"));
    for (std::size_t i=0; i<info.times.size(); ++i) {
        if (!info.times[i]) continue;
        char label[24]{};
        std::snprintf(label,sizeof(label),"%02u:00-%02u:59", unsigned(i*3),unsigned(i*3+2));
        std::size_t total{};
        for (auto amount:info.times) total+=amount;
        const auto portion=std::to_string((info.times[i]*100+total/2)/total)+"%";
        const auto n=std::to_string(info.times[i]);
        const std::string_view args[]{label,portion,n};
        line(c.text.Format("status.hours_row","{0} {1} {2}",args));
    }
}

void DrawExports(const CabbirdUiServiceV1* ui,Context& c) {
    Context::Export job;
    std::string notice;
    bool ok{};
    int last{};
    skd_backup::Status restored{};
    {
        std::scoped_lock lock(c.mutex);
        if (c.waiting || c.exporting || c.ledger.date.empty()) return;
        job.owner=c.account;
        job.day=c.ledger.date;
        job.title=c.text.Text("window.title","Azur Daily")+"   "+job.day;
        const std::array<std::string,6> totals{
            std::to_string(c.ledger.total),std::to_string(c.normalCaptures.size()),
            std::to_string(c.eggCaptures.size()),std::to_string(c.ledger.normalKills),
            std::to_string(c.ledger.eliteKills),std::to_string(c.ledger.bossKills)};
        const std::string_view args[]{totals[0],totals[1],totals[2],totals[3],totals[4],totals[5]};
        job.message=c.text.Format("export.body","Special {0} · Regular catches {1} · Regular hatches {2}\nRegular foes {3} · Elite {4} · Boss {5}",args);
        auto& card=job.card;
        card.title=c.text.Text("window.title","Azur Daily");
        card.date=job.day;
        card.stats=totals;
        card.labels={c.text.Text("card.special","Special Kibos"),c.text.Text("card.caught","Regular catches"),
                     c.text.Text("card.eggs","Regular hatches"),c.text.Text("card.normal","Regular"),
                     c.text.Text("card.elite","Elite"),c.text.Text("card.boss","Boss")};
        card.variants=c.text.Text("card.types","Special variants");
        card.battle=c.text.Text("card.defeats","Defeats");
        card.note=c.text.Text("card.scope","Local records only. Special Kibos include hatches.");
        for (unsigned i=0;i<c.ledger.exact.size();++i) {
            card.names[i]=SpecialTypeText(c.text,i+1);
            card.amounts[i]=std::to_string(c.ledger.exact[i]);
            if (c.ledger.exact[i]) job.message+="\n"+card.names[i]+"   "+card.amounts[i];
        }
        last=c.exportKind;
        notice=c.exportNotice;
        ok=c.exportSuccess;
        job.missing=c.restoreCandidates;
        job.snapshot=c.restorePlan;
        restored=c.restoreState;
    }
    DailyLine(ui,StringView(job.message));
    JournalRow row(ui);
    const auto button=[&](const char* id,const char* fallback,int kind,bool first=false) {
        const auto caption=c.text.Text(id,fallback);
        row.Next(caption,first);
        if (DailyButton(ui,caption,false)) job.kind=kind;
    };
    button("export.json","Export JSON",1,true);
    button("export.csv","Export CSV",2);
    if (!c.stateDirectory.empty()) button("export.png","Save PNG and HTML",3);
    button("export.copy","Copy summary",7);
    button("export.archive","Save closed days",4,true);
    if (job.missing.empty()) button("export.check","Check missing files",5);
    else {
        button("export.confirm","Restore missing files",6);
        button("export.cancel","Cancel",8);
    }
    if (!c.stateDirectory.empty()) {
        if (restored==skd_backup::Status::Applied)
            DailyLine(ui,StringView(c.text.Text("backup.applied","Backup checked on reload. Current files were kept.")));
        if (restored==skd_backup::Status::Failed)
            DailyLine(ui,StringView(c.text.Text("backup.blocked","Restore interrupted. Check the latest backup and reload to retry.")));
        DailyLine(ui,StringView(c.text.Text("backup.scope",
            "Local backup for all characters, including draws and private activity. Keep it private. Restore fills gaps only.")));
        button("backup.save","Back up all records",9,true);
        if (job.snapshot.missing) {
            button("backup.confirm","Confirm restore on reload",11);
            button("export.cancel","Cancel",8);
        } else button("backup.preview","Check latest backup",10);
    }
    if (job.kind) {
        const bool copied=job.kind==7 && cabbird::plugins::CopyClipboardUtf8(job.title+"\n"+job.message);
        std::scoped_lock lock(c.mutex);
        if (job.owner!=c.account || c.waiting || job.day!=c.ledger.date) return;
        c.restoreCandidates.clear();
        c.restorePlan={};
        c.exportNotice.clear();
        if (job.kind==8) return;
        if (job.kind==7) {
            c.exportKind=7;
            c.exportSuccess=copied;
            c.exportNotice="-";
            return;
        }
        std::scoped_lock persist(c.persistMutex);
        if (c.persistStopping) return;
        if (job.kind==9) c.savePlayers.insert(job.owner);
        c.exportJob=std::move(job);
        SchedulePersistLocked(c,0);
        c.exporting=c.persistTask.id!=0;
        if (!c.exporting) { c.exportJob.reset(); c.exportSuccess=false; c.exportNotice="-"; }
        return;
    }
    if (notice.empty()) return;
    const std::string_view pos[]{notice};
    DailyLine(ui,StringView(!ok ? c.text.Text("export.failed","Could not complete the operation.") :
        last==11 ? c.text.Format("backup.queued","Reload to recover missing records from {0}",pos) :
        last==10 ? c.text.Format("backup.checked","Latest snapshot · missing / total  {0}",pos) :
        last==9 ? c.text.Format("backup.done","Saved to cabbird.special-kibo-daily-backups · {0} files",pos) :
        last==7 ? c.text.Text("export.copied","Copied") :
        last==6 ? c.text.Format("export.repaired","Restored {0} files. Reload the journal.",pos) :
        last==5 ? c.text.Format("export.preview","Missing files available to restore · {0}",pos) :
        last==4 ? c.text.Format("export.archived","Saved {0} files for this character",pos) :
        c.text.Format("export.saved","Saved · {0}",pos)));
}
