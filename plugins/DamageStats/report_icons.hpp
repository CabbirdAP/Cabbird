// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "kibo_appearance.hpp"
#include "report_backdrops.hpp"
#include <optional>
#include <tuple>

#include "cabbird/sdk/cpp.hpp"
#include "cabbird/sdk/services/ui_resources.h"
#include <miniz.h>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <atomic>
#include <bit>
#include <array>
#include <cmath>
#include <filesystem>
#include <map>
#include <memory>
#include <span>
#include <utility>
#include <vector>

namespace damage_stats {
// The same UI paths as main_bottom_buttons, controller_roulette,
// system_unlock and battle_info. Game reads once per requested sprite;
// Worker only consumes published, immutable pixels. No textures in archives.
class ReportArt {
    struct Asset { unsigned stat; std::string_view path; };
    static constexpr Asset assets[]{
        {0,"UI/IconNotDynamicAtlas/MainUIIcon/tex_mainui_icon_team01.png"},
        {0,"UI/IconNotDynamicAtlas/MainUIIcon/tex_mainui_icon_team.png"},
        {0,"UI/Icon/SystemIcon/tex_unlock_team_icon.png"},
        {0,"UI/IconNotDynamicAtlas/MainUIIcon/tex_mainui_icon_achievement.png"},
        {0,"UI/IconNotDynamicAtlas/MainUIIcon/tex_mainui_icon_time01.png"},
        {0,"UI/IconNotDynamicAtlas/MainUIIcon/tex_mainui_icon_handbook.png"},
        {0,"UI/IconNotDynamicAtlas/MainUIIcon/tex_mainui_icon_herolist.png"},
        {0,"UI/IconNotDynamicAtlas/MainUIIcon/tex_mainui_icon_multiteam.png"},
        {0,"UI/IconNotDynamicAtlas/MainUIIcon/tex_mainui_icon_task.png"},
        {0,"UI/Icon/SystemIcon/tex_unlock_soulessence_icon.png"},
        {1,"UI/Atlas/BSCommon/tex_icon_status_atk.png"},
        {3,"UI/Atlas/BSCommon/tex_icon_status_def.png"},
        {5,"UI/Atlas/BSCommon/tex_icon_status_hp.png"},
        {7,"UI/Atlas/BSCommon/tex_icon_status_bjl.png"},
        {8,"UI/Atlas/BSCommon/tex_icon_status_bjsh.png"},
        {21,"UI/Atlas/BSCommon/tex_icon_status_zf.png"},
        {22,"UI/Atlas/BSCommon/tex_icon_status_sj.png"},
        {23,"UI/Atlas/BSCommon/tex_icon_status_zhljc.png"},
        {24,"UI/Atlas/BSCommon/tex_icon_status_zhljc2.png"},
        {29,"UI/Atlas/BSCommon/tex_icon_status_wswf.png"},
        {107,"UI/Atlas/BSCommon/tex_icon_status_wlct.png"},
        {115,"UI/Atlas/BSCommon/tex_icon_status_js.png"},
        {222,"UI/Atlas/BSCommon/tex_icon_status_star2.png"},
        {229,"UI/Atlas/BSCommon/tex_icon_status_jstk.png"},
        {230,"UI/Atlas/BSCommon/tex_icon_status_brk.png"},
        {231,"UI/Atlas/BSCommon/tex_icon_status_cxhxl.png"},
        {105,"UI/Atlas/BSCommon/tex_icon_status_nlhfzf.png"},
        {0,"UI/Texture/MainCity/Background/tex_esc_mainui_bg_01__z81.png"},
        {0,"UI/Icon/PointArea/tex_icon_pointarea_xysg.png"},
        {0,"UI/Icon/PointArea/tex_icon_pointarea_zlcb.png"},
        {0,"UI/Icon/PointArea/tex_icon_pointarea_xllc.png"},
        {0,"UI/IconNotDynamicAtlas/MainUIIcon/tex_mainui_icon_starjourney01.png"},
    };
    static_assert(std::size(assets)<=32);
    static constexpr unsigned headers[]{3,6,4,6,9,4,5,8,0,7,0};
public:
    struct Sprite {
        std::vector<std::uint32_t> pixels;
        float aspect{};
        int width{},height{};
        bool cutout{};
        int subjectX{},subjectY{},subjectWidth{},subjectHeight{};
    };
    // The immutable gallery is metadata only. A rapid sequence of choices
    // uses at most one panorama readback and one published canvas. Workers
    // hold their own lease while GDI+ reads the old pixels.
    const std::vector<Backdrop> gallery=ReportGallery();
    struct Canvas { const Backdrop* source{}; Sprite image,subject; };
    std::atomic_bool ambient{true};
    std::atomic<GlassStyle> glass{GlassStyle{}};
    struct View {
        const Backdrop* background{};
        GlassStyle style;
        bool layered{};
        const GlassStyle* PlayerStyle() const { return layered ? &style : nullptr; }
        bool operator==(const View&) const = default;
    };
    // The foreground is one immutable cache entry. A playing surface may
    // change frames, but never invalidates the chart or its hit regions.
    View Appearance() const {
        const bool layered=streamed.load() || bool(film.load());
        return {layered ? nullptr : Visible(),glass.load(),layered};
    }
    std::atomic_bool streamed{};
    std::atomic<std::shared_ptr<const ReportFilm>> film;
    const Backdrop* Selected() const { return desired_.load(); }
    void Select(const Backdrop* choice) {
        desired_.store(choice);
    }
    std::span<const Backdrop> Group(Gallery group) const {
        const auto first=std::find_if(gallery.begin(),gallery.end(),[&](const auto& e){return e.group==group;});
        const auto last=std::find_if(first,gallery.end(),[&](const auto& e){return e.group!=group;});
        return {first,last};
    }
    std::shared_ptr<const Canvas> Background() const {
        const auto* choice=Selected();
        if (!choice) return {};
        const auto scene=canvas_.load();
        if (scene && scene->source==choice && scene->image.width) return scene;
        return {};
    }
    const Backdrop* Visible() const {
        const auto frame=Background();
        return frame && frame->image.width ? frame->source : nullptr;
    }
    bool ScenePending() const {
        const auto* choice=Selected();
        if (!choice) return false;
        const auto frame=canvas_.load();
        return !frame || frame->source!=choice;
    }
    bool ReadingScene(unsigned lane) const {
        return readingScene_ && work_[lane].entry==&*sceneSlot_;
    }
    static constexpr unsigned panorama=27, journey=31;
    static unsigned Region(std::string_view scene) {
        return scene=="100" ? 28 : scene=="101" ? 29 : scene=="200" ? 30 : journey;
    }
    // One entry per game asset path, shared by aliases, cards and effects.
    // A report can request the same effect on multiple pages or from Worker.
    struct DynamicImage {
        Sprite image;
        DynamicImage* fallback{};
        enum Status { Idle, Queuing, Requested, Loading, Ready, Missing };
        std::atomic<Status> state{Idle};
        bool portrait{}, primary{};
    };
    void LoadEffects(const nlohmann::json& catalog, bool skills=false) {
        const std::string_view prefix=skills ? "UI/Icon/SkillIcon/" : "UI/Icon/BuffS/";
        auto& index=skills ? skills_ : byId_;
        auto paths=catalog.find(skills ? "skill_sprites" : "buff_sprites");
        if (paths==catalog.end() || !paths->is_object()) return;
        for (const auto& [path,ids]:paths->items()) {
            if (!path.starts_with(prefix) || !path.ends_with(".png") || !ids.is_array() ||
                path.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_",prefix.size())!=path.size()-4)
                continue;
            auto& entry=imagesByPath_[path];
            for (const auto& id:ids) if (id.is_number_unsigned()) index.emplace(std::to_string(id.get<unsigned>()),&entry);
        }
    }
    // Only the identifiers present in hero_clothing.avatarTexture and
    // pet.kiboBoxCardIcon are registered. Multiple forms can share one card.
    void LoadCards(const nlohmann::json& catalog) {
        const auto code=[](std::string_view id) {
            return (id.size()==6 || (id.size()==9 && id.substr(6,2)=="_s" && id[8]>='1' && id[8]<='3')) &&
                id.substr(0,6).find_first_not_of("0123456789")==std::string_view::npos;
        };
        auto link=[&](const std::string& key,const std::string& path) {
            auto& image=imagesByPath_[path];
            // Bare unit IDs (including outfits), heads and pixel badges are
            // subjects. Never process the scenery or its effect layers as one.
            image.portrait=key.find('/')==key.npos || key.starts_with("head/") || key.starts_with("stamp/");
            image.primary=key.find('/')==key.npos;
            pictures_.emplace(key,&image);
        };
        const auto heroes=catalog.find("hero_full");
        if (heroes!=catalog.end() && heroes->is_array()) for (const auto& item:*heroes) {
            if (!item.is_string()) continue;
            const auto& id=item.get_ref<const std::string&>();
            if (!code(id)) continue;
            // JP uses clothing_item.teamPic for the two player models. Their
            // nominal HeroHeadBig and HeroFull paths time out even in a loaded map.
            // A vertical profile illustration is not a face icon.
            auto views=[&](const std::string& key,std::initializer_list<std::string> prefixes) {
                DynamicImage* previous{};
                for (const auto& prefix:prefixes) {
                    auto& image=imagesByPath_[prefix+id+".png"];
                    image.portrait=true;
                    image.primary=key.find('/')==key.npos;
                    if (previous) previous->fallback=&image;
                    else pictures_.emplace(key,&image);
                    previous=&image;
                }
            };
            if (id=="199001" || id=="199002") {
                views(id,{"UI/Texture/HeroGet/tex_icon_hero_get_",
                          "UI/Texture/HeroL/tex_icon_hero_l_"});
                // The live team illustration doubles as the avatar source.
                pictures_.emplace("head/"+id,pictures_.at(id));
            } else {
                views(id,{"UI/Texture/HeroL/tex_icon_hero_l_",
                          "UI/Texture/HeroFullBig/tex_icon_hero_fullbig_",
                          "UI/Texture/HeroFull/tex_icon_hero_full_"});
                views("head/"+id,{"UI/Icon/HeroHeadBig/tex_hero_head_big_",
                                  "UI/Icon/HeroCircle/tex_hero_circle_",
                                  "UI/Icon/HeroM/tex_icon_hero_m_"});
            }
        }
        const auto pets=catalog.find("kibo_cards");
        if (pets!=catalog.end() && pets->is_object()) for (const auto& [id,item]:pets->items()) {
            if (!item.is_string()) continue;
            const auto& name=item.get_ref<const std::string&>();
            if (!code(id) || !code(name)) continue;
            link("head/"+id,"UI/Icon/Pet/tex_icon_pet_"+name+".png");
            link(id,"UI/Texture/PetBoxIcon/tex_pet_kibo_card_kibo_"+name+".png");
            // pet.kiboBoxCardIcon[Sp] stores five independent sprite layers.
            link("bg/"+id,"UI/Texture/PetBoxIcon/tex_pet_kibo_card_background_"+name+".png");
            link("backfx/"+id,"UI/Texture/PetBoxIcon/tex_pet_kibo_card_backeffect_"+name+".png");
            link("frontfx/"+id,"UI/Texture/PetBoxIcon/tex_pet_kibo_card_foreeffect_"+name+".png");
            link("fg/"+id,"UI/Texture/PetBoxIcon/tex_pet_kibo_card_foreground_"+name+".png");
        }
        // Only references, not textures: outfits, head-only pets, elements and essences.
        const auto extras=catalog.find("report_sprites");
        if (extras!=catalog.end() && extras->is_object()) for (const auto& [key,value]:extras->items()) {
            if (!value.is_string()) continue;
            const auto& path=value.get_ref<const std::string&>();
            if (!(path.starts_with("UI/Icon/") || path.starts_with("UI/Texture/HeroFull/")) ||
                !path.ends_with(".png") || path.find_first_not_of(
                    "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_/")!=path.size()-4) continue;
            link(key,path);
        }
        for (const std::string id:{"100","101"})
            link("area/"+id,"UI/Texture/KiboArea/tex_kibo_area_bg_"+id+".png");
    }
    const Sprite* Picture(const std::string& id) const { return RequestImage(pictures_,id); }
    const Sprite* LoadedPicture(const std::string& id) const {
        const auto it=pictures_.find(id);
        return it!=pictures_.end() && it->second->state==DynamicImage::Ready ? &it->second->image : nullptr;
    }
    bool HasHead(const std::string& id) const {return pictures_.contains("head/"+id) || pictures_.contains("stamp/"+id);}
    bool HasSkill(const std::string& id) const {return skills_.contains(id);}
    const Sprite* Head(const std::string& id) const { return id.empty() ? nullptr : Picture("head/"+id); }
    const Sprite* Skill(const std::string& id) const { return RequestImage(skills_,id); }
    const Sprite* CardBack(const std::string& scene,const std::string& id,bool pet) const {
        if (pet) return Picture("bg/"+id);
        if (scene=="100") return Picture("area/100");
        if (scene=="101" || scene=="200") return Picture("area/101");
        return nullptr;
    }
    const Sprite* Buff(const std::string& id) const { return RequestImage(byId_,id); }
    const Sprite* RequestImage(const std::map<std::string,DynamicImage*>& entries,const std::string& id) const {
        const auto it=entries.find(id);
        if (it==entries.end()) return nullptr;
        auto* entry=it->second;
        while (entry && entry->state==DynamicImage::Missing) entry=entry->fallback;
        if (!entry) return nullptr;
        Queue(*entry);
        return entry->state==DynamicImage::Ready ? &entry->image : nullptr;
    }
    unsigned CardsReady() const { return cardsReady_; }
    unsigned ImageVersion() const { return imageVersion_.load(); }
    bool ImagesPending() const { return outstanding_.load()!=0; }
    unsigned PortraitVersion() const { return portraits_.load(); }
    bool PortraitsPending() const { return primary_.load()!=0; }
    static unsigned Header(unsigned section) { return headers[section]; }
    static unsigned OverviewMask(std::string_view scene) {
        return Bit(panorama)|Bit(journey)|Bit(Region(scene))|Bit(Header(10))|Bit(Header(2))|Bit(Header(3))|Bit(Header(4));
    }
    static unsigned Stat(unsigned id) {
        if (id==6 || id==110 || id==228) id=222; // Shared energy glyph in battle_info.
        if (id==118) id=115; // Both cooldown attributes share the same artwork.
        if (id) for (unsigned i=0;i<std::size(assets);++i) if (assets[i].stat==id) return i;
        return static_cast<unsigned>(std::size(assets));
    }
    static unsigned Bit(unsigned i) { return i<std::size(assets) ? 1u<<i : 0u; }
    const Sprite* Get(unsigned i) const {
        return (published_.load() & Bit(i)) ? &sprites_[i] : nullptr;
    }
    void Request(unsigned mask) { wanted_.fetch_or(mask); }
    bool Pending() const { return (wanted_.load() & ~done_.load())!=0 || ImagesPending() || sceneBusy_ || ScenePending(); }
    bool Finished(unsigned mask) const { return (mask & ~done_.load())==0; }
    unsigned Ready(unsigned mask) const { return published_.load() & mask; }

    // Only Game advances a request. A menu varies between client releases;
    // try the other two known team sprites only if the primary is missing.
    static constexpr unsigned lanes=5;
    std::string_view Next(unsigned lane=0) {
        auto& [active_,currentImage_]=work_[lane];
        if (currentImage_) return currentImage_->first;
        if (!active_) {
            const auto mask=wanted_.load() & ~done_.load() & ~reserved_;
            // Card illustrations, then heads and skills. Do not let scene
            // furniture, stat glyphs or paper layers stall the visible team.
            auto best=mask ? 3u : 5u;
            if (outstanding_.load()>reading_) for (auto& job:imagesByPath_) {
                const auto& item=job.second;
                if (item.state!=DynamicImage::Requested) continue;
                const unsigned rank=item.primary ? 0 : item.portrait ? 1 :
                    job.first.starts_with("UI/Icon/") ? 2 : 4;
                if (rank>=best) continue;
                currentImage_=&job;
                best=rank;
                if (!best) break;
            }
            if (best>0 && !readingScene_ && ScenePending()) {
                if (const auto* choice=Selected()) {
                    readingScene_=choice;
                    sceneBusy_=true;
                    currentImage_=&sceneSlot_.emplace(std::piecewise_construct,
                        std::forward_as_tuple(choice->path),std::tuple<>());
                    return currentImage_->first;
                }
            }
            if (currentImage_) {
                currentImage_->second.state=DynamicImage::Loading;
                ++reading_;
                return currentImage_->first;
            }
            if (!mask) return {};
            active_=1u<<std::countr_zero(mask);
            reserved_|=active_;
        }
        const auto index=std::countr_zero(active_);
        return assets[index ? index : alternate_].path;
    }
    bool Publish(const CabbirdTextureRequestV1& image, float aspect,unsigned lane=0) {
        const auto& [active_,currentImage_]=work_[lane];
        auto& art=currentImage_ ? currentImage_->second.image : sprites_[std::countr_zero(active_)];
        // Portrait readbacks have an extra sRGB transfer (e.g. the PetBox
        // leaf #ffef9a arrives as #fff8cc). Undo it once before publication,
        // not on each draw. Alpha is coverage, not an RGB channel.
        const bool portrait=currentImage_ && currentImage_->second.portrait;
        const auto* pixels=image.encoded_bytes.data;
        const auto n=image.encoded_bytes.size/4;
        art.pixels.resize(n);
        bool visible{};
        std::size_t transparent{};
        for (std::size_t i=0;i<n;++i,pixels+=4) {
            const auto a=static_cast<std::uint32_t>(pixels[3]);
            visible |= a>32;
            transparent+=a<16;
            if (portrait)
                art.pixels[i]=(a<<24)|(portraitRgb_[pixels[0]]<<16)|(portraitRgb_[pixels[1]]<<8)|portraitRgb_[pixels[2]];
            else
                art.pixels[i]=(a<<24)|(pixels[0]<<16)|(pixels[1]<<8)|pixels[2];
        }
        if (visible) {
            art.aspect=aspect;
            art.cutout=transparent>n/10;
            art.width=static_cast<int>(image.width);
            art.height=static_cast<int>(image.height);
            art.subjectWidth=art.width;
            art.subjectHeight=art.height;
            // Compute visible bounds just once. Only head slots crop the art;
            // full illustrations keep the framing authored for the team screen.
            if (art.cutout && currentImage_ && (currentImage_->first.starts_with("UI/Icon/Hero") ||
                currentImage_->first.starts_with("UI/Texture/Hero") || currentImage_->first.starts_with("UI/Icon/Pet/"))) {
                int x0=art.width,x1=0,y0=art.height,y1=0;
                for (int y=0;y<art.height;++y) for (int x=0;x<art.width;++x) {
                    if ((art.pixels[y*art.width+x]>>24)<=32) continue;
                    x0=std::min(x0,x);x1=std::max(x1,x);
                    y0=std::min(y0,y);y1=std::max(y1,y);
                }
                art.subjectX=x0; art.subjectY=y0;
                art.subjectWidth=x1-x0+1; art.subjectHeight=y1-y0+1;
            }
            if (!currentImage_) published_.fetch_or(active_);
        }
        return visible;
    }
    void Complete(unsigned lane=0) {
        auto& [active_,currentImage_]=work_[lane];
        if (ReadingScene(lane)) {
            if (readingScene_==Selected()) {
                auto& image=currentImage_->second.image;
                if (!readingScene_->subject.empty() && currentImage_->first==readingScene_->path) {
                    scenicPlate_=std::move(image);
                    currentImage_=&sceneSlot_.emplace(std::piecewise_construct,
                        std::forward_as_tuple(readingScene_->subject),std::tuple<>());
                    return;
                }
                auto canvas=std::make_shared<Canvas>();
                canvas->source=readingScene_;
                if (readingScene_->subject.empty()) canvas->image=std::move(image);
                else if (image.width) {
                    if (scenicPlate_.width) {
                        canvas->image=std::move(scenicPlate_);
                        canvas->subject=std::move(image);
                    } else canvas->image=std::move(image);
                }
                // A missing subject must not be shown as an empty scene.
                canvas_.store(std::move(canvas));
            }
            scenicPlate_={};
            currentImage_=nullptr;
            sceneSlot_.reset();
            readingScene_=nullptr;
            sceneBusy_=false;
            return;
        }
        if (currentImage_) {
            auto& entry=currentImage_->second;
            if (!entry.image.width && entry.fallback) Queue(*entry.fallback);
            entry.state=entry.image.width ? DynamicImage::Ready : DynamicImage::Missing;
            if (entry.image.width) {
                ++imageVersion_;
                if (currentImage_->first.starts_with("UI/Texture/")) ++cardsReady_;
            }
            if (entry.primary) {
                if (entry.image.width) ++portraits_;
                --primary_;
            }
            --reading_;
            --outstanding_;
            currentImage_=nullptr;
            return;
        }
        if (active_==1 && !Ready(active_) && alternate_<2) { ++alternate_; return; }
        done_.fetch_or(active_);
        reserved_&=~active_;
        active_=0;
    }
private:
    inline static const auto portraitRgb_=[] {
        std::array<std::uint8_t,256> table{};
        for (std::size_t i=0;i<table.size();++i) {
            const double c=double(i)/255.;
            const double value=c<=.04045 ? c/12.92 : std::pow((c+.055)/1.055,2.4);
            table[i]=static_cast<std::uint8_t>(value*255.+.5);
        }
        return table;
    }();
    std::array<Sprite,std::size(assets)> sprites_;
    std::atomic_uint wanted_{}, published_{}, done_{};
    unsigned reserved_{}, reading_{}, alternate_{}, cardsReady_{};
    std::map<std::string,DynamicImage> imagesByPath_;
    struct Work { unsigned bit{}; decltype(imagesByPath_)::value_type* entry{}; };
    std::array<Work,lanes> work_{};
    std::atomic<const Backdrop*> desired_{};
    std::atomic<std::shared_ptr<const Canvas>> canvas_;
    Sprite scenicPlate_;
    std::atomic_bool sceneBusy_{};
    const Backdrop* readingScene_{};
    std::optional<decltype(imagesByPath_)::value_type> sceneSlot_;
    std::map<std::string,DynamicImage*> byId_,skills_,pictures_;
    mutable std::atomic_uint outstanding_{}, primary_{};
    std::atomic_uint imageVersion_{}, portraits_{};
    // Requests can originate on Render or Worker. Publish the counts
    // before the game thread can claim the work, including fallbacks.
    void Queue(DynamicImage& entry) const {
        if (entry.state!=DynamicImage::Idle) return;
        auto idle=DynamicImage::Idle;
        if (!entry.state.compare_exchange_strong(idle,DynamicImage::Queuing)) return;
        if (entry.primary) ++primary_;
        ++outstanding_;
        entry.state=DynamicImage::Requested;
    }
};

class ReportIcons {
    struct Image {
        std::vector<std::uint8_t> png;
        CabbirdGenerationHandleV1 texture{};
        std::uint64_t seen{};
        std::array<int,3> viewport{};
        bool custom{};
    };
    std::map<std::string, Image> images_;
    std::vector<std::uint32_t> sky_;
    void LoadSky(const std::filesystem::path& path);
    std::map<std::string, std::string> aliases_;
    std::string SkillFile(const std::string& id) const {
        auto name="skill-"+id+".png";
        if (images_.contains(name)) return name;
        const auto alias=aliases_.find(id);
        return alias==aliases_.end() ? name : alias->second;
    }
    // The catalog stays fixed after Load. Only requested textures need aging.
    std::vector<Image*> resident_;
    std::map<const ReportArt::Sprite*,Image> gameTextures_;
    std::uint64_t frame_{};
    unsigned requested_{};

