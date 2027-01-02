// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "rank_labels.hpp"

std::string_view RankStatus(RankMessage msg) {
    switch(msg) {
        case RankMessage::Working: return "working";
        case RankMessage::Missing: return "missing";
        case RankMessage::Partial: return "partial";
        case RankMessage::None: return "none";
        case RankMessage::Storage: return "storage";
        case RankMessage::Retry: return "retry";
        case RankMessage::Busy: return "busy";
        case RankMessage::Refused: return "refused";
        case RankMessage::Unavailable: return "unavailable";
        case RankMessage::Deleted: return "deleted";
        case RankMessage::Revoked: return "revoked";
        case RankMessage::Failed: return "failed";
        case RankMessage::Linked: return "linked";
        case RankMessage::Cancelled: return "cancelled";
        case RankMessage::Unlinked: return "unlinked";
        case RankMessage::Left: return "left";
        case RankMessage::WrongDevice: return "wrongDevice";
        case RankMessage::Changed: return "changed";
        case RankMessage::WaitingBrowser: return "waitingBrowser";
        case RankMessage::PendingBrowser: return "pendingBrowser";
        case RankMessage::Absent: return "absent";
        case RankMessage::Approved: return "approved";
        case RankMessage::ApprovedShowcase: return "approvedShowcase";
        case RankMessage::ApprovedGoals: return "approvedGoals";
        case RankMessage::Rejected: return "rejected";
        default: return {};
    }
}

std::string RankValue(double v,bool percent=false) {
    char buf[72]{};
    std::snprintf(buf,sizeof(buf),"%.4f",v*(percent?100.0:1.0));
    std::string result(buf);
    while (result.ends_with('0')) result.pop_back();
    if (result.ends_with('.')) result.pop_back();
    if (percent) result+='%';
    return result;
}

// The host's CJK glyph range omits the Unicode Roman numeral block.
std::string RankGlyphs(std::string name) {
    constexpr std::array<std::string_view,12> glyph{"Ⅰ","Ⅱ","Ⅲ","Ⅳ","Ⅴ","Ⅵ","Ⅶ","Ⅷ","Ⅸ","Ⅹ","Ⅺ","Ⅻ"};
    constexpr std::array<std::string_view,12> latin{"I","II","III","IV","V","VI","VII","VIII","IX","X","XI","XII"};
    if (name.find("\xe2\x85")==name.npos) return name;
    for (std::size_t i=0;i<glyph.size();++i) {
        for (auto pos=name.find(glyph[i]);pos!=name.npos;pos=name.find(glyph[i],pos+latin[i].size()))
            name.replace(pos,glyph[i].size(),latin[i]);
    }
    return name;
}

#include "panel_card.hpp"
#include "panel_ui.hpp"

// Labels arrive with the result page. They are never followed as a link or
// passed to the host as an ID. Old encrypted pages still work without them.
std::string RankWord(const nlohmann::json& page,const std::string& key) {
    const auto d=page.find("display");
    if (d==page.end()) return {};
    const auto names=d->find("names");
    if (names==d->end()) return {};
    const auto value=names->find(key);
    if (value==names->end() || !value->is_string()) return {};
    const auto& s=value->get_ref<const std::string&>();
    if (s.size()>384 || s.find("##")!=s.npos || std::ranges::any_of(s,[](unsigned char c){return c<32 || c==127;})) return {};
    return RankGlyphs(s);
}

std::string RankTerm(const nlohmann::json& page,const nlohmann::json& row,
                     std::string_view field,const nlohmann::json& id) {
    if (!id.is_number_integer()) return {};
    auto key=id.dump();
    if (field=="pool" && row.at("code").get_ref<const std::string&>().starts_with("A")) {
        const auto& cohort=row.at("cohort").get_ref<const std::string&>();
        const auto start=cohort.find('/',cohort.find('/')+1);
        if (start!=cohort.npos) key="banner:"+cohort.substr(start+1,cohort.find('/',start+1)-start-1);
    } else if (field=="stage") key="stage:"+key;
    else if (field=="enemy" || field=="form") key=std::string(field)+":"+key;
    auto label=RankWord(page,key);
    return label.empty()?"#"+id.dump():label;
}

std::string RankCaption(Context& c,const nlohmann::json& page,const nlohmann::json& row) {
    const auto& fields=row.at("summary");
    auto title=RankLabel(c,row.value("code",""));
    for (const auto* key:{"stage","skill","hero","species","egg","pool"}) {
        if (!fields.contains(key)) continue;
        title+=" · "+RankTerm(page,row,key,fields.at(key));
        break;
    }
    if (fields.contains("stat")) title+=" · "+RankLabel(c,"attr"+fields.at("stat").dump());
    if (fields.contains("job")) title+=" · "+LaborName(c.text,fields.value("job",0));
    if (fields.contains("day")) title+=" · "+fields.value("day","");
    return title;
}

