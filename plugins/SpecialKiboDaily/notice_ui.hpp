#pragma once

// Independent, non-modal community window. It neither invokes nor imitates
// an official game dialog. Expiration and acknowledgement survive reloads.
void DrawAdvisory(const CabbirdUiServiceV1* ui,Context& c) {
    if (!HAS_UI_FIELD(ui,begin_window) || !HAS_UI_FIELD(ui,end_window)) return;
    auto& s=c.notices;
    {
        std::scoped_lock lock(c.mutex);
        const auto until=c.query.advisoryUntil, now=c.clock.Now();
        const auto profile=s.data.profiles.find(s.live);
        if (!SessionReady(c) || !Sharing(c) || profile==s.data.profiles.end() ||
            !profile->second.alerts || !profile->second.informed || until<=now || until>now+1800) {
            s.showing=0;
            return;
        }
        if (until>s.data.lastAlert) {
            s.data.lastAlert=s.showing=until;
            NoticeChanged(c);
        }
        if (!s.showing) return;
    }
    int open=1;
    if (HAS_UI_FIELD(ui,set_next_window_size)) ui->set_next_window_size(ui->user,368,156,4u);
    const auto title=c.text.Text("case.alert_title","Azur Daily · Community alert")+"###skd-advisory";
    const bool visible=ui->begin_window(ui->user,StringView(title),&open,0)!=0;
    if (visible) {
        DailyLine(ui,StringView(c.text.Text("case.burst",
            "This region received several independent restriction reports in 30 minutes. Community data only. Check official notices.")));
        if (DailyButton(ui,c.text.Text("case.close","Dismiss"),false)) open=0;
    }
    ui->end_window(ui->user);
    if (!open) s.showing=0;
}

void DrawNoticeDisclosure(const CabbirdUiServiceV1* ui,Context& c,int page) {
    auto& service=c.notices;
    std::string owner;
    bool first{};
    {
        std::scoped_lock lock(c.mutex);
        if (c.waiting || service.unreadable || c.account.empty()) return;
        owner=PlayerKey(c,c.account);
        const auto it=service.data.profiles.find(owner);
        if (it==service.data.profiles.end()) return;
        auto& profile=it->second;
        if (profile.log && profile.reviewed && service.live==owner && service.lastPage!=page &&
            profile.activity.contains(service.liveDay)) {
            auto& activity=profile.activity.at(service.liveDay);
            const int group=page==12 ? 1 : page==10 || page==11 ? 4 : page==3 ? 3 :
                page==4 || !page ? 0 : 2;
            MarkActivity(activity,service.lastMinute,group,4);
            service.lastPage=page;
            ++service.version;
        }
        if ((!profile.informed && Sharing(c)) || (profile.log && !profile.reviewed)) service.reminder=owner;
        first=service.reminder==owner && (!profile.reviewed || Sharing(c));
    }
    if (!first) return;
    DailyLine(ui,StringView(c.text.Text("case.disclosure",
        "New characters share anonymous totals, verified restriction categories and daily enabled/used flags by default. Change in Community. Detailed activity stays local.")));
    JournalRow row(ui);
    const auto review=c.text.Text("case.settings","Review sharing"), done=c.text.Text("case.close","Dismiss");
    row.Next(review,true);
    const bool settings=DailyButton(ui,review+"##initial-notices",false);
    row.Next(done,false);
    const bool dismiss=DailyButton(ui,done+"##initial-done",false);
    const auto noLog = c.text.Text("case.no_log", "Do not record activity");
    row.Next(noLog, false);
    const bool decline = DailyButton(ui, noLog+"##initial-skip", false);
    {
        std::scoped_lock lock(c.mutex);
        if (c.account.empty() || PlayerKey(c,c.account)!=owner) return;
        auto& profile = service.data.profiles.at(owner);
        if (!profile.informed && Sharing(c)) {
            EndActivity(c);
            profile.informed = true;
            NoticeChanged(c);
        }
        if (settings || dismiss || decline) {
            service.reminder.clear();
            EndActivity(c);
            profile.reviewed = true;
            if (decline) {
                profile.log = profile.categories = profile.named = false;
                ++service.epoch;
                for (auto& item : profile.cases) if (!item.sent && (item.pending || item.deferred)) {
                    item.include = false;
                    item.categories = {};
                    item.signals.clear();
                }
            }
            NoticeChanged(c);
        }
    }
    if (settings) { c.skdPage=4; service.showSettings=true; }
}

