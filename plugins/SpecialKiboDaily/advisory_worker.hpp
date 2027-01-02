#pragma once

// One asynchronous WinHTTP read stays outstanding. A scheduled worker checks
// its local completion flag; it does not send requests on each tick.
void CABBIRD_CALL AdvisoryTask(void* raw,CabbirdGenerationHandleV1 task) noexcept;

bool QueueAdvisory(Context& c,unsigned delay) {
    auto& w=c.notices.watch;
    if (w.task.id) return true;
    CabbirdGenerationHandleV1 task{};
    if (!c.running || !c.scheduler ||
        !Succeeded(c.scheduler->schedule(c.scheduler->user,delay,AdvisoryTask,&c,&task)) || !task.id) return false;
    w.task=task;
    return true;
}

// Called under c.mutex. On an unsupported proxy we still use the compact
// public GET. Reconnects are independent of the upload and manual-read slots.
bool NeedAdvisoryPoll(Context& c,std::uint64_t now) {
    auto& w=c.notices.watch;
    if (!PulseAllowed(c)) return false;
    if (w.session!=c.notices.session) {
        ++w.epoch;
        w.session=c.notices.session;
        w.online=false;
        c.notices.nextRead=0;
    }
    if (!w.task.id && now>=w.retry && !QueueAdvisory(c,0)) return true;
    return !w.online && w.failures && now<w.retry;
}

void CABBIRD_CALL AdvisoryTask(void* raw,CabbirdGenerationHandleV1 task) noexcept {
    auto& c=*static_cast<Context*>(raw);
    auto& s=c.notices;
    auto& w=s.watch;
    // At most one scheduled job can own this transport. Stop runs after
    // Worker leases drain. Session changes invalidate old callbacks.
    try {
        skd_share::SummaryKey key;
        std::uint64_t epoch{};
        {
            std::scoped_lock guard(c.mutex);
            if (w.task.id!=task.id || w.task.generation!=task.generation) return;
            if (s.session && w.session==s.session && SummaryAllowed(c) && PulseAllowed(c)) {
                epoch=w.epoch.load();
                key={c.client,c.ledger.date,7,14};
            }
        }
        const auto now=GetTickCount64();
        if (w.stream && w.stream->epoch!=epoch) w.closing=true;
        if (epoch && !w.stream) {
            w.stream=std::make_unique<skd_share::Exchange>(epoch);
            w.started=now;
            if (!w.stream->Subscribe(key.region,w.epoch)) w.closing=true;
        } else if (epoch && !w.closing) {
            if (auto status=w.stream->Poll()) {
                const auto frame=w.stream->Reply();
                const bool ping=*status==200 && frame=="0";
                std::scoped_lock lock(c.mutex);
                const auto test=skd_share::ParseDrill(key.region,frame,skd_share::Now());
                auto alert=(ping || test) ? std::optional<skd_share::ReportWindow>{} :
                    skd_share::ParseAdvisory(key,*status,frame,c.clock.Now(),false);
                if (*status!=200 || (!ping && !alert && !test) || w.epoch!=epoch || !PulseAllowed(c) ||
                    w.session!=s.session || !SessionReady(c)) w.closing=true;
                else {
                    if (alert) RememberAdvisory(c,*alert);
                    if (test>s.data.lastDrill && test>s.drillExpiry) {
                        s.drillExpiry=test;
                        if (c.core && c.core->log)
                            c.core->log(c.core->user,CABBIRD_CORE_LOG_LEVEL_V1_INFO,
                                StringView("Azur Daily: regional test received over live connection"));
                    }
                    w.online=true;
                    w.retry=0;
                    if (now-w.started>=110000) w.failures=0;
                }
                if (*status==429 || *status==503) {
                    w.retry=now+1000ull*std::clamp(w.stream->retryAfter,60u,86400u);
                    if (*status==429) s.nextRead=(std::max)(s.nextRead,w.retry);
                }
            } else {
                std::scoped_lock lock(c.mutex);
                w.task={};
                QueueAdvisory(c,w.stream->Connected() ? 500 : 50);
                return;
            }
            if (!w.closing && !w.stream->Receive()) w.closing=true;
        }
        const bool drained=w.stream && w.closing && w.stream->Close(0);
        std::scoped_lock guard(c.mutex);
        w.task={};
        if (drained) {
            if (epoch && w.stream->epoch==epoch && w.epoch==epoch) {
                w.failures=(std::min)(w.failures+1,5u);
                constexpr unsigned backoff[]{0,5,60,300,900,3600};
                w.retry=(std::max)(w.retry,now+backoff[w.failures]*1000ull+w.session%4000);
                if (w.online || w.failures==1) s.nextRead=(std::max)(s.nextRead,now+12000);
            }
            w.online=w.closing=false;
            w.stream.reset();
        }
        if (w.stream) QueueAdvisory(c,w.closing || !w.stream->Connected() ? 50 : 500);
    } catch (...) {
        std::scoped_lock lock(c.mutex);
        w.online=false;
        w.task={};
        if (w.stream) { w.closing=true; QueueAdvisory(c,100); }
        else { w.failures=1; w.retry=GetTickCount64()+60000; }
    }
}

bool StopAdvisory(Context& c) {
    auto& w=c.notices.watch;
    ++w.epoch;
    auto task=std::exchange(w.task,{});
    if (task.id) c.scheduler->cancel(c.scheduler->user,task);
    if (w.stream && !w.stream->Close(200)) return false;
    w.stream.reset();
    w.closing=w.online=false;
    return true;
}