    void LoadOverrides(const std::filesystem::path& directory, std::size_t remaining);

    static bool Named(std::string_view name) {
        if (name.starts_with("hero-element-") || name.starts_with("kibo-element-")) name.remove_prefix(5);
        const auto dash = name.find('-');
        if (dash == name.npos || !name.ends_with(".png") || name.size() <= dash + 5) return false;
        const auto kind = name.substr(0, dash);
        return (kind == "hero" || kind == "kibo" || kind == "skill" || kind == "essence" || kind == "element") &&
            name.substr(dash + 1, name.size() - dash - 5).find_first_not_of("0123456789") == name.npos;
    }

public:
    ReportArt art;
    // Lifecycle only. Keep PNG bytes, never perform filesystem or archive I/O in a render callback.
    static constexpr int skyWidth=2172, skyHeight=724;
    const auto& Sky() const { return sky_; }
    // Character, Kibo, skill and badge pixels still come from the game.
    void RegisterGameArt(const nlohmann::json& catalog) {
        art.LoadEffects(catalog);
        art.LoadEffects(catalog,true);
        art.LoadCards(catalog);
    }
    // Share the report canvas, not the offline portrait/icon fallbacks.
    void LoadReportArt(const std::filesystem::path& package, const nlohmann::json& catalog) {
        LoadSky(package / "assets" / "sky-isle.png");
        RegisterGameArt(catalog);
    }
    void Load(const std::filesystem::path& package, const nlohmann::json& catalog = {}) {
        LoadReportArt(package,catalog);
        struct Reader {
            mz_zip_archive zip{};
            ~Reader() { if (zip.m_pState) mz_zip_reader_end(&zip); }
        };
        const auto path = package / "assets" / "icons.zip";
        FILE* streamFile{};
        _wfopen_s(&streamFile, path.c_str(), L"rb");
        std::unique_ptr<FILE, decltype(&fclose)> file(streamFile, &fclose);
        Reader input;
        std::size_t remaining = 32 * 1024 * 1024;
        if (file && mz_zip_reader_init_cfile(&input.zip, file.get(), 0, 0)) {
            for (mz_uint i = 0; i < mz_zip_reader_get_num_files(&input.zip); ++i) {
                mz_zip_archive_file_stat info{};
                if (!mz_zip_reader_file_stat(&input.zip, i, &info) || !Named(info.m_filename) ||
                    !info.m_uncomp_size || info.m_uncomp_size > 1024 * 1024 || info.m_uncomp_size > remaining) continue;
                std::vector<std::uint8_t> bytes(static_cast<std::size_t>(info.m_uncomp_size));
                if (!mz_zip_reader_extract_to_mem(&input.zip, i, bytes.data(), bytes.size(), 0)) continue;
                remaining -= bytes.size();
                images_[info.m_filename].png = std::move(bytes);
            }
        }
        // Small full-body illustrations need a tighter viewport in a 76 px
        // roster slot. Overrides always keep their own original framing.
        if (auto views=catalog.find("hero_viewports");views!=catalog.end() && views->is_object())
            for (const auto& [id,view]:views->items()) {
                const auto it=images_.find("hero-"+id+".png");
                if (it!=images_.end() && view.is_array() && view.size()==3)
                    it->second.viewport=view.get<std::array<int,3>>();
            }
        LoadOverrides(package / "icons", remaining);
        // One PNG per image, not per hit/projectile ID. A user override for
        // the exact skill still wins over the shared image.
        if (auto it=catalog.find("skill_aliases"); it!=catalog.end() && it->is_object())
            for (const auto& [id,target]:it->items()) if (target.is_string())
                aliases_.emplace(id,"skill-"+target.get<std::string>()+".png");
        resident_.reserve(images_.size());
    }