std::string RankDisplayValue(Context& c,const nlohmann::json& page,std::size_t index) {
    const auto& row=page.at("items").at(index);
    const auto& s=row.at("summary");
    const auto code=row.value("code","");
    const auto d=page.find("display");
    if (d!=page.end() && d->is_object() && d->value("lang","")==c.text.Locale()) {
        const auto list=d->find("values");
        if (list!=d->end() && list->is_array() && index<list->size() && list->at(index).is_string()) {
            const auto& v=list->at(index).get_ref<const std::string&>();
            if (!v.empty() && v.size()<=160 && v.find_first_of("\n\r")==v.npos) return v;
        }
    }
    const auto stat=s.value("stat",0);
    const auto value=s.at("value").get<double>();
    if (code=="E02") return RankValue(value/100,true);
    auto text=RankValue(value,s.value("method","")=="wilson" || code=="A10" || (stat && PercentStat(stat)));
    if(c.text.Locale()=="en-US") {
        if(code=="A01" || code=="A02" || code=="A03" || code=="A04" || code=="A11") text+=" pulls";
        if(code=="E06") text+=" DPS";
        if(code=="E08") text+=" stagger/s";
        if(code=="B13" || code=="C07") text+=" rainbow";
    }
    if (code=="B11" || code=="C06") text+=" / 6";
    for (auto id:{"A13","A14","B09","B10","B12","B14","B16","B17","B18","C01","C05","C08","C10","C12","D10"})
        if (code==id) return text+" / 100";
    return text;
}


