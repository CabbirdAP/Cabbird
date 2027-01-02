#pragma once

std::string NoticeFile(const Context& c) { return "community-notices-"+c.client+".json"; }

void ReadNoticeStore(Context& c) noexcept {
    if (!skd_share::KnownClient(c.client)) return;
    auto& service=c.notices;
    try {
        std::string bytes;
        // A short-lived, explicit one-shot local test. Never ship this file.
        // It cannot contain a message, URL, player ID or a report.
        if (c.storage->remove) {
            const auto name="advisory-preview-"+c.client+".txt";
            std::array<std::uint8_t,10> digits{};
            std::size_t length=digits.size();
            if (Succeeded(c.storage->read(c.storage->user,StringView(name),{digits.data(),digits.size()},&length)) &&
                length==digits.size()) {
                const auto* first=reinterpret_cast<const char*>(digits.data());
                std::int64_t until{};
                const auto parsed=std::from_chars(first,first+length,until);
                const auto now=skd_share::Now();
                if (parsed.ec==std::errc{} && parsed.ptr==first+length && until>now && until<=now+900 &&
                    Succeeded(c.storage->remove(c.storage->user,StringView(name))))
                    service.localTestUntil=GetTickCount64()+static_cast<std::uint64_t>(until-now)*1000u;
            }
        }
        const auto path=NoticeFile(c);
        switch (ReadState(c.storage,path,bytes)) {
            case StateRead::Missing: return;
            case StateRead::Failed: service.unreadable=true; return;
            default: break;
        }
        DailyRecords page;
        auto doc=ArchiveDocument(bytes);
        if (!ReadSegments(c,path,page,doc) || doc.at("version")!=1 || doc.at("region")!=c.client) {
            service.unreadable=true;
            return;
        }
        c.noticeParts=page.segments;
        // Profiles from v1 lack the optional feature fields. All original
        // fields are still required. Never write defaults over a partial file.
        const auto& local = doc.at("local");
        for (const auto& raw : local.at("profiles")) {
            for (const auto* name : {"notices","alerts","categories","log","informed","zone","activity","cases"})
                if (!raw.contains(name)) throw std::invalid_argument("Incomplete activity profile");
            for (const auto& day : raw.at("activity"))
                for (const auto* name : {"first","last","flags","events"})
                    if (!day.contains(name)) throw std::invalid_argument("Incomplete activity day");
            for (const auto& item : raw.at("cases"))
                for (const auto* name : {"deadline","receipt","day","seen","retry","slot","start","term",
                                         "reason","context","attempts","categories","include","pending","sent"})
                    if (!item.contains(name)) throw std::invalid_argument("Incomplete notice");
        }
        if (!local.contains("lastAlert")) throw std::invalid_argument("Incomplete alert state");
        auto verified=local.get<skd_notice::Store>();
        for (const auto& [owner,p] : verified.profiles) {
            if (owner.empty() || !owner.starts_with(c.client+"-")) throw std::invalid_argument("Invalid profile scope");
            for (const auto& [date,day] : p.activity) {
                if (!skd_share::Date(date) || day.first<0 || day.first>=1440 || day.last<0 || day.last>=1440)
                    throw std::invalid_argument("Invalid activity interval");
                for (auto [m,k,a] : day.events)
                    if (m<0 || m>=1440 || k<0 || (k>11 && !skd_notice::KnownSignal(k)) || a<1 || a>8)
                        throw std::invalid_argument("Invalid activity");
                for (auto [k,bits] : day.signals)
                    if (!skd_notice::KnownSignal(k) || bits<1 || bits>3) throw std::invalid_argument("Invalid signal");
            }
            for (const auto& item : p.cases) {
                if (!skd_share::Date(item.day) || item.deadline.empty() || item.estimate<0 || item.estimate>5 || item.hold<0 || item.hold>4 || item.slot<0 || item.slot>7 ||
                    item.band<0 || item.band>4 || item.start < -1 || item.start>7 || item.reason<0 || item.reason>5 || item.term<0 || item.term>11 ||
                    item.context<0 || item.context>2 || (item.sent && item.pending))
                    throw std::invalid_argument("Invalid notice");
                std::set<int> seen;
                for (auto [k,bits] : item.signals)
                    if (!skd_notice::KnownSignal(k) || !seen.insert(k).second || bits<1 || bits>3)
                        throw std::invalid_argument("Invalid notice signal");
            }
        }
        service.data=std::move(verified);
        for (auto& [owner,p]:service.data.profiles) {
            // Upgrading a profile must never widen its previous sharing scope.
            if (!local.at("profiles").at(owner).contains("named") || !p.categories) p.named=false;
            // Legacy paused cases carry no resume marker. Only consider
            // unsent local records from the same destination and owner, and
            // wait for that player's explicit off -> on action.
            if (p.informed && (!p.notices || c.declined.contains(owner))) {
                const auto& source=local.at("profiles").at(owner).at("cases");
                for (std::size_t i=0;i<p.cases.size();++i) {
                    auto& item=p.cases[i];
                    if (!source.at(i).contains("deferred") && !item.pending && !item.sent &&
                        !item.attempts && skd_share::ValidId(item.receipt)) item.deferred=true;
                }
            }
            if (skd_share::StoredOrigin(doc.at("destination").get_ref<const std::string&>())!=skd_share::Origin) {
                p.informed=false;
                for (auto& item:p.cases) item.pending=item.deferred=false;
            }
            for (auto& item:p.cases)
                if (item.pending && (!skd_share::Date(item.day) || item.receipt.size()!=32 ||
                    item.receipt.find_first_not_of("0123456789abcdef")!=std::string::npos))
                    service.unreadable=true;
        }
    } catch (...) { service.unreadable=true; }
}