std::string ActivityMinute(int minute) {
    char out[16]{};
    std::snprintf(out,sizeof(out),"%02d:%02d",minute/60,minute%60);
    return out;
}


namespace {
void DrawActivityModules(const CabbirdUiServiceV1* ui, Context& c, const CommunityView& view,
                         const std::string& owner, const std::string& date) {
    using namespace skd_notice;
    auto& s = c.notices;
    constexpr std::size_t perPage = 7;
    if (cabbird::plugins::DrawPageControls(ui,c.text,modules.size(),perPage,s.modulePage,"activity-modules")) {
        s.selectedModule = 0;
        return;
    }
    DailyLine(ui,StringView(c.text.Text("case.feature_note",
        "Sampled every two seconds. Unavailable is unknown. Enabling a feature does not prove use.")));
    const auto first = (std::min)(s.modulePage * perPage, modules.size()-1);
    const auto end = (std::min)(first+perPage,modules.size());
    std::array<int,perPage> flags{};
    std::array<int,16> details{};
    std::array<Service::Live,perPage> live{};
    {
        std::scoped_lock lock(c.mutex);
        if (c.waiting || c.shareEpoch!=view.epoch || owner!=PlayerKey(c,c.account)) return;
        const auto it=s.data.profiles.find(owner);
        if (it==s.data.profiles.end() || !it->second.activity.contains(date)) return;
        const auto& day=it->second.activity.at(date);
        const auto bits=[&](int code) {
            auto pos=day.signals.find(code);
            return pos==day.signals.end() ? 0 : pos->second;
        };
        for (auto n=first;n<end;++n) {
            const int id=modules[n].id;
            flags[n-first]=bits(Code(id));
            if (date==s.liveDay && s.live==owner && it->second.log && it->second.reviewed)
                live[n-first]=s.modulesLive[n];
            if (id==s.selectedModule)
                for (int bit=0;bit<featureCounts[n];++bit) details[bit]=bits(Code(id,bit+1));
        }
    }
    const auto status=[&](int value,bool current,bool module) {
        std::string result;
        if (current) result=module ? c.text.Text("case.loaded","Loaded") : c.text.Text("case.current","Enabled now");
        else if (value & 1) result=module ? c.text.Text("case.on_today","Observed") : c.text.Text("case.detected","Enabled");
        if (value & 2) result+=(result.empty() ? "" : " · ")+c.text.Text("case.used","Used");
        return result.empty() ? c.text.Text("case.unknown","Unobserved") : result;
    };
    for (auto n=first;n<end;++n) {
        const int id=modules[n].id;
        const auto& now=live[n-first];
        const auto name=ActivityName(c,Code(id));
        const auto state=status(flags[n-first],now.present,true);
        JournalRow width(ui);
        width.Fits(name,true);
        const bool stacked=!width.Fits(state,false);
        const auto title=stacked ? name : name+"   "+state;
        const bool open=s.selectedModule==id;
        if (DailyButton(ui,title+"##usage-"+std::to_string(id),open)) {
            s.selectedModule=open ? 0 : id;
            return;
        }
        if (stacked) DailyLine(ui,StringView(state));
        if (!open) continue;
        for (int bit=0;bit<featureCounts[n];++bit) {
            const auto key="feature."+std::to_string(Code(id,bit+1));
            const auto feature=c.text.Text(key,"#"+std::to_string(bit+1));
            const auto value=status(details[bit],(now.enabled & (1u<<bit))!=0,false);
            DailyLine(ui,StringView("   "+feature+"  ·  "+value));
        }
    }
}

std::string LocalDeadline(Context& c, const std::string& raw) {
    if (raw=="permanent") return c.text.Text("term.11","Permanent");
    if (raw.size()<8 || raw.size()>14 || raw.find_first_not_of("0123456789")!=std::string::npos) return "?";
    std::string text=raw.substr(0,4)+"-"+raw.substr(4,2)+"-"+raw.substr(6,2);
    if (raw.size()>=12) text+=" "+raw.substr(8,2)+":"+raw.substr(10,2);
    return text;
}
} // namespace

