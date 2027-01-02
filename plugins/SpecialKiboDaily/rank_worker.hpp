// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

// Included after community_worker.hpp, inside the plugin's private namespace.
// The UI queues one explicit operation. The host Worker owns all cryptography,
// disk and WinHTTP work. There is no periodic rank check or auto-enrolment.
using RankCommand = skd_rank::Command;
using RankMessage = skd_rank::Message;
using RankTask = skd_rank::Task;

bool RankActive(const Context& c,const RankTask& task) {
    if (!c.running || task.epoch!=c.shareEpoch || !SessionReady(c) ||
        c.client!=task.client || PlayerKey(c,c.account)!=task.owner) return false;
    return (task.command!=RankCommand::Sync && task.command!=RankCommand::SavePanel) || (ShareReady(c) && Sharing(c) &&
        c.dayZone==task.zone && !c.storageError && !c.settingsError && !c.history.remaining &&
        c.deleteStatus!=1 && c.history.removing.empty());
}

// Product images are optional. If a host cannot schedule cleanup, retain
// the native text export without acquiring a Unity resource.
CabbirdStatusV1 CABBIRD_CALL CleanupCardArt(void* raw) noexcept {
    auto& c=*static_cast<Context*>(raw);
    auto& art=c.ranks.art;
    if(!art.reader.HasWork()&&!art.reader.NeedsCleanup())return Ok();
    return c.il2cpp->with_runtime_v2(c.il2cpp->user,[](void* ctx,const CabbirdIl2CppApiV2* api) noexcept{
        try{
            if(!api)return MakeStatus(CABBIRD_STATUS_V1_UNAVAILABLE);
            cabbird::plugins::native::Runtime runtime(*api);
            static_cast<Context*>(ctx)->ranks.art.reader.Stop(runtime);
            return Ok();
        }catch(...){return MakeStatus(CABBIRD_STATUS_V1_FAILED);}
    },raw);
}
CabbirdStatusV1 CABBIRD_CALL ReadCardArt(void* raw,const CabbirdIl2CppApiV2* api) noexcept {
    auto& c=*static_cast<Context*>(raw);
    auto& art=c.ranks.art;
    using Subject=skd_rank::Subject;
    Subject subject;
    bool primary{};
    std::uint64_t batch{};
    std::shared_ptr<const ::skd_export::Portrait> bitmap;
    try{
        if(!api)return MakeStatus(CABBIRD_STATUS_V1_UNAVAILABLE);
        cabbird::plugins::native::Runtime rt(*api);
        {
            std::scoped_lock lock(c.mutex);
            if(!art.work.load())return Ok();
            batch=art.generation;
            if(GetTickCount64()<art.deadline)subject=art.Next();
            primary=art.cursor==0;
        }
        if(art.started!=subject || art.path.empty()){
            if(art.reader.HasWork()||art.reader.NeedsCleanup())art.reader.Stop(rt);
            art.started=subject;
            art.path=subject.kind==Subject::None?std::string{}:subject.Path(rt);
        }
        const bool large=(primary && (subject.kind==Subject::SoulArt || subject.kind==Subject::Pet)) ||
                         subject.kind==Subject::HeroArt||subject.kind==Subject::PetArt||
                         subject.kind==Subject::Area||subject.kind==Subject::PetBackground;
        if(!art.path.empty()&&!art.reader.ReadOnce(rt,art.path,std::chrono::steady_clock::now(),
            [&](const auto& source,float){
                bitmap=skd_rank::CardArt::Copy(source);
                return bool(bitmap);
            },large?768u:(subject.kind==Subject::HeroTile || subject.kind==Subject::SoulArt)?288u:192u))return Ok();
    }catch(...){bitmap.reset();}
    art.path.clear();
    std::scoped_lock lock(c.mutex);
    art.Complete(batch,std::move(bitmap));
    return Ok();
}

// Only add delay to Retry-After, so a batch of throttled clients does not
// retry on the same millisecond. WinHTTP parses both seconds and HTTP dates.
unsigned RankRetryDelay(unsigned seconds) noexcept {
    return (std::min)(seconds,86400u)*1000u + static_cast<unsigned>(GetTickCount64()%997u);
}

