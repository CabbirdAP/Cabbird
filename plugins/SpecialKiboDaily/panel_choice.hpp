// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace skd_rank {
// Local picker state only. Nothing in this file is serialized.
inline constexpr std::size_t petPage=8;
struct PetOption {
    std::uint64_t guid{};
    std::string species;
    int level{};
    unsigned form{};
    int id{};
    int points{}; // Six ranks, F=1 through SSS=9. Zero means unread.
    std::array<int,6> grades{};
};
struct Picker {
    std::array<char,128> query{};
    std::uint32_t minLevel{},minPoints{};
    std::size_t form{},axis{},minGrade{},order{};
    bool operator==(const Picker&) const = default;
    bool Accept(std::string_view name,int id,int level,int points=0) const {
        if(level<static_cast<int>(minLevel)||points<static_cast<int>(minPoints))return false;
        std::string_view token(query.data(),std::find(query.begin(),query.end(),'\0')-query.begin());
        while(token.starts_with(" "))token.remove_prefix(1);
        while(token.ends_with(" "))token.remove_suffix(1);
        if(token.empty())return true;
        if(std::to_string(id).find(token)!=std::string::npos)return true;
        const auto lower=[](unsigned char c){return c>='A'&&c<='Z'?c+32:int(c);};
        return std::search(name.begin(),name.end(),token.begin(),token.end(),
            [&](char a,char b){return lower(a)==lower(b);})!=name.end();
    }
};
inline std::vector<std::size_t> FilterPets(const std::vector<PetOption>& rows,const Picker& filter){
    std::vector<std::size_t> list;
    list.reserve(rows.size());
    for(std::size_t i=0;i<rows.size();++i){
        const auto& row=rows[i];
        // 0=any, 1=special, 2=normal, 3..7=the five specific forms.
        if((filter.form==1 && (row.form==0||row.form>5)) ||
           (filter.form>=2 && (filter.form>7||row.form!=filter.form-2)))continue;
        if(filter.axis && (filter.axis>row.grades.size() ||
           row.grades[filter.axis-1]<static_cast<int>(filter.minGrade)))continue;
        if(filter.Accept(row.species,row.id,row.level,row.points))list.push_back(i);
    }
    if(filter.order)std::stable_sort(list.begin(),list.end(),[&](auto a,auto b){
        const auto& x=rows[a];const auto& y=rows[b];
        if(filter.order==1 && x.points!=y.points)return x.points>y.points;
        if(filter.order==2 && x.level!=y.level)return x.level>y.level;
        if(filter.order==3 && x.species!=y.species)return x.species<y.species;
        if(filter.order==4 && filter.axis && filter.axis<=x.grades.size() &&
           x.grades[filter.axis-1]!=y.grades[filter.axis-1])
            return x.grades[filter.axis-1]>y.grades[filter.axis-1];
        return false;
    });
    return list;
}
struct RosterIndex {
    std::vector<PetOption> rows;
    std::vector<std::uint64_t> ids;
    std::map<int,std::string> labels;
    std::size_t next{};
};
} // namespace skd_rank