bool DrawNoticeSettings(const CabbirdUiServiceV1* ui,Context& c,const CommunityView& view) {
    auto& service=c.notices;
    if (DailyButton(ui,c.text.Text("case.settings","Restriction reports & privacy")+"##case-settings",service.showSettings))
        service.showSettings=!service.showSettings;
    if (!service.showSettings) return false;
    const auto line=[&](const std::string& msg){DailyLine(ui,StringView(msg));};
    skd_notice::Profile snapshot;
    std::size_t cases{};
    std::string owner;
    bool error{};
    {
        std::scoped_lock lock(c.mutex);
        if (c.waiting || c.account.empty() || c.shareEpoch!=view.epoch) return true;
        owner=PlayerKey(c,c.account);
        const auto it=service.data.profiles.find(owner);
        error=service.failed || service.unreadable;
        if (it!=service.data.profiles.end()) {
            const auto& source = it->second;
            snapshot.log = source.log;
            snapshot.categories = source.categories;
            snapshot.named = source.named;
            snapshot.notices = source.notices;
            snapshot.alerts = source.alerts;
            cases=source.cases.size();
            if (cases) {
                service.casePage=(std::min)(service.casePage,cases-1);
                const auto& src=source.cases[cases-service.casePage-1];
                auto& item=snapshot.cases.emplace_back();
                item.day=src.day;
                item.slot=src.slot;
                item.start=src.start;
                item.term=src.term;
                item.reason=src.reason;
                item.sent=src.sent;
                item.pending=src.pending;
                item.deadline=src.deadline;
                item.context=src.context;
            }
            for (const auto& item : source.activity) snapshot.activity.try_emplace(item.first);
        }
    }
    if (error) line(c.text.Text("case.io","Local history error. Upload paused."));
    if (service.unreadable) return true;
    if (snapshot.activity.empty()) service.showActivity=false;
    else {
        JournalRow sections(ui);
        const auto settings=c.text.Text("case.privacy","Sharing");
        const auto history=c.text.Text("case.history","Local activity · 30 days");
        sections.Next(settings,true);
        if (DailyButton(ui,settings+"##usage-opt",!service.showActivity)) service.showActivity=false;
        sections.Next(history,false);
        if (DailyButton(ui,history+"##usage-history",service.showActivity)) service.showActivity=true;
    }
    using Profile=skd_notice::Profile;
    JournalRow options(ui);
    bool firstOption=true;
    const auto option=[&](const char* id,const char* label,bool Profile::*member) {
        bool value=snapshot.*member;
        const auto caption=(value ? c.text.Text("case.enabled","On") : c.text.Text("case.disabled","Off"))+" · "+c.text.Text(id,label)+"##"+id;
        options.Next(std::string_view(caption).substr(0,caption.find("##")),firstOption);
        firstOption=false;
        if (!DailyButton(ui,caption,value)) return;
        std::scoped_lock lock(c.mutex);
        if (c.waiting || c.shareEpoch!=view.epoch || owner!=PlayerKey(c,c.account)) return;
        auto& p=service.data.profiles[owner];
        if (!p.reviewed) EndActivity(c);
        p.*member=!value;
        p.informed=true;
        p.reviewed=true;
        if (member==&Profile::alerts) {
            service.nextRead=0;
            if (!p.alerts) service.showing=0;
        }
        if (member==&Profile::notices) {
            if (p.notices) ResumeNotices(c,owner);
            else CancelNotices(c,owner);
        }
        if (member==&Profile::log) {
            EndActivity(c);
            if (!p.log) p.categories=false;
        }
        if (!p.categories) p.named=false;
        if (member==&Profile::named && !p.named) {
            ++service.epoch;
            for (auto& item:p.cases) if (!item.sent && (item.pending || item.deferred)) item.signals.clear();
        }
        if (!p.categories) {
            ++service.epoch;
            for (auto& item:p.cases) if (!item.sent && (item.pending || item.deferred)) {
                item.include=false;
                item.categories={};
                item.signals.clear();
            }
        }
        NoticeChanged(c);
    };
    if (!service.showActivity) {
        if (view.joined) {
            if (!snapshot.notices && view.deferredCases) {
                const auto catchUpCount=std::to_string(view.deferredCases);
                const std::string_view totals[]{catchUpCount};
                line(c.text.Format("case.resume",
                    "Resuming includes {0} verified restrictions from the last 30 days under your current settings. Backfills never trigger alerts.",totals));
            }
            option("case.auto","Report verified restrictions",&Profile::notices);
            option("case.alerts","Community alerts",&Profile::alerts);
        }
        option("case.local","Keep a local activity history",&Profile::log);
        if (view.joined && snapshot.log && snapshot.notices)
            option("case.groups","Include anonymous usage categories",&Profile::categories);
        if (snapshot.log && view.joined && snapshot.notices && snapshot.categories)
            option("case.named","Include anonymous module and feature counts",&Profile::named);
        line(c.text.Text("case.scope",
            "Reports contain a time range, duration, reason group and login status. Category sharing adds enabled/used flags. No UID, text or action log."));
        if (!snapshot.cases.empty()) {
            line(c.text.Text("case.ledger","Restriction history")+"   "+std::to_string(cases));
            if (cases>1 && cabbird::plugins::DrawPageControls(ui,c.text,cases,1,service.casePage,"restriction-history")) return true;
            const auto& item=snapshot.cases.back();
            const auto status=item.sent ? c.text.Text("case.sent","Received") :
                item.pending ? c.text.Text("case.pending","Queued") : c.text.Text("case.private","Local");
            line(item.day+"   "+std::to_string(item.slot*3)+"–"+std::to_string(item.slot*3+3)+"h  "+
                c.text.Text(("reason."+std::to_string(item.reason)).c_str(),"?")+" · "+
                c.text.Text(("term."+std::to_string(item.term)).c_str(),"?")+" · "+status);
            const auto where=item.context==1 ? c.text.Text("case.game","In session") :
                             item.context==2 ? c.text.Text("case.login","At login") : "?";
            const auto start=item.start<0 ? "?" : std::to_string(item.start*3)+"–"+std::to_string(item.start*3+3)+"h";
            line(where+"  ·  "+c.text.Text("case.start","Start")+" "+start+
                 "  ·  "+c.text.Text("case.ends","Official end")+" "+LocalDeadline(c,item.deadline));
        }
    } else {
        if (cabbird::plugins::DrawPageControls(ui,c.text,snapshot.activity.size(),1,service.activityPage,"case-days")) { service.eventPage=0; return true; }
        auto it=snapshot.activity.rbegin();
        std::advance(it,(std::min)(service.activityPage,snapshot.activity.size()-1));
        // Take only the selected page. Rendering never clones thirty days
        // or holds the journal mutex while calling a UI service.
        constexpr std::size_t limit=12;
        std::vector<std::array<int,3>> visible;
        std::size_t count{};
        int start{}, end{};
        bool truncated{};
        {
            std::scoped_lock lock(c.mutex);
            if (c.waiting || c.shareEpoch!=view.epoch || owner!=PlayerKey(c,c.account)) return true;
            const auto& dates=service.data.profiles.at(owner).activity;
            const auto pos=dates.find(it->first);
            if (pos==dates.end()) return true;
            const auto& day=pos->second;
            start=day.first;
            end=day.last;
            truncated=day.truncated;
            count=day.events.size();
            if (count) service.eventPage=(std::min)(service.eventPage,(count-1)/limit);
            for (auto n=service.eventPage*limit;n<count && visible.size()<limit;++n)
                visible.push_back(day.events[count-n-1]);
        }
        line(count ? it->first+"   "+ActivityMinute(start)+" – "+ActivityMinute(end) : it->first);
        if (DailyButton(ui,(service.showModules ? c.text.Text("case.events","Timeline") :
                c.text.Text("case.modules","By plugin"))+"##module-list",service.showModules))
            service.showModules=!service.showModules;
        if (service.showModules) {
            DrawActivityModules(ui,c,view,owner,it->first);
            return true;
        }
        line(c.text.Text("case.local_only","Local minutes. Session end is last observed online."));
        if (truncated) line(c.text.Text("case.truncated","Earlier entries omitted. Daily totals are retained."));
        if (cabbird::plugins::DrawPageControls(ui,c.text,count,limit,service.eventPage,"activity-log")) return true;
        for (const auto& row:visible) {
            if (row[1]<0 || (row[1]>11 && !skd_notice::KnownSignal(row[1]))) continue;
            const auto action = row[2]==1 ? c.text.Text("case.enabled","Enabled") :
                row[2]==3 ? c.text.Text("case.disabled","Off") :
                row[2]==4 ? c.text.Text("case.viewed","Viewed") :
                row[2]==5 ? c.text.Text("case.absent","No longer detected") :
                row[2]==6 ? c.text.Text("case.online","Session confirmed") :
                row[2]==7 ? c.text.Text("case.alerted","Restriction observed") :
                row[2]==8 ? c.text.Text("case.ended","Session ended") :
                c.text.Text("case.used","Used");
            const auto name=row[2]>=6 ? std::string{} : ActivityName(c,row[1]);
            line(ActivityMinute(row[0])+"    "+name+"   "+action);
        }
    }
    return true;
}