void CABBIRD_CALL DismissStep(void*,CabbirdGenerationHandleV1) noexcept;
bool ScheduleDismiss(Context& c,unsigned delay) {
    auto& out=c.ranks.departures;
    if (!c.running || !c.scheduler || out.scheduled.id || out.queue.empty()) return false;
    CabbirdGenerationHandleV1 h{};
    if (!Succeeded(c.scheduler->schedule(c.scheduler->user,delay,DismissStep,&c,&h)) || !h.id) return false;
    out.scheduled=h;
    return true;
}

// Account lock held. Swapping accounts invalidates the old grant only.
// A day change or an inventory refresh is not an account change.
void DismissBrowser(Context& c) {
    auto& out=c.ranks.departures;
    if(!out.active.empty() && out.validUntil>GetTickCount64()){
        if(out.queue.size()>=16){
            skd_rank::Wipe(out.queue.back());
            out.queue.pop_back();
        }
        out.queue.push_back(std::move(out.active));
    }
    out.Forget();
    ScheduleDismiss(c,0);
}
void CABBIRD_CALL DismissStep(void* raw,CabbirdGenerationHandleV1 handle) noexcept {
    auto& c=*static_cast<Context*>(raw);
    auto& out=c.ranks.departures;
    std::scoped_lock serial(out.worker);
    try{
        std::string token;
        {
            std::scoped_lock lock(c.mutex);
            if(!c.running || handle.id!=out.scheduled.id ||
                handle.generation!=out.scheduled.generation || out.queue.empty())return;
            if(!out.request)token=out.queue.front();
        }
        if(!out.request){
            out.request=std::make_unique<skd_share::Exchange>(out.epoch.load());
            const bool started=out.request->Ranking("dismiss",token,"{}",out.epoch);
            skd_rank::Wipe(token);
            if(!started)out.completed=0;
        }else if(!out.completed)out.completed=out.request->Poll();
        const bool done=out.completed.has_value() && out.request->Close(0);
        std::scoped_lock lock(c.mutex);
        out.scheduled={};
        if(!done){ScheduleDismiss(c,75);return;}
        const unsigned status=*out.completed;
        const auto retryAfter=out.request->retryAfter;
        out.request.reset();
        out.completed.reset();
        if((status==0||status==429||status>=500)&&out.retries++<2){
            const auto wait=(std::max)(status==429?60u:0u,retryAfter);
            ScheduleDismiss(c,wait?RankRetryDelay(wait):1500u*out.retries);
            return;
        }
        out.retries=0;
        skd_rank::Wipe(out.queue.front());
        out.queue.erase(out.queue.begin());
        ScheduleDismiss(c,0);
    }catch(...){
        std::scoped_lock lock(c.mutex);
        out.scheduled={};
        out.completed=0;
        if(out.request)ScheduleDismiss(c,150);
    }
}

void CABBIRD_CALL RankStep(void*,CabbirdGenerationHandleV1) noexcept;
bool ScheduleRank(Context& c,unsigned delay) {
    CabbirdGenerationHandleV1 task{};
    if (!c.running || !Succeeded(c.scheduler->schedule(c.scheduler->user,delay,RankStep,&c,&task)) ||
        !task.id) return false;
    c.ranks.scheduled=task;
    return true;
}

