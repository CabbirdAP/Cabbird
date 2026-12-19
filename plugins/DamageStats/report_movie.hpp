// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include "report_stream.hpp"
#include "report_essence.hpp"
#include "cabbird/plugin_support/world_hud_icons.hpp"

#include <deque>
#include <optional>

namespace damage_stats {

// Game-domain only. Create a bare movie material, not a window, camera,
// main-menu controller or Story director. CRIWARE owns the decoder.
// The only cross-domain result is a frame from our own render target.
class ReportMovie {
    using Clock=std::chrono::steady_clock;
    using Runtime=cabbird::plugins::native::Runtime;
    using Root=cabbird::plugins::native::Root;
    using Object=cabbird::plugins::native::Object;
    using Surface=cabbird::plugins::world_hud::HudIcons;
    static constexpr auto component="CriWare.CriManaMovieMaterial";
    static constexpr auto player="CriWare.CriMana.Player";
    static constexpr auto surface="UnityEngine.RenderTexture";
    static constexpr auto unityObject="UnityEngine.Object";
    static constexpr auto gameObject="UnityEngine.GameObject";
    static constexpr auto assets="Lens.Framework.AzurAssets";
    static constexpr auto assetFile="YooAsset.AssetHandle";
    static constexpr auto rawFile="YooAsset.RawFileHandle";
    static constexpr auto readback="UnityEngine.Rendering.AsyncGPUReadbackRequest";
    static constexpr auto str="System.String",boolean="System.Boolean",integer="System.Int32";
    static constexpr auto nothing="System.Void";

    std::optional<Root> owner_,movie_,target_,file_;
    std::deque<Root> pending_;
    SceneRequest active_{};
    Clock::time_point nextFrame_{},deadline_{},nextCatalog_{};
    int width_{},height_{},endStatus_{},errorStatus_{};
    std::uint64_t mask_{};
    unsigned scan_{};
    bool scanning_{},announced_{};
    std::uint32_t channelBits_{};
    Clock::time_point blackDeadline_{};
    Clock::duration interval_{};
    std::string detail_;
    bool spine_{};
    EssencePlayback essence_;

    static bool Unlocked(Runtime& r,unsigned slot) {
        int id=int(slot);
        return r.Value<bool>(r.Invoke(r.Method("Lens.Gameplay.UI.MainCity.MainMenuState",
            "IsEscBackgroundTableUnlocked",boolean,{integer},true),nullptr,{&id}));
    }

    static bool Alive(Runtime& r,Object* obj) {
        return obj && r.Value<bool>(r.Invoke(r.Method(unityObject,"op_Implicit",boolean,
            {unityObject},true),nullptr,{obj}));
    }

    void Catalog(Runtime& r,ReportStream& stream,Clock::time_point now) {
        if (!scanning_) {
            if (now<nextCatalog_) return;
            nextCatalog_=now+std::chrono::seconds(2);
            if (!r.Value<bool>(r.Invoke(r.Method("CriWare.CriManaPlugin","get_isInitialized",boolean,{},true)))) {
                stream.PublishCatalog(0);
                return;
            }
            scanning_=true;
            mask_=scan_=0;
        }
        // Spread the menu's account checks across frames. No file opens here.
        const auto limit=std::min(std::size(menuScenes),std::size_t(scan_)+3);
        while (scan_<limit) {
            const auto& scene=menuScenes[scan_++];
            if (!Unlocked(r,scene.slot)) continue;
            if (!(stream.Available()&scene.bit())) {
                const auto path=scene.Spine() ? std::string(scene.movie) : "Video/Standalone/"+std::string(scene.movie);
                const auto method=scene.Spine() ? "CheckLocationValid" : "CheckRawLocationValid";
                if (!r.Value<bool>(r.Invoke(r.Method(assets,method,boolean,{str},true),nullptr,{r.String(path)})))
                    continue;
            }
            mask_|=scene.bit();
        }
        if (scan_==std::size(menuScenes)) {
            scanning_=false;
            stream.PublishCatalog(mask_);
        }
    }