// Worker and the drained stop path are the only file writers. Save the
// random retry key before issuing any request, including after reconnect.
bool SaveNotices(Context& c) noexcept {
    auto& s=c.notices;
    try {
        unsigned revision{};
        skd_notice::Store local;
        {
            std::scoped_lock lock(c.mutex);
            if (s.unreadable || s.saved==s.version) return true;
            local=s.data;
            revision=s.version;
        }
        const nlohmann::json doc{{"version",1},{"region",c.client},{"destination",skd_share::Origin},{"local",local}};
        const auto status=WritePlayer(c,NoticeFile(c),c.noticeParts,ArchiveBytes(doc.dump(),1));
        std::scoped_lock lock(c.mutex);
        s.failed=!Succeeded(status);
        if (!s.failed) s.saved=revision;
        return !s.failed;
    } catch (...) {
        std::scoped_lock lock(c.mutex);
        s.failed=true;
        return false;
    }
}

void CABBIRD_CALL NoticeTask(void* raw,CabbirdGenerationHandleV1 task) noexcept;

// Called with the journal mutex held.
void WakeNotices(Context& c,std::uint32_t delay) {
    auto& s=c.notices;
    if (!c.running || s.unreadable || s.task.id || !c.scheduler) return;
    CabbirdGenerationHandleV1 task{};
    if (Succeeded(c.scheduler->schedule(c.scheduler->user,delay,NoticeTask,&c,&task))) s.task=task;
}
void NoticeChanged(Context& c) {
    ++c.notices.version;
    WakeNotices(c,0);
}
bool CaseAllowed(const Context& c,const std::string& owner,const skd_notice::Profile& p) {
    return skd_share::Configured && skd_share::KnownClient(c.client) && !c.notices.unreadable &&
        p.notices && !c.declined.contains(owner) &&
        ((!owner.starts_with(c.client+"-notice-") && std::ranges::none_of(p.cases,[&](const auto& e){return e.pending && e.include && !c.grants.contains(owner);})) || (owner.starts_with(c.client+"-notice-") && p.cases.size()==1 &&
         !p.cases.front().include && p.cases.front().signals.empty() &&
         owner==c.client+"-notice-"+p.cases.front().receipt));
}
void CancelNotices(Context& c,const std::string& owner) {
    ++c.notices.epoch;
    auto it=c.notices.data.profiles.find(owner);
    if (it==c.notices.data.profiles.end()) return;
    for (auto& item:it->second.cases) if (item.pending && !item.sent) {
        item.pending=false;
        item.deferred=true;
    }
    NoticeChanged(c);
}