using RankFields=std::vector<std::pair<std::string,std::string>>;
RankFields RankDetails(Context& c,const nlohmann::json& page,std::size_t index) {
    const auto& row=page.at("items").at(index);
    RankFields values;
    const auto& s=row.at("summary");
    const bool wilson=s.value("method","")=="wilson";
    const auto add=[&](std::string_view label,const std::string& text) {
        values.emplace_back(RankLabel(c,label),text);
    };
    const int stat=s.value("stat",0);
    if (wilson) add("rate",std::to_string(s.value("hits",0))+" / "+
        std::to_string(s.value("trials",0))+"  "+RankValue(s.value("rate",0.0),true));
    add(stat?"attr"+std::to_string(stat):wilson?"lower":"score",RankDisplayValue(c,page,index));
    if (s.contains("spread")&&s.at("spread").is_object()) {
        const auto& q=s.at("spread");
        add("spread",RankValue(q.value("base",0.),true)+" / "+RankValue(q.value("middle",0.),true)+" / "+RankValue(q.value("peak",0.),true));
    }
    const std::string code=row.value("code","");
    const char mode=code.empty()?' ':code[0];
    const auto metric=[&](double v) {
        if(code=="E02")return RankValue(v/100,true);
        return RankValue(v,wilson || code=="A10" || (stat && PercentStat(stat)));
    };
    const auto benchmark=row.find("benchmark");
    if (row.value("n",0)>=3 && benchmark!=row.end() && benchmark->is_object()) {
        for (const auto key : {"above","median","below"}) {
            const auto it=benchmark->find(key);
            if (it!=benchmark->end() && it->is_number())
                add(std::string_view(key)=="median"?"against":std::string_view(key)=="above"?"peerAbove":"peerBelow",
                    metric(it->get<double>()));
        }
    } else if(row.value("n",0)>=3 && row.contains("median") && row.at("median").is_number()) {
        add("against",metric(row.at("median").get<double>()));
    }
    if(row.value("n",0)>=3 && row.contains("high") && row.at("high").is_number())
        add("high",metric(row.at("high").get<double>()));
    if (const auto b=row.find("budget");b!=row.end() && b->is_object()) {
        const int n=b->value("n",0),rank=b->value("rank",0),tied=b->value("tied",0);
        if(n==1)add("budget",RankLabel(c,"single"));
        else if(n>1 && rank>0 && rank<=n && tied>0 && tied<=n-rank+1) {
            add("budget",std::to_string(rank)+" / "+std::to_string(n)+" · "+
                RankLabel(c,"tied")+" "+std::to_string(tied));
            add("budgetMid",RankValue((n-rank+1-tied*0.5)/n,true));
        }
    }
    if(wilson && s.contains("high") && s.at("high").is_number())
        add("upper",RankValue(s.at("high").get<double>(),true));
    const auto actual=[&](const char* field,const char* key) {
        if (s.contains(field) && s.at(field).is_number_integer())
            add(key,s.at(field).dump());
    };
    const auto named=[&](const char* field,const char* key) {
        if (s.contains(field) && s.at(field).is_number_integer() && s.at(field)>0)
            add(key,RankTerm(page,row,field,s.at(field)));
    };
    const auto list=[&](const char* field,const char* key,bool first=false) {
        if (!s.contains(field) || !s.at(field).is_array()) return;
        std::string words;
        for (const auto& id:s.at(field)) if (id.is_number_integer() && id>0) {
            if (!words.empty()) words+=" / ";
            words+=RankTerm(page,row,field,id);
            if (first) break;
        }
        if (!words.empty()) add(key,words);
    };
    if (s.contains("day") && s.at("day").is_string()) add("period",s.at("day").get<std::string>());
    if(code=="E06"||code=="E08"){
        add(s.value("mode","")=="burst"?"simBurst":"simSteady","v"+s.value("modelVersion",""));
        named("enemy","enemy");
        add("elapsed",RankValue(s.value("seconds",0.0),false)+" s");
        add("simGap",RankValue(s.value("deficit",0.0),false));
    }
    if(code=="E07"){
        add("simSupport",RankDisplayValue(c,page,index));
    }
    named("hero","actor");actual("level","level");named("item","got");
    named("skill","ability");
    if (s.contains("lv") && s.contains("cap")) add("skill",s.at("lv").dump()+" / "+s.at("cap").dump());
    list("weapon","weapon",true);list("soul","soul",true);named("pet","partnerName");
    list("awards","award");
    named("pool","pool");named("species","kibo");named("egg","egg");
    if (s.contains("job")) add("traits",LaborName(c.text,s.value("job",0)));
    if (s.contains("form")) {
        const auto form=RankWord(page,"form:"+s.at("form").dump());
        if (!form.empty()) add("form",form);
    }
    if(s.contains("rainbow"))list("rainbow","factor");
    else named("factor","factor");
    list("matched","fit");list("penalty","penalty");list("traits","traits");
    actual("gap","range");
    if(mode=='A'){
        actual("n","pullTotal");actual("gold","five");actual("carry","carry");actual("first","first");
        if(s.value("known",0)>0||code=="A13")actual("up","targetCount");
        actual("tens","tenTimes");actual("cycles","cycles");actual("remaining","unfinished");actual("pools","poolCount");
    }else if(mode=='B'){
        actual("n",code=="B09"?"speciesTotal":"captureTotal");actual("amount","formTotal");
        actual("minutes","minutes");actual("deaths","defeated");actual("renewed","renewed");
    }else if(mode=='C'){
        actual("n","eggTotal");actual("kinds","eggTypes");
    }else if(mode=='D'){
        actual("products","products");actual("rareCount","rareCount");actual("count","kinds");
        if(s.contains("productRate")&&s.at("productRate").is_number())
            add("productRate",RankValue(s.at("productRate").get<double>(),true));
        actual("hitBoxes","hitBoxes");actual("boxes","boxes");actual("tail","tail");
        actual("duplicates","duplicates");
    }
    if(s.contains("share")&&s.at("share").is_number())
        add(s.value("method","")=="published-weights"?"weightShare":"sampleShare",
            RankValue(s.at("share").get<double>(),true));
    actual("individuals","individuals");actual("full","perfect");actual("samples","comparable");
    list("other","otherTraits");
    if (s.contains("axes") && s.at("axes").is_array() && s.at("axes").size()==6) {
        std::string text;
        for (const auto& val:s.at("axes")) {
            if (!text.empty()) text+=" / ";
            const auto i=val.get<std::size_t>();
            text+=i && i<=skd_share::Letters.size()?skd_share::Letters[i-1]:std::string_view("—");
        }
        add("grade",text);
        const auto reference=s.find("axesReference");
        const auto count=s.value("individuals",0);
        if(count>1 && count<=1000000000 && reference!=s.end() &&
            reference->is_array() && reference->size()==6) {
            static constexpr const char* attributes[]={"attr5","attr1","attr3","attr7","attr230","attr229"};
            for(std::size_t i=0;i<6;i++) {
                const auto& bin=reference->at(i);
                if(!bin.is_array() || bin.size()!=3 || !bin.at(0).is_number_integer() ||
                    !bin.at(1).is_number_integer() || !bin.at(2).is_number_integer())continue;
                const auto below=bin.at(0).get<std::int64_t>(),same=bin.at(1).get<std::int64_t>();
                const auto middle=bin.at(2).get<std::size_t>();
                const auto current=s.at("axes").at(i).get<std::size_t>();
                if(below<0 || below>=count || same<=0 || same>count-below ||
                    !current || !middle || current>skd_share::Letters.size() || middle>skd_share::Letters.size())continue;
                add(attributes[i],std::string(skd_share::Letters[current-1])+"  "+
                    RankLabel(c,"gradeMedian")+" "+std::string(skd_share::Letters[middle-1])+
                    "  "+RankLabel(c,"gradeTie")+" "+std::to_string(same)+"/"+std::to_string(count)+
                    "  "+RankLabel(c,"pctGrade")+" "+RankValue((static_cast<double>(below)+static_cast<double>(same)*0.5)/count,true));
            }
        }
    }
    return values;
}

// Choose a compact (five rows) or extended (up to eight) view. The comparison
// table's sort order. The private session and the cohort key stay out.
RankFields CardFields(Context& c,const std::string& code,const RankFields& fields,bool hide) {
    RankFields result;
    if(hide || code.empty())return result;
    const auto select=[&](std::initializer_list<std::string_view> labels){
        for(const auto key:labels){
            if(result.size()>=8)break;
            const auto word=RankLabel(c,key);
            const auto found=std::ranges::find_if(fields,[&](const auto& v){return v.first==word;});
            if(found!=fields.end()&&std::ranges::find(result,*found)==result.end())result.push_back(*found);
        }
    };
    if(code[0]=='A')select({"pool","got","award","score","pullTotal","carry","range","rate","five","unfinished","cycles"});
    if(code[0]=='B'||code[0]=='C')select({"kibo","form","egg","score","grade","factor","fit","penalty","traits","defeated","renewed","minutes","captureTotal","eggTotal","period"});
    if(code[0]=='D')select({"pool","score","rate","products","rareCount","kinds","tail","duplicates","productRate"});
    if(code[0]=='E'){
        select({"actor","enemy","score"});
        if(!fields.empty()&&(code=="E01"||code=="E03"||code=="E07"||code=="E11"))result.push_back(fields.front());
        select({"level","weapon","soul","partnerName","ability","skill"});
    }
    for(const auto& value:fields)
        if(result.size()<8&&std::ranges::find(result,value)==result.end())result.push_back(value);
    return result;
}