    // Prewarm the registered resource asynchronously. The game player
    // itself maps a table-relative USM name to the platform package;
    // handing it the resolved file would prefix Video/Standalone/ twice.
    void Resolve(Runtime& r,const MenuScene& scene) {
        spine_=scene.Spine();
        if (spine_) {
            auto* name=r.String(scene.movie);
            if (!r.Value<bool>(r.Invoke(r.Method(assets,"CheckLocationValid",boolean,{str},true),nullptr,{name})))
                throw std::runtime_error("essence graphic missing from UI catalog");
            int priority=r.Enum("YooAsset.LoadPriority","Mid");
            constexpr auto package="YooAsset.ResourcePackage";
            Object* handle=nullptr;
            for (auto getter:{"get_DefaultPackageName","get_StaticPackageName"}) {
                auto* id=r.Invoke(r.Method(assets,getter,str,{},true));
                auto* bundle=r.Invoke(r.Method("YooAsset.YooAssets","TryGetPackage",package,{str},true),nullptr,{id});
                if (!bundle || !r.Value<bool>(r.Invoke(r.Method(package,"CheckLocationValid",boolean,{str}),bundle,{name})))
                    continue;
                // Use the non-generic API. The generic wrapper is not a
                // callable closed GameObject overload in the JP player.
                handle=r.Invoke(r.Method(package,"LoadAssetAsync",assetFile, {str,"System.Type","YooAsset.LoadPriority"}),
                                bundle,{name,r.SystemType(gameObject),&priority});
                break;
            }
            if (!handle) throw std::runtime_error("essence request unavailable");
            file_.emplace(r,handle);
            return;
        }
        auto* name=r.String("Video/Standalone/"+std::string(scene.movie));
        if (!r.Value<bool>(r.Invoke(r.Method(assets,"CheckRawLocationValid",boolean,{str},true),
                                    nullptr,{name})))
            throw std::runtime_error("movie is not in the desktop media catalog");
        int priority=r.Enum("YooAsset.LoadPriority","Mid");
        auto* handle=r.Invoke(r.Method(assets,"LoadRawFileAsync",rawFile,{str,"YooAsset.LoadPriority"},true),
                              nullptr,{name,&priority});
        if (!handle) throw std::runtime_error("movie request unavailable");
        file_.emplace(r,handle);
    }

    void Open(Runtime& r,Object* path) {
        auto* owner=r.New(gameObject,false);
        r.Invoke(r.Method(gameObject,".ctor",nothing,{str}),owner,{r.String("DamageStats Background")});
        owner_.emplace(r,owner);
        auto* movie=r.Invoke(r.Method(gameObject,"AddComponent","UnityEngine.Component",{"System.Type"}),
                             owner,{r.SystemType(component)});
        if (!movie) throw std::runtime_error("movie material unavailable");
        movie_.emplace(r,movie);
        // Configure only this newly created component, before its first Start.
        // The material is generated by CRIWARE; no renderer is attached.
        auto* decoder=r.Invoke(r.Method(component,"get_player",player),movie);
        if (!decoder) throw std::runtime_error("movie material has no player");
        float muted=0.f;
        r.Invoke(r.Method(player,"SetVolume",nothing,{"System.Single"}),decoder,{&muted});
        bool loop=active_.single;
        r.Invoke(r.Method(component,"set_loop",nothing,{boolean}),movie,{&loop});
        r.Invoke(r.Method(component,"set_moviePath",nothing,{str}),movie,{path});
        r.Set<bool>(movie,"playOnStart",boolean,true);
        // Use the actual status return type rather than enumerating nested
        // classes or assuming numerical enum values across CRIWARE releases.
        const auto* status=r.Method(player,"get_status","CriWare.CriMana.Player.Status");
        const auto* type=r.Api().v1.il2cpp_method_get_return_type(status);
        auto* cls=r.Api().il2cpp_class_from_type(type);
        if (!cls || !r.Matches(type,"@enum32")) throw std::runtime_error("unsupported movie status");
        endStatus_=r.Static<int>(r.Field(cls,"PlayEnd","CriWare.CriMana.Player.Status",true));
        errorStatus_=r.Static<int>(r.Field(cls,"Error","CriWare.CriMana.Player.Status",true));
    }