// The server accepts the current civil date and 29 earlier dates. Retain
// older cases locally. Never infer a snapshot from activity recorded later.
bool DeferredNotice(const skd_notice::Incident& item, std::chrono::sys_days today) {
    const auto date=skd_share::Date(item.day);
    return item.deferred && !item.pending && !item.sent && skd_share::ValidId(item.receipt) &&
        date && *date<=today && *date>=today-std::chrono::days{29};
}

void ResumeNotices(Context& c,const std::string& owner) {
    auto& s=c.notices;
    const auto p=s.data.profiles.find(owner);
    if (!c.clock.Synced() || c.waiting || c.account.empty() || owner!=PlayerKey(c,c.account) ||
        p==s.data.profiles.end() || !CaseAllowed(c,owner,p->second)) return;
    const auto today=skd_share::Date(c.clock.CivilDay());
    if (!today) return;
    bool changed=false;
    auto& profile=p->second;
    for (auto& item:profile.cases) {
        if (!DeferredNotice(item,*today)) continue;
        if (!profile.categories || !profile.log) {
            item.include=false;
            item.categories={};
        }
        if (!item.include || !profile.named) item.signals.clear();
        item.pending=true;
        changed=true;
    }
    if (changed) NoticeChanged(c);
}

#include "activity_worker.hpp"
#include "advisory_worker.hpp"

// Called with the journal locked, or after all callbacks have drained.
// Use the last verified minute, never the next account's clock or day.
void EndActivity(Context& c) {
    auto& s = c.notices;
    const auto pos = s.data.profiles.find(s.live);
    if (!s.unreadable && pos != s.data.profiles.end() && pos->second.reviewed && pos->second.log &&
        s.lastMinute >= 0 && pos->second.activity.contains(s.liveDay)) {
        auto& day = pos->second.activity.at(s.liveDay);
        MarkActivity(day, s.lastMinute, 0, 8);
        ++s.version;
    }
    s.live.clear();
    s.session = 0;
    s.drillExpiry = 0;
    s.pollDue = false;
    s.modulesLive = {};
}

// New observations have their own transport. A delayed HTTP response from
// an older receipt cannot hold the fresh item behind it. If a five-minute
// window expires in flight the other lane must still skip that receipt.
void AdvanceNotice(Context& c,bool urgent,bool saved,std::int64_t now) {
    auto& s=c.notices;
    auto& lane=urgent ? s.urgent : s.history;
    const auto& other=urgent ? s.history : s.urgent;
    std::string body;
    {
        std::scoped_lock lock(c.mutex);
        if (saved && s.saved==s.version && !lane.post && c.running && (urgent || !s.urgent.post)) {
            for (const auto& [owner,p]:s.data.profiles) {
                if (!CaseAllowed(c,owner,p)) continue;
                for (const auto& item:p.cases) {
                    if (!item.pending || item.sent || item.retry>now || item.Recent(now)!=urgent ||
                        (other.post && other.receipt==item.receipt)) continue;
                    body=item.Body(c.client,now);
                    lane.posting=owner;
                    lane.receipt=item.receipt;
                    lane.post=std::make_unique<skd_share::Exchange>(s.epoch.load());
                    break;
                }
                if (lane.post) break;
            }
        }
    }
    if (lane.post) {
        if (lane.post->epoch!=s.epoch) lane.response=0;
        else if (!body.empty()) {
            if (!c.settings.Flush() || !lane.post->BeginNotice(std::move(body),s.epoch)) lane.response=0;
        } else if (!lane.response) lane.response=lane.post->Poll();
        if (lane.response && lane.post->Close(0)) {
            std::scoped_lock lock(c.mutex);
            const auto status=*lane.response;
            auto it=s.data.profiles.find(lane.posting);
            if (it!=s.data.profiles.end()) {
                for (auto& item:it->second.cases) if (item.receipt==lane.receipt && item.pending) {
                    item.sent=status==204;
                    item.pending=!item.sent && status!=400 && status!=422 && status!=413 &&
                        now-item.seen<29*86400 && CaseAllowed(c,lane.posting,it->second);
                    if (!item.pending) item.deferred=false;
                    if (item.pending) {
                        ++item.attempts;
                        const auto backoff=(std::min)(3600u,5u << std::clamp(item.attempts,0,10));
                        item.retry=now+(status==429 ? std::clamp(lane.post->retryAfter,30u,86400u) : backoff);
                    }
                    ++s.version;
                    break;
                }
            }
            lane.post.reset();
            lane.response.reset();
        }
    }
}

