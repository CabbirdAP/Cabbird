#pragma once

// Foreground draw primitives remain active when the host hides tool windows.
// Never move the cursor or capture input. Wrap on UTF-8 boundaries.
void DrawAdvisory(const CabbirdUiServiceV1* ui,Context& c,bool inlineNotice=false) {
    if (!HAS_UI_FIELD(ui,overlay_viewport_size) || !HAS_UI_FIELD(ui,overlay_measure_text) ||
        !HAS_UI_FIELD(ui,overlay_text) || !HAS_UI_FIELD(ui,overlay_rect_filled)) return;
    auto& s=c.notices;
    AdvisoryMessage msg;
    std::uint64_t serial{};
    std::string disclosure;
    {
        std::scoped_lock lock(c.mutex);
        if (s.loginUnbound && s.loginPreview && !s.failed && !s.unreadable && skd_share::Configured) {
            if (inlineNotice) return;
            disclosure=s.loginPreview->receipt;
            msg.title=c.text.Text("case.alert_title","Daily report");
            msg.region=c.client;
            msg.body=c.text.Text("case.once_hint","No profile. No automatic upload. In Community you can share this event once with server day, time window, term, reason category, estimate and deduplication code. No UID, original text or usage.");
        } else {
            if (!s.overlay) return;
            serial=s.overlaySerial;
            if (!SessionReady(c)) return;
            if (!PulseAllowed(c)) {
                s.overlay.reset();return;
            }
            msg=*s.overlay;
        }
    }
    float vw{},vh{};
    ui->overlay_viewport_size(ui->user,&vw,&vh);
    if (!(vw>120 && vh>90)) return;
    const float unit=std::clamp((std::min)(vw/1600.f,vh/900.f),.62f,2.5f);
    const float width=(std::min)(vw*.90f,824.f*unit);
    const float room=width-72*unit;
    const unsigned accent=msg.test ? 0xffe6d184u : msg.level>=3 ? 0xff98a3ffu : 0xff91d8ffu;
    struct Line {std::string text;float size,w,h;unsigned color;};
    std::vector<Line> lines;
    float height{};
    const auto wrap=[&](const std::string& text,float size,unsigned color) {
        std::size_t at{};
        while (at<text.size()) {
            std::size_t end=at;
            float widthSoFar{},high{};
            while (end<text.size()) {
                std::size_t to=end+1;
                while (to<text.size() && (static_cast<unsigned char>(text[to])&0xc0)==0x80) ++to;
                float w{},h{};
                ui->overlay_measure_text(ui->user,StringView(std::string_view(text).substr(at,to-at)),size,&w,&h);
                if (w>room && end>at) break;
                widthSoFar=w;high=h;end=to;
            }
            lines.push_back({text.substr(at,end-at),size,widthSoFar,(std::max)(size,high)+5*unit,color});
            height+=lines.back().h;
            at=end;
        }
        if (!text.empty()) {height+=8*unit;lines.back().h+=8*unit;}
    };
    for (float factor:{1.f,.80f,.62f,.45f}) {
        height=91*unit;lines.clear();
        wrap(msg.title,32*unit*factor,accent);
        wrap(msg.region,25*unit*factor,0xffffffffu);
        wrap(msg.body,24*unit*factor,0xfff4f7fbu);
        wrap(msg.note,19*unit*factor,0xffc7d5e5u);
        if (height<vh*.90f) break;
    }
    const float x=(vw-width)*.5f,y=disclosure.empty() ? (vh-height)*.5f : vh*.025f;
    ui->overlay_rect_filled(ui->user,x,y+6*unit,width,height,0x48110c09u,18*unit);
    ui->overlay_rect_filled(ui->user,x,y,width,height,0xf236281du,18*unit);
    ui->overlay_rect_filled(ui->user,x+width*.37f,y,width*.26f,3*unit,accent,1*unit);
    float top=y+22*unit;
    for (const auto& l:lines) {
        ui->overlay_text(ui->user,(vw-l.w)*.5f,top,StringView(l.text),l.color,l.size);
        top+=l.h;
    }
    const float bw=(disclosure.empty()?260.f:390.f)*unit,bh=40*unit;
    const float bx=(vw-bw)*.5f,by=y+height-56*unit;
    CabbirdInputSnapshotV1 keys{sizeof(keys)};
    const auto* input=c.advisoryInput;
    const bool available=input && input->struct_size>=sizeof(*input) && input->snapshot &&
        Succeeded(input->snapshot(input->user,&keys));
    const bool hover=available && keys.mouse_x>=bx && keys.mouse_x<bx+bw && keys.mouse_y>=by && keys.mouse_y<by+bh;
    const bool down=available && (keys.mouse_buttons&1u);
    const bool hot=available && (keys.modifiers&CABBIRD_INPUT_MODIFIER_V1_CONTROL) &&
        (keys.keys[13/8] & (1u<<(13%8)));
    const auto label=disclosure.empty() ? c.text.Text("case.preview_ok","Got it")+(available ? "   Ctrl + Enter" : "")
                                        : c.text.Text("case.once","Keep local")+(available ? "   Ctrl + Enter" : "");
    float w{},h{};
    ui->overlay_measure_text(ui->user,StringView(label),18*unit,&w,&h);
    ui->overlay_rect_filled(ui->user,bx,by,bw,bh,hover ? 0xffffffffu : accent,bh*.5f);
    ui->overlay_text(ui->user,(vw-w)*.5f,by+(bh-h)*.5f,StringView(label),0xff36281du,18*unit);
    {
        std::scoped_lock lock(c.mutex);
        if (!disclosure.empty()) {
            if (!available || height>vh*.95f) return;
            if (s.disclosureReceipt!=disclosure) { s.disclosureReceipt=disclosure; s.disclosureReleased=false; }
            if (!down && !hot) s.disclosureReleased=true;
            if (s.disclosureReleased && (hot || (hover && down))) ResolveLoginDisclosure(c,disclosure,false);
            return;
        }
        if (!s.overlay || s.overlaySerial!=serial) return;
        if (available && !down && !hot) s.released=true;
        if (s.released && (hot || (hover && down && !s.wasDown))) {
            s.overlay.reset();
            s.released=false;
        }
        s.wasDown=down;
    }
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
        "Map, Kibo, hatch and draw records stay local by default. Opt in under Community to share anonymous daily totals, verified restrictions and daily feature usage summaries. Draws and openings are optional separately.")));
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
    if (raw.size()==14) text+=":"+raw.substr(12,2);
    return text;
}

