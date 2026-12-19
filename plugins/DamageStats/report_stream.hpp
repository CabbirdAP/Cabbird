// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include "report_backdrops.hpp"

#include <bit>
#include <chrono>
#include <cstring>
#include <random>
#include <string_view>

namespace damage_stats {
// esc_background.id, not the equipment story id or a gacha video number.
// Only a player's current availability mask can make an entry selectable.
struct MenuScene {
    unsigned slot,essence;
    std::string_view movie;
    constexpr bool Spine() const { return movie.ends_with(".prefab"); }
    constexpr unsigned Kind() const { return !essence ? 0 : Spine() ? 2 : 1; }
    constexpr std::uint64_t bit() const { return 1ull << (essence ? slot-1000 : slot-2000+40); }
};
// soulessence.video, soulessence.cgPath and esc_background.storyUsm.
// Keep the authoritative desktop table names, not local video files.
inline constexpr MenuScene menuScenes[]={
    {1000,10032,"SoulEssence/usm_soulessence_108002_032.usm"},
    {1001,10037,"SoulEssence/usm_soulessence_109001_037.usm"},
    {1002,10071,"SoulEssence/usm_soulessence_109002_071.usm"},
    {1003,10076,"SoulEssence/usm_soulessence_111001_076.usm"},
    {1004,10083,"SoulEssence/usm_soulessence_101014_083.usm"},
    {1005,10122,"SoulEssence/usm_soulessence_101010_122.usm"},
    {1006,10146,"SoulEssence/usm_soulessence_107002_146.usm"},
    {1007,10147,"SoulEssence/usm_soulessence_107003_147.usm"},
    {1008,10154,"SoulEssence/usm_soulessence_103002_154.usm"},
    {1009,10021,"SoulEssence/usm_soulessence_101008_021.usm"},
    {1010,10255,"SoulEssence/usm_soulessence_112001_255.usm"},
    {1011,10001,"UI/SoulEssenceL/SoulEssenceLPre/pre_soulessencel_199003_001.prefab"},
    {1012,10008,"UI/SoulEssenceL/SoulEssenceLPre/pre_soulessencel_107003_008.prefab"},
    {1013,10011,"UI/SoulEssenceL/SoulEssenceLPre/pre_soulessencel_101007_011.prefab"},
    {1014,10018,"UI/SoulEssenceL/SoulEssenceLPre/pre_soulessencel_108003_018.prefab"},
    {1015,10044,"UI/SoulEssenceL/SoulEssenceLPre/pre_soulessencel_108001_044.prefab"},
    {1016,10078,"UI/SoulEssenceL/SoulEssenceLPre/pre_soulessencel_109001_078.prefab"},
    {1017,10084,"UI/SoulEssenceL/SoulEssenceLPre/pre_soulessencel_107001_084.prefab"},
    {1018,10094,"UI/SoulEssenceL/SoulEssenceLPre/pre_soulessencel_109002_094.prefab"},
    {1019,10095,"UI/SoulEssenceL/SoulEssenceLPre/pre_soulessencel_102001_095.prefab"},
    {1020,10101,"UI/SoulEssenceL/SoulEssenceLPre/pre_soulessencel_111001_101.prefab"},
    {1021,10107,"UI/SoulEssenceL/SoulEssenceLPre/pre_soulessencel_108002_107.prefab"},
    {1022,10120,"UI/SoulEssenceL/SoulEssenceLPre/pre_soulessencel_101014_120.prefab"},
    {1023,10121,"UI/SoulEssenceL/SoulEssenceLPre/pre_soulessencel_101010_121.prefab"},
    {1024,10130,"UI/SoulEssenceL/SoulEssenceLPre/pre_soulessencel_112001_130.prefab"},
    {1025,10132,"UI/SoulEssenceL/SoulEssenceLPre/pre_soulessencel_107002_132.prefab"},
    {1026,10149,"UI/SoulEssenceL/SoulEssenceLPre/pre_soulessencel_101003_149.prefab"},
    {1027,10155,"UI/SoulEssenceL/SoulEssenceLPre/pre_soulessencel_103002_155.prefab"},
    {1028,10170,"UI/SoulEssenceL/SoulEssenceLPre/pre_soulessencel_108005_170.prefab"},
    {1029,10175,"UI/SoulEssenceL/SoulEssenceLPre/pre_soulessencel_112002_175.prefab"},
    {1030,10200,"UI/SoulEssenceL/SoulEssenceLPre/pre_soulessencel_199008_200.prefab"},
    {1031,10248,"UI/SoulEssenceL/SoulEssenceLPre/pre_soulessencel_101008_248.prefab"},
    {1035,10098,"UI/SoulEssenceL/SoulEssenceLPre/pre_soulessencel_109002_098.prefab"},
    {1036,10123,"UI/SoulEssenceL/SoulEssenceLPre/pre_soulessencel_101010_123.prefab"},
    {2000,0,"Story_Loop/usm_10132901_1.usm"},
    {2001,0,"Story_Loop/usm_10132901_2.usm"},
    {2002,0,"Story_Loop/usm_101243.usm"},
    {2003,0,"Story_Loop/usm_101246_4.usm"},
    {2004,0,"Story_Loop/usm_101132.usm"},
    {2005,0,"Story_Loop/usm_1015142.usm"},
    {2006,0,"Story_Loop/usm_208307.usm"},
};

inline const MenuScene* FindScene(unsigned slot) {
    for (const auto& entry:menuScenes) if (entry.slot==slot) return &entry;
    return nullptr;
}

inline const MenuScene* EssenceScene(unsigned id) {
    for (const auto& entry:menuScenes) if (id && entry.essence==id) return &entry;
    return nullptr;
}

// Game owns playback; Render publishes intent and consumes the latest immutable
// frame. The intervening frames are disposable, not a recording or export source.
struct SceneRequest {
    unsigned slot{},epoch{};
    bool single{},thumbnail{};
    bool operator==(const SceneRequest&) const = default;
};

class ReportStream {
    using Clock=std::chrono::steady_clock;
    struct Frame {
        SceneRequest source;
        ReportFilm image;
    };
    std::atomic<Clock::duration::rep> demand_{};
    std::atomic<std::uint64_t> available_{};
    std::atomic<SceneRequest> wanted_{};
    std::atomic<unsigned> finished_{},failed_{};
    std::atomic<std::shared_ptr<Frame>> latest_;
    std::shared_ptr<Frame> staging_;
    unsigned epoch_{};
    struct Cover {
        unsigned slot{};
        std::shared_ptr<const ReportFilm> frame;
    };
    std::array<Cover,64> covers_;
    std::uint64_t remaining_{},skipped_{};
    std::mt19937 rng_{static_cast<unsigned>(Clock::now().time_since_epoch().count())};

public:
    // Game. A hidden overlay may stop receiving Draw entirely.
    bool Needed() const {
        return Clock::now().time_since_epoch().count()<demand_.load();
    }
    SceneRequest Requested() const { return wanted_.load(); }
    void PublishCatalog(std::uint64_t mask) { available_=mask; }
    void Finish(SceneRequest req,bool failed) {
        (failed ? failed_ : finished_).store(req.epoch);
    }
    void ReleaseStaging() { staging_.reset(); }
    void Publish(SceneRequest req,const std::uint8_t* pixels,int w,int h) {
        if (req!=Requested()) return;
        // A retired frame is no longer reachable through latest_. Reuse
        // it only after the UI and gallery covers have let it go.
        auto frame=staging_ && staging_.use_count()==1 ? std::move(staging_) : std::make_shared<Frame>();
        frame->source=req;
        frame->image.width=w;
        frame->image.height=h;
        // Unity render targets use a bottom-left origin. Never retain
        // AsyncGPUReadback's transient buffer after this frame.
        if (frame->image.rgba.empty()) frame->image.rgba.emplace_back();
        auto& data=frame->image.rgba.front();
        data.resize(std::size_t(w)*h);
        // An opaque background has no alpha channel of its own; opacity is
        // controlled by the glass layer, never by unused decoder padding.
        for (int y=0;y<h;++y) {
            auto* row=data.data()+w*y;
            const auto* input=pixels+4*w*(h-1-y);
            for (int x=0;x<w;++x) {
                std::uint32_t p;
                std::memcpy(&p,input+4*x,4);
                row[x]=p|0xff000000u;
            }
        }
        // The CRI render flag can remain set for several game ticks
        // (e.g. 71 reads for 30 visual changes). Do not schedule an
        // identical texture upload for every visible report section.
        const auto previous=latest_.load();
        if (previous && previous->source==req && previous->image.width==w &&
            previous->image.height==h && previous->image.rgba.front()==data) {
            staging_=std::move(frame);
            return;
        }
        staging_=latest_.exchange(std::move(frame));
    }

