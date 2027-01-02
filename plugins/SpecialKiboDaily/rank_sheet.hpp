// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "journal_card.hpp"
#include "rank_templates.hpp"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <stdexcept>

// Data only. The renderer has no access to the local profile, consent proof,
// raw receipt or game objects. Only the explicitly selected page is copied.
namespace skd_export {
struct ScoreField {
    std::string label,value;
    int id{};
};
struct ScoreEntry {
    std::string title,header,meta,place,tag,mark,sub,name,score,caption,legend,note,stamp,badge;
    std::string pool,detail,record,pullTitle,pullNote,pullCount;
    std::vector<ScoreField> rows,strip,axes,prizes;
    int art{},cover{};
};
struct ScorePage {
    std::string mode;
    std::vector<ScoreEntry> entries;
    std::vector<int> ids;  // first = portrait, rest = optional textures
    bool Fits() const {
        const auto n=entries.size();
        return n && ((mode=="B1" && n<=12) || (mode=="B3" && n<=6) ||
                     ((mode=="B2" || mode=="B4") && n==1));
    }
    void Prepare() {
        if(!Fits())throw std::invalid_argument("score page");
        auto& first=entries.front();
        if(mode=="B3"){
            if(!first.pullTitle.empty())first.title=first.pullTitle;
            if(!first.pullNote.empty())first.legend=first.pullNote;
            if(!first.pullCount.empty()){
                first.sub=first.pullCount;
                const auto pos=first.sub.find("{n}");
                if(pos!=first.sub.npos)first.sub.replace(pos,3,std::to_string(entries.size()));
            }
        }
        ids.clear();
        const auto add=[&](int id){
            if(id>0 && id<=99999999 && ids.size()<=Images::Count &&
               std::find(ids.begin(),ids.end(),id)==ids.end())ids.push_back(id);
        };
        for(const auto& e:entries)if(mode=="B1" || &e==&first)add(e.art?e.art:e.cover);
        for(const auto& e:entries){
            if(mode=="B1"){
                if(!e.strip.empty())add(e.strip.front().id);
            }else if(mode=="B3"){
                for(const auto& cell:e.prizes)add(cell.id);
            }else for(const auto& cell:e.strip)add(cell.id);
        }
        // Never substitute a different character for a missing portrait.
    }
    std::string Caption() const {
        std::string out;
        for(const auto& v:entries){
            if(!out.empty())out+='\n';
            auto line=[&](const std::string& val){if(!val.empty())out+=val+'\n';};
            for(const auto* field:{&v.header,&v.title,&v.sub,&v.caption,&v.score,&v.tag,&v.place,&v.note})line(*field);
            if(!v.mark.empty())line(v.legend+" "+v.mark);
            line(v.detail);line(v.record);
            for(const auto* fields:{&v.rows,&v.strip,&v.axes,&v.prizes})
                for(const auto& field:*fields)line(field.label+"  "+field.value);
            line(v.meta);line(v.stamp);
        }
        return out;
    }
};
inline const nlohmann::json& Templates(){
    static const auto local=nlohmann::json::parse(ScoreTemplates);
    return local;
}
inline std::vector<std::size_t> ScoreSelection(const nlohmann::json& rows,std::size_t index,std::string_view mode) {
    if(index>=rows.size())return {};
    std::vector<std::size_t> result{index};
    if(mode=="B1"){
        for(std::size_t i=0;i<rows.size() && result.size()<12;++i)if(i!=index)result.push_back(i);
    }else if(mode=="B3"){
        if(rows.at(index).at("code")!="A05")return {};
        for(std::size_t i=0;i<rows.size() && result.size()<6;++i){
            const auto& item=rows.at(i);
            if(item.at("code")!="A05")continue;
            if(std::none_of(result.begin(),result.end(),[&](auto j){
                return rows.at(j).at("cohort")==item.at("cohort");
            }))result.push_back(i);
        }
    }
    return result;
}
inline bool ReadEntry(const nlohmann::json& page,std::size_t index,std::string_view locale,ScoreEntry& result) {
    // Older encrypted pages and other locales use the built-in translation
    // path. Reject an entire mismatched ticket, never mix it with other rows.
    try{
        const auto& d=page.at("display");
        if(d.at("lang").get_ref<const std::string&>()!=locale || !d.contains("sheets"))return false;
        const auto& all=d.at("sheets");
        if(!all.is_array() || all.size()!=page.at("items").size())return false;
        const auto& v=all.at(index);
        const auto& row=page.at("items").at(index);
        if(!v.is_object() || v.at("code")!=row.at("code") || v.at("rank")!=row.at("rank") ||
           v.at("n")!=row.at("n") || v.at("tied")!=row.at("tied"))return false;
        const auto text=[](const nlohmann::json& part){
            const auto& str=part.get_ref<const std::string&>();
            if(str.size()>300 || str.find_first_of("<>")!=str.npos || str.find("://")!=str.npos ||
                str.find("##")!=str.npos || std::any_of(str.begin(),str.end(),[](unsigned char ch){return ch<32||ch==127;}))
                throw std::invalid_argument("score text");
            return str;
        };
        const auto word=[&](const char* k){return v.contains(k)?text(v.at(k)):std::string{};};
        const auto id=[](const nlohmann::json& value){
            if(!value.is_number_integer() || value<0 || value>99999999)throw std::invalid_argument("game id");
            return value.get<int>();
        };
        ScoreEntry e;
        e.title=word("title");e.header=word("header");e.meta=word("meta");
        e.place=word("place");e.tag=word("tag");e.mark=word("mark");
        e.sub=word("sub");e.name=word("name");e.score=word("score");e.caption=word("caption");
        e.legend=word("legend");e.note=word("note");e.stamp=word("stamp");e.badge=word("badge");
        e.pool=word("pool");e.detail=word("detail");e.record=word("record");
        e.pullTitle=word("pullTitle");e.pullNote=word("pullNote");e.pullCount=word("pullCount");
        e.art=id(v.at("art"));e.cover=id(v.at("cover"));
        if(e.title.empty() || e.header.empty() || e.place.empty() || e.score.empty())return false;
        const auto fields=[&](const char* key,std::vector<ScoreField>& to,std::size_t limit,bool prize=false){
            const auto& list=v.at(key);
            if(!list.is_array() || list.size()>limit)throw std::invalid_argument("score fields");
            for(const auto& parts:list){
                if(!parts.is_array() || parts.size()!=3)throw std::invalid_argument("score tuple");
                to.push_back({text(parts.at(prize?1:0)),text(parts.at(prize?2:1)),id(parts.at(prize?0:2))});
            }
        };
        fields("rows",e.rows,6);fields("strip",e.strip,8);
        fields("axes",e.axes,6);fields("prizes",e.prizes,7,true);
        if(e.strip.empty() || (!e.axes.empty() && e.axes.size()<3))return false;
        for(const auto& axis:e.axes)if(axis.id<0 || axis.id>10000)return false;
        result=std::move(e);
        return true;
    }catch(...){return false;}
}
} // namespace skd_export
