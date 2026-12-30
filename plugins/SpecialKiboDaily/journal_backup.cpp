// SPDX-License-Identifier: AGPL-3.0-only
// User-initiated local snapshots. No host preferences, foreign files,
// imports, exports or executables are included. Never replace a newer
// receipt, a live account or a player's current sharing selection.
#include "journal_backup.hpp"
#include <windows.h>
#include <bcrypt.h>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <cstdio>
#include <fstream>
#include <map>
#include <stdexcept>

namespace skd_backup {
namespace {
namespace fs = std::filesystem;
using Files = std::map<std::string,std::string>;
void Check(bool good) { if (!good) throw std::runtime_error("Snapshot check failed"); }

bool Safe(const fs::path& p,bool dir) {
    const auto a=GetFileAttributesW(p.c_str());
    return a!=INVALID_FILE_ATTRIBUTES && !(a&FILE_ATTRIBUTE_REPARSE_POINT) &&
           bool(a&FILE_ATTRIBUTE_DIRECTORY)==dir;
}
void Folder(const fs::path& p) {
    fs::create_directory(p);
    Check(Safe(p,true));
}
bool Stamp(std::string_view v) {
    return v.size()==19 && v[8]=='-' && v[15]=='-' &&
        v.find_first_not_of("0123456789-")==v.npos && std::count(v.begin(),v.end(),'-')==2;
}
bool Region(std::string_view name) {
    return name=="jp" || name=="cn" || name=="global" || name=="local";
}
bool Record(std::string_view name) {
    if (name.empty() || name.size()>200 || name.find_first_not_of("0123456789abcdefghijklmnopqrstuvwxyz-./")!=name.npos)
        return false;
    if (name.starts_with("gacha/")) {
        name.remove_prefix(6);
        const auto end=name.find('/');
        if (end==name.npos || !Region(name.substr(0,end))) return false;
        name.remove_prefix(end+1);
        return name.size()==21 && name.ends_with(".json") &&
            name.substr(0,16).find_first_not_of("0123456789abcdef")==name.npos;
    }
    if (name.find('/')!=name.npos) return false;
    const auto json=name.find(".json");
    if (json==name.npos) return false;
    auto tail=name.substr(json+5);
    if (!tail.empty() && (!tail.starts_with(".0.") && !tail.starts_with(".1."))) return false;
    if (!tail.empty() && (tail.size()<4 || tail.size()>9 || tail.substr(3).find_first_not_of("0123456789")!=name.npos)) return false;
    name=name.substr(0,json);
    if (name.starts_with("community-notices-")) return Region(name.substr(18));
    if (name.starts_with("saved-history-")) name.remove_prefix(14);
    else if (name.starts_with("history-")) name.remove_prefix(8);
    else if (name.starts_with("daily-")) name.remove_prefix(6);
    else return false;
    if (name.ends_with("-individuals")) name.remove_suffix(12);
    if (name.empty() || name.find('.')!=name.npos) return false;
    const auto dash=name.find('-');
    if (dash!=name.npos && Region(name.substr(0,dash))) name.remove_prefix(dash+1);
    return !name.empty() && name.front()!='-' && name.back()!='-' && name.find_first_not_of("0123456789-")==name.npos;
}
std::string Read(const fs::path& file,std::uintmax_t limit) {
    Check(Safe(file,false));
    const auto n=fs::file_size(file);
    Check(n>0 && n<=limit);
    std::string out(static_cast<std::size_t>(n),'\0');
    std::ifstream in(file,std::ios::binary);
    Check(in.read(out.data(),static_cast<std::streamsize>(n)).good() && in.peek()==EOF);
    return out;
}
std::string Digest(std::string_view bytes) {
    std::array<UCHAR,32> out{};
    Check(BCRYPT_SUCCESS(BCryptHash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,
        reinterpret_cast<PUCHAR>(const_cast<char*>(bytes.data())),static_cast<ULONG>(bytes.size()),
        out.data(),static_cast<ULONG>(out.size()))));
    constexpr char hex[]="0123456789abcdef";
    std::string result;
    for (auto x:out) { result+=hex[x>>4]; result+=hex[x&15]; }
    return result;
}
std::string Fingerprint(const fs::path& file) {
    // Gacha caches can be larger than the journal's 4 MiB pages.
    return Digest(Read(file,128u*1024*1024));
}
void Publish(const fs::path& path,std::string_view bytes) {
    auto temporary=path;
    temporary+=L".writing";
    const auto h=CreateFileW(temporary.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    Check(h!=INVALID_HANDLE_VALUE);
    DWORD done{};
    const bool wrote=WriteFile(h,bytes.data(),static_cast<DWORD>(bytes.size()),&done,nullptr) &&
        done==bytes.size() && FlushFileBuffers(h);
    CloseHandle(h);
    if (!wrote || !MoveFileExW(temporary.c_str(),path.c_str(),MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temporary.c_str());
        Check(false);
    }
}
struct Paths {
    fs::path root,base,request;
    explicit Paths(const std::string& state) {
        Check(!state.empty());
        root=fs::path(std::u8string_view(reinterpret_cast<const char8_t*>(state.data()),state.size())).lexically_normal();
        if (!root.has_filename()) root=root.parent_path();
        Check(root.is_absolute() && root.filename()==L"cabbird.special-kibo-daily" && Safe(root,true));
        base=root.parent_path()/L"cabbird.special-kibo-daily-backups";
        request=base/L"restore.json";
    }
};
// Only two fixed child directories are allowed. Reject junctions and
// symlinks in every component before reading, creating or restoring a file.
fs::path At(const fs::path& root,const std::string& name,bool create=false) {
    Check(Record(name) && Safe(root,true));
    if (name.starts_with("gacha/")) {
        for (const auto& p : {root/"gacha",(root/name).parent_path()}) {
            if (create) Folder(p);
            if (fs::exists(p)) Check(Safe(p,true));
        }
    }
    return root/name;
}
Files Scan(const fs::path& root) {
    Files files;
    auto scan=[&](const fs::path& dir) {
        Check(Safe(dir,true));
        for (const auto& entry:fs::directory_iterator(dir)) {
            const auto u=entry.path().lexically_relative(root).generic_u8string();
            std::string name(reinterpret_cast<const char*>(u.data()),u.size());
            if (Record(name)) files.emplace(name,Fingerprint(entry.path()));
        }
    };
    scan(root);
    if (fs::exists(root/"gacha")) {
        Check(Safe(root/"gacha",true));
        for (auto region:{"cn","jp","global","local"}) {
            const auto dir=root/"gacha"/region;
            if (fs::exists(dir)) scan(dir);
        }
    }
    return files;
}
std::string Latest(const Paths& p) {
    std::string latest;
    Check(Safe(p.base,true));
    for (const auto& entry:fs::directory_iterator(p.base)) {
        const auto u=entry.path().filename().u8string();
        std::string name(reinterpret_cast<const char*>(u.data()),u.size());
        if (Stamp(name) && name>latest && Safe(entry.path(),true) && Safe(entry.path()/"index.json",false))
            latest=std::move(name);
    }
    Check(!latest.empty());
    return latest;
}
constexpr std::size_t manifestSize=16u*1024*1024;
Plan Inspect(const Paths& p,std::string id,Files& pending) {
    Check(Stamp(id) && Safe(p.base,true) && Safe(p.base/id,true));
    const auto source=p.base/id;
    const auto raw=Read(source/"index.json",manifestSize);
    auto data=nlohmann::json::parse(raw);
    Check(data.at("v")==1 && data.at("id")==id);
    auto files=data.at("files").get<Files>();
    Check(!files.empty());
    Plan plan{id,Digest(raw),files.size(),0};
    for (const auto& [name,hash]:files) {
        const auto path=At(p.root,name);
        Check(Fingerprint(At(source,name))==hash);
        if (fs::exists(path)) { Check(Safe(path,false)); continue; }
        // Do not graft pages from an older revision onto a newer head.
        auto head=name.substr(0,name.find(".json")+5);
        if (head!=name && fs::exists(p.root/head) && Fingerprint(p.root/head)!=files.at(head)) continue;
        pending.emplace(name,hash);
    }
    plan.missing=pending.size();
    return plan;
}
} // namespace

Plan Save(const std::string& state) {
    Paths p(state);
    Folder(p.base);
    SYSTEMTIME now{};
    GetSystemTime(&now);
    char stamp[32]{};
    std::snprintf(stamp,sizeof stamp,"%04u%02u%02u-%02u%02u%02u-%03u",now.wYear,now.wMonth,
        now.wDay,now.wHour,now.wMinute,now.wSecond,now.wMilliseconds);
    const auto files=Scan(p.root);
    Check(!files.empty() && Stamp(stamp));
    const auto dst=p.base/stamp;
    Check(fs::create_directory(dst) && Safe(dst,true));
    for (const auto& [name,hash]:files) {
        const auto target=At(dst,name,true);
        Check(fs::copy_file(At(p.root,name),target) && Fingerprint(target)==hash);
    }
    // The index is the commit record. A concurrent write or a failed copy
    // never publishes an incomplete backup as the latest one.
    Check(Scan(p.root)==files);
    const auto index=nlohmann::json{{"v",1},{"id",stamp},{"files",files}}.dump();
    Check(index.size()<=manifestSize);
    Publish(dst/"index.json",index);
    return {stamp,Digest(index),files.size(),0};
}

Plan Preview(const std::string& state) {
    Paths p(state);
    Files pending;
    return Inspect(p,Latest(p),pending);
}

void Schedule(const std::string& state,const Plan& expected) {
    Paths p(state);
    Files pending;
    const auto plan=Inspect(p,Latest(p),pending);
    Check(plan==expected && plan.missing);
    Publish(p.request,nlohmann::json{{"id",plan.id},{"hash",plan.hash},{"restore",pending}}.dump());
}

Status Apply(const std::string& state) noexcept {
    try {
        if (state.empty()) return Status::None;
        const auto root=fs::path(std::u8string_view(reinterpret_cast<const char8_t*>(state.data()),state.size()));
        if (!fs::exists(root) || (root.has_filename()?root:root.parent_path()).filename()!=L"cabbird.special-kibo-daily")
            return Status::None;
        Paths p(state);
        if (!fs::exists(p.base)) return Status::None;
        Check(Safe(p.base,true));
        if (!fs::exists(p.request)) return Status::None;
        const auto req=nlohmann::json::parse(Read(p.request,manifestSize));
        const auto id=req.at("id").get<std::string>();
        Files pending;
        const auto checked=Inspect(p,id,pending);
        Check(checked.hash==req.at("hash").get<std::string>());
        const auto approved=req.at("restore").get<Files>();
        Check(!approved.empty());
        // Preflight first. Existing destinations win even after confirmation.
        // Publish segment files before heads. A failed run is resumable.
        for (int heads:{0,1}) for (const auto& [name,hash]:pending) {
            if (!approved.contains(name) || approved.at(name)!=hash || name.ends_with(".json")!=bool(heads)) continue;
            auto bytes=Read(At(p.base/id,name),128u*1024*1024);
            Check(Digest(bytes)==hash);
            Publish(At(p.root,name,true),bytes);
        }
        Check(DeleteFileW(p.request.c_str())!=0);
        return Status::Applied;
    } catch (...) { return Status::Failed; }
}
} // namespace skd_backup
