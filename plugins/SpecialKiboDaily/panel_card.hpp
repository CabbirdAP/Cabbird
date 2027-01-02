// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

// Included in the journal UI, after RankLabel / RankValue. Only the presentation
// fields enter Card. Never serialize a BuildView, owner, upload, or battle result.
bool PercentStat(int id);

namespace local_panel {
using Json=nlohmann::json;
using Snapshot=skd_rank::BuildView;


// An unresolved game display name may have an internal "#number" fallback.
// Keep missing names explicit rather than exporting a database key.
std::string Caption(std::string value,const std::string& missing) {
    if (value.find_first_not_of(" #0123456789")==value.npos ||
        value.find_first_of("\r\n\t")!=value.npos || value.find('\0')!=value.npos) return missing;
    return RankGlyphs(std::move(value));
}

bool HasPartner(const skd_rank::Builds& b) {
    if(b.pets || !b.preview)return false;
    const auto& doc=b.preview->data;
    const auto pet=doc.find("pet");
    return pet!=doc.end() && pet->is_number_integer() && *pet>0;
}

bool Prepare(Context& c,const skd_rank::Builds& b,const std::string& day,Context::Export& job) {
    if(!b.preview || day.empty())return false;
    const auto& view=*b.preview;
    const auto& doc=view.data;
    const auto label=[&](std::string_view id){return RankLabel(c,id);};
    const auto missing=label("panelMissing");
    const auto name=[&](int id){
        const auto found=view.names.find(id);
        return found==view.names.end()?missing:Caption(found->second,missing);
    };
    const auto number=[](const Json& n){return std::to_string(n.get<std::int64_t>());};
    const auto attr=[&](int id){return label("attr"+std::to_string(id));};
    auto page=std::make_shared<::skd_export::ScorePage>();
    auto model=std::make_shared<::skd_export::SheetModel>();
    page->mode=b.landscape?"B2":"B4";
    auto& first=page->entries.emplace_back();
    first.header=label("sheetDaily")+"  /  "+label(c.client=="cn"?"sheetCN":c.client=="jp"?"sheetJP":"sheetGL");
    first.meta="v"+doc.at("patch").get<std::string>()+"   ·   "+day;
    first.title=label(b.pets?"kibo":"actor");
    auto& m=*model;
    first.art=doc.at(b.pets?"species":"hero").get<int>();
    m.hero=!b.pets;m.unit=name(first.art);m.level="Lv."+number(doc.at("level"));
    for(int element:view.guide.elements)m.type.push_back({{}, {},8000000+element});
    m.tone=view.guide.elements.empty()?0:view.guide.elements.front();
    const auto value=[](int id,const Json& v){return RankValue(v.get<double>()/(id==6?1.:10000.),PercentStat(id));};
    const auto join=[&](const std::string& title,const std::vector<std::string>& vals){
        std::string line;
        bool head=true;
        auto flush=[&](){if(line.empty())return;m.effects.push_back({head?title:"",line});line.clear();head=false;};
        int count=0;
        for(const auto& s:vals){
            if(s.empty())continue;
            if(++count>3||line.size()+s.size()>95){flush();count=1;}
            if(!line.empty())line+="    ";
            line+=s;
        }
        flush();
    };
    const auto stats=[&](const Json& obj,bool appendix){
        std::map<int,Json> map;
        if(obj.contains("stats"))for(const auto& r:obj.at("stats"))map.emplace(r[0].get<int>(),r[1]);
        std::vector<std::string> tail;
        auto emit=[&](int id){
            if(!map.contains(id))return;
            auto val=value(id,map.at(id));
            if(!appendix&&m.stats.size()<14)m.stats.push_back({attr(id),val,
                (id==1||id==3||id==5||id==6||id==7||id==8||id==21||id==22||id==23||id==24||id==29||id==105||id==229||id==230||id==231)?8100000+id:0});
            else tail.push_back(attr(id)+" "+val);
            map.erase(id);
        };
        for(int id:{5,1,3,7,230,229,8,222,6,105,21,22,23,24,29,231})emit(id);
        while(!map.empty())emit(map.begin()->first);
        join(appendix?label("partnerName"):label("cardStats"),tail);
    };
    const auto petArt=[](const Json& pet){
        int id=pet.at("species").get<int>(),form=pet.at("form").get<int>(),variant=pet.value("variant",0);
        if(form==1||form==3)return variant>0&&variant<=3?id+7000000+(variant-1)*100000:0;
        return id+6000000;
    };
    const auto petDetails=[&](const Json& pet,bool bound){
        const int form=pet.at("form").get<int>();
        auto kind=form?SpecialTypeText(c.text,form):label("petPlain");
        if(bound){
            m.partner={label("partnerName"),name(pet.at("species").get<int>()),petArt(pet)};
            m.effects.push_back({m.partner.label,m.partner.value+"  Lv."+number(pet.at("level"))+"  "+kind});
        }else{
            m.kind=kind;m.art=petArt(pet);m.subtitle=label("cardPet");
            first.score=m.level;first.tag=kind;
        }
        stats(pet,bound);
        std::vector<std::string> axes,base,work,life;
        int full=0;
        for(std::size_t i=0;i<6;++i){
            const int id=skd_share::Axes[i],g=pet.at("axes").at(i).get<int>();
            const std::string grade=g>=1&&g<=9?std::string(skd_share::Letters[g-1]):missing;
            if(g==9)++full;
            std::string points;
            if(pet.contains("potential")&&!pet.at("potential")[i].is_null())points=number(pet.at("potential")[i]);
            axes.push_back(attr(id)+" "+grade+(points.empty()?"":" ("+points+")"));
            if(!bound){
                first.axes.push_back({attr(id),grade,(g*10000+4)/9});
                auto& part=m.gear.emplace_back();
                part.name=attr(id);part.detail=grade;
                if(!points.empty())part.rows.push_back({label("panelPoints"),points});
            }
            if(pet.contains("values")&&pet.at("values").size()==6){
                const auto& r=pet.at("values")[i];
                auto v=value(id,r[0])+(r[1].get<double>()<0?" ":" + ")+value(id,r[1]);
                if(!bound&&!pet.contains("stats"))m.stats.push_back({attr(id),v,8100000+id});
                else base.push_back(attr(id)+" "+v);
            }
        }
        if(bound)join(label("cardPet"),axes);
        for(const auto& k:{"rank","favor","crown"})if(pet.contains(k))
            life.push_back(label(std::string("life")+k)+" "+number(pet.at(k)));
        if(!bound){
            for(const auto& s:life)m.extra+=s+"   ";
            m.extra+=label("fullAxes")+" "+std::to_string(full)+" / 6";
            if(m.stats.empty())for(std::size_t i=0;i<6;++i)m.stats.push_back({m.gear[i].name,m.gear[i].detail,8100000+int(skd_share::Axes[i])});
        }else join(label("partnerName"),life);
        for(const auto& r:pet.at("work")){
            int jobId=r[0].get<int>();
            auto v=number(r[1]);
            if(pet.contains("ceilings"))for(const auto& limit:pet.at("ceilings"))if(limit[0]==jobId)v+=" / "+number(limit[1]);
            auto labor=LaborName(c.text,jobId);
            work.push_back(labor+" "+v);
            if(!bound&&m.skills.size()<6)m.skills.push_back({labor,v,8200000+jobId});
        }
        join(label("petFactors"),bound?view.boundFactors:view.localFactors);
        join(label("traits"),bound?view.boundTalents:view.localTalents);
        join(c.text.Text("labor.other","Trade"),work);
        join(label("panelBase"),base);
    };
    if(b.pets){
        if(doc.at("day")!=day)return false;
        petDetails(doc,false);
    }else{
        m.art=first.art;m.back=8700000+first.art;m.emblem=8300000+first.art;
        m.stage=std::clamp(doc.at("grade").get<int>(),0,6);
        m.steps=view.guide.stages;
        m.kind=number(doc.at("star"))+"★    "+label("liferank")+" "+number(doc.at("rank"))+"    "+label("tuning")+" "+number(doc.at("grade"));
        if(m.stage&&m.steps.size()>=std::size_t(m.stage))m.subtitle=m.steps[m.stage-1];
        first.tag=m.kind;
        auto equip=[&](const Json& row,bool weapon){
            if(!row.is_array()||row.size()<3)return;
            const int id=row[0].get<int>();
            ::skd_export::SheetPart part;
            part.name=name(id);part.id=id;part.detail="Lv."+number(row[1])+"   "+number(row[2])+"★";
            if(auto ref=view.guide.parts.find(id);ref!=view.guide.parts.end()){
                const auto& data=ref->second;
                if(!data.quality.empty())part.detail=data.quality+"  "+part.detail;
                for(const auto& n:data.attrs)part.rows.push_back({n.label,RankValue(n.value/(n.percent?10000.:1.),n.percent)});
                for(const auto& [idx,skill]:data.skills)part.rows.push_back({skill.first,"Lv."+std::to_string(skill.second)});
            }
            if(weapon)m.weapon=std::move(part);else m.gear.push_back(std::move(part));
        };
        for(std::size_t i=0;i<doc.at("gear").size();++i)equip(doc.at("gear")[i],i==0);
        equip(doc.at("soul"),false);
        for(const auto& bonus:view.guide.sets)m.effects.push_back({bonus.title+" · "+std::to_string(bonus.count)+label("setCount"),bonus.detail});
        if(doc.value("stable",false))stats(doc,false);
        if(!m.stats.empty()){first.caption=m.stats[0].label;first.score=m.stats[0].value;}
        else m.base=label("panelMissing");
        std::vector<std::string> skillNames,stages;
        for(const auto& r:doc.at("skills")){
            int id=r[0].get<int>();auto lv="Lv."+number(r[1]);auto title=name(id);
            if(m.skills.size()<6)m.skills.push_back({title,lv,id});
            skillNames.push_back(title+" "+lv);
        }
        join(label("skill"),skillNames);
        for(int i=0;i<m.stage&&i<int(m.steps.size());++i)if(!m.steps[i].empty())stages.push_back(std::to_string(i+1)+" · "+m.steps[i]);
        if(stages.size()>1)join(label("tuning"),stages);
        if(!b.hideCardPet&&HasPartner(b)){
            if(doc.contains("companion")&&doc.at("companion").at("species")==doc.at("pet")&&doc.at("companion").at("patch")==doc.at("patch")&&doc.at("companion").at("day")==day)
                petDetails(doc.at("companion"),true);
            else m.partner={label("partnerName"),name(doc.at("pet").get<int>()),doc.at("pet").get<int>()};
        }
    }
    const auto& ramps=::skd_export::Templates().at("artTones");
    m.tone=ramps.value(std::to_string(m.art),m.tone);
    first.profile=std::move(model);
    page->Prepare();
    job.kind=3;job.card={};job.card.ranking=true;job.card.date=day;job.card.title=label("sheetDaily");
    job.card.sheet=std::move(page);
    job.message=job.card.sheet->Caption();
    return true;
}
} // namespace local_panel