// Called with the account lock. Only a player's button press can queue work.
bool RequestRank(Context& c,RankCommand command,int offset=0) {
    auto& panel=c.ranks;
    if (!skd_share::HasService(c.client) || !SessionReady(c) ||
        panel.task || (command!=RankCommand::Restore && panel.retryAt>GetTickCount64()) ||
        panel.owner!=PlayerKey(c,c.account) || offset<0 || offset>20000) return false;
    auto task=std::make_unique<RankTask>();
    task->command=command;
    if (skd_rank::ReviewOp(command)) {
        if (command==RankCommand::Inspect) {
            if (panel.state==RankMessage::Code || panel.state==RankMessage::WaitingBrowser)
                task->code=panel.code;
        } else {
            if (panel.state!=RankMessage::PendingBrowser || panel.until<=GetTickCount64() ||
                !panel.review.Valid()) return false;
            task->review=panel.review;
            task->until=panel.until;
        }
    }
    task->client=c.client;
    task->locale=c.text.Locale();
    if (task->locale!="zh-CN" && task->locale!="zh-TW" && task->locale!="ja-JP" && task->locale!="en-US")
        task->locale="zh-CN";
    task->owner=panel.owner;
    task->epoch=c.shareEpoch;
    task->offset=offset;
    task->zone=c.dayZone;
    task->now=c.clock.Now();
    task->scope=std::string(skd_share::Origin)+"/rank/"+task->owner;
    if(command==RankCommand::OfferDevice||command==RankCommand::AcceptDevice){
        const bool offer=command==RankCommand::OfferDevice;
        if(offer){
            task->code=skd_share::NewId();
            task->until=GetTickCount64()+600000;
        }
        task->deviceProof=skd_rank::DeviceProof(offer?task->code.c_str():panel.input.data(),task->scope);
        panel.ClearInput();
        if(!skd_rank::Key(task->deviceProof)){
            panel.state=RankMessage::WrongDevice;
            return false;
        }
    }
    if (command==RankCommand::SavePanel || command==RankCommand::DropPanel) {
        auto& b=panel.builds;
        const bool save=command==RankCommand::SavePanel;
        if (!panel.known || !b.open || (save ? !b.confirm || !b.preview || b.expires<=GetTickCount64() : !b.remove)) return false;
        task->loadout={{"v",3},{"region",task->client},{"consent",true},{"slot",b.slot},
                       {"participate",save&&b.participate},{"snapshot",save?b.preview->data:nlohmann::json(nullptr)}};
        if(save&&!b.pets){
            // Work on the outgoing copy only. A local card still shows
            // this character's verified partner, including when offline.
            auto& snapshot=task->loadout["snapshot"];
            if(b.attachPet&&!snapshot.contains("companion"))return false;
            if(!b.attachPet){
                snapshot.erase("companion");
                snapshot["pet"]=nullptr;
            }
        }
        if(b.pets){
            if(b.participate)return false;
            task->loadout["subject"]="companion";
        }
        // Only collapse immediate double submits in this signed-in session.
        // A later retry still reaches the server in case another device wrote.
        if(save&&panel.panelAcknowledged&&GetTickCount64()-panel.panelAcknowledged<15000 &&
           panel.lastPanel==task->loadout.dump()){
            b.confirm=false;panel.state=RankMessage::Ready;
            return false;
        }
        b.confirm=b.remove=false;
    }
    if (!RankActive(c,*task)) { panel.state=RankMessage::Unavailable; return false; }
    panel.task=std::move(task);
    if (!ScheduleRank(c,0)) {
        panel.task.reset();
        panel.state=RankMessage::Failed;
        return false;
    }
    if (command!=RankCommand::Mine) {
        skd_rank::Wipe(panel.code);
        panel.until=0;
    }
    panel.review.Clear();
    panel.confirm=panel.erase=panel.preview=false;
    if(skd_rank::DeviceOp(command))panel.ClearInput();
    panel.state=RankMessage::Working;
    return true;
}

bool SaveRank(Context& c,const RankTask& task) {
    std::string bytes;
    return skd_rank::Seal(task.profile,task.scope,bytes) &&
        Succeeded(c.storage->write_atomic(c.storage->user,StringView(task.file),
        {reinterpret_cast<const std::uint8_t*>(bytes.data()),bytes.size()}));
}

bool ReadRank(Context& c,RankTask& task) {
    const auto name=skd_share::DailyId(task.scope,"2026-11-26",skd_share::Channel::Kibo);
    if (name.empty()) return false;
    task.file="rank-"+name+".bin";
    std::string sealed;
    const auto state=ReadState(c.storage,task.file,sealed);
    if (state==StateRead::Failed || (state==StateRead::Present &&
        !skd_rank::Restore(task.profile,task.scope,task.client,sealed))) return false;
    task.loaded=true;
    return true;
}

