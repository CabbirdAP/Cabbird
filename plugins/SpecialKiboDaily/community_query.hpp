#pragma once

#include "activity_modules.hpp"
#include "community_http.hpp"
#include "peer_query.hpp"
#include <cabbird/sdk/base.h>

namespace skd_share {

inline constexpr std::array<int, 3> Periods{1, 7, 30};
inline constexpr std::array<int, 12> Sources{3, -2, 10, -5, 8, 9, 11, -6, -7, 12, 13, 14};

struct SummaryKey {
    std::string region, today;
    int period{}, source{};
    auto operator<=>(const SummaryKey&) const = default;

    bool Valid() const {
        return KnownClient(region) && Date(today) &&
            std::ranges::find(Periods, period) != Periods.end() &&
            std::ranges::find(Sources, source) != Sources.end();
    }

    // Only the public region leaves the client. This
    // request never sees the account, local date, outbox or daily token.
    std::wstring Path(bool pulse=false) const {
        if (!Valid()) return {};
        return (pulse ? L"/v2/pulse?region=" : L"/v2/brief?region=")+std::wstring(region.begin(),region.end());
    }
    std::wstring AdvisoryPath(bool preview) const {
        if (!Valid()) return {};
        return (preview ? L"/v2/advisory/preview?region=" : L"/v2/advisory?region=")+std::wstring(region.begin(),region.end());
    }
    bool HasOrdinary() const { return source == 10 || source == -5 || source == -6 || source == -7; }
};

struct LaborSample {
    std::uint64_t count{}, sum{};
    int minimum{}, maximum{};
    void Add(int score, int carriers) {
        if (!count || score < minimum) minimum = score;
        if (score > maximum) maximum = score;
        count += carriers;
        sum += static_cast<std::uint64_t>(score) * carriers;
    }
};
using LaborSummary = std::map<int, LaborSample>;

struct TalentShare {
    struct Entry {
        int id{};
        std::uint64_t count{};
        std::array<std::string, 3> names;
    };
    std::uint64_t read{};
    std::vector<Entry> top;
};

struct Summary {
    std::string through;
    std::uint64_t reports{}, active{};
    std::array<std::uint64_t, 6> counts{};
    bool published{};
    std::uint64_t expires{};
    std::array<std::optional<std::uint64_t>,30> trend{};
    struct Week {
        std::uint64_t reports{}, results{};
        unsigned days{};
        bool estimated{};
    };
    std::array<Week, 2> weeks{};
    bool lowerBound{};
    std::array<std::uint64_t,12> terms{};
    std::array<std::uint64_t,6> reasons{};
    std::array<std::uint64_t,8> enabled{}, used{}, received{};
    std::array<std::uint64_t,3> contexts{};
    std::array<std::uint64_t,9> starts{};
    std::uint64_t participation{};
    TalentShare talents, unmarked;
    LaborSummary labor, unmarkedLabor;
    std::map<int, std::uint64_t> weekly;
    std::uint64_t named{};
    std::vector<std::array<std::uint64_t,3>> features;
    bool moreFeatures{};
};

inline std::optional<Summary> ParseSummary(const SummaryKey& key, std::string_view body) noexcept {
    try {
        if (body.empty() || body.size() > 2048 || !key.Valid()) return {};
        unsigned keys{};
        const auto object = nlohmann::json::parse(body, [&](int depth, auto event, const auto&) {
            if (depth > 2) throw std::invalid_argument("Nested summary");
            if (event == nlohmann::json::parse_event_t::key) ++keys;
            return true;
        });
        if (!object.is_object() || object.size() != 9 || keys != 9 ||
            !object.at("v").is_number_integer() || object.at("v") != 1 ||
            object.at("region") != key.region ||
            !object.at("period").is_number_integer() || object.at("period") != key.period ||
            !object.at("source").is_number_integer() || object.at("source") != key.source ||
            !object.at("published").is_boolean()) return {};
        Summary result;
        object.at("through").get_to(result.through);
        const auto day = Date(result.through);
        if (!day || *Date(key.today) - *day != std::chrono::days(1)) return {};
        object.at("published").get_to(result.published);
        const auto& counts = object.at("counts");
        if (!counts.is_array() || counts.size() != result.counts.size() ||
            !object.at("reports").is_number_unsigned() || !object.at("active").is_number_unsigned()) return {};
        object.at("reports").get_to(result.reports);
        object.at("active").get_to(result.active);
        if (result.active > result.reports || result.active > UINT64_MAX / MaxCount / 1001) return {};
        auto remaining = result.active * MaxCount;
        for (std::size_t i{}; i < counts.size(); ++i) {
            if (!counts[i].is_number_unsigned()) return {};
            counts[i].get_to(result.counts[i]);
            if (result.counts[i] > remaining) return {};
            remaining -= result.counts[i];
        }
        if ((!key.HasOrdinary() && result.counts.front()) || (result.published != (result.reports > 0))) return {};
        result.expires = GetTickCount64() + 600000;
        return result;
    } catch (...) { return {}; }
}

inline std::optional<std::int64_t> ParsePulse(const SummaryKey& key,unsigned status,
                                              std::string_view bytes,std::int64_t now) noexcept {
    try {
        if (!key.Valid()) return {};
        if (status==204 && bytes.empty()) return 0;
        if (status!=200 || bytes.empty() || bytes.size()>64) return {};
        auto row=nlohmann::json::parse(bytes);
        if (!row.is_array() || row.size()!=3 || !row[0].is_number_unsigned() ||
            row[0]!=1 || row[1]!=key.region || !row[2].is_number_unsigned()) return {};
        const auto until=row[2].get<std::int64_t>();
        if (until<=now || until>now+1800) return {};
        return until;
    } catch (...) { return {}; }
}

struct ReportWindow {
    std::int64_t id{},until{},total{},month{},year{},decade{},unclear{},level{},concentrated{};
};
inline ReportWindow ReadWindow(const nlohmann::json& value) {
    if (!value.is_array() || value.size()!=9) throw std::invalid_argument("Invalid report window");
    for (const auto& n:value) if (!n.is_number_unsigned() || n.get<std::uint64_t>()>100000000000ULL)
        throw std::invalid_argument("Invalid report count");
    ReportWindow w{value[0],value[1],value[2],value[3],value[4],value[5],value[6],value[7],value[8]};
    if (w.level>4 || w.concentrated>1 || w.decade>w.year || w.year>w.month || w.month+w.unclear>w.total ||
        (w.total ? (!w.level || !w.id || w.until<=w.id || w.until>w.id+3600) :
                   (w.level || w.id || w.until || w.concentrated)))
        throw std::invalid_argument("Inconsistent report window");
    return w;
}
// Unlike a restriction window, this frame has no counts, text, or player data.
// The operator-selected expiry also identifies the campaign across reconnects.
inline std::int64_t ParseDrill(std::string_view region,std::string_view frame,std::int64_t now) noexcept {
    if (frame.size()<26 || frame.size()>40 || !KnownClient(region) || !frame.starts_with("[2,\"")) return 0;
    frame.remove_prefix(4);
    if (!frame.starts_with(region)) return 0;
    frame.remove_prefix(region.size());
    constexpr std::string_view kind="\",\"drill\",";
    if (!frame.starts_with(kind)) return 0;
    frame.remove_prefix(kind.size());
    if (frame.size()!=11 || frame.back()!=']') return 0;
    std::int64_t expiry{};
    for (unsigned i=0;i<10;++i) {
        if (frame[i]<'0' || frame[i]>'9') return 0;
        expiry=expiry*10+(frame[i]-'0');
    }
    return now>0 && expiry>now && expiry-now<=93600 ? expiry : 0;
}

inline std::optional<ReportWindow> ParseAdvisory(const SummaryKey& key,unsigned status,std::string_view body,
                                                std::int64_t now,bool preview) noexcept {
    try {
        if (!key.Valid()) return {};
        if (!preview && status==204 && body.empty()) return ReportWindow{};
        if (status!=200 || body.empty() || body.size()>192) return {};
        const auto row=nlohmann::json::parse(body);
        if (!row.is_array() || row.size()!=3 || !row[0].is_number_unsigned() ||
            row[0]!=2 || row[1]!=key.region) return {};
        if (preview) {
            if (row[2]!="preview") return {};
            return ReportWindow{};
        }
        auto w=ReadWindow(row[2]);
        if (!w.total || w.until<=now || w.id>now+60 || w.until>now+1860) return {};
        return w;
    } catch (...) {return {};}
}

struct Bulletin {
    ReportWindow window;
    std::map<SummaryKey,Summary> cache;
    std::int64_t advisoryUntil{};
};

inline std::optional<Bulletin> ParseBrief(const SummaryKey& key,std::string_view body) noexcept {
    using namespace std::chrono;
    try {
        if (body.empty() || body.size()>65536 || !key.Valid()) return {};
        const auto j=nlohmann::json::parse(body,[](int depth,auto,const auto&){
            if (depth>5) throw std::invalid_argument("Invalid public digest");
            return true;
        });
        if (j.at("v")!=1 || j.at("region")!=key.region) return {};
        const auto game=j.at("game").get<std::string>(), civil=j.at("civil").get<std::string>();
        const auto today=j.at("today").get<std::string>();
        if (!Date(game) || !Date(civil) || !Date(today) || *Date(today)-*Date(civil)!=days(1) ||
            *Date(civil)<*Date(game) || *Date(civil)-*Date(game)>days(1) ||
            std::abs((*Date(key.today)-*Date(game)).count()-1)>1) return {};
        const auto& rows=j.at("days");
        if (!rows.is_array() || rows.size()>330 || j.at("notices").size()>30 || j.at("detail").size()>3) return {};
        Bulletin result;
        if (j.contains("window")) result.window=ReadWindow(j.at("window"));
        result.advisoryUntil=j.at("until").get<std::int64_t>();
        const auto expires=GetTickCount64()+600000;
        for (auto p:Periods) for (auto s:Sources) {
            auto& item=result.cache[{key.region,key.today,p,s}];
            item.through=s==14 ? today : s>=12 ? civil : game;
            item.expires=expires;
        }
        auto number=[](const auto& v) {
            if (!v.is_number_unsigned() || v.template get<std::uint64_t>()>100000000000000ULL)
                throw std::invalid_argument("Invalid public count");
            return v.template get<std::uint64_t>();
        };
        for (const auto& r:rows) {
            if (!r.is_array() || r.size()!=6 || !r.at(4).is_array() || r.at(4).size()!=6) return {};
            const int source=r.at(0).get<int>(), age=r.at(1).get<int>();
            const auto reports=number(r.at(2)), active=number(r.at(3));
            if (age<0 || age>=30 || !reports || reports<active || source==14) return {};
            for (int p:Periods) if (age<p) {
                auto& a=result.cache.at({key.region,key.today,p,source});
                if (a.trend[age]) return {};
                a.reports+=reports;
                a.active+=active;
                a.published=true;
                a.lowerBound|=r.at(5).get<bool>();
                std::uint64_t sum{};
                for (std::size_t k=0;k<6;++k) {
                    const auto n=number(r.at(4).at(k));
                    if (!k && source<12 && !SummaryKey{key.region,key.today,p,source}.HasOrdinary()) continue;
                    sum+=n; a.counts[k]+=n;
                }
                a.trend[age]=sum;
                if (p == 30 && age < 14) {
                    auto& week = a.weeks[age / 7];
                    week.reports += reports;
                    week.results += sum;
                    week.estimated |= r.at(5).get<bool>();
                    ++week.days;
                }
            }
        }
        // Optional sections are also understood by older servers' clients.
        // Never treat public text as a format string or an interactive label.
        std::map<int, std::array<std::string, 3>> labels;
        if (j.contains("talentNames")) {
            const auto& names = j.at("talentNames");
            if (!names.is_array() || names.size() > 45) return {};
            for (const auto& row : names) {
                if (!row.is_array() || row.size() != 4 || number(row.at(0)) > 99999999) return {};
                const int id = row.at(0).get<int>();
                if (!TalentId(id) || labels.contains(id)) return {};
                for (int i = 0; i < 3; ++i) {
                    auto text = row.at(i + 1).get<std::string>();
                    if (text.empty() || text.size() > 144 || text.find_first_of("<>{}%#") != text.npos ||
                        std::ranges::any_of(text, [](unsigned char ch) { return ch < 32 || ch == 127; })) return {};
                    labels[id][i] = std::move(text);
                }
            }
        }
        if (j.contains("talents")) {
            const auto& groups = j.at("talents");
            if (!groups.is_array() || groups.size() > 60) return {};
            for (const auto& row : groups) {
                if (!row.is_array() || row.size() != 4 || !row.at(0).is_number_integer() ||
                    row.at(0) < -7 || row.at(0) > -2 || row.at(0) == -3 ||
                    number(row.at(1)) > 30 || number(row.at(2)) > 99999999) return {};
                const int s = row.at(0).get<int>(), p = row.at(1).get<int>(), id = row.at(2).get<int>();
                auto& summary = result.cache.at({key.region, key.today, p, s == -4 ? -2 : s});
                auto& top = s == -4 ? summary.unmarked : summary.talents;
                const auto n = number(row.at(3));
                if (!n) return {};
                if (!id) {
                    if (top.read) return {};
                    top.read = n;
                } else {
                    if (!TalentId(id) || n > top.read || top.top.size() >= 3 ||
                        std::ranges::any_of(top.top, [id](const auto& item) { return item.id == id; })) return {};
                    top.top.push_back({id, n, labels[id]});
                }
            }
        }
        if (j.contains("labor")) {
            const auto& groups = j.at("labor");
            if (!groups.is_array() || groups.size() > 5 * Periods.size() * LaborJobs.size()) return {};
            for (const auto& row : groups) {
                if (!row.is_array() || row.size() != 7 || !row.at(0).is_number_integer() ||
                    row.at(0) < -7 || row.at(0) > -2 || row.at(0) == -3 ||
                    number(row.at(1)) > 30 || number(row.at(2)) > 11 ||
                    number(row.at(5)) > 10000 || number(row.at(6)) > 10000 ||
                    !row.at(4).is_number_unsigned()) return {};
                const int s = row.at(0).get<int>(), days = row.at(1).get<int>(), job = row.at(2).get<int>();
                const auto n = number(row.at(3)), sum = row.at(4).get<std::uint64_t>();
                const int lo = row.at(5).get<int>(), hi = row.at(6).get<int>();
                // Both extrema must actually occur. The count limit keeps
                // all products within uint64_t even at score 10000.
                if (!LaborJob(job) || !n || !LaborScore(lo) || hi < lo ||
                    sum < (n - 1) * lo + hi || sum > (n - 1) * hi + lo) return {};
                auto& summary = result.cache.at({key.region, key.today, days, s == -4 ? -2 : s});
                auto& work = s == -4 ? summary.unmarkedLabor : summary.labor;
                if (!work.emplace(job, LaborSample{n, sum, lo, hi}).second) return {};
            }
        }
        if (j.contains("weekly")) {
            const auto& groups = j.at("weekly");
            if (!groups.is_array() || groups.size() > 96) return {};
            for (const auto& row : groups) {
                if (!row.is_array() || row.size() != 3 || number(row.at(0)) > 30 ||
                    number(row.at(1)) > 999999 || !number(row.at(2))) return {};
                auto& summary = result.cache.at({key.region, key.today, row.at(0).get<int>(), -2});
                const int id = row.at(1).get<int>();
                if (id < 1 || !summary.weekly.emplace(id, number(row.at(2))).second) return {};
            }
        }
        for (const auto& r:j.at("notices")) {
            const auto date=Date(r.at(0).get<std::string>());
            if (!date) return {};
            const auto age=(*Date(today)-*date).count();
            if (age<0 || age>=30) return {};
            for (int p:Periods) if (age<p) {
                auto& a=result.cache.at({key.region,key.today,p,14});
                if (a.trend[age]) return {};
                const auto n=number(r.at(1));
                a.trend[age]=n;
                a.reports+=n;
                a.published=true;
            }
        }
        for (const auto& r:j.at("detail")) {
            auto& a=result.cache.at({key.region,key.today,r.at(0).get<int>(),14});
            if (r.size()!=10 || number(r.at(1))!=a.reports) return {};
            auto read=[&](int pos,auto& values) {
                if (r.at(pos).size()!=values.size()) throw std::invalid_argument("Invalid summary length");
                for (std::size_t k=0;k<values.size();++k) values[k]=number(r.at(pos).at(k));
            };
            read(2,a.terms); read(3,a.reasons); read(4,a.contexts); read(5,a.received); read(6,a.starts);
            a.participation=number(r.at(7)); read(8,a.enabled); read(9,a.used);
            if (a.participation>a.reports) return {};
        }
        if (j.contains("moduleHighlights")) {
            const auto& groups=j.at("moduleHighlights");
            if (!groups.is_array() || groups.size()>3) return {};
            for (const auto& r:groups) {
                if (!r.is_array() || r.size()!=4 || !r.at(3).is_array() || r.at(3).size()>10) return {};
                auto& a=result.cache.at({key.region,key.today,r.at(0).get<int>(),14});
                if (a.named) return {};
                a.named=number(r.at(1));
                if (!a.named || a.named>a.participation || number(r.at(2))<r.at(3).size()) return {};
                a.moreFeatures=number(r.at(2))>r.at(3).size();
                std::set<int> codes;
                for (const auto& row:r.at(3)) {
                    if (!row.is_array() || row.size()!=3) return {};
                    const auto code=number(row[0]), on=number(row[1]), used=number(row[2]);
                    if (code>4096 || on>a.named || used>a.named || !(on||used)) return {};
                    const auto id=static_cast<int>(code);
                    if (!codes.insert(id).second) return {};
                    // A newer service may know additional feature codes.
                    if (skd_notice::KnownSignal(id)) a.features.push_back({code,on,used});
                    else a.moreFeatures=true;
                }
            }
        }
        return result;
    } catch (...) { return {}; }
}

struct SummaryQuery {
    ReportWindow window;
    bool preview{};
    std::string civilDay;
    std::int64_t advisoryUntil{};
    std::map<SummaryKey, Summary> cache;
    std::optional<SummaryKey> pending, failed, afterPulse;
    bool pulse{};
    // One HTTP slot for both the regional bulletin and a player-initiated
    // comparison. Only the worker reads the response or advances the timer.
    std::optional<PeerKey> peer, peerFailed;
    std::map<PeerKey, std::shared_ptr<const Comparison>> comparisons;
    std::uint64_t peerRetry{};
    std::atomic<std::uint64_t> epoch{1};
    std::uint64_t armed{}, retry{};
    CabbirdGenerationHandleV1 task{};
    // Network handles and buffers are used only by the Worker and drained
    // before the plugin is unloaded.
    std::unique_ptr<Exchange> request;
    std::optional<unsigned> completed;
};

} // namespace skd_share
