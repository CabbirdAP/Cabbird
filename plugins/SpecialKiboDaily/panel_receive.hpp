// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
// SDK worker receives a short-lived navigation request. UI state is changed
// only by the Render callback. Both sides independently verify the owner.
bool CanOpenPanel(const Context& c) {
    const auto& p=c.ranks;
    return SessionReady(c) && skd_share::KnownClient(c.client) && !c.exporting &&
           !p.task && !p.devices && !p.confirm && !p.erase && !p.builds.open &&
           !p.review.Valid() && p.code.empty() && p.retryAt<=GetTickCount64();
}

CabbirdStatusV1 CABBIRD_CALL QueuePanel(void* raw,const CabbirdIpcRequestContextV1* caller,
    CabbirdByteSpanV1 input,CabbirdMutableByteSpanV1 out,std::size_t* n) noexcept {
    if(!raw || !n || !out.data || out.size<1)return MakeStatus(CABBIRD_STATUS_V1_INVALID_ARGUMENT);
    *n=1;out.data[0]=0;
    try {
        auto& c=*static_cast<Context*>(raw);
        const auto now=GetTickCount64();
        const auto s=cabbird::plugins::panel_link::Read(caller,input,now);
        if(!s.player)return MakeStatus(CABBIRD_STATUS_V1_PERMISSION_DENIED);
        std::scoped_lock lock(c.mutex);
        if(!CanOpenPanel(c) || !c.windows->set_open || c.openPanel.Current(now) ||
           !s.Matches(c.account) || s.time<=c.lastPanelTime)return Ok();
        c.openPanel=s;
        c.lastPanelTime=s.time;
        c.panelEpoch=c.shareEpoch;
        c.panelWaiting.store(true);
        out.data[0]=1;
        return Ok();
    } catch(...) {return MakeStatus(CABBIRD_STATUS_V1_FAILED);}
}

void ReceivePanel(Context& c) {
    if(!c.panelWaiting.exchange(false))return;
    std::scoped_lock lock(c.mutex);
    if(!c.openPanel.time)return;
    const auto s=c.openPanel;
    c.openPanel={};
    if(!s.Current(GetTickCount64()) || c.panelEpoch!=c.shareEpoch || !s.Matches(c.account) ||
       !c.earlyPrompt.empty() || c.historyView.remove.open || c.memoryView.remove.open ||
       !CanOpenPanel(c) || !Succeeded(c.windows->set_open(c.windows->user,c.window,1)))return;
    const auto owner=PlayerKey(c,c.account);
    auto& p=c.ranks;
    if(p.owner!=owner){p.Reset();p.owner=owner;}
    p.open=true;
    p.builds={};
    p.builds.open=true;
    p.builds.request=static_cast<int>(s.hero);
    p.builds.selectedLevel=static_cast<int>(s.level);
    if(!p.known)RequestRank(c,RankCommand::Restore);
    c.skdPage=4;
    c.queryOpen=false;
}