// Snapshot immutable reports only. Do not reread another profile's ledger,
// omitted sources or any item marked for deletion. An open day is not a
// verified receipt even if it was shared with the early button.
void RankSources(Context& c,RankTask& task) {
    const auto eligible=[&](const skd_rank::Source& src){
        if (!skd_share::EligibleDay(src.day,c.ledger.date) || c.LocalOnly(src.day) ||
            !skd_rank::Settled(src.delivery,task.zone)) return false;
        const auto found=task.profile.receipts.find(src.Slot());
        return found==task.profile.receipts.end() || found->second<src.delivery.revision;
    };
    for (const auto& [day,row] : c.history.days) {
        const auto d=c.history.deliveries.find(day);
        if (!row || row->unreadable || d==c.history.deliveries.end()) continue;
        skd_rank::Source src{0,day,d->second,row,0};
        if (eligible(src)) task.sources.push_back(std::move(src));
    }
    if (!ShareDraws(c)) return;
    task.pulls=skd_draw::Snapshot(c.draws.get(),c.account);
    if (task.pulls && (!task.pulls->complete || task.pulls->sync.active || task.pulls->sync.code))
        task.pulls.reset();
    const auto collect=[&](int channel,const skd_share::RewardQueue& queue){
        for (const auto& [day,r] : queue.days) {
            if (c.history.drawExcluded.contains(day) || r.acknowledged<=0 || r.acknowledged!=r.total) continue;
            skd_rank::Source src{channel,day,r.receipt,{},r.total};
            if (!eligible(src)) continue;
            if (channel==2) {
                const auto it=c.history.days.find(day);
                if (it!=c.history.days.end()) src.frozen=it->second;
            }
            task.sources.push_back(std::move(src));
        }
    };
    collect(1,c.pulls);
    collect(2,c.openings);
}

inline skd_rank::Batch RankBatch(const std::string& region) {
    return {"{\"v\":3,\"region\":\""+region+"\",\"consent\":true,\"receipts\":[",{}};
}
void RankPack(RankTask& task) {
    std::map<std::string,skd_share::DrawRows> rows;
    skd_rank::Markers marks;
    if (task.pulls && std::ranges::any_of(task.sources,[](const auto& s){ return s.channel==1; })) {
        const auto& draw=*task.pulls;
        rows=skd_share::DrawDays(draw.verified,*draw.infos,task.zone,task.now);
        marks=skd_rank::DrawMarkers(draw.verified,*draw.infos,task.zone,task.now);
    }
    task.pulls.reset();
    auto batch=RankBatch(task.client);
    const auto flush=[&]{
        if (!batch.sent.empty()) {
            batch.json+="]}";
            task.batches.push_back(std::move(batch));
            batch=RankBatch(task.client);
        }
    };
    constexpr std::size_t maxBytes=248u*1024u;
    for (const auto& src : task.sources) {
        skd_share::DrawRows memory;
        const skd_share::DrawRows* found{};
        if (src.channel==1) {
            if (auto it=rows.find(src.day);it!=rows.end()) found=&it->second;
        } else if (src.channel==2 && src.frozen && !src.frozen->unreadable) {
            skd_share::AppendMemories(memory,src.frozen->memories);
            found=&memory;
        }
        const auto body=skd_rank::Document(src,task.client,found,&marks);
        if (!body.is_object()) {task.partial=true;continue;}
        const auto text=body.dump();
        if (text.size()+128>maxBytes) {task.partial=true;continue;}
        if (batch.sent.size()==60 || batch.json.size()+text.size()+4>maxBytes) flush();
        if (!batch.sent.empty()) batch.json.push_back(',');
        batch.json+=text;
        batch.sent.emplace_back(src.Slot(),src.delivery.revision);
    }
    flush();
    task.sources.clear();
}

