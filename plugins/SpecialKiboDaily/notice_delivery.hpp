#pragma once

// This file runs on the game thread. Nothing from the server is interpreted
// as a format string, a command, or game text. Only validated numbers enter.
using AdvisoryMessage=skd_notice::Service::Message;

std::string AdvisoryRegion(Context& c) {
    return c.client=="jp" ? c.text.Text("case.jp","Japan") :
           c.client=="cn" ? c.text.Text("case.cn","China") : c.text.Text("case.global","Global");
}

AdvisoryMessage AdvisoryText(Context& c,const skd_share::ReportWindow& w,bool test) {
    AdvisoryMessage msg;
    msg.test=test;
    msg.level=static_cast<int>(w.level);
    if (test) {
        msg.title=c.text.Text("case.preview_title","Azur Daily · Test notification");
        msg.region=AdvisoryRegion(c)+" · "+c.text.Text("case.preview_scope","Test only · No restriction was issued");
        msg.body=c.text.Text("case.preview_note","Just kidding! The Azur Daily test worked. No restriction report was submitted.");
        return msg;
    }
    msg.title=c.text.Text("case.alert_title","Azur Daily · Community alert");
    const auto label=w.level==4 ? c.text.Text("case.level4","Important") :
        w.level==3 ? c.text.Text("case.level3","Long restrictions reported") :
        w.level==2 ? c.text.Text("case.level2","Take note") : c.text.Text("case.level1","New report");
    msg.region=AdvisoryRegion(c)+" · "+label;
    const auto total=std::to_string(w.total), month=std::to_string(w.month),
               year=std::to_string(w.year), decade=std::to_string(w.decade);
    const std::string_view args[]{total,month,year,decade};
    if (!w.total) msg.body=c.text.Text("case.burst","Several reports in this region.");
    else if (w.month) msg.body=c.text.Format("case.detail",
        "{0} reports in 30 min. {1} for at least a month, including {2} for a year and {3} for 10+ years or permanent.",args);
    else if (w.unclear) msg.body=c.text.Format("case.unsure","{0} reports in 30 min. Some durations are unknown.",args);
    else msg.body=c.text.Format("case.short","{0} reports in 30 min. All known durations are under one month.",args);
    msg.note=c.text.Text("case.source_note","Community reports only. Check official notices for your account status.");
    return msg;
}

enum class TipResult { Busy, Native, Overlay };

TipResult TryCommunityTip(rt::Runtime& r,const AdvisoryMessage& msg,const std::string& accept) noexcept {
    try {
        constexpr auto ui="Azur.Gameplay.UI.UIManager";
        constexpr auto options="Lens.Gameplay.UI.PageCommonTipParams";
        constexpr auto common="Lens.Gameplay.UI.CommonTipParams";
        const auto* visible=r.TryMethod(ui,"IsPageOpeningOrOpened","System.Boolean",{"System.String"},true);
        if (!visible) return TipResult::Overlay;
        auto* name=r.String("pageCommonTip");
        if (r.Value<bool>(r.Invoke(visible,nullptr,{name})) ||
            r.Value<bool>(r.Invoke(visible,nullptr,{r.String("pageNetCommonTip")}))) return TipResult::Busy;
        // Only the ordinary UI. Do not close, alter, or impersonate a game or network prompt.
        const auto* show=r.TryMethod("Lens.Gameplay.UI.Util.GameUtil","ShowCommonTip","System.Void",{options},true);
        if (!show) return TipResult::Overlay;
        auto* args=r.New(options);
        r.SetRef(args,r.Field(common,"txtTitle","System.String"),r.String(msg.title));
        r.SetRef(args,r.Field(common,"txtConfirm","System.String"),r.String(accept));
        r.Set(args,r.Field(common,"hideCancel","System.Boolean"),true);
        r.Set(args,r.Field(common,"hideExtra","System.Boolean"),true);
        r.Set(args,r.Field(common,"hideConfirm","System.Boolean"),false);
        // Use the game's normal dismiss-on-confirm behavior. No callback or timer.
        r.Set(args,r.Field(options,"autoClose","System.Boolean"),true);
        const auto content=msg.region+"\n\n"+msg.body+(msg.note.empty() ? "" : "\n\n"+msg.note);
        r.SetRef(args,r.Field(options,"txtContent","System.String"),r.String(content));
        r.Invoke(show,nullptr,{args});
        return r.Value<bool>(r.Invoke(visible,nullptr,{name})) ? TipResult::Native : TipResult::Overlay;
    } catch (...) { return TipResult::Overlay; }
}

void DeliverAdvisory(Context& c,rt::Runtime& r,const std::string& key) noexcept {
    try {
        auto& s=c.notices;
        skd_share::ReportWindow w;
        bool test{},legacy{};
        std::int64_t oldUntil{},drill{};
        const auto tick=GetTickCount64();
        {
            std::scoped_lock guard(c.mutex);
            if (key.empty() || c.account!=key || !SessionReady(c) || !PulseAllowed(c) || s.overlay || s.nextTip>tick) return;
            const auto now=c.clock.Now();
            w=c.query.window;
            oldUntil=c.query.advisoryUntil;
            legacy=!w.total && oldUntil>now && oldUntil<=now+1800 && oldUntil>s.data.lastAlert;
            const bool fresh=w.total && w.until>now && w.id<=now+60 && w.until<=now+1860 &&
                (w.id>s.data.windowId || (w.id==s.data.windowId && w.level>s.data.level));
            if (!fresh && !legacy) {
                if (s.drillExpiry>skd_share::Now() && s.drillExpiry>s.data.lastDrill) drill=s.drillExpiry;
                test=drill || s.previewUntil>tick;
                if (!test) return;
            }
            if (legacy) w.level=2;
        }
        auto msg=AdvisoryText(c,w,test);
        if (drill) {
            msg.level=0;
            msg.title=c.text.Text("case.drill_title","Azur Daily · Regional push test");
            msg.body=c.text.Text("case.drill_note","The regional server sent this test. Your account is unaffected.");
        }
        const auto result=TryCommunityTip(r,msg,c.text.Text("case.preview_ok","Got it"));
        if (result==TipResult::Busy) return;
        {
            std::scoped_lock guard(c.mutex);
            if (c.account!=key || !PulseAllowed(c)) return;
            if (drill) {
                s.data.lastDrill=drill;
                s.drillExpiry=0;
                NoticeChanged(c);
            } else if (test) s.previewUntil=0;
            else {
                if (!legacy) { s.data.windowId=w.id; s.data.level=static_cast<int>(w.level); }
                if (legacy || w.concentrated) s.data.lastAlert=oldUntil;
                NoticeChanged(c);
            }
            s.nextTip=tick+1000;
            if (result==TipResult::Overlay) {
                s.overlay=std::move(msg);
                ++s.overlaySerial;
                s.wasDown=s.released=false;
            }
        }
        if (test && c.core && c.core->log)
            c.core->log(c.core->user,CABBIRD_CORE_LOG_LEVEL_V1_INFO,StringView(result==TipResult::Native ?
                "Azur Daily test: native common tip opened" : "Azur Daily test: foreground notice requested"));
    } catch (...) {}
}