    void OpenGraphic(Runtime& r,Object* prefab,ReportStream& stream) {
        auto* owner=r.New(gameObject,false);
        r.Invoke(r.Method(gameObject,".ctor",nothing,{str}),owner,{r.String("DamageStats Illustration")});
        owner_.emplace(r,owner);
        const auto item=FindScene(active_.slot)->essence;
        const auto gallery=ReportGallery();
        const auto entry=std::find_if(gallery.begin(),gallery.end(),[&](const auto& it) {
            return it.group==Gallery::Essence && it.id==item;
        });
        if (entry==gallery.end()) throw std::runtime_error("no matched essence illustration");
        movie_.emplace(r,essence_.Open(r,prefab,owner,entry->path));
        const auto requested=stream.heightLimit.load();
        const unsigned h=requested ? requested :
            std::max(1,r.Value<int>(r.Invoke(r.Method("UnityEngine.Screen","get_height",integer,{},true))));
        if (!(essence_.aspect>0.f && essence_.aspect<6.f)) throw std::runtime_error("invalid graphic aspect");
        CreateTarget(r,std::max(1u,unsigned(h*essence_.aspect+.5f)),h,0.,stream);
    }

    void MakeTarget(Runtime& r,Object* decoder,ReportStream& stream) {
        constexpr auto info="CriWare.CriMana.MovieInfo";
        auto* meta=r.Invoke(r.Method(player,"get_movieInfo",info),decoder);
        const auto w=r.Read<std::uint32_t>(meta,"dispWidth","System.UInt32");
        const auto h=r.Read<std::uint32_t>(meta,"dispHeight","System.UInt32");
        if (!w || !h || w>16384 || h>16384) throw std::runtime_error("invalid movie dimensions");
        const auto n=r.Read<std::uint32_t>(meta,"framerateN","System.UInt32");
        const auto d=r.Read<std::uint32_t>(meta,"framerateD","System.UInt32");
        CreateTarget(r,w,h,d ? double(n)/d : 0.,stream);
    }
    void CreateTarget(Runtime& r,unsigned w,unsigned h,double fps,ReportStream& stream) {
        const auto cap=active_.thumbnail ? 360u : stream.heightLimit.load();
        const auto scale=cap ? std::min(1.,double(cap)/h) : 1.;
        const auto limit=stream.fpsLimit.load();
        const double rate=limit && (!fps || limit<fps) ? limit : fps;
        // Native movies have their own presentation clock. Only pace a
        // lower user-defined limit; never interpolate frames.
        interval_=limit && (!fps || limit<fps) ? std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(1./rate)) : Clock::duration{};
        nextFrame_=Clock::now();
        width_=std::max(1,int(w*scale+.5));
        height_=std::max(1,int(h*scale+.5));
        char info[170]{};
        if (spine_)
            std::snprintf(info,sizeof(info),"graphic, output %dx%d, %s",width_,height_,limit ? "capped" : "game clock");
        else
            std::snprintf(info,sizeof(info),"USM source %ux%u %.3f fps, output %dx%d %.3f fps",
                          w,h,fps,width_,height_,rate);
        detail_=info;
        int depth=spine_ ? 24 : 0;
        auto format=r.Enum("UnityEngine.RenderTextureFormat","ARGB32");
        auto* target=r.New(surface,false);
        r.Invoke(r.Method(surface,".ctor",nothing,{integer,integer,integer,"UnityEngine.RenderTextureFormat"}),
                 target,{&width_,&height_,&depth,&format});
        target_.emplace(r,target);
        channelBits_=0;
        blackDeadline_=Clock::now()+std::chrono::seconds(4);
    }

    void Capture(Runtime& r,Object* material) {
        const auto* blit=r.Method("UnityEngine.Graphics","Blit",nothing,
                                  {"UnityEngine.Texture",surface,"UnityEngine.Material"},true);
        const auto* restore=r.Method(surface,"set_active",nothing,{surface},true);
        auto* source=r.Invoke(r.Method("UnityEngine.Material","get_mainTexture","UnityEngine.Texture"),material);
        auto* previous=r.Invoke(r.Method(surface,"get_active",surface,{},true));
        try { r.Invoke(blit,nullptr,{source,target_->Get(),material}); }
        catch (...) { r.Invoke(restore,nullptr,{previous}); throw; }
        r.Invoke(restore,nullptr,{previous});
        RequestFrame(r);
    }
    void RequestFrame(Runtime& r) {
        Object* request{};
        try { request=Surface::RequestPixels(r,target_->Get()); }
        catch (const std::runtime_error& ex) {
            // Like a missed asynchronous result, an unavailable request
            // should not drop the last good frame or extend the deadline.
            if (std::string_view(ex.what()).find("AsyncGPUReadback.Request raised System.NullReferenceException")
                    ==std::string_view::npos || !Alive(r,target_->Get())) throw;
            return;
        }
        if (!request) throw std::runtime_error("movie readback unavailable");
        pending_.emplace_back(r,request);
    }