void CABBIRD_CALL NoticeTask(void* raw,CabbirdGenerationHandleV1 task) noexcept {
    auto& c=*static_cast<Context*>(raw);
    std::scoped_lock transport(c.noticeTransportMutex);
    auto& s=c.notices;
    try {
        {
            std::scoped_lock lock(c.mutex);
            if (task.id!=s.task.id || task.generation!=s.task.generation || !c.running) return;
        }
        const bool saved=SaveNotices(c);
        const auto now=skd_share::Now();
        AdvanceNotice(c,true,saved,now);
        AdvanceNotice(c,false,saved,now);
        if (!s.urgent.post) PollActivity(c);
        std::scoped_lock lock(c.mutex);
        s.task={};
        if (s.urgent.post || s.history.post) WakeNotices(c,50);
        else if (s.saved!=s.version) WakeNotices(c,saved ? 0u : 5000u);
        // Long backoffs are checked by the normal Game poll. Keeping the
        // scheduler slot free lets a different incident go out immediately.
    } catch (...) {
        std::scoped_lock lock(c.mutex);
        s.task={};
        s.failed=true;
        if (s.urgent.post) s.urgent.response=0;
        if (s.history.post) s.history.response=0;
        WakeNotices(c,5000);
    }
}

bool StopNotices(Context& c) {
    std::scoped_lock transport(c.noticeTransportMutex);
    EndActivity(c);
    auto& s=c.notices;
    ++s.epoch;
    auto task=std::exchange(s.task,{});
    if (task.id) c.scheduler->cancel(c.scheduler->user,task);
    bool released=StopAdvisory(c);
    for (auto* lane:{&s.urgent,&s.history}) {
        if (lane->post && !lane->post->Close(200)) released=false;
        else {
            lane->post.reset();
            lane->response.reset();
        }
    }
    if (s.ipc && c.panelEndpoint.id) {
        const auto status=s.ipc->unregister_endpoint(s.ipc->user,c.panelEndpoint);
        if (Succeeded(status) || status.code==CABBIRD_STATUS_V1_NOT_FOUND) c.panelEndpoint={};
        else released=false;
    }
    if (s.ipc && s.endpoint.id) {
        auto status=s.ipc->unregister_endpoint(s.ipc->user,s.endpoint);
        if (Succeeded(status) || status.code==CABBIRD_STATUS_V1_NOT_FOUND) s.endpoint={};
        else released=false;
    }
    return SaveNotices(c) && released;
}