// Shared display tickets are an optional addition to compact results. A
// cached page from an older build is still exportable without network I/O.
::skd_export::ScoreEntry LocalRankEntry(Context& c,const nlohmann::json& page,std::size_t index,bool hide) {
    using namespace ::skd_export;
    const auto& row=page.at("items").at(index);
    const auto& s=row.at("summary");
    const auto code=row.value("code","");
    const auto txt=[&](std::string_view id){return RankLabel(c,id);};
    ScoreEntry e;
    const auto server=txt(c.client=="cn"?"sheetCN":c.client=="jp"?"sheetJP":"sheetGL");
    const auto date=page.value("asOf","").substr(0,10);
    const auto edition=page.value("batchRef",""),rule=page.value("rule","");
    e.header=txt("sheetDaily")+"  /  "+server+"  ·  "+txt("sheet"+code.substr(0,1));
    e.meta=rule+(edition.size()==12?"   ·   "+edition:"")+"   ·   "+date;
    e.stamp=txt("sheetStamp");
    e.title=txt(code);
    const int rank=row.at("rank"),n=row.at("n"),tied=row.at("tied"),below=n-rank-tied+1;
    const bool solo=n==1,same=code=="E03" && tied==n;
    e.tag=txt(solo?"sheetSolo":same?"same":tied>1?"sheetTie":"sheetPos");
    e.place=solo || same?txt("sheetCount")+" "+std::to_string(n):"#"+std::to_string(rank)+" / "+std::to_string(n);
    e.badge=e.tag;
    e.legend=txt("sheetAgainst");
    e.strip={{txt("sheetCount"),std::to_string(n)}};
    if(!solo && !same){
        e.strip.push_back({txt("sheetPlace"),std::to_string(rank-1)});
        e.strip.push_back({txt("sheetTies"),std::to_string(tied)});
        e.strip.push_back({txt("sheetLower"),std::to_string(below)});
        e.mark=RankValue(std::round((below+tied*.5)/n*10000.)/10000.,true);
        e.note=e.strip[tied>1?2:3].label+" "+std::to_string(tied>1?tied:below);
    }
    e.cover=code[0]=='A'?104001:code[0]=='B'?500020:code[0]=='C'?500573:code[0]=='D'?10014:101010;
    // Start from public rank + cohort size. No species, pool, date of play,
    // equipment, award, or original summary is copied into a hidden export.
    if(hide){
        e.rows={{txt("sheetServer"),server},{txt("sheetDate"),date},{txt("sheetVersion"),rule}};
        e.caption=e.tag;e.score=e.place;e.tag=txt("sheetHidden");e.place.clear();e.note.clear();
        e.badge.clear();
        return e;
    }
    e.caption=txt("sheetValue");
    e.score=s.value("method","")=="wilson"?RankValue(s.value("rate",0.),true):RankDisplayValue(c,page,index);
    const auto caption=RankCaption(c,page,row);
    if(caption.starts_with(e.title+" · "))e.sub=caption.substr(e.title.size()+4);
    const auto id=[](const nlohmann::json& v){
        return v.is_number_integer() && v>0 && v<=99999999?v.get<int>():0;
    };
    const auto name=[&](int v){
        const auto text=RankWord(page,std::to_string(v));
        return text.empty()?"#"+std::to_string(v):text;
    };
    for(const auto* key:{"hero","species","item","egg"}){
        const auto it=s.find(key);
        if(it!=s.end() && (e.art=id(*it))!=0)break;
    }
    if(s.contains("axes") && s.at("axes").is_array() && s.at("axes").size()==6){
        static constexpr const char* labels[]={"attr5","attr1","attr3","attr7","attr230","attr229"};
        for(const auto& a:s.at("axes")){
            const auto v=id(a);
            if(!v || std::size_t(v)>skd_share::Letters.size()){e.axes.clear();break;}
            e.axes.push_back({txt(labels[e.axes.size()]),std::string(skd_share::Letters[v-1]),(v*10000+4)/9});
        }
    }
    std::vector<ScoreField> slots;
    if(code[0]=='A'){
        e.pool=e.sub.empty()?e.title:e.sub;
        e.pullTitle=txt("sheetPulls")+"  /  "+e.pool;
        e.pullCount=txt("sheetBanner");e.pullNote=txt("sheetBreak");
        e.record=txt("sheetBrief");
        if(s.contains("n") && s.contains("gold"))
            e.detail=txt("pullTotal")+" "+s.at("n").dump()+"    "+txt("five")+" "+s.at("gold").dump();
        if(s.contains("prizes") && s.at("prizes").is_array()){
            for(const auto& prize:s.at("prizes")){
                if(prize.size()!=3 || !prize.is_array() || !id(prize[0]) || e.prizes.size()==7)continue;
                const auto key=id(prize[0]),gap=id(prize[1]),count=id(prize[2]);
                auto cost=gap?std::to_string(gap)+" "+txt("sheetUnit"):std::string("—");
                if(count>1)cost+=" ×"+std::to_string(count);
                e.prizes.push_back({name(key),cost,key});
                if(!e.art)e.art=key;
                if(slots.size()<5)slots.push_back(e.prizes.back());
            }
            if(!e.prizes.empty())e.record=txt("five");
        }
    }else if(code[0]=='E'){
        const auto append=[&](const nlohmann::json& data){
            if(data.is_array() && data.size()>=2 && id(data[0]) && data[1].is_number_integer() && slots.size()<6)
                slots.push_back({name(id(data[0])),"Lv."+data[1].dump(),id(data[0])});
        };
        if(s.contains("weapon"))append(s.at("weapon"));
        if(s.contains("gear") && s.at("gear").is_array())for(const auto& piece:s.at("gear"))append(piece);
        if(s.contains("soul"))append(s.at("soul"));
    }
    if(e.art)e.name=name(e.art);
    if(slots.empty())for(const auto& a:e.axes)slots.push_back({a.label,a.value});
    if(!slots.empty())e.strip=std::move(slots);
    for(const auto& [key,value]:CardFields(c,code,RankDetails(c,page,index),false)){
        if(e.rows.size()==6)break;
        if(value.empty() || value.size()>112 || key==txt("grade"))continue;
        e.rows.push_back({key,value});
    }
    return e;
}

