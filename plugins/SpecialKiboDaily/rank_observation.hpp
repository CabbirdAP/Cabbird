// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include "community.hpp"

namespace skd_share {

// Aggregate sizes of actual, single-kind opening requests. Rewards within
// a request are unordered. Never join requests or keep a timeline of them.
struct OpeningProof {
    // box, civil rollover, size, batches, high rewards, best batch
    std::map<std::array<int,3>,std::array<int,3>> sizes;
    // box, civil rollover -> total, earliest and latest first hit, longest
    // completed drought, incomplete tail. A negative drought is unavailable.
    std::map<std::array<int,2>,std::array<int,5>> spans;

    void Record(int box, bool early, int size, int hits) {
        if (size<=0 || size>100000) return;
        auto& s=spans[{box,early}];
        auto& [n,lo,hi,longest,tail]=s;
        if (n<0 || n>100000-size || hits<0 || hits>size) { n=-1; return; }
        auto& [batches,high,best]=sizes[{box,early,size}];
        if (batches<0 || batches>=100000 || high<0 || high>100000-hits ||
            lo<0 || hi<lo || hi>n || tail>n || longest>n) { n=-1; return; }
        ++batches;
        high+=hits;
        best=(std::max)(best,hits);
        if (!lo && hits) { lo=n+1; hi=n+size-hits+1; }
        if (longest>=0) {
            if (!hits) tail+=size;
            else if (hits==size) { longest=(std::max)(longest,tail); tail=0; }
            else longest=tail=-1;
        }
        n+=size;
    }

    nlohmann::json Save() const { return nlohmann::json::array({sizes,spans}); }
    void Load(const nlohmann::json& v) {
        try {
            if (!v.is_array() || v.size()!=2 || v[0].size()>2700 || v[1].size()>6) return;
            v[0].get_to(sizes);
            v[1].get_to(spans);
            if (v!=Save()) *this={};
        } catch (const nlohmann::json::exception&) { *this={}; }
    }

    void Attach(nlohmann::json& doc, const Memories& totals) const {
        for (const auto& [key,s]:spans) {
            const auto [box,early]=key;
            int n{}, high{}, read{};
            for (const auto& [row,count]:totals) if (row[0]==box && (row[3]<4)==early) {
                n+=count;
                if (row[2]) read+=count;
                if (row[2]==4) high+=count;
            }
            if (!n || read!=n || s[0]!=n) continue;
            auto list=nlohmann::json::array();
            std::int64_t observed{},hits{};
            for (const auto& [band,b]:sizes) if (band[0]==box && band[1]==early) {
                if (band[2]<=0 || band[2]>n || b[0]<=0 || b[0]>n || b[1]<0 || b[1]>n ||
                    b[2]<0 || b[2]>band[2] || b[2]>b[1]) { observed=-1; break; }
                observed+=static_cast<std::int64_t>(band[2])*b[0];
                hits+=b[1];
                list.push_back({band[2],b[0],b[1],b[2]});
            }
            if (observed==n && hits==high) doc["memory"].push_back({box,early,std::move(list),s[1],s[2],s[3],s[4]});
        }
    }
};

// Frozen at the same rollover as the V2 totals. No object IDs, actor IDs,
// positions, timestamps, specimen names, acquisition order or later upgrades.
struct Comparisons {
    // Six base/bonus pairs are fixed point on the wire. An empty vector
    // means that no contemporary numeric reading was available.
    using Six = std::vector<std::array<std::int64_t,2>>;
    using Individual = std::tuple<int,int,int,int,int,std::array<int,6>,int,std::vector<int>,LaborGrades,std::vector<int>,Six,int>;
    static bool ValidSix(const Six& values){
        if(values.size()!=6 || values[0][0]<=0)return false;
        for(std::size_t i=0;i<6;++i){
            const auto limit=i==3?1000000LL:100000000000LL;
            if(values[i][0]<0||values[i][0]>limit||values[i][1]<-limit||values[i][1]>limit)return false;
        }
        return true;
    }
    using Measurements = std::map<std::uint64_t,Six>;
    using Run = std::array<int,7>;
    std::vector<Individual> individuals;
    std::vector<Run> runs;