CabbirdStatusV1 CABBIRD_CALL ReadSkillActivity(void* raw,const CabbirdIpcRequestContextV1* sender,
    CabbirdByteSpanV1 input,CabbirdMutableByteSpanV1 output,std::size_t* size) noexcept {
    using Report=cabbird::plugins::activity::Report;
    if (!sender || sender->struct_size<sizeof(*sender) || !sender->caller_plugin_id.data ||
        std::string_view(sender->caller_plugin_id.data,sender->caller_plugin_id.size)!="mayuzumi.kibo-skill-auto" ||
        !size || !input.data || input.size!=sizeof(Report) || !output.data || output.size<1)
        return MakeStatus(CABBIRD_STATUS_V1_INVALID_ARGUMENT);
    try {
        Report message{};
        std::memcpy(&message,input.data,sizeof(message));
        *size=1;
        output.data[0]=1;
        auto& c=*static_cast<Context*>(raw);
        auto& s=c.notices;
        std::scoped_lock lock(c.mutex);
        // No response leaks the player's journal or sharing preference.
        if (!SessionReady(c) || s.unreadable || s.live.empty() || s.lastMinute<0 ||
            c.account!=std::to_string(message.player)+"-"+std::to_string(message.display) ||
            PlayerKey(c,c.account)!=s.live || c.clock.CivilDay()!=s.liveDay) return Ok();
        auto& profile=s.data.profiles.at(s.live);
        if (!profile.Observing() || !profile.informed || !profile.activity.contains(s.liveDay)) return Ok();
        auto& activity=profile.activity.at(s.liveDay);
        const auto before=activity.events.size();
        const auto wall=c.clock.Wall();
        const int minute=60*wall.wHour+wall.wMinute;
        for (int i=0;i<4;++i) {
            const unsigned flag=1u<<i;
            if ((s.enabled^message.enabled)&flag) MarkActivity(activity,minute,8+i,(message.enabled&flag) ? 1 : 3);
            if (message.used&flag) MarkActivity(activity,minute,8+i,2);
        }
        s.enabled=message.enabled;
        if (before!=activity.events.size()) NoticeChanged(c);
        return Ok();
    } catch (...) {return MakeStatus(CABBIRD_STATUS_V1_FAILED);}
}

void NoticeSession(Context& c,bool swept) {
    if (!skd_share::KnownClient(c.client)) return;
    skd_share::SummaryKey summary;
    std::uint64_t epoch{};
    bool preview{};
    {
        std::scoped_lock lock(c.mutex);
        auto& s=c.notices;
        if (s.unreadable || !SessionReady(c) || !c.clock.Synced()) { EndActivity(c); return; }
        const auto owner=PlayerKey(c,c.account);
        auto& p=s.data.profiles[owner];
        const auto day=c.clock.CivilDay();
        const auto wall=c.clock.Wall();
        const int minute=wall.wHour*60+wall.wMinute;
        const bool fresh=s.live!=owner || s.liveDay!=day || !s.session;
        if (fresh) {
            EndActivity(c);
            s.lastPage = -1;
            // An opaque, transient generation changes even when switching
            // between two accounts within the same clock tick.
            static std::atomic<std::uint64_t> sequence{GetTickCount64() << 16};
            s.session = ++sequence;
        }
        p.zone=c.clock.zone;
        if (p.Observing() && (fresh || minute!=s.lastMinute || swept || !p.activity.contains(day))) {
            while (p.activity.size()>=30 && !p.activity.contains(day)) p.activity.erase(p.activity.begin());
            auto& value=p.activity[day];
            const auto count=value.events.size();
            value.detailed=p.reviewed;
            if (value.detailed && value.events.empty()) value.first=minute;
            if (fresh) {
                s.enabled=0;
                MarkActivity(value,minute,0,6);
                MarkActivity(value,minute,skd_notice::Code(skd_notice::daily),1);
                s.modulesLive[skd_notice::daily - 1].present = true;
            }
            if (value.detailed) value.last=minute;
            if (swept) MarkActivity(value,minute,skd_notice::Code(skd_notice::daily,2),2);
            if (count!=value.events.size() || (minute%5==0 && minute!=s.lastMinute)) NoticeChanged(c);
            else if (minute!=s.lastMinute) ++s.version;
        }
        s.live=owner;
        s.liveDay=day;
        s.lastMinute=minute;
        if (p.Observing() && s.ipc && s.ipc->invoke && p.activity.contains(day)) {
            s.pollDue = true;
            WakeNotices(c,0);
        }
        const auto tick=GetTickCount64();
        if (s.localTestUntil>tick && PulseAllowed(c)) {
            s.localTestUntil=0;
            s.testState=1;
            s.testDeadline=tick+60000;
            s.testCooldown=tick+10000;
        }
        if (s.testState==1 && s.testDeadline<=tick) s.testState=-1;
        preview=s.testState==1;
        if (!PulseAllowed(c) || !SummaryAllowed(c)) return;
        const bool fallback=NeedAdvisoryPoll(c,tick);
        if (preview || (fallback && tick>=s.nextRead)) {
            if (c.query.pending || c.query.retry>tick) return;
            if (!preview) s.nextRead=tick+PulseDelay(s.session);
            summary={c.client,c.ledger.date,7,14};
            epoch=c.query.epoch.load();
        }
    }
    if (epoch) RequestSummary(c,summary,epoch,true,preview);
}