bool SplitRank(RankTask& task) {
    auto& batch=task.batches.at(task.cursor);
    if (batch.sent.size()==1) {task.partial=true;++task.cursor;return true;}
    const auto docs=nlohmann::json::parse(batch.json).at("receipts");
    auto left=RankBatch(task.client), right=RankBatch(task.client);
    for (std::size_t i=0;i<docs.size();++i) {
        auto& target=i<docs.size()/2?left:right;
        if (!target.sent.empty()) target.json.push_back(',');
        target.json+=docs.at(i).dump();
        target.sent.push_back(batch.sent.at(i));
    }
    left.json+="]}";right.json+="]}";
    batch=std::move(left);
    task.batches.insert(task.batches.begin()+static_cast<std::ptrdiff_t>(task.cursor+1),std::move(right));
    return true;
}

RankMessage BeginRank(Context& c,RankTask& job) {
    if (!ReadRank(c,job)) return RankMessage::Storage;
    if (job.command==RankCommand::Restore) return job.profile.exists?RankMessage::Ready:RankMessage::Idle;
    if(job.command==RankCommand::AcceptDevice) {
        if(job.profile.exists||job.profile.linked)return RankMessage::WrongDevice;
        if(!job.profile.pending) {
            job.profile.pending=true;
            if(!skd_rank::MakeKey(job.profile)||!SaveRank(c,job)){
                job.profile.Clear();
                return RankMessage::Storage;
            }
        }
        job.initialized=true;
        return RankMessage::Working;
    }
    if(job.profile.pending){
        if(job.command!=RankCommand::LeaveDevice)return RankMessage::WrongDevice;
        job.initialized=true;
        return RankMessage::Working;
    }
    if(job.command==RankCommand::LeaveDevice&&!job.profile.linked)return RankMessage::WrongDevice;
    if(job.profile.linked&&(job.command==RankCommand::Forget||job.command==RankCommand::OfferDevice||
        job.command==RankCommand::UnlinkDevices||job.command==RankCommand::CancelInvite))return RankMessage::WrongDevice;
    if (job.command==RankCommand::Sync) {
        {
            std::scoped_lock lock(c.mutex);
            if (!RankActive(c,job)) return RankMessage::Changed;
            RankSources(c,job);
        }
        RankPack(job);
        if (job.batches.empty() && !job.profile.exists) return RankMessage::Missing;
        if (!job.profile.exists) {
            // Persist the new credential BEFORE the first request. A lost
            // reply or interrupted process must not strand a remote account.
            if (!skd_rank::MakeKey(job.profile) || !SaveRank(c,job)) return RankMessage::Storage;
            job.profile.exists=true;
        }
    } else if (!job.profile.exists) return RankMessage::Missing;
    job.initialized=true;
    return RankMessage::Working;
}

bool SendRank(Context& c,RankTask& job) {
    std::string action,body;
    if (job.cursor<job.batches.size()) {
        action="upload";
        body=job.batches[job.cursor].json;
    } else if (!job.loadout.is_null() && !job.wrotePanel) {
        action="loadout";
        body=job.loadout.dump();
    } else {
        nlohmann::json packet{{"region",job.client}};
        if(const char* operation=skd_rank::DeviceOp(job.command)){
            action="devices";
            packet["operation"]=operation;
            if(!job.deviceProof.empty())packet["proof"]=job.deviceProof;
        }
        else if(const char* review=skd_rank::ReviewOp(job.command)){
            action="review";
            packet["operation"]=review;
            if(job.command!=RankCommand::Inspect){
                if(!job.review.Valid() || job.until<=GetTickCount64())return false;
                packet["request"]=job.review.tag;
            }
        }
        else if (job.command==RankCommand::Issue) action="code";
        else if (job.command==RankCommand::Revoke) action="revoke";
        else if (job.command==RankCommand::Forget) action="forget";
        else {
            action="mine";
            packet["offset"]=job.offset;
            packet["compact"]=true;
            packet["sheets"]=1;
            packet["lang"]=job.locale;
            job.fetching=true;
        }
        body=packet.dump();
    }
    job.request=std::make_unique<skd_share::Exchange>(job.epoch);
    return job.request->Ranking(action,job.profile.key,std::move(body),c.shareEpoch);
}