std::string EstimateNotice(Context& c,const skd_notice::Incident& item) {
    if (item.estimate<1 || item.estimate>5 || item.term) return {};
    const auto days=skd_notice::candidateDays[item.estimate];
    auto stamp=skd_notice::WallStamp(item.deadline);
    if (stamp<=0) return {};
    ULARGE_INTEGER value{};
    value.QuadPart=static_cast<ULONGLONG>(stamp-86400LL*days+11644473600LL)*10000000;
    FILETIME ft{value.LowPart,value.HighPart};
    SYSTEMTIME t{};
    if (!FileTimeToSystemTime(&ft,&t)) return {};
    char buf[32]{};
    std::snprintf(buf,sizeof(buf),"%04u-%02u-%02u %02u:%02u:%02u",unsigned(t.wYear),unsigned(t.wMonth),
                  unsigned(t.wDay),unsigned(t.wHour),unsigned(t.wMinute),unsigned(t.wSecond));
    const auto count=std::to_string(days);
    const std::string_view args[]{count,buf};
    return c.text.Format("case.estimate","If {0} days, start would be {1}. Estimate only.",args);
}

bool DrawLoginIncident(const CabbirdUiServiceV1* ui,Context& c) {
    skd_notice::Incident item;
    bool unbound{}, failed{};
    {
        std::scoped_lock guard(c.mutex);
        auto& s=c.notices;
        if (!s.loginPreview) return false;
        item=*s.loginPreview;
        unbound=s.loginUnbound;
        failed=s.failed || s.unreadable;
        if (auto it=s.data.profiles.find(s.loginOwner);it!=s.data.profiles.end())
            for (const auto& saved:it->second.cases) if (saved.receipt==item.receipt) { item=saved; break; }
    }
    const auto line=[&](const std::string& text) { DailyLine(ui,StringView(text)); };
    line(c.text.Text("case.login","At login")+"  ·  "+c.client+"  ·  "+
        c.text.Text(("reason."+std::to_string(item.reason)).c_str(),"?"));
    line(c.text.Text("case.ends","Official end")+"  "+LocalDeadline(c,item.deadline));
    line(c.text.Text(("term."+std::to_string(item.term)).c_str(),"?"));
    if (auto estimate=EstimateNotice(c,item);!estimate.empty()) line(estimate);
    if (item.confirmedStart && item.historical) {
        const auto age=skd_share::Now()-item.confirmedStart;
        if (age>=1800) line(age<86400 ? c.text.Text("case.day_old","Within 24 hours · statistics only") :
                                      c.text.Text("case.older","Earlier · statistics only"));
    }
    if (!item.include) line(c.text.Text("case.no_history","No matching usage history attached."));
    if (failed) line(c.text.Text("case.io","Local data unavailable"));
    else if (unbound) {
        if constexpr (skd_share::Configured) {
            line(c.text.Text("case.once_hint","No profile. No automatic upload. In Community you can share this event once with server day, time window, term, reason category, estimate and deduplication code. No UID, original text or usage."));
            const bool cancel=DailyButton(ui,c.text.Text("case.once","Keep local")+"##skd-case-once",false);
            const bool shareOnce=DailyButton(ui,c.text.Text("case.send_once","Share this event only")+"##skd-case-send",false);
            if (cancel || shareOnce) {
                std::scoped_lock guard(c.mutex);
                ResolveLoginDisclosure(c,item.receipt,shareOnce && !cancel);
            }
        } else line(c.text.Text("case.private","Local"));
    } else line(item.sent ? c.text.Text("case.sent","Received") :
                item.pending ? c.text.Text("case.pending","Queued") : c.text.Text("case.private","Local"));
    return true;
}
} // namespace