    void Drain(Runtime& r,ReportStream& stream,Clock::time_point now) {
        const auto* ready=r.Method(readback,"get_done",boolean);
        if (!r.Value<bool>(r.Invoke(ready,pending_.front().Get()))) return;
        if (pending_.size()>1 && r.Value<bool>(r.Invoke(ready,pending_.back().Get()))) pending_.pop_front();
        auto* request=pending_.front().Get();
        // A missed one-frame readback is disposable. Don't block for it.
        if (!r.Value<bool>(r.Invoke(r.Method(readback,"get_hasError",boolean),request))) {
            Surface::VisitPixels(r,request,width_,height_,float(width_)/height_,
                [&](const CabbirdTextureRequestV1& image,float) {
                    // Ignore empty frames during decoder startup. A ready
                    // material is not proof of a visible picture.
                    if (blackDeadline_!=Clock::time_point{}) {
                        const auto* bytes=image.encoded_bytes.data;
                        for (std::size_t i=0;i<image.encoded_bytes.size;i+=4*509) {
                            std::uint32_t sample;
                            std::memcpy(&sample,bytes+i,4);
                            channelBits_|=sample;
                        }
                        if (!(channelBits_&0xf0f0f0u)) {
                            if (now<blackDeadline_) return true;
                            if (spine_) throw std::runtime_error("empty graphic a="+
                                std::to_string(channelBits_>>24)+" "+essence_.Describe(r,movie_->Get()));
                            auto* componentObj=movie_->Get();
                            auto* decoder=r.Invoke(r.Method(component,"get_player",player),componentObj);
                            auto* frame=r.Invoke(r.Method(player,"get_frameInfo","CriWare.CriMana.FrameInfo"),decoder);
                            auto* material=r.Invoke(r.Method(component,"get_material","UnityEngine.Material"),componentObj);
                            auto* shader=r.Invoke(r.Method("UnityEngine.Material","get_shader","UnityEngine.Shader"),material);
                            auto* name=r.Invoke(r.Method(unityObject,"get_name",str),shader);
                            throw std::runtime_error("empty material: "+r.View().ReadString(name,128).value_or("")+
                                " frame="+std::to_string(frame ? r.Read<int>(frame,"frameNo",integer) : -1)+
                                " alpha="+std::to_string(channelBits_>>24));
                        }
                        blackDeadline_={};
                    }
                    stream.Publish(active_,image.encoded_bytes.data,width_,height_);
                    deadline_=now+std::chrono::seconds(5);
                    return true;
                },[](const char* reason)->bool {throw std::runtime_error(reason);});
        }
        pending_.pop_front();
    }

    void Release(Runtime& r) noexcept {
        pending_.clear();
        if (spine_) {
            essence_.Release(r);
            // The invisible owner never receives OnEnable. Release the
            // meshes allocated by the graphic before its parent goes away.
            try {
                if (movie_ && Alive(r,movie_->Get()))
                    r.Invoke(r.Method("Spine.Unity.SkeletonGraphic","Clear",nothing),movie_->Get());
            } catch (...) {}
            movie_.reset();
        } else if (movie_) {
            try {
                if (Alive(r,movie_->Get())) r.Invoke(r.Method(component,"Stop",nothing),movie_->Get());
            } catch (...) {} // Still destroy the component owner and release the asset.
            movie_.reset();
        }
        for (auto* item:{&owner_,&target_}) if (*item) {
            try {
                if (Alive(r,(*item)->Get()))
                    r.Invoke(r.Method(unityObject,"Destroy",nothing,{unityObject},true),nullptr,{(*item)->Get()});
            } catch (...) {}
            item->reset();
        }
        if (file_) {
            try { r.Invoke(r.Method(spine_ ? assetFile : rawFile,"Dispose",nothing),file_->Get()); } catch (...) {}
            file_.reset();
        }
    }

public:
    std::string TakeDetail() { return std::exchange(detail_,{}); }
    bool Pending() const { return active_.slot || scanning_ || announced_; }
    void Stop(Runtime& r,ReportStream& stream) {
        Release(r);
        stream.PublishCatalog(0);
        stream.ReleaseStaging();
        active_={};
        scanning_=announced_=false;
        nextCatalog_={};
    }