    using Genes = std::map<std::uint64_t,std::vector<int>>;
    static Comparisons Freeze(const Book& book, const Genes& genes={}, const Measurements& measuredSix={}, const std::map<std::uint64_t,int>& levels={}) {
        Comparisons out;
        for (const auto& [guid,a] : book.observations) {
            const auto& g = a.group;
            if ((g.source != 6 && !(g.source == 5 && a.place == Place::World)) ||
                !a.aptitude.Complete() || !book.totals.contains(g)) continue;
            out.individuals.emplace_back(g.species,g.source,g.special,g.egg.id,g.egg.mask,
                a.aptitude.levels,a.factor.value_or(-1),a.talents,a.labor,
                genes.contains(guid) ? genes.at(guid) : std::vector<int>{},
                measuredSix.contains(guid)?measuredSix.at(guid):Six{},levels.contains(guid)?levels.at(guid):0);
            if (out.individuals.size() > 2048) { out.individuals.clear(); break; }
        }
        std::ranges::sort(out.individuals);
        if (book.legacyDefeats || book.legacyWaves || book.ignoredDefeats || book.ignoredWild ||
            book.excludedCounts[0] || book.excludedCounts[1]) return out;
        for (const auto map : book.surveyedMaps) {
            const int world = PublicWorld(map);
            if (!world) continue;
            int seconds{}, deaths{}, renewed{}, stars{};
            bool verified = true, timed = true;
            for (const auto& [key,count] : book.watched)
                if (key.first == world) seconds += count;
            if (seconds < 60) continue;
            for (const auto& e : book.wild) {
                if (static_cast<std::uint32_t>(e.world) != map) continue;
                timed &= e.minute >= 0 && (e.source == 8 || e.source == 9);
                if (e.source == 9) ++renewed;
                else if (e.source == 8 && e.special == 4) ++stars;
            }
            if (!timed) continue;
            for (const auto& e : book.defeats) {
                if (static_cast<std::uint32_t>(e.world) != map) continue;
                verified &= e.proof != KillKind::Legacy;
                ++deaths;
            }
            const auto it = book.spans.find(world);
            const bool measured = verified && it != book.spans.end() && it->second.opened &&
                it->second.defeats == deaths && it->second.refreshed == (renewed > 0);
            // Retain first-scan data even if a disconnect invalidated efficiency.
            out.runs.push_back({world, measured && !it->second.broken ? 1 : 0, seconds/60, deaths,
                measured ? it->second.before : -1, renewed, stars});
        }
        return out;
    }

    static nlohmann::json Packed(const std::vector<Individual>& rows) {
        nlohmann::json result=rows;
        for(auto& row:result)if(row.back()==0){row.erase(11);if(row.back().empty())row.erase(10);}
        return result;
    }
    void Write(nlohmann::json& doc) const {
        if (!individuals.empty()) doc["individuals"] = Packed(individuals);
        if (!runs.empty()) doc["runs"] = runs;
    }

    // Optional additions must not make an older journal unreadable. A bad
    // sidecar is discarded, never copied into a request verbatim.
    void Read(const nlohmann::json& doc) {
        try {
            if (const auto it=doc.find("individuals"); it!=doc.end() && it->is_array() && it->size()<=2048) {
                auto source=*it;
                for(auto& item:source)if(item.is_array()){
                    if(item.size()==9)item.push_back(nlohmann::json::array());
                    if(item.size()==10)item.push_back(nlohmann::json::array());
                    if(item.size()==11)item.push_back(0);
                }
                auto values=source.get<std::vector<Individual>>();
                if(nlohmann::json(values)==source){
                    for(auto& v:values)if(!ValidSix(std::get<10>(v)))std::get<10>(v).clear();
                    individuals=std::move(values);
                }
            }
            if (const auto it=doc.find("runs"); it!=doc.end() && it->is_array() && it->size()<=3) {
                auto values=it->get<std::vector<Run>>();
                if (nlohmann::json(values)==*it) runs=std::move(values);
            }
        } catch (const nlohmann::json::exception&) { individuals.clear(); runs.clear(); }
    }

    void Attach(nlohmann::json& doc, const Report& report) const {
        const auto& receipt=doc.at("receipt");
        if (!runs.empty() && receipt.contains("watch") &&
            (receipt.contains("hours") || std::ranges::none_of(report.totals,[](const auto& r){
                return EncounterSource(r.first.source);
            }))) doc["runs"]=runs;
        if (individuals.empty()) return;
        auto rows=individuals;
        for (auto& row : rows) {
            if (!receipt.contains("talents")) std::get<7>(row).clear();
            if (!receipt.contains("labor")) std::get<8>(row).clear();
        }
        doc["individuals"]=Packed(rows);
    }
};

} // namespace skd_share
