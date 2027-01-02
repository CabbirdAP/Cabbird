#pragma once

// JP tables/errorCode.json, rows 10009 and 103. The constants here are input
// tokens in the shipped data, independent of the user's interface language.
// The only accepted JP text is the full official error 10009. A timeout,
// 103, maintenance and failed ban checks do not identify an account.
namespace skd_notice {
struct Signal {
    std::string uid, deadline;
    int reason{}, term{}, start{-1}, band{};
    std::string began;
};

inline std::string_view Trim(std::string_view text) {
    const auto begin=text.find_first_not_of(" \r\n\t");
    return begin==text.npos ? std::string_view{} : text.substr(begin,text.find_last_not_of(" \r\n\t")-begin+1);
}

inline int Classify(std::string_view reason) {
    if (reason.empty() || reason=="\u65E0" || reason=="\u672A\u77E5" || reason=="-") return 0;
    const auto has=[&](auto term){return reason.find(term)!=reason.npos;};
    if (has("\u4EA4\u6613") || has("\u9000\u6B3E") || has("\u5145\u503C")) return 2;
    if (has("\u8A00\u8BBA") || has("\u53D1\u8A00") || has("\u8FB1\u9A82") || has("\u804A\u5929")) return 3;
    if (has("\u5B89\u5168") || has("\u76D7\u53F7") || has("\u88AB\u76D7")) return 4;
    if (has("\u7B2C\u4E09\u65B9\u8F85\u52A9") || has("\u8FDD\u89C4") || has("\u8FDD\u53CD") || has("\u4F5C\u5F0A") || has("\u5916\u6302") || has("\u975E\u6CD5")) return 1;
    return 5;
}

// Do not turn a remaining time, a login time or a displayed end into a
// duration. Only an explicit duration or a permanent restriction qualifies.
inline int Term(std::string_view text,int* band=nullptr) {
    if (text=="\u6C38\u4E45" || text=="\u6C38\u4E45\u5C01\u7981" || text=="\u6C38\u4E45\u5C01\u505C") return 11;
    int value{};
    const auto [end,ec]=std::from_chars(text.data(),text.data()+text.size(),value);
    if (ec!=std::errc{} || value<1 || value>100000000) return 0;
    const auto unit=Trim(text.substr(end-text.data()));
    if (band) {
        if (unit=="\u6708" || unit=="\u4E2A\u6708") *band=value>=120 ? 4 : value>=12 ? 3 : 2;
        else if (unit=="\u5E74") *band=value>=10 ? 4 : 3;
    }
    if (unit=="\u6708" || unit=="\u4E2A\u6708") return value==1 ? 6 : value<=12 ? 7 : value<120 ? 8 : value<240 ? 9 : 10;
    if (unit=="\u5E74") return value==1 ? 7 : value<10 ? 8 : value<20 ? 9 : 10;
    const int scale=unit=="\u5206\u949F" ? 1 : unit=="\u5C0F\u65F6" ? 60 : unit=="\u5929" ? 1440 : unit=="\u5468" ? 10080 : 0;
    if (!scale) return 0;
    const auto minutes=static_cast<std::int64_t>(value)*scale;
    if (band) *band=minutes>=5256000 ? 4 : minutes>=525600 ? 3 : minutes>=43200 ? 2 : 1;
    return minutes<=5 ? 1 : minutes<=60 ? 2 : minutes<=1440 ? 3 : minutes<=4320 ? 4 :
        minutes<=10080 ? 5 : minutes<=44640 ? 6 : minutes<=527040 ? 7 :
        minutes<5256000 ? 8 : minutes<10512000 ? 9 : 10;
}

// Wall times are interpreted in the verified region, never in the PC's zone.
inline std::int64_t WallStamp(std::string_view digits) {
    if ((digits.size()!=14 && digits.size()!=12 && digits.size()!=8) ||
        digits.find_first_not_of("0123456789")!=digits.npos) return 0;
    auto field=[&](unsigned at,unsigned width=2) {
        int n{};
        if (at+width<=digits.size()) std::from_chars(digits.data()+at,digits.data()+at+width,n);
        return n;
    };
    SYSTEMTIME t{};
    t.wYear=static_cast<WORD>(field(0,4));
    t.wMonth=static_cast<WORD>(field(4));
    t.wDay=static_cast<WORD>(field(6));
    t.wHour=static_cast<WORD>(field(8));
    t.wMinute=static_cast<WORD>(field(10));
    t.wSecond=static_cast<WORD>(field(12));
    FILETIME v{};
    if (t.wYear<2000 || !SystemTimeToFileTime(&t,&v)) return 0;
    return static_cast<std::int64_t>(((std::uint64_t{v.dwHighDateTime}<<32)|v.dwLowDateTime)/10000000)-11644473600LL;
}

inline std::string StampDigits(std::string_view value) {
    std::string digits;
    for (unsigned char ch:value) if (ch>='0' && ch<='9') digits+=static_cast<char>(ch);
    return WallStamp(digits) ? digits : std::string{};
}

inline constexpr int candidateDays[]{0,1,3,7,30,365};

inline std::optional<Signal> Parse(std::string_view text) {
    if (text.size()>4096) return {};
    text=Trim(text);
    auto line=[&] {
        const auto end=text.find('\n');
        auto value=Trim(text.substr(0,end));
        text=end==text.npos ? std::string_view{} : text.substr(end+1);
        return value;
    };
    auto field=[&](std::string_view name)->std::string_view {
        const auto value=line();
        return value.starts_with(name) ? Trim(value.substr(name.size())) : std::string_view{};
    };
    const auto uid=field(text.starts_with("UID\uFF1A") ? "UID\uFF1A" : "UID:");
    if (uid.empty() || uid.size()>20 || uid.find_first_not_of("0123456789")!=uid.npos ||
        line()!="\u60A8\u7684\u8D26\u53F7\u5DF2\u88AB\u5C01\u7981\uFF0C\u5982\u6709\u95EE\u9898\u8BF7\u8054\u7CFB\u5BA2\u670D\u3002") return {};
    const auto end=field("\u5C01\u7981\u7ED3\u675F\u65F6\u95F4\uFF1A");
    if (end.empty() || end.size()>64 || !text.starts_with("\u5C01\u7981\u7406\u7531\uFF1A")) return {};
    const auto reason=field("\u5C01\u7981\u7406\u7531\uFF1A");
    Signal s;
    s.uid=uid;
    s.reason=Classify(reason);
    if (end=="\u6C38\u4E45" || end=="\u6C38\u4E45\u5C01\u7981") {
        s.deadline="permanent";
        s.term=11;
    } else {
        s.deadline=StampDigits(end);
        if (s.deadline.empty()) return {};
    }
    while (!text.empty()) {
        const auto extra=line();
        constexpr std::string_view duration="\u5C01\u7981\u65F6\u957F\uFF1A", start="\u5C01\u7981\u5F00\u59CB\u65F6\u95F4\uFF1A";
        if (!s.term && extra.starts_with(duration)) s.term=Term(Trim(extra.substr(duration.size())),&s.band);
        if (extra.starts_with(start)) {
            const auto time=Trim(extra.substr(start.size()));
            s.began=StampDigits(time);
            const auto mark=time.find(':');
            if (mark>=2 && mark<time.size()) {
                int hour{};
                auto p=time.data()+mark;
                auto [last,error]=std::from_chars(p-2,p,hour);
                if (error==std::errc{} && last==p && hour>=0 && hour<24) s.start=hour/3;
            }
        }
    }
    return s;
}

struct Incident {
    std::string deadline, receipt, day;
    std::int64_t seen{}, retry{};
    int slot{}, start{-1}, term{}, reason{}, context{}, attempts{};
    std::array<unsigned,8> categories{};
    bool include{}, pending{}, sent{};
    // Only an explicit resumption may queue a deferred event. Its original
    // receipt and snapshot survive, but it must never raise a live alert.
    bool deferred{};
    int band{}, estimate{}, hold{};
    bool historical{};
    std::int64_t confirmedStart{}; // Local only, never serialized into the request.
    std::vector<std::array<int, 2>> signals;
    NLOHMANN_DEFINE_TYPE_INTRUSIVE_WITH_DEFAULT(Incident,deadline,receipt,day,seen,retry,slot,start,term,reason,
        context,attempts,categories,include,pending,sent,signals,deferred,band,estimate,hold,historical,confirmedStart)
    bool Recent(std::int64_t now) const noexcept {
        return !historical && !deferred && (context==1 || context==2) && now>=seen && now-seen<=300 &&
            (!confirmedStart || (now>=confirmedStart && now-confirmedStart<1800));
    }
    std::string Body(const std::string& region,std::int64_t now) const {
        nlohmann::json payload{{"v",1},{"region",region},{"receipt",receipt},{"day",day},{"slot",slot},
            {"start",start},{"term",term},{"reason",reason},{"context",context},
            {"recent",Recent(now)},{"activity",nullptr}};
        if (band && (term==6 || term==7)) payload["band"]=band;
        if (estimate && !term) payload["estimate"]=estimate;
        if (hold) payload["hold"]=hold;
        if (include) payload["activity"]=categories;
        if (include && !signals.empty()) payload["signals"]=signals;
        return payload.dump();
    }
};

// Local session changes use server wall minutes. Only coarse category bits
// and optionally daily feature bits may accompany a verified report.
// The event sequence and local timestamps never leave this file.
struct Activity {
    int first{}, last{};
    std::array<unsigned,8> flags{};
    std::vector<std::array<int,3>> events;
    // Indexes are local accelerators, reconstructed on first append after a restart.
    std::map<int, std::array<int, 2>> latest;
    std::map<int, int> signals;
    // Runtime only. Before the player acknowledges the local timeline, keep
    // just the day-wide bits disclosed on the first visible frame.
    bool detailed{true};
    bool truncated{};
    NLOHMANN_DEFINE_TYPE_INTRUSIVE_WITH_DEFAULT(Activity,first,last,flags,events,signals,truncated)
};
struct Profile {
    bool notices{true}, alerts{true}, categories{true}, log{true}, informed{};
    int zone{99};
    std::map<std::string,Activity> activity;
    std::vector<Incident> cases;
    bool named{true}, reviewed{};
    bool Observing() const { return log && (reviewed || (informed && notices && categories)); }
    NLOHMANN_DEFINE_TYPE_INTRUSIVE_WITH_DEFAULT(Profile,notices,alerts,categories,log,informed,zone,activity,cases,named,reviewed)
};
struct Store {
    std::map<std::string,Profile> profiles;
    std::int64_t lastAlert{};
    std::int64_t windowId{};
    int level{};
    std::int64_t lastDrill{};
    NLOHMANN_DEFINE_TYPE_INTRUSIVE_WITH_DEFAULT(Store,profiles,lastAlert,windowId,level,lastDrill)
};

struct Service {
    Store data;
    const CabbirdIpcServiceV1* ipc{};
    CabbirdGenerationHandleV1 endpoint{};
    unsigned enabled{};
    std::string reminder;
    bool unreadable{}, failed{};
    unsigned version{}, saved{};
    std::string live, liveDay;
    // A short disclosure may outlive the dialog. A new account cannot inherit
    // another character's consent or activity. No UID is persisted here.
    std::string loginOwner;
    std::optional<Incident> loginPreview;
    bool loginUnbound{};
    std::string disclosureReceipt;
    std::uint64_t disclosureTick{}, disclosureMs{};
    bool disclosureReleased{};
    int lastMinute{-1}, lastPage{-1};
    std::uint64_t nextRead{};
    struct Watch {
        std::atomic<std::uint64_t> epoch{1};
        std::uint64_t session{},retry{},started{};
        unsigned failures{};
        bool online{},closing{};
        CabbirdGenerationHandleV1 task{};
        std::unique_ptr<skd_share::Exchange> stream;
    } watch;
    std::atomic<std::uint64_t> epoch{1};
    struct Upload {
        std::string posting,receipt;
        std::optional<unsigned> response;
        std::unique_ptr<skd_share::Exchange> post;
    } urgent,history;
    CabbirdGenerationHandleV1 task{};
    struct Live {
        bool present{};
        std::uint16_t enabled{};
    };
    std::array<Live, modules.size()> modulesLive{};
    std::uint64_t session{};
    bool pollDue{};
    bool showSettings{}, showActivity{}, showModules{};
    std::size_t activityPage{}, eventPage{}, modulePage{}, casePage{};
    int selectedModule{};
    std::int64_t showing{};
    std::uint64_t previewUntil{}, testDeadline{}, testCooldown{};
    int testState{};
    struct Message {
        std::string title, region, body, note;
        int level{};
        bool test{};
    };
    std::optional<Message> overlay;
    std::uint64_t overlaySerial{};
    bool wasDown{}, released{};
    std::uint64_t nextTip{};
    std::uint64_t localTestUntil{};
    std::int64_t drillExpiry{};
};
} // namespace skd_notice