    void Tick(Runtime& r,ReportStream& stream) {
        const auto now=Clock::now();
        if (!stream.Needed()) { Stop(r,stream); return; }
        try {
            announced_=true;
            try { Catalog(r,stream,now); }
            catch (...) { stream.PublishCatalog(0); throw; }
            const auto wanted=stream.Requested();
            if (wanted!=active_) {
                Release(r);
                active_=wanted;
                const auto* scene=FindScene(active_.slot);
                if (!scene) return;
                if (!(stream.Available()&scene->bit()) || !Unlocked(r,active_.slot))
                    throw std::runtime_error("background not available for this player");
                deadline_=now+std::chrono::seconds(10);
                nextFrame_=now;
                Resolve(r,*scene);
                return;
            }
            // A finished or failed selection waits for Render to advance the epoch.
            if (!movie_ && !file_) return;
            if (!(stream.Available()&FindScene(active_.slot)->bit())) {
                Release(r);
                return;
            }
            if (now>=deadline_) throw std::runtime_error("movie frame timed out");
            if (!movie_) {
                const auto kind=spine_ ? assetFile : rawFile;
                if (!r.Value<bool>(r.Invoke(r.Method(kind,"get_IsDone",boolean),file_->Get()))) return;
                const auto state=r.Value<int>(r.Invoke(
                    r.Method(kind,"get_Status","YooAsset.EOperationStatus"),file_->Get()));
                if (state!=r.Enum("YooAsset.EOperationStatus","Succeed"))
                    throw std::runtime_error("movie asset unavailable");
                if (spine_) OpenGraphic(r,r.Invoke(r.Method(assetFile,"get_AssetObject",unityObject),file_->Get()),stream);
                else Open(r,r.String(FindScene(active_.slot)->movie));
                return;
            }
            auto* movie=movie_->Get();
            if (!Alive(r,movie)) throw std::runtime_error("movie scene closed");
            if (!pending_.empty()) Drain(r,stream,now);
            if (pending_.size()>=2 || now<nextFrame_) return;
            // Preserve fractional frame timing. An overrun skips stale
            // presentations rather than shifting every later deadline.
            if (interval_.count()) {
                nextFrame_+=interval_;
                if (nextFrame_<=now) nextFrame_=now+interval_;
            }
            if (spine_) {
                if (!active_.single && essence_.Ended(now)) {
                    Release(r);
                    stream.Finish(active_,false);
                    return;
                }
                if (essence_.Draw(r,movie,target_->Get(),now,width_,height_)) RequestFrame(r);
                return;
            }
            auto* decoder=r.Invoke(r.Method(component,"get_player",player),movie);
            const int state=r.Value<int>(r.Invoke(r.Method(player,"get_status","CriWare.CriMana.Player.Status"),decoder));
            if (state==errorStatus_) throw std::runtime_error("movie decoder error");
            if (state==endStatus_) {
                Release(r);
                stream.Finish(active_,false);
                return;
            }
            if (!r.Value<bool>(r.Invoke(r.Method(component,"get_isMaterialAvailable",boolean),movie))) return;
            auto* material=r.Invoke(r.Method(component,"get_material","UnityEngine.Material"),movie);
            if (!material) return;
            if (!target_) MakeTarget(r,decoder,stream);
            if (interval_==Clock::duration{} && blackDeadline_==Clock::time_point{} &&
                !r.Value<bool>(r.Invoke(r.Method(player,"HasRenderedNewFrame",boolean),decoder))) return;
            Capture(r,material);
        } catch (...) {
            Release(r);
            if (active_.slot) stream.Finish(active_,true);
            if (scanning_) scanning_=false;
            throw;
        }
    }
};
} // namespace damage_stats