bool DrawNoticeSettings(const CabbirdUiServiceV1* ui,Context& c,const CommunityView& view) {
    auto& service=c.notices;
    if (DailyButton(ui,c.text.Text("case.settings","Restriction reports & privacy")+"##case-settings",service.showSettings))
        service.showSettings=!service.showSettings;
    if (!service.showSettings) return false;
    const auto line=[&](const std::string& msg){DailyLine(ui,StringView(msg));};
    bool alertVisible{};
    { std::scoped_lock lock(c.mutex);alertVisible=service.overlay.has_value(); }
    if (alertVisible && DailyButton(ui,c.text.Text("case.close","Dismiss")+"##close-advisory",false)) {
        std::scoped_lock lock(c.mutex);
        service.overlay.reset();
    }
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
                item.estimate=src.estimate;
                item.reason=src.reason;
                item.sent=src.sent;
                item.pending=src.pending;
                item.deadline=src.deadline;
                item.context=src.context;
            }
            for (const auto& item : source.activity) snapshot.activity.try_emplace(item.first);
        }
    }
    if (view.joined && snapshot.alerts && !service.unreadable && !service.showActivity) {
        const auto label=c.text.Text("case.check","Test notification here");
        const bool pressed=DailyButton(ui,label+"##check-alert",false);
        int status{};
        bool connected{},fallback{};
        {
            std::scoped_lock lock(c.mutex);
            const auto now=GetTickCount64();
            connected=service.watch.online && owner==service.live;
            fallback=!connected && service.watch.failures && service.watch.retry>now;
            if (pressed && c.shareEpoch==view.epoch && service.testCooldown<=now &&
                owner==service.live && PulseAllowed(c) && service.testState!=1) {
                service.testState=1;
                service.testDeadline=now+60000;
                service.testCooldown=now+10000;
            }
            status=service.testState;
        }
        line(connected ? c.text.Text("case.live_on","Regional alerts connected") :
            fallback ? c.text.Text("case.live_fallback","Reconnecting · Periodic checks may delay alerts") :
                       c.text.Text("case.live_wait","Connecting to regional alerts…"));
        if (status==1) line(c.text.Text("case.wait","Waiting for the test response…"));
        if (status==2) line(c.text.Text("case.test_received","Test received. Only this device displays it."));
        if (status<0) line(c.text.Text("case.recheck","The test did not arrive. Try again shortly."));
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
            ++service.watch.epoch;
            if (!p.alerts) { service.showing=0; service.testState=0; service.overlay.reset(); service.previewUntil=0; service.drillExpiry=0; }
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
        if (view.joined && snapshot.notices) line(c.text.Text("case.priority",
            "Verified notices go first. Daily totals wait for settlement. Backfills do not send alerts."));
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
            if (auto estimate=EstimateNotice(c,item);!estimate.empty()) line(estimate);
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