std::optional<skd_notice::Signal> NoticeFromPage(rt::Runtime& r) {
    constexpr auto ui="Azur.Gameplay.UI.UIManager";
    const auto* shown=r.TryMethod(ui,"IsPageOpeningOrOpened","System.Boolean",{"System.String"},true);
    if (!shown) return {};
    for (auto caption:{"pageNetCommonTip","pageCommonTip"}) {
        auto* name=r.String(caption);
        if (!r.Value<bool>(r.Invoke(shown,nullptr,{name}))) continue;
        auto* page=r.Invoke(r.Method(ui,"GetPage","Azur.Gameplay.UI.Page",{"System.String"},true),nullptr,{name});
        if (!page) continue;
        auto* options=r.GetProperty(page,"options","Azur.Gameplay.UI.UIOptions");
        if (!options || r.TypeName(options)!="Lens.Gameplay.UI.PageCommonTipParams") continue;
        auto* message=r.Read<rt::Object*>(options,"txtContent","System.String");
        if (message) if (auto text=r.ReadString(message))
            if (auto signal=skd_notice::Parse(*text)) return signal;
    }
    return {};
}

// An event pseudonym, scoped to this destination, region and official end.
// Exclude the observation time, remaining duration, language and device.
std::string IncidentKey(const Context& c,const skd_notice::Signal& signal) {
    auto end=signal.deadline;
    if (end.size()==12) end+="00";
    auto input="cabbird/notice/v2/"+std::string(skd_share::IncidentNamespace)+"/"+c.client+"/"+signal.uid+"/"+end;
    std::array<UCHAR,32> digest{};
    if (!BCRYPT_SUCCESS(BCryptHash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,
        reinterpret_cast<PUCHAR>(input.data()),static_cast<ULONG>(input.size()),digest.data(),32))) return {};
    return skd_share::HexId(digest.data());
}