std::shared_ptr<const ::skd_export::ScorePage> RankSheet(Context& c,const nlohmann::json& cache,
        std::size_t index,const std::string& mode,bool hide){
    using namespace ::skd_export;
    if(hide && mode!="B2" && mode!="B4")return {};
    auto page=std::make_shared<ScorePage>();
    page->mode=mode;
    for(const auto i:ScoreSelection(cache.at("items"),index,mode)){
        ScoreEntry entry;
        if(hide || !ReadEntry(cache,i,c.text.Locale(),entry))
            entry=LocalRankEntry(c,cache,i,hide);
        page->entries.emplace_back(std::move(entry));
    }
    if(!page->Fits())return {};
    page->Prepare();
    return page;
}

bool ExportRank(Context& c,const std::string& owner,const nlohmann::json& cache,
                std::shared_ptr<const ::skd_export::ScorePage> sheet) {
    if(!sheet || !sheet->Fits())return false;
    Context::Export job;
    job.kind=3;
    auto& card=job.card;
    card.ranking=true;
    card.title=RankLabel(c,"sheetDaily");
    card.date=cache.value("asOf","").substr(0,10);
    card.sheet=std::move(sheet);
    job.message=card.sheet->Caption();
    const auto [subject,list]=skd_rank::ScoreArt(*card.sheet);
    std::scoped_lock lock(c.mutex);
    if (!SessionReady(c) || PlayerKey(c,c.account)!=owner || c.exporting ||
        !c.ranks.cached || c.ranks.cached.get()!=&cache ||
        !c.ranks.preview || c.ranks.prepared!=card.sheet) return false;
    if(c.ranks.art.wanted==subject && c.ranks.art.extras==list){
        card.portrait=c.ranks.art.ready;
        card.images=c.ranks.art.images;
    }
    job.owner=c.account;
    job.day=c.ledger.date;
    std::scoped_lock persist(c.persistMutex);
    if (c.persistStopping || c.exportJob) return false;
    c.exportNotice.clear();
    c.exportJob=std::move(job);
    SchedulePersistLocked(c,0);
    c.exporting=c.persistTask.id!=0;
    if (!c.exporting) c.exportJob.reset();
    return c.exporting;
}

