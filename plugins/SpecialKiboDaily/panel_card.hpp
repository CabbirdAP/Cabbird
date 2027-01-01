// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

// Included in the journal UI, after RankLabel / RankValue. Only the presentation
// fields enter Card. Never serialize a BuildView, owner, upload, or battle result.
bool PercentStat(int id);

namespace local_panel {
using Json=nlohmann::json;
using Snapshot=skd_rank::BuildView;

skd_rank::Subject Picture(const Snapshot& view,bool pet) {
    const auto& data=view.data;
    const int id=data.value(pet?"species":"hero",0);
    if (pet && id>0 && id<=99999999) return {skd_rank::Subject::PetArt,id};
    if (!pet && id>=100000 && id<200000) return {skd_rank::Subject::HeroArt,id};
    return {};
}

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

// Use only the preview the player picked. The rest of the roster is
// never traversed for artwork, and hiding a pet also cancels its read.
skd_rank::ArtList Illustrations(const skd_rank::Builds& builds) {
    using Slot=::skd_export::Images;
    using S=skd_rank::Subject;
    const auto& doc=builds.preview->data;
    skd_rank::ArtList out{};
    if(builds.pets){
        out[Slot::Background]={S::PetBackground,doc.value("species",0)};
        return out;
    }
    out[Slot::Background]={S::Area,0};
    if(!builds.hideCardPet && HasPartner(builds))
        out[Slot::Partner]={S::PetArt,doc.at("pet").get<int>()};
    const auto item=[&](std::size_t at, S::Kind kind, const Json& row) {
        if(row.is_array()&&!row.empty()&&row.front().is_number_integer())
            out[at]={kind,row.front().get<int>()};
    };
    if(doc.contains("gear")){
        const auto& rows=doc.at("gear");
        for(std::size_t i=0;i<rows.size() && i<5;++i)item(Slot::Gear+i,S::Equipment,rows.at(i));
    }
    if(doc.contains("soul"))item(Slot::Gear+5,S::Soul,doc.at("soul"));
    if(doc.contains("skills")){
        const auto& rows=doc.at("skills");
        for(std::size_t i=0;i<rows.size() && i<6;++i)item(Slot::Skill+i,S::Ability,rows.at(i));
    }
    return out;
}

bool Prepare(Context& c,const skd_rank::Builds& b,const std::string& day,Context::Export& job) {
    if(!b.preview || day.empty())return false;
    const auto& view=*b.preview;
    const auto& doc=view.data;
    const auto label=[&](std::string_view id){return RankLabel(c,id);};
    const auto missing=label("panelMissing"),empty=label("panelEmpty");
    const auto name=[&](int id){
        const auto found=view.names.find(id);
        return found==view.names.end()?missing:Caption(found->second,missing);
    };
    const auto number=[](const Json& n){return std::to_string(n.get<std::int64_t>());};
    const auto attr=[&](int id){return label("attr"+std::to_string(id));};
    auto& card=job.card;
    card={};
    job.kind=3;
    card.title=c.text.Text("window.title","Azur Daily")+" · "+label(b.pets?"kibo":"actor");
    card.date=day;
    card.actor=!b.pets;
    card.note=label("localCard")+"  ·  v"+doc.at("patch").get<std::string>();

    const auto add=[&](std::string title,bool paired=false)->auto& {
        return card.panel.emplace_back(::skd_export::PanelSection{std::move(title),paired,{}}).rows;
    };
    const auto petSections=[&](const Json& pet,bool bound) {
        const auto form=pet.at("form").get<unsigned>();
        const std::string description="Lv."+number(pet.at("level"))+"  ·  "+
            (form?SpecialTypeText(c.text,form):label("petPlain"));
        const auto species=name(pet.at("species").get<int>());
        if(!bound) { card.variants=species;card.battle=description; }
        else { card.partnerName=species;card.partnerLevel=description; }
        auto& axes=add(bound?label("partnerName")+"  ·  "+species+"  "+description:label("cardPet"),true);
        for(std::size_t i=0;i<skd_share::Axes.size();++i) {
            const int grade=pet.at("axes").at(i).get<int>();
            axes.emplace_back(attr(skd_share::Axes[i]),grade>=1 && grade<=9?
                std::string(skd_share::Letters[grade-1]):missing);
        }
        const auto& work=pet.at("work");
        if(!work.empty()){
            auto& trades=add(c.text.Text("labor.other","Trade"),true);
            for(const auto& row:work)
                trades.emplace_back(LaborName(c.text,row.at(0).get<int>()),number(row.at(1)));
        }
        auto& traits=add(label("petFactors")+"  ·  "+label("traits"));
        const auto names=[&](std::string_view key,const std::vector<std::string>& values,const Json& ids){
            if(values.empty()){traits.emplace_back(label(key),ids.empty()?empty:missing);return;}
            for(const auto& value:values)traits.emplace_back(label(key),Caption(value,missing));
        };
        names("petFactors",bound?view.boundFactors:view.localFactors,pet.at("genes"));
        names("traits",bound?view.boundTalents:view.localTalents,pet.at("traits"));
    };
    if (b.pets) {
        if(doc.at("day")!=day)return false;
        petSections(doc,false);
    } else {
        card.variants=name(doc.at("hero").get<int>());
        card.battle="Lv."+number(doc.at("level"))+"  ·  "+label("phase")+"  "+number(doc.at("rank"))+
            " / "+number(doc.at("star"))+" / "+number(doc.at("grade"));
        auto& stats=add(label("cardStats"),true);
        if(doc.value("stable",false))for(const auto& row:doc.at("stats")){
            const int id=row.at(0).get<int>();
            const auto value=row.at(1).get<double>()/(id==6?1.:10000.);
            stats.emplace_back(attr(id),RankValue(value,PercentStat(id)));
        }
        if(stats.empty()){
            for(int id:{1,3,5})stats.emplace_back(attr(id),missing);
        }
        auto& gear=add(label("cardGear"));
        const auto equip=[&](std::string_view slot,const Json& row){
            std::string item=missing;
            if(row.is_array() && row.empty())item=empty;
            else if(row.is_array() && row.size()>=3){
                item=name(row.at(0).get<int>())+"  Lv."+number(row.at(1))+"  ★"+number(row.at(2));
                if(row.size()==4)item+="  Q"+number(row.at(3));
            }
            gear.emplace_back(label(slot),std::move(item));
        };
        constexpr std::array slots{"weapon","top","legs","head","wrist"};
        for(std::size_t i=0;i<slots.size();++i)equip(slots[i],doc.at("gear").at(i));
        equip("soul",doc.at("soul"));
        if(!doc.at("skills").empty()){
            auto& skills=add(label("skill"),true);
            for(const auto& row:doc.at("skills")){
                auto title=name(row.at(0).get<int>());
                if(title==missing)title=label("ability")+" "+std::to_string(skills.size()+1);
                skills.emplace_back(std::move(title),"Lv."+number(row.at(1)));
            }
        }
        if(!b.hideCardPet && HasPartner(b)){
            card.companionAt=card.panel.size();
            const auto partner=doc.find("companion");
            if(partner!=doc.end() && partner->is_object() && partner->at("species")==doc.at("pet") &&
               partner->at("patch")==doc.at("patch") && partner->at("day")==day)
                petSections(*partner,true);
            else add(label("partnerName")).emplace_back(label("kibo"),name(doc.at("pet").get<int>()));
        }
    }
    job.message=card.title+"  "+day+"\n"+card.variants+"  "+card.battle+"\n";
    for(const auto& section:card.panel){
        job.message+="\n"+section.heading+"\n";
        for(const auto& [what,value]:section.rows)job.message+=what+"  "+value+"\n";
    }
    job.message+="\n"+card.note;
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
    const auto picture=local_panel::Picture(*b.preview,b.pets);
    const auto requested=local_panel::Illustrations(b);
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
        if(!local_panel::Prepare(c,b,day,job)){failure();return true;}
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
