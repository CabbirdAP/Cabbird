// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include "rank_proof.hpp"
#include "panel_choice.hpp"
#include "rank_art.hpp"
#include "community_http.hpp"
#include <cabbird/sdk/base.h>
#include <dpapi.h>

namespace skd_rank {

enum class Command { Restore, Sync, Mine, Issue, Revoke, Forget, SavePanel, DropPanel, OfferDevice, AcceptDevice, CancelInvite, UnlinkDevices, LeaveDevice,
                     Inspect, Approve, ApproveGoals, ApproveShowcase, Reject };
inline const char* ReviewOp(Command cmd) {
    switch(cmd){
        case Command::Inspect:return "inspect";
        case Command::Approve:return "approve";
        case Command::ApproveGoals:return "goals";
        case Command::ApproveShowcase:return "showcase";
        case Command::Reject:return "reject";
        default:return nullptr;
    }
}

inline const char* DeviceOp(Command cmd){
    switch(cmd){
        case Command::OfferDevice:return "offer";
        case Command::AcceptDevice:return "accept";
        case Command::CancelInvite:return "cancel";
        case Command::UnlinkDevices:return "unlink";
        case Command::LeaveDevice:return "leave";
        default:return nullptr;
    }
}

inline void Wipe(std::string& text) {
    SecureZeroMemory(text.data(),text.size());
    text.clear();
}

inline std::string DeviceCode(std::string_view input){
    std::string code;
    for(auto ch:input){
        if(ch=='-'||ch==' ')continue;
        if(ch>='A' && ch<='F')ch=static_cast<char>(ch-'A'+'a');
        if(!(ch>='0'&&ch<='9') && !(ch>='a'&&ch<='f'))return {};
        code.push_back(ch);
    }
    return skd_share::ValidId(code)?code:std::string{};
}

// The random 128-bit device code is the HMAC key. A different game
// character, service or region produces a different short-lived proof.
// Do not send the code, local scope or player id with the request.
inline std::string DeviceProof(std::string_view input,std::string_view scope){
    auto code=DeviceCode(input);
    if(code.empty()||scope.empty()||scope.size()>2048)return {};
    auto message=std::string("cabbird/rank/admission/v1/")+std::string(scope);
    std::array<UCHAR,32> output{};
    const auto ok=BCryptHash(BCRYPT_HMAC_SHA256_ALG_HANDLE,
        reinterpret_cast<PUCHAR>(code.data()),static_cast<ULONG>(code.size()),
        reinterpret_cast<PUCHAR>(message.data()),static_cast<ULONG>(message.size()),
        output.data(),static_cast<ULONG>(output.size()));
    Wipe(code);
    if(!BCRYPT_SUCCESS(ok))return {};
    const auto result=skd_share::HexId(output.data())+skd_share::HexId(output.data()+16);
    SecureZeroMemory(output.data(),output.size());
    return result;
}

// Plain presentation values from the selected live game objects. Excluded
// from BuildView::data, so localized names, tables and art never travel
// through the rank protocol or the saved profile.
struct LocalGuide {
    struct Number {std::string label; int value{}; bool percent{};};
    struct Part {
        std::string quality;
        std::vector<Number> attrs;
        std::map<int,std::pair<std::string,int>> skills;
    };
    struct Bonus {std::string title; int count{}; std::string detail;};
    std::vector<int> elements;
    std::map<int,Part> parts;
    std::vector<std::string> stages;
    std::vector<Bonus> sets;
};
struct BuildView {
    LocalGuide guide;
    std::uint64_t boundGuid{};
    int sameSpecies{};
    std::vector<std::string> boundFactors,boundTalents;
    std::vector<std::string> localFactors,localTalents;
    nlohmann::json data;
    std::map<int,std::string> names;
};
struct Builds {
    bool pets{},petMore{},attachPet{},verify{},stale{};
    bool hideCardPet{},landscape{};
    std::weak_ptr<const BuildView> sheetInput;
    std::shared_ptr<const skd_export::ScorePage> localSheet;
    std::string sheetDay,sheetLocale;
    bool sheetHidesPet{},sheetLandscape{};
    std::weak_ptr<const BuildView> localCardSource;
    Picker picker;
    std::shared_ptr<const std::map<int,int>> actorLevels;
    std::shared_ptr<const RosterIndex> scan;
    std::shared_ptr<const std::vector<std::size_t>> matches;
    std::size_t petOffset{},petTotal{};
    std::uint64_t petGuid{};
    std::shared_ptr<const std::vector<PetOption>> petList;
    std::shared_ptr<const std::map<int,std::string>> actors;
    std::shared_ptr<const BuildView> preview,checking;
    std::size_t index{};
    int request{},slot{},selectedLevel{};
    bool open{},error{},confirm{},remove{},participate{};
    unsigned retries{};
    ULONGLONG expires{};
};
enum class Message { Idle, Ready, Working, Missing, Partial, None, Storage, Retry,
                     Busy, Refused, Unavailable, Deleted, Revoked, Code, Failed, Changed,
                     Offered, Linked, Unlinked, Left, Cancelled, WrongDevice,
                     WaitingBrowser, PendingBrowser, Absent, Approved, ApprovedGoals, ApprovedShowcase, Rejected };

struct Local {
    std::string key;
    std::map<std::string,int> receipts;
    nlohmann::json cache;
    bool exists{},linked{},pending{};
    Local() = default;
    Local(const Local&) = delete;
    Local& operator=(const Local&) = delete;
    void Clear() {
        SecureZeroMemory(key.data(),key.size());
        key.clear();
        cache=nullptr;
        receipts.clear();
        exists=linked=pending=false;
    }
    ~Local(){ SecureZeroMemory(key.data(),key.size()); }
};

// Only the SDK storage service receives the sealed blob. Scope includes
// site + verified server + character. A copied file cannot switch owners.
inline bool Protect(std::string_view source,std::string_view scope,std::string& dest,bool open) {
    if (source.empty() || scope.empty() || source.size() > 4 * 1024 * 1024 || scope.size()>2048) return false;
    const auto data=[](std::string_view bytes) -> DATA_BLOB {
        return {static_cast<DWORD>(bytes.size()),reinterpret_cast<BYTE*>(const_cast<char*>(bytes.data()))};
    };
    auto in=data(source),entropy=data(scope);
    DATA_BLOB out{};
    if (!(open ? CryptUnprotectData(&in,nullptr,&entropy,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&out)
               : CryptProtectData(&in,nullptr,&entropy,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&out))) return false;
    struct Cleanup {
        DATA_BLOB value;
        ~Cleanup(){ if(value.pbData){ SecureZeroMemory(value.pbData,value.cbData);LocalFree(value.pbData); } }
    } wipe{out};
    dest.assign(reinterpret_cast<const char*>(out.pbData),out.cbData);
    return !dest.empty();
}
inline bool Key(std::string_view s) {
    return s.size()==64 && skd_share::ValidId(s.substr(0,32)) && skd_share::ValidId(s.substr(32));
}
inline bool MakeKey(Local& profile) {
    auto a=skd_share::NewId(),b=skd_share::NewId();
    profile.key=a+b;
    SecureZeroMemory(a.data(),a.size());SecureZeroMemory(b.data(),b.size());
    return Key(profile.key);
}
inline bool CardSet(const nlohmann::json& doc,const std::string& region) {
    return doc.is_object() && doc.value("region","")==region && doc.value("v",0)==3 &&
        doc.contains("asOf") && doc.at("asOf").is_string() && doc.at("asOf").get_ref<const std::string&>().size()<=36 &&
        doc.contains("rule") && doc.at("rule").is_string() &&
        doc.contains("items") && doc.at("items").is_array() && doc.at("items").size()<=80 &&
        doc.contains("more") && doc.at("more").is_boolean() &&
        std::ranges::all_of(doc.at("items"),[](const nlohmann::json& row){
            if (!row.is_object()) return false;
            const auto code=row.value("code","");
            const int place=row.value("rank",0),count=row.value("n",0),tied=row.value("tied",0);
            return place>0 && place<=count && tied>0 && tied<=count-place+1 &&
                code.size()==3 && code[0]>='A' && code[0]<='E' && code[1]>='0' && code[1]<='9' &&
                code[2]>='0' && code[2]<='9' && row.contains("cohort") && row.at("cohort").is_string() &&
                row.at("cohort").get_ref<const std::string&>().size()<=180 &&
                row.contains("summary") && row.at("summary").is_object() &&
                row.at("summary").contains("value") && row.at("summary").at("value").is_number();
        });
}
// A cached page may predate the retirement of clear-time comparisons.
// Remove whole rows and the corresponding formatted values together.
inline void RemoveClearResults(nlohmann::json& page) {
    auto& rows=page.at("items");
    auto display=page.find("display");
    for (auto i=rows.size();i>0;--i) {
        const auto& row=rows[i-1];
        if (row.at("code")!="E10" && !(row.at("code")=="E07" && row.at("summary").contains("dungeon"))) continue;
        if (display!=page.end()) for (auto key:{"values","sheets"}) {
            if (!display->contains(key)) continue;
            auto& values=display->at(key);
            if (values.is_array() && i<=values.size()) values.erase(i-1);
        }
        rows.erase(i-1);
    }
}
inline bool Seal(const Local& profile,const std::string& scope,std::string& sealed) {
    if (!profile.key.empty() && !Key(profile.key)) return false;
    nlohmann::json data{{"v",1},{"key",profile.key},{"linked",profile.linked},{"pending",profile.pending},
        {"acks",profile.receipts},{"result",profile.cache}};
    auto raw=data.dump();
    auto& key=data.at("key").get_ref<std::string&>();
    SecureZeroMemory(key.data(),key.size());
    const bool success=Protect(raw,scope,sealed,false);
    SecureZeroMemory(raw.data(),raw.size());
    return success;
}
inline bool Restore(Local& profile,const std::string& scope,const std::string& region,const std::string& sealed) {
    std::string raw;
    if (!Protect(sealed,scope,raw,true)) return false;
    auto doc=nlohmann::json::parse(raw,nullptr,false);
    SecureZeroMemory(raw.data(),raw.size());
    if (!doc.is_object() || doc.value("v",0)!=1) return false;
    auto& secret=doc.at("key").get_ref<std::string&>();
    if (!secret.empty() && !Key(secret)) return false;
    profile.key=secret;
    SecureZeroMemory(secret.data(),secret.size());
    profile.pending=doc.value("pending",false);
    profile.linked=doc.value("linked",false);
    if ((profile.pending&&profile.linked)||((profile.linked||profile.pending)&&profile.key.empty()))return false;
    profile.exists=!profile.key.empty()&&!profile.pending;
    if (!profile.exists) return true;
    doc.at("acks").get_to(profile.receipts);
    if (CardSet(doc.at("result"),region)) {
        profile.cache=std::move(doc.at("result"));
        RemoveClearResults(profile.cache);
    }
    return true;
}

struct Batch {
    std::string json;
    std::vector<std::pair<std::string,int>> sent;
};
// Memory-only state for a single browser request, never saved with a profile.
struct BrowserReview {
    std::string tag, digits, time;
    void Clear() { Wipe(tag); Wipe(digits); Wipe(time); }
    ~BrowserReview() { Clear(); }
    bool Valid() const {
        if(tag.size()!=32||tag.find_first_not_of("0123456789abcdef")!=std::string::npos||
            digits.size()!=6||digits.find_first_not_of("0123456789")!=std::string::npos||
            time.size()!=24)return false;
        constexpr std::string_view format="0000-00-00T00:00:00.000Z";
        for(std::size_t i=0;i<format.size();++i)
            if(format[i]=='0'?(time[i]<'0'||time[i]>'9'):time[i]!=format[i])return false;
        return true;
    }
};
struct Task {
    BrowserReview review;
    Command command{};
    std::uint64_t epoch{};
    std::string owner,scope,file,client,locale;
    std::int64_t now{};
    int zone{}, offset{};
    Local profile;
    bool initialized{}, loaded{}, partial{}, fetching{}, wrotePanel{};
    nlohmann::json loadout;
    std::vector<Source> sources;
    std::vector<Batch> batches;
    std::size_t cursor{};
    std::shared_ptr<const skd_draw::View> pulls;
    std::unique_ptr<skd_share::Exchange> request;
    std::optional<unsigned> completed;
    unsigned tries{},retryAfter{};
    Message outcome{Message::Idle};
    std::string code,deviceProof,withdrawal;
    ULONGLONG until{};
    ~Task(){ Wipe(code); Wipe(deviceProof); Wipe(withdrawal); }
};
// This queue contains only per-issue, one-way logout capabilities. Never
// retain a character's ranking key to perform cleanup after a switch.
struct Departures {
    std::atomic<std::uint64_t> epoch{1};
    CabbirdGenerationHandleV1 scheduled{};
    std::mutex worker;
    std::string active;
    ULONGLONG validUntil{};
    std::vector<std::string> queue;
    std::unique_ptr<skd_share::Exchange> request;
    unsigned retries{};
    std::optional<unsigned> completed;
    void Forget() { Wipe(active); validUntil=0; }
    ~Departures(){ Forget(); for(auto& value:queue)Wipe(value); }
};
struct Panel {
    Departures departures;
    CardArt art;
    BrowserReview review;
    std::mutex worker;
    CabbirdGenerationHandleV1 scheduled{};
    std::unique_ptr<Task> task;
    std::string owner,code;
    std::array<char,64> input{};
    bool devices{},linked{},pending{},accept{},detach{};
    void ClearInput(){ SecureZeroMemory(input.data(),input.size());accept=detach=false; }
    ULONGLONG until{},retryAt{};
    Message state{};
    std::shared_ptr<const nlohmann::json> cached;
    std::size_t selected{};
    std::size_t sheetMode{};
    std::shared_ptr<const skd_export::ScorePage> prepared;
    Builds builds;
    std::string lastPanel;
    ULONGLONG panelAcknowledged{};
    int offset{};
    bool open{},known{},confirm{},erase{},offline{},copied{},hide{},preview{};
    void Reset() {
        open=known=confirm=erase=offline=copied=hide=preview=false;
        owner.clear();Wipe(code);review.Clear();cached.reset();offset=0;selected=0;sheetMode=0;prepared.reset();
        devices=linked=pending=false;ClearInput();
        state=Message::Idle;until=retryAt=panelAcknowledged=0;lastPanel.clear();builds={};art.Select({});
    }
};

} // namespace skd_rank