RankMessage FinishRank(Context& c,RankTask& job,unsigned& delay) {
    const auto status=job.completed.value_or(0);
    job.completed.reset();
    auto reply=std::move(job.request);
    if (status==425 || status==429 || status==503) {
        // Only a proof upload can be retried automatically on a short
        // verifier queue. A POST that issues a code must not be replayed.
        const bool queue=status==503 && reply->retryAfter==3 && job.cursor<job.batches.size();
        job.retryAfter=queue?3u:((std::max)(status==425?10u:60u,reply->retryAfter));
        if (((status==425 && job.cursor<job.batches.size()) || queue) && job.tries++<2 && job.retryAfter<=30) {
            delay=RankRetryDelay(job.retryAfter);
            return RankMessage::Working;
        }
        return status==425?RankMessage::Retry:RankMessage::Busy;
    }
    if ((status==409 || status==422 || status==413) && job.cursor<job.batches.size()) {
        SplitRank(job);
        delay=350;
        return RankMessage::Working;
    }
    if((status==401||status==409||status==410)&&job.command==RankCommand::AcceptDevice)
        return RankMessage::WrongDevice;
    if(status==401&&job.command==RankCommand::LeaveDevice&&job.profile.pending){
        job.profile.Clear();
        return SaveRank(c,job)?RankMessage::Left:RankMessage::Storage;
    }
    if (status==401 || status==410 || status==403) return RankMessage::Refused;
    if (status!=200 || !reply) return RankMessage::Failed;
    const auto packet=nlohmann::json::parse(reply->Reply(),nullptr,false);
    if (!packet.is_object() || packet.value("region","")!=job.client) return RankMessage::Failed;
    job.tries=0;
    if (job.cursor<job.batches.size()) {
        const auto& sent=job.batches[job.cursor].sent;
        const auto state=packet.value("status","");
        if (packet.value("v",0)!=3 || (state!="ranked" && state!="incomplete") ||
            packet.value("received",0u)!=sent.size()) return RankMessage::Failed;
        for (const auto& [slot,revision]:sent) job.profile.receipts[slot]=revision;
        if (!SaveRank(c,job)) return RankMessage::Storage;
        ++job.cursor;
        delay=200;
        return RankMessage::Working;
    }
    if (!job.loadout.is_null() && !job.wrotePanel) {
        const bool save=job.command==RankCommand::SavePanel;
        if (packet.value("subject","")!=job.loadout.value("subject","") ||
            packet.value("slot",-1)!=job.loadout.at("slot").get<int>() ||
            packet.value("status","")!=(save?"saved":"removed")) return RankMessage::Failed;
        job.wrotePanel=true;
        job.profile.cache=nullptr;
        if (!SaveRank(c,job)) return RankMessage::Storage;
        delay=200;
        return RankMessage::Working;
    }
    if (job.fetching) {
        if (!skd_rank::CardSet(packet,job.client)) return RankMessage::Failed;
        job.profile.cache=packet;
        skd_rank::RemoveClearResults(job.profile.cache);
        job.profile.cache["offset"]=job.offset;
        if (!SaveRank(c,job)) return RankMessage::Storage;
        if (job.partial) return RankMessage::Partial;
        return job.profile.cache.at("items").empty()?RankMessage::None:RankMessage::Ready;
    }
    if(skd_rank::DeviceOp(job.command)){
        const auto outcome=packet.value("status","");
        if(job.command==RankCommand::OfferDevice&&outcome=="offered"&&packet.value("seconds",0)==600){
            if(!skd_share::ValidId(job.code)||job.until<=GetTickCount64())return RankMessage::Failed;
            for(unsigned at:{24u,16u,8u})job.code.insert(at,1,'-');
            return RankMessage::Offered;
        }
        if(job.command==RankCommand::AcceptDevice&&outcome=="linked"){
            job.profile.pending=false;
            job.profile.linked=job.profile.exists=true;
            if(SaveRank(c,job))return RankMessage::Linked;
            job.profile.pending=true;
            job.profile.linked=job.profile.exists=false;
            return RankMessage::Storage;
        }
        if(job.command==RankCommand::LeaveDevice&&outcome=="left"){
            job.profile.Clear();
            return SaveRank(c,job)?RankMessage::Left:RankMessage::Storage;
        }
        if(job.command==RankCommand::UnlinkDevices&&outcome=="unlinked")return RankMessage::Unlinked;
        if(job.command==RankCommand::CancelInvite&&outcome=="cancelled")return RankMessage::Cancelled;
        return RankMessage::Failed;
    }
    if (skd_rank::ReviewOp(job.command)) {
        const auto statusName=packet.value("status","");
        if(job.command==RankCommand::Inspect){
            if(statusName=="absent")return RankMessage::Absent;
            const int seconds=packet.value("seconds",0);
            if(seconds<1||seconds>600)return RankMessage::Failed;
            job.until=GetTickCount64()+static_cast<ULONGLONG>(seconds)*1000;
            if(statusName=="waiting")return RankMessage::WaitingBrowser;
            if(statusName!="pending")return RankMessage::Failed;
            job.review.tag=packet.value("request","");
            job.review.digits=packet.value("challenge","");
            job.review.time=packet.value("requested","");
            return job.review.Valid()?RankMessage::PendingBrowser:RankMessage::Failed;
        }
        if(job.command==RankCommand::Reject)
            return statusName=="rejected"?RankMessage::Rejected:RankMessage::Failed;
        const bool allowGoals=job.command==RankCommand::ApproveGoals;
        const bool publish=job.command==RankCommand::ApproveShowcase;
        if(packet.value("publish",false)!=publish)return RankMessage::Failed;
        if(statusName!="approved" || packet.value("seconds",0)!=1800 ||
           !packet.contains("choices") || !packet.at("choices").is_boolean() ||
           packet.at("choices").get<bool>()!=allowGoals)return RankMessage::Failed;
        if(publish)return RankMessage::ApprovedShowcase;
        return allowGoals?RankMessage::ApprovedGoals:RankMessage::Approved;
    }
    if (job.command==RankCommand::Issue) {
        auto code=packet.value("code","");
        const int seconds=packet.value("seconds",0);
        if (seconds<1 || seconds>600 || code.size()!=27 || code[6]!='-' || code[13]!='-' || code[20]!='-' ||
            std::count(code.begin(),code.end(),'-')!=3 || code.find_first_not_of("0123456789abcdef-")!=code.npos)
            return RankMessage::Failed;
        job.withdrawal=packet.value("withdrawal","");
        if(!skd_rank::Key(job.withdrawal))return RankMessage::Failed;
        job.code=std::move(code);
        job.until=GetTickCount64()+static_cast<ULONGLONG>(seconds)*1000;
        return RankMessage::Code;
    }
    if (job.command==RankCommand::Forget && packet.value("status","")=="forgotten") {
        job.profile.Clear();
        return SaveRank(c,job)?RankMessage::Deleted:RankMessage::Storage;
    }
    return job.command==RankCommand::Revoke && packet.value("status","")=="revoked"
        ? RankMessage::Revoked : RankMessage::Failed;
}