bool DrawLocalPanelCard(const CabbirdUiServiceV1* ui,Context& c,const skd_rank::Builds& b,
                        const std::string& owner) {
    if(!b.preview || b.request || b.verify || b.confirm || b.remove)return false;
    const auto text=[&](std::string_view key){return RankLabel(c,key);};
    const auto line=[&](const std::string& value){DailyLine(ui,StringView(value));};
    const auto failure=[&]{line(c.text.Text("export.failed","Could not complete the operation."));};
    if(b.expires<=GetTickCount64()){
        line(text("panelExpired"));
        return false;
    }
    Context::Export draft;
    std::string selectedDay;
    {std::scoped_lock lock(c.mutex);selectedDay=c.ledger.date;}
    if(b.sheetInput.lock()==b.preview&&b.sheetHidesPet==b.hideCardPet&&b.sheetLandscape==b.landscape&&
       b.sheetDay==selectedDay&&b.sheetLocale==c.text.Locale())draft.card.sheet=b.localSheet;
    if(!draft.card.sheet){
        try{if(!local_panel::Prepare(c,b,selectedDay,draft))return false;}catch(...){return false;}
    }
    const auto [picture,requested]=skd_rank::ScoreArt(*draft.card.sheet);
    auto& live=c.ranks.builds;
    // All reads of the mutable selection are under the account lock. Use
    // the immutable preview to prepare the job after releasing it.
    const auto current=[&]{
        return SessionReady(c) && c.ranks.owner==owner && PlayerKey(c,c.account)==owner &&
            live.open && live.preview==b.preview && live.pets==b.pets &&
            live.hideCardPet==b.hideCardPet && !live.request && !live.verify &&
            !live.confirm && !live.remove && live.expires>GetTickCount64();
    };
    bool loading{},hasArt{},busy{},saved{};
    std::string day,notice;
    {
        std::scoped_lock lock(c.mutex);
        if(!current())return false;
        day=c.ledger.date;
        live.sheetInput=b.preview;live.sheetHidesPet=b.hideCardPet;live.sheetLandscape=b.landscape;
        live.sheetDay=selectedDay;live.sheetLocale=c.text.Locale();live.localSheet=draft.card.sheet;
        busy=c.exporting;
        if(live.localCardSource.lock()==b.preview && c.exportKind==3) {
            saved=c.exportSuccess;
            notice=c.exportNotice;
        }
        auto& art=c.ranks.art;
        if(picture.kind!=skd_rank::Subject::None){
            art.Select(picture,requested);
            hasArt=art.wanted==picture && !!art.ready;
            loading=art.wanted==picture && art.work.load() && GetTickCount64()<art.deadline;
        }
    }
    line(text("localCard")+(hasArt?"  ·  "+text("withArt"):""));
    if(busy){line(text("busyExport"));return false;}
    if(local_panel::HasPartner(b)){
        const auto toggle=text(b.hideCardPet?"cardShowPet":"cardHidePet");
        if(DailyButton(ui,toggle+"###daily-local-show-partner",false)){
            std::scoped_lock lock(c.mutex);
            if(current()){
                live.hideCardPet=!b.hideCardPet;
                live.localCardSource.reset();
            }
            return true;
        }
    }
    if(DailyButton(ui,text(b.landscape?"sheetSquare":"sheetWide")+"###daily-local-ratio",false)){
        std::scoped_lock lock(c.mutex);
        if(current()){live.landscape=!b.landscape;live.localCardSource.reset();}
        return true;
    }
    if(loading){line(text("working"));return false;}
    if(!DailyButton(ui,text("export")+"###daily-local-save",true)){
        if(!notice.empty()){
            if(saved)line(text("save")+"  "+notice);
            else failure();
        }
        return false;
    }
    try{
        Context::Export job;
        if(day!=selectedDay||!local_panel::Prepare(c,b,day,job)){failure();return true;}
        std::scoped_lock lock(c.mutex);
        if(!current() || c.exporting || c.ledger.date!=day)return true;
        if(picture.kind!=skd_rank::Subject::None && c.ranks.art.wanted==picture && c.ranks.art.extras==requested){
            job.card.portrait=c.ranks.art.ready;
            job.card.images=c.ranks.art.images;
        }
        job.owner=c.account;
        job.day=day;
        std::scoped_lock persist(c.persistMutex);
        if(c.persistStopping || c.exportJob)return true;
        live.localCardSource=b.preview;
        c.exportNotice.clear();
        c.exportJob=std::move(job);
        SchedulePersistLocked(c,0);
        c.exporting=c.persistTask.id!=0;
        if(!c.exporting){
            c.exportJob.reset();
            c.exportKind=3;
            c.exportSuccess=false;
            c.exportNotice="-";
        }
    }catch(...){failure();}
    return true;
}