bool DrawRanks(const CabbirdUiServiceV1* ui,Context& c,const CommunityView& view) {
    const auto txt=[&](std::string_view k){return RankLabel(c,k);};
    const auto line=[&](const std::string& s){ DailyLine(ui,StringView(s)); };
    const auto button=[&](std::string_view k,bool primary=false) {
        return DailyButton(ui,txt(k)+"###daily-rank-"+std::string(k),primary);
    };
    std::string owner,code,notice;
    skd_rank::BrowserReview review;
    std::shared_ptr<const nlohmann::json> result;
    std::size_t index{};
    std::size_t mode{};
    std::shared_ptr<const ::skd_export::ScorePage> sheet;
    RankMessage state{};
    std::array<char,64> input{};
    bool devices{},linked{},pending{},accept{},detach{},preview{};
    bool builds{},open{},busy{},known{},confirm{},erase{},offline{},hide{},copied{},exporting{},saved{};
    int offset{};
    {
        std::scoped_lock lock(c.mutex);
        if (!SessionReady(c) || c.shareEpoch!=view.epoch || !skd_share::KnownClient(c.client)) return false;
        owner=PlayerKey(c,c.account);
        auto& p=c.ranks;
        if (p.owner!=owner) {p.Reset();p.owner=owner;}
        if (p.until && p.until<=GetTickCount64()) {
            skd_rank::Wipe(p.code);p.review.Clear();p.copied=false;p.until=0;
            if(p.state==RankMessage::PendingBrowser || p.state==RankMessage::WaitingBrowser ||
               p.state==RankMessage::Code)p.state=RankMessage::Absent;
        }
        if(p.state==RankMessage::PendingBrowser)review=p.review;
        devices=p.devices;linked=p.linked;pending=p.pending;accept=p.accept;detach=p.detach;
        if(devices&&!accept)input=p.input;
        builds=p.builds.open;
        state=p.state;open=p.open;known=p.known;confirm=p.confirm;erase=p.erase;
        busy=!!p.task||p.retryAt>GetTickCount64();
        offline=p.offline;result=p.cached;index=p.selected;code=p.code;offset=p.offset;
        hide=p.hide;copied=p.copied;preview=p.preview;mode=p.sheetMode;sheet=p.prepared;
        exporting=c.exporting;
        if (c.exportKind==3) {saved=c.exportSuccess;notice=c.exportNotice;}
    }
    const auto edit=[&](auto change){
        std::scoped_lock lock(c.mutex);
        if (view.epoch==c.shareEpoch && c.ranks.owner==owner && SessionReady(c)) change(c.ranks);
    };
    const auto begin=[&](RankCommand cmd,int from=0) {
        edit([&](auto& p){ p.copied=false;RequestRank(c,cmd,from); });
    };
    if (!open) {
        if (button("open")) edit([&](auto& p){
            p.open=true;
            if (!p.known && !p.task) RequestRank(c,RankCommand::Restore);
        });
        return false;
    }
    if(!busy && state==RankMessage::PendingBrowser && review.Valid()){
        line(txt("pendingBrowser"));
        auto stamp=review.time.substr(0,19);
        stamp[10]=' ';
        line(stamp+" UTC");
        line(txt("checkDigits")+"  "+review.digits);
        line(txt("reviewHint"));
        const auto decide=[&](RankCommand cmd){
            edit([&](auto& p){if(p.review.tag==review.tag)RequestRank(c,cmd);});
        };
        JournalRow actions(ui);
        actions.Next(txt("approve"),true);
        if(button("approve"))decide(RankCommand::Approve);
        actions.Next(txt("approveGoals"),false);
        if(button("approveGoals"))decide(RankCommand::ApproveGoals);
        actions.Next(txt("approveShowcase"),false);
        if(button("approveShowcase"))decide(RankCommand::ApproveShowcase);
        actions.Next(txt("reject"),false);
        if(button("reject"))decide(RankCommand::Reject);
        return true;
    }
    if(devices){
        if(button("devices_back")){
            edit([](auto& p){p.devices=false;p.ClearInput();p.copied=false;skd_rank::Wipe(p.code);p.until=0;});
            return true;
        }
        line(txt("devices"));
        const auto status=RankStatus(state);
        if(!status.empty())line(txt(status));
        if(busy)return true;
        if(detach){
            line(txt(linked||pending?"leaveHelp":"unlinkHelp"));
            if(button("confirmCut",true))begin(linked||pending?RankCommand::LeaveDevice:RankCommand::UnlinkDevices);
            if(button("cancel"))edit([](auto& p){p.ClearInput();});
            return true;
        }
        if(!known){
            if(pending)line(txt("pending"));
            line(txt("newHelp"));
            if(accept){
                line(txt("consentDevice"));
                if(button("confirmDevice",true))begin(RankCommand::AcceptDevice);
                if(button("cancel"))edit([](auto& p){p.ClearInput();});
            }else if(HAS_UI_FIELD(ui,input_text)){
                if(ui->input_text(ui->user,StringView(txt("input")+"###daily-rank-pair"),input.data(),input.size(),0)){
                    input.back()=0;
                    edit([&](auto& p){p.input=input;});
                }
                if(button("accept",true))edit([](auto& p){
                    if(skd_rank::DeviceCode(p.input.data()).empty())p.state=RankMessage::WrongDevice;
                    else p.accept=true;
                });
                if(pending&&button("leave"))edit([](auto& p){p.detach=true;});
            }
            SecureZeroMemory(input.data(),input.size());
            return true;
        }
        line(txt(linked?"primaryOnly":"primaryHelp"));
        if(!linked){
            if(state==RankMessage::Offered&&!code.empty()){
                line(code);
                if(button("copy_device"))edit([&](auto& p){
                    if(p.code==code&&GetTickCount64()<p.until)p.copied=cabbird::plugins::CopyClipboardUtf8(code);
                });
                if(copied)line(txt("copied"));
            }
            if(button("offer",true))begin(RankCommand::OfferDevice);
            if(button("cancelInvite"))begin(RankCommand::CancelInvite);
        }
        if(button(linked?"leave":"unlink"))edit([](auto& p){p.detach=true;});
        return true;
    }
    if(builds && !confirm && !erase && DrawPanelPicker(ui,c,view,owner,known,busy,state))return true;
    JournalRow top(ui);
    top.Next(txt("back"),true);
    if (button("back")) {
        edit([](auto& p){p.open=p.confirm=p.erase=p.copied=p.preview=false;p.prepared.reset();p.art.Select({});skd_rank::Wipe(p.code);p.ClearInput();});
        return true;
    }
    if(!preview&&!confirm&&!erase&&!busy){
        top.Next(txt("devices"),false);
        if(button("devices"))edit([](auto& p){p.devices=true;p.ClearInput();p.copied=false;skd_rank::Wipe(p.code);});
    }
    if(!preview&&!confirm && !erase && !busy && !pending) {
        top.Next(txt("panel"),false);
        if (DrawPanelPicker(ui,c,view,owner,known,busy,state)) return true;
    }
    if (confirm || erase) {
        line(txt(erase?"warning":"scope"));
        if (button(erase?"remove":"confirm",true)) begin(erase?RankCommand::Forget:RankCommand::Sync);
        if (button("cancel")) edit([](auto& p){p.confirm=p.erase=false;});
        return true;
    }
    if(pending)line(txt("pending"));
    else if (!known) line(txt("intro"));
    const auto status=RankStatus(state);
    if (!status.empty()) line(txt(status));
    if (!view.joined) line(txt("disabled"));
    const bool issued=state==RankMessage::Code||state==RankMessage::WaitingBrowser;
    if (!code.empty() && !busy && issued) {
        line(txt("codeUse"));
        line(code);
        if (button("copy")) edit([&](auto& p){
            if (p.code==code && GetTickCount64()<p.until) p.copied=cabbird::plugins::CopyClipboardUtf8(code);
        });
        if (copied) line(txt("copied"));
    }
    if (issued && !busy && button("inspect",true))begin(RankCommand::Inspect);
    if (result && !result->at("items").empty()) {
        const auto& rows=result->at("items");
        index=(std::min)(index,rows.size()-1);
        const auto& row=rows.at(index);
        ui->separator(ui->user);
        if (!preview && rows.size()>1 && HAS_UI_FIELD(ui,combo)) {
            line(txt("choose")+"  "+std::to_string(index+1)+" / "+std::to_string(rows.size()));
            std::vector<std::string> captions;
            std::vector<CabbirdStringViewV1> choices;
            captions.reserve(rows.size());choices.reserve(rows.size());
            for (const auto& item:rows) {
                captions.push_back(std::to_string(captions.size()+1)+". "+RankCaption(c,*result,item));
                choices.push_back(StringView(captions.back()));
            }
            std::size_t selected=index;
            if (HAS_UI_FIELD(ui,set_next_item_width)) ui->set_next_item_width(ui->user,-1.f);
            ui->combo(ui->user,StringView("##daily-rank-choice"),choices.data(),choices.size(),&selected);
            if (selected!=index && selected<rows.size()) {
                edit([&](auto& p){if (p.cached==result){p.selected=selected;p.prepared.reset();p.sheetMode=0;}});
                return true;
            }
        } else if(!preview)line(txt(row.value("code","")));

        const auto n=row.value("n",0),tied=row.value("tied",0),rank=row.value("rank",0);
        if (!preview && n==1) line(txt("single"));
        else if (!preview && row.value("code","")=="E03" && tied==n) line(txt("same")+"  "+txt("players")+" "+std::to_string(n));
        else if(!preview){
            const int below=n-rank-tied+1;
            line(txt("position")+"  "+std::to_string(rank)+" / "+std::to_string(n)+"   "+txt("tied")+"  "+std::to_string(tied));
            line(txt("below")+"  "+std::to_string(below)+"   "+txt("middle")+"  "+RankValue((below+tied*0.5)/n,true));
        }
        if(preview&&!exporting){
            std::vector<std::string> formats{"B2","B4"},labels{txt("sheetWide"),txt("sheetSquare")};
            const auto offer=[&](const char* key,const char* label){
                const auto count=::skd_export::ScoreSelection(rows,index,key).size();
                if(count){
                    formats.emplace_back(key);
                    labels.push_back(txt(label)+" · "+std::to_string(count));
                }
            };
            if(!hide && rows.size()>1)offer("B1","sheetSet");
            if(!hide && row.at("code")=="A05")offer("B3","sheetPulls");
            if(mode>=formats.size())mode=0;
            if(HAS_UI_FIELD(ui,combo)){
                line(txt("sheetLayout"));
                std::vector<CabbirdStringViewV1> views;
                for(auto& label:labels)views.push_back(StringView(label));
                auto selected=mode;
                if(HAS_UI_FIELD(ui,set_next_item_width))ui->set_next_item_width(ui->user,-1.f);
                ui->combo(ui->user,StringView("##daily-rank-layout"),views.data(),views.size(),&selected);
                if(selected!=mode && selected<formats.size()){
                    edit([&](auto& p){
                        if(p.cached==result){p.sheetMode=selected;p.prepared.reset();}
                    });
                    return true;
                }
            }
            if(!sheet || sheet->mode!=formats[mode]){
                try{sheet=RankSheet(c,*result,index,formats[mode],hide);}
                catch(...){sheet.reset();}
            }
            bool loadingArt{},hasArt{};
            if(sheet){
                const auto [subject,extras]=skd_rank::ScoreArt(*sheet);
                edit([&](auto& p){
                    if(p.cached!=result || !p.preview || p.hide!=hide || p.selected!=index)return;
                    p.prepared=sheet;
                    p.art.Select(subject,extras);
                    hasArt=p.art.wanted==subject && !!p.art.ready;
                    loadingArt=subject.kind!=skd_rank::Subject::None && p.art.work.load() &&
                               GetTickCount64()<p.art.deadline;
                });
                const auto& first=sheet->entries.front();
                line(first.header);
                if(sheet->entries.size()>1)line(txt("sheetIssue")+" · "+std::to_string(sheet->entries.size()));
                for(const auto& e:sheet->entries){
                    line((sheet->mode=="B3"?e.pool:e.title)+"  "+e.score+"  "+e.place);
                    if(sheet->mode=="B3")line(e.detail);
                    else if(!e.sub.empty())line(e.sub);
                }
                if(sheet->entries.size()==1 && sheet->mode!="B3"){
                    line(first.tag+(first.mark.empty()?"":"  ·  "+first.legend+" "+first.mark));
                    for(const auto& part:first.rows)line(part.label+"  "+part.value);
                    for(const auto& part:first.strip)line(part.label+"  "+part.value);
                }else if(sheet->mode=="B3")line(first.legend);
                if(loadingArt)line(txt("sheetMedia"));
                else line(txt(hasArt?"withArt":"sheetMedia"));
            }else line(txt("failed"));
            JournalRow controls(ui);
            if(sheet && !loadingArt){
                controls.Next(txt("export"),true);
                if(button("export",true)){
                    if(ExportRank(c,owner,*result,sheet))
                        edit([](auto& p){p.preview=false;p.prepared.reset();p.art.Select({});});
                    return true;
                }
            }
            controls.Next(txt("cancel"),loadingArt || !sheet);
            if(button("cancel"))edit([](auto& p){p.preview=false;p.prepared.reset();p.art.Select({});});
            return true;
        }
        const auto values=RankDetails(c,*result,index);
        JournalRow share(ui);
        share.Next(txt(hide?"details":"hide"),true);
        if (button(hide?"details":"hide")) edit([](auto& p){p.hide=!p.hide;});
        if (!exporting) share.Next(txt("previewCard"),false);
        if (exporting) line(txt("busyExport"));
        else if (button("previewCard"))edit([](auto& p){p.preview=true;p.sheetMode=0;p.prepared.reset();});
        else if (!notice.empty()) line(saved?txt("save")+"  "+notice:txt("storage"));
        for (const auto& [what,value]:values) line(what+"  "+value);
        if (row.at("summary").contains("axes")) line(txt("gradeHint"));
        auto stamp=result->value("asOf","").substr(0,16);
        if (stamp.size()==16 && stamp[10]=='T') stamp[10]=' ';
        line(txt(offline?"snapshot":"asof")+"  "+stamp+" UTC");
        if (const auto version=result->value("batchRef",""); version.size()==12)
            line(txt("edition")+"  "+version+(result->value("settling",false)?"  "+txt("settling"):""));
        JournalRow nav(ui);
        if (rows.size()>1) {
            nav.Next(txt("previous"),true);
            if (button("previous")) edit([&](auto& p){if (p.cached==result) p.selected=(index+rows.size()-1)%rows.size();});
            nav.Next(txt("next"),false);
            if (button("next")) edit([&](auto& p){if (p.cached==result) p.selected=(index+1)%rows.size();});
        }
        if (!busy && offset>0) {
            nav.Next(txt("less"),rows.size()<2);
            if (button("less")) begin(RankCommand::Mine,(std::max)(0,offset-24));
        }
        if (!busy && result->value("more",false)) {
            nav.Next(txt("more"),rows.size()<2 && offset==0);
            if (button("more")) begin(RankCommand::Mine,offset+24);
        }
    }
    ui->separator(ui->user);
    if (!busy) {
        JournalRow buttons(ui);
        const auto item=[&](std::string_view k,bool first=false){
            buttons.Next(txt(k),first);
            return button(k);
        };
        if (!pending && view.joined && item("sync",true)) edit([](auto& p){p.confirm=true;});
        if (known) {
            if (item("refresh",!view.joined)) begin(RankCommand::Mine,offset);
            if (item("newcode")) begin(RankCommand::Issue);
            if (!issued && item("inspect")) begin(RankCommand::Inspect);
        }
    }
    const auto url=std::string(skd_share::Origin)+"/rank?region="+c.client+"&lang="+SiteLocale(c.text.Locale())+"#mine";
    if (HAS_UI_FIELD(ui,text_link)) ui->text_link(ui->user,StringView(txt("web")),StringView(url));
    else line(url);
    if (known && !busy) {
        ui->separator(ui->user);
        JournalRow manage(ui);
        manage.Next(txt("revoke"),true);
        if (button("revoke")) begin(RankCommand::Revoke);
        if(!linked){
            manage.Next(txt("forget"),false);
            if (button("forget")) edit([](auto& p){p.erase=true;});
        }
    }
    return true;
}