void CABBIRD_CALL RankStep(void* raw,CabbirdGenerationHandleV1 handle) noexcept {
    auto& c=*static_cast<Context*>(raw);
    auto& panel=c.ranks;
    std::scoped_lock serial(panel.worker);
    RankTask* job{};
    unsigned delay=55;
    RankMessage result=RankMessage::Working;
    try {
        {
            std::scoped_lock lock(c.mutex);
            if (!panel.task || panel.scheduled.id!=handle.id || panel.scheduled.generation!=handle.generation) return;
            panel.scheduled={};
            job=panel.task.get();
            if (!RankActive(c,*job)) result=RankMessage::Changed;
        }
        if (result==RankMessage::Working && !job->initialized) result=BeginRank(c,*job);
        if (result==RankMessage::Working && !job->request) {
            if (!SendRank(c,*job)) {
                // A browser request may expire while waiting for the SDK worker.
                // There is then no HTTP exchange to poll or close.
                if (!job->request) result=RankMessage::Refused;
                else job->completed=0;
            }
        } else if (result==RankMessage::Working && !job->completed) job->completed=job->request->Poll();
        if (result==RankMessage::Working && job->completed && job->request && job->request->Close(0))
            result=FinishRank(c,*job,delay);
    } catch (...) {result=RankMessage::Failed;}
    std::unique_ptr<RankTask> done;
    try {
        std::scoped_lock lock(c.mutex);
        if (!job) return;
        if (result==RankMessage::Working && RankActive(c,*job) && ScheduleRank(c,delay)) return;
        const bool matches=panel.owner==job->owner && c.shareEpoch==job->epoch && c.running;
        done=std::move(panel.task);
        if(result==RankMessage::Code){
            auto& out=panel.departures;
            out.Forget();
            out.active=std::move(job->withdrawal);
            out.validUntil=job->until+1800000;
            if(!matches)DismissBrowser(c);
        }
        if(result==RankMessage::Revoked || result==RankMessage::Rejected || result==RankMessage::Deleted ||
           result==RankMessage::Left || result==RankMessage::Unlinked)panel.departures.Forget();
        if (!matches) {if (panel.state==RankMessage::Working) panel.state=RankMessage::Changed;return;}
        if(result==RankMessage::Revoked || result==RankMessage::Rejected || result==RankMessage::Deleted ||
           result==RankMessage::Left || result==RankMessage::Unlinked){
            panel.lastPanel.clear();panel.panelAcknowledged=0;
        }
        panel.state=result==RankMessage::Working?RankMessage::Failed:result;
        if (job->wrotePanel) {
            panel.lastPanel=job->loadout.dump();panel.panelAcknowledged=GetTickCount64();
            panel.cached.reset();
            panel.builds={};
        }
        skd_rank::Wipe(panel.code);
        panel.review.Clear();
        if(result==RankMessage::Code||result==RankMessage::Offered||result==RankMessage::WaitingBrowser)
            panel.code=std::move(job->code);
        if(result==RankMessage::PendingBrowser)panel.review=job->review;
        panel.until=(!panel.code.empty()||result==RankMessage::PendingBrowser||result==RankMessage::WaitingBrowser)
                        ?job->until:0;
        if (result==RankMessage::Retry || result==RankMessage::Busy)
            panel.retryAt=GetTickCount64()+RankRetryDelay(job->retryAfter);
        if (job->loaded) {
            panel.known=job->profile.exists;
            panel.linked=job->profile.linked;
            panel.pending=job->profile.pending;
            panel.prepared.reset();panel.preview=false;panel.sheetMode=0;
            if (job->profile.cache.is_object()) {
                panel.offset=job->profile.cache.value("offset",0);
                panel.selected=0;
                panel.cached=std::make_shared<const nlohmann::json>(std::move(job->profile.cache));
                panel.offline=job->command==RankCommand::Restore || result==RankMessage::Failed ||
                    result==RankMessage::Retry || result==RankMessage::Busy || result==RankMessage::Refused;
            } else panel.cached.reset();
        }
    } catch (...) {
        std::scoped_lock lock(c.mutex);
        panel.state=RankMessage::Failed;
        done=std::move(panel.task);
    }
}

bool StopRanks(Context& c) {
    auto& panel=c.ranks;
    std::scoped_lock serial(panel.worker);
    auto& out=panel.departures;
    {
        std::scoped_lock draining(out.worker);
        ++out.epoch;
        const auto h=std::exchange(out.scheduled,{});
        if(h.id)c.scheduler->cancel(c.scheduler->user,h);
        if(out.request&&!out.request->Close(200))return false;
        out.request.reset();
        out.completed.reset();
        for(auto& token:out.queue)skd_rank::Wipe(token);
        out.queue.clear();out.Forget();out.retries=0;
    }
    const auto task=std::exchange(panel.scheduled,{});
    if (task.id) c.scheduler->cancel(c.scheduler->user,task);
    if (panel.task && panel.task->request && !panel.task->request->Close(200)) return false;
    panel.task.reset();
    panel.Reset();
    return true;
}