    // Immutable after Load. The timeline worker only reads the encoded bytes.
    std::string CardId(bool pet,const std::string& id,unsigned form=0,KiboColors colors={}) const {
        const auto it=images_.find((pet ? "kibo-" : "hero-")+id+".png");
        if (it!=images_.end() && it->second.custom) return {};
        // A unique pet without a separate alternate card must not borrow
        // the common species' alternate. Keep the recorded variant's own art.
        if (pet && colors.Alternate(form)) {
            auto colorId=colors.alternate;
            // An older recording is unambiguous only for a single alternate.
            if (!colorId && !art.HasHead(id+"_s2")) colorId=1;
            const auto alternate=id+"_s"+std::to_string(colorId);
            if (art.HasHead(alternate)) return alternate;
        }
        return id;
    }
    bool HasPortrait(bool pet,const std::string& id) const {
        return art.HasHead(id) || !Portrait(pet,id).empty();
    }
    const ReportArt::Sprite* Head(const std::string& id) const {
        if (id.empty()) return nullptr;
        if (auto* image=art.Head(id)) return image;
        // A few old pets have only a pixel badge. Keep a full portrait when
        // installed and reserve the badge for small no-archive displays.
        return Portrait(true,id).empty() ? art.Picture("stamp/"+id) : nullptr;
    }
    bool HasSkill(const std::string& id) const {return art.HasSkill(id) || !Skill(id).empty();}
    std::span<const std::uint8_t> Portrait(bool companion, const std::string& id) const {
        // Only a portrait for this unit can identify it on a report.
        const auto it = images_.find((companion ? "kibo-" : "hero-") + id + ".png");
        if (it == images_.end()) return {};
        return it->second.png;
    }
    std::array<int,3> HeroViewport(const std::string& id) const {
        const auto it=images_.find("hero-"+id+".png");
        return it==images_.end() ? std::array<int,3>{} : it->second.viewport;
    }
    const ReportArt::Sprite* NativeEssence(const std::string& id) const {
        const auto it=images_.find("essence-"+id+".png");
        return it!=images_.end() && it->second.custom ? nullptr : art.Picture("essence/"+id);
    }
    const ReportArt::Sprite* NativeElement(bool pet,unsigned id) const {
        const auto it=images_.find((pet ? "kibo-element-" : "hero-element-")+std::to_string(id)+".png");
        return it!=images_.end() && it->second.custom ? nullptr :
            art.Picture((pet ? "petElement/" : "element/")+std::to_string(id));
    }
    std::span<const std::uint8_t> Essence(const std::string& id) const {
        const auto it=images_.find("essence-"+id+".png");
        return it==images_.end() ? std::span<const std::uint8_t>{} : it->second.png;
    }
    const ReportArt::Sprite* NativeSkill(const std::string& id) const {
        const auto it=images_.find(SkillFile(id));
        return it!=images_.end() && it->second.custom ? nullptr : art.Skill(id);
    }
    std::span<const std::uint8_t> Skill(const std::string& id) const {
        const auto it = images_.find(SkillFile(id));
        if (it == images_.end()) return {};
        return it->second.png;
    }
    std::span<const std::uint8_t> Element(bool companion, unsigned id) const {
        const auto it=images_.find((companion ? "kibo-element-" : "hero-element-")+std::to_string(id)+".png");
        if (it==images_.end()) return {};
        return it->second.png;
    }