bool RegisterNotice(Context& c,const skd_notice::Signal& signal,const std::string& key,GameClock clock) {
    auto& service=c.notices;
    if (service.unreadable || !skd_share::KnownClient(c.client)) return false;
    const auto receipt=IncidentKey(c,signal);
    if (receipt.empty()) return false;
    const auto isolated=c.client+"-notice-"+receipt;
    std::string owner;
    for (const auto& [name,p]:service.data.profiles) {
        if (!name.starts_with(c.client+"-") || name.starts_with(c.client+"-notice-") ||
            !name.ends_with("-"+signal.uid)) continue;
        if (!owner.empty()) return false;
        owner=name;
    }
    if (!key.empty() && PlayerKey(c,key)!=owner) return false;
    const bool login=key.empty() || !SessionReady(c);
    if (service.data.profiles.contains(isolated)) owner=isolated;
    // A local profile may exist before the first Community page visit.
    // During login use the same visible, cancellable event-only disclosure
    // as for a missing profile. Never widen a saved opt-out or resend a case.
    if (key.empty() && !owner.empty() && owner!=isolated) {
        const auto& prior=service.data.profiles.at(owner);
        if ((!prior.informed || !c.grants.contains(owner)) && prior.notices &&
            !c.declined.contains(owner) && std::ranges::none_of(prior.cases,[&](const auto& e){ return e.receipt==receipt || e.deadline==signal.deadline; }))
            owner.clear();
    }
    const bool unbound=owner.empty();
    if (unbound) {
        if (!key.empty()) return false;
        for (const auto& id:c.declined)
            if (id.starts_with(c.client+"-") && id.ends_with("-"+signal.uid)) return false;
        owner=isolated;
    }
    const auto existing=service.data.profiles.find(owner);
    if (!clock.Synced()) {
        const int zone=unbound ? 8 : existing->second.zone;
        if (zone < -12 || zone>14) return false;
        clock={GameClock::Mono::now(),static_cast<double>(skd_share::Now()),zone};
    }
    const auto show=[&](const skd_notice::Incident& item) {
        if (!login) return;
        service.loginOwner=owner;
        service.loginPreview=item;
        service.loginUnbound=unbound;
    };
    if (!unbound) for (const auto& prior:existing->second.cases)
        if (prior.receipt==receipt || prior.deadline==signal.deadline ||
            (signal.deadline!="permanent" && skd_notice::WallStamp(prior.deadline)==skd_notice::WallStamp(signal.deadline))) {
            show(prior);
            return false;
        }
    skd_notice::Incident item;
    item.day=clock.CivilDay();
    item.slot=clock.Wall().wHour/3;
    item.context=login ? 2 : 1;
    item.deadline=signal.deadline;
    item.seen=clock.Now();
    item.receipt=receipt;
    const auto wall=item.seen+clock.zone*3600LL;
    const auto start=skd_notice::WallStamp(signal.began);
    const auto ends=skd_notice::WallStamp(signal.deadline);
    const auto remaining=ends-wall;
    if (signal.deadline!="permanent" && (!ends || (signal.deadline.size()>=12 && remaining < -60))) return false;
    if (start && (start>wall+300 || (ends && start>=ends))) return false;
    item.hold=!ends || remaining>36600LL*86400 ? 4 : remaining>3659LL*86400 ? 3 :
              remaining>368LL*86400 ? 2 : remaining>28LL*86400 ? 1 : 0;
    // Login is an observation, not proof that a restriction just began.
    if (start && signal.began.size()>=12) item.confirmedStart=start-clock.zone*3600LL;
    item.historical=(start && (start>wall || wall-start>=1800)) ||
        (login && (!start || signal.began.size()<12));
    if (!signal.term && !start && remaining>3600 && signal.deadline.size()>=12)
        for (int i=1;i<=5;++i) if (remaining<=86400LL*skd_notice::candidateDays[i]) {
            item.estimate=i;
            break;
        }
    item.term=signal.term;
    item.band=signal.band;
    item.reason=signal.reason;
    item.start=signal.start;
    if (!item.term && start && ends>start && signal.began.size()>=12 && signal.deadline.size()>=12) {
        const auto minutes=(ends-start+59)/60;
        item.term=skd_notice::Term(std::to_string(minutes)+"\u5206\u949F",&item.band);
    }
    if (unbound) { show(item); return false; }
    auto& p=existing->second;
    item.pending=!item.receipt.empty() && CaseAllowed(c,owner,p);
    item.deferred=!item.pending && !item.receipt.empty() && p.informed;
    std::string activityDay;
    if (start && start<=wall && signal.began.size()>=12) {
        const GameClock began{GameClock::Mono::now(),static_cast<double>(start-clock.zone*3600LL),clock.zone};
        activityDay=began.CivilDay();
    } else if (!login && owner==service.live && !start) activityDay=item.day;
    item.include=c.grants.contains(owner) && (item.pending || item.deferred) && p.Observing() && p.categories && p.activity.contains(activityDay);
    if (item.include) {
        const auto& day = p.activity.at(activityDay);
        item.categories = day.flags;
        if (p.named) {
            for (const auto& [id, flags] : day.signals)
                if (skd_notice::KnownSignal(id) && flags > 0 && flags <= 3)
                    item.signals.push_back({id, flags});
        }
    }
    if (!login && p.log && p.reviewed) {
        auto& day = p.activity[item.day];
        const int minute = clock.Wall().wHour * 60 + clock.Wall().wMinute;
        if (day.events.empty()) day.first = minute;
        day.last = minute;
        MarkActivity(day, minute, 0, 7);
        while (p.activity.size()>30) p.activity.erase(p.activity.begin());
    }
    show(item);
    p.cases.push_back(std::move(item));
    NoticeChanged(c);
    return true;
}