    // Render
    std::atomic<unsigned> heightLimit{},fpsLimit{};
    unsigned selected{};
    bool shuffle{},error{};
    std::shared_ptr<const ReportFilm> current;
    std::size_t revision{};
    std::uint64_t Available() const { return available_.load(); }
    // A cached cover never grants
    // access: Tick only restores it after a fresh availability check.
    void RememberPoster() {
        const auto slot=Requested().slot;
        if (current && slot) covers_[std::countr_zero(FindScene(slot)->bit())]={slot,current};
    }
    void Suspend() {
        if (!demand_.exchange(0) && !current) return;
        wanted_.store({});
        latest_.store({});
        current.reset();
    }
    void Restart() {
        covers_={};
        Suspend();
        error=false;
    }
    void Select(unsigned slot,bool rotate=false) {
        Suspend();
        selected=slot;
        shuffle=rotate;
        remaining_=skipped_=0;
        error=false;
        if (shuffle) Next(true);
    }
private:
    bool Next(bool first=false) {
        const auto mask=Available() & ~skipped_;
        std::uint64_t allowed{};
        for (const auto& item:menuScenes)
            if ((item.essence!=0)==(selected<2000)) allowed|=item.bit()&mask;
        remaining_&=allowed;
        if (!remaining_) remaining_=allowed;
        auto candidates=remaining_;
        if (const auto* old=FindScene(selected); !first && old && (candidates & ~old->bit()))
            candidates&=~old->bit();
        if (!candidates) return false;
        auto pick=std::uniform_int_distribution<int>(0,std::popcount(candidates)-1)(rng_);
        for (const auto& item:menuScenes) if ((candidates&item.bit()) && pick--==0) {
            remaining_&=~item.bit();
            selected=item.slot;
            return true;
        }
        return false;
    }
public:
    void Tick(bool browsing,bool display,unsigned preview=0,bool thumbnail=false) {
        if (!browsing && (!display || (!selected && !preview) || error)) { Suspend(); return; }
        demand_=(Clock::now()+std::chrono::seconds(2)).time_since_epoch().count();
        const auto* scene=FindScene(preview ? preview : selected);
        const auto req=Requested();
        if (!display || !scene || error) {
            if (req.slot) { wanted_.store({}); latest_.store({}); current.reset(); }
            return;
        }
        const bool revoked=!(scene->bit()&Available());
        const bool failed=req.slot && failed_.load()==req.epoch;
        const bool ended=req.slot && finished_.load()==req.epoch;
        if (revoked || failed) {
            if (req.slot) covers_[std::countr_zero(scene->bit())]={};
            current.reset();
            wanted_.store({});
            latest_.store({});
            if (preview) { error=failed; return; }
            if (failed) skipped_|=scene->bit();
            if (!shuffle || !Next()) { error=failed; return; }
        } else {
            auto frame=latest_.load();
            if (frame && frame->source==req && current.get()!=&frame->image) {
                current=std::shared_ptr<const ReportFilm>(frame,&frame->image);
                ++revision;
            }
            if (!preview && shuffle && ended) Next();
        }
        const auto slot=preview ? preview : selected;
        if (req.slot!=slot || ended) {
            const auto& poster=covers_[std::countr_zero(FindScene(slot)->bit())];
            if (!current && !preview && poster.slot==slot && poster.frame) {
                current=poster.frame;
                ++revision;
            }
            wanted_.store({slot,++epoch_,preview || !shuffle,thumbnail});
        }
    }
};
} // namespace damage_stats