    void Frame(const CabbirdTextureServiceV1* textures) {
        requested_ = 0;
        if (++frame_ % 60 == 0) Release(textures, false);
    }
    void Release(const CabbirdTextureServiceV1* textures, bool all = true) {
        if (!textures) return;
        std::erase_if(resident_, [&](Image* image) {
            if (!all && frame_ - image->seen <= 60) return false;
            textures->release(textures->user, std::exchange(image->texture, {}));
            return true;
        });
    }
    bool Draw(const CabbirdTextureServiceV1* textures, std::string_view kind, const std::string& id, float size,
              float overlayX=0,float overlayY=0,bool overlay=false,unsigned form=0,KiboColors colors={}) {
        if (!textures || id.empty() || (overlay && !textures->draw_overlay)) return false;
        const auto found = images_.find(kind=="skill" ? SkillFile(id) : std::string(kind) + "-" + id + ".png");
        const auto* native=kind=="skill" ? NativeSkill(id) : kind=="essence" ? NativeEssence(id) :
            Head(CardId(kind=="kibo",id,form,colors));
        if (!native && found==images_.end()) return false;
        auto& icon=native ? gameTextures_[native] : found->second;
        icon.seen = frame_;
        if (!icon.texture.id) {
            if (requested_ >= 2) return false;
            ++requested_;
            CabbirdTextureRequestV1 desc{sizeof(desc)};
            std::vector<std::uint32_t> rgba;
            if (native) {
                rgba=native->pixels;
                for (auto& pixel:rgba)
                    pixel=(pixel&0xff00ff00u)|((pixel>>16)&255u)|((pixel&255u)<<16);
                desc.format=CABBIRD_TEXTURE_FORMAT_V1_RGBA8;
                desc.width=native->width;
                desc.height=native->height;
                desc.encoded_bytes={reinterpret_cast<const std::uint8_t*>(rgba.data()),rgba.size()*4};
            } else {
                desc.format=CABBIRD_TEXTURE_FORMAT_V1_AUTO;
                desc.encoded_bytes={icon.png.data(),icon.png.size()};
            }
            if (!cabbird::sdk::Succeeded(textures->request(textures->user, &desc, &icon.texture)) ||
                !icon.texture.id) return false;
            resident_.push_back(&icon);
        }
        if (overlay) return textures->draw_overlay && cabbird::sdk::Succeeded(
            textures->draw_overlay(textures->user,icon.texture,overlayX,overlayY,size,size,0xffffffff));
        return cabbird::sdk::Succeeded(textures->draw(textures->user, icon.texture, size, size, 0xffffffff));
    }
};
} // namespace damage_stats