// Count visible frames only. Neither a hidden menu nor a stalled render thread can grant disclosure time.
// The isolated profile cannot enable ordinary sharing or collect activity.
bool AdvanceLoginDisclosure(Context& c,const std::string& receipt,bool cancel,std::uint64_t tick) {
    auto& s=c.notices;
    if (!skd_share::HasService(c.client) || s.unreadable ||
        !s.loginUnbound || !s.loginPreview || s.loginPreview->receipt!=receipt ||
        !skd_share::ValidId(receipt) || s.loginOwner!=c.client+"-notice-"+receipt ||
        s.data.profiles.contains(s.loginOwner)) return false;
    if (s.disclosureReceipt!=receipt || tick<s.disclosureTick || tick-s.disclosureTick>1000) {
        s.disclosureReceipt=receipt;
        s.disclosureMs=0;
    } else s.disclosureMs+=tick-s.disclosureTick;
    s.disclosureTick=tick;
    if (!cancel && s.disclosureMs<10000) return false;
    auto item=*s.loginPreview;
    item.include=false;
    item.signals.clear();
    item.categories={};
    item.pending=!cancel;
    skd_notice::Profile isolated;
    isolated.notices=!cancel;
    isolated.informed=true;
    isolated.log=isolated.named=isolated.categories=isolated.alerts=false;
    isolated.zone=8;
    isolated.cases.push_back(item);
    s.data.profiles.emplace(s.loginOwner,std::move(isolated));
    s.loginPreview=item;
    s.loginUnbound=false;
    NoticeChanged(c);
    return true;
}

void ObserveNotice(Context& c,rt::Runtime& r,const std::string& key,const GameClock& clock) noexcept {
    if (!skd_share::KnownClient(c.client)) return;
    try {
        const auto signal=NoticeFromPage(r);
        std::scoped_lock lock(c.mutex);
        auto& s=c.notices;
        // A player may dismiss the original dialog before the opt-out period
        // elapses. Keep only its isolated event until timeout or account change.
        const bool retain=!signal && key.empty() && s.loginUnbound && s.loginPreview &&
            skd_share::Now()-s.loginPreview->seen<60;
        if (!retain) {
            s.loginPreview.reset();
            s.loginOwner.clear();
            s.loginUnbound=false;
            if (signal) RegisterNotice(c,*signal,key,clock);
        }
        if (key.empty()) EndActivity(c);
        if (s.task.id || s.unreadable) return;
        const auto now=skd_share::Now();
        for (const auto& [owner,p]:s.data.profiles)
            if (CaseAllowed(c,owner,p) && std::ranges::any_of(p.cases,[&](const auto& item) {
                return item.pending && item.retry<=now;
            })) { WakeNotices(c,0); break; }
    } catch (...) {}
}
