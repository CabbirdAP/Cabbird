// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include "cabbird/plugin_support/native_runtime.hpp"

#include <chrono>
#include <cmath>
#include <optional>
#include <vector>

namespace damage_stats {

// A native UI track is not a USM. Play only the prefab's own graphic on
// an inactive, private hierarchy. No scene camera, UI page or audio events.
class EssencePlayback {
    using Runtime=cabbird::plugins::native::Runtime;
    using Root=cabbird::plugins::native::Root;
    using Object=cabbird::plugins::native::Object;
    using Clock=std::chrono::steady_clock;
    static constexpr auto sg="Spine.Unity.SkeletonGraphic",graphic="UnityEngine.UI.Graphic";
    static constexpr auto cb="UnityEngine.Rendering.CommandBuffer",texture="UnityEngine.Texture";
    static constexpr auto matrix="UnityEngine.Matrix4x4",material="UnityEngine.Material";
    static constexpr auto props="UnityEngine.MaterialPropertyBlock",object="UnityEngine.Object";
    static constexpr auto go="UnityEngine.GameObject",targetId="UnityEngine.Rendering.RenderTargetIdentifier";
    static constexpr auto boolean="System.Boolean",integer="System.Int32",real="System.Single",nothing="System.Void";
    struct Bounds {float x,y,z,hx,hy,hz;};
    struct Layer { Object* mesh; Object* mat; Object* tex; };
    std::optional<Root> commands_,block_,target_,projection_,identity_;
    std::optional<Root> plateOwner_,plateImage_,plate_;
    float uvScale_[2]{},uvOffset_[2]{};
    static constexpr auto image="Lens.Framework.UI.LImage",loadType="Azur.Gameplay.UI.ELImageLoadType";

    // The UI shader only writes RGB. Draw the item's own scenic layer
    // before its mesh, rather than interpreting its empty area as black.
    void OpenPlate(Runtime& r,std::string_view path) {
        auto* holder=r.New(go,false);
        r.Invoke(r.Method(go,".ctor",nothing,{"System.String"}),holder,{r.String("DamageStats Backplate")});
        plateOwner_.emplace(r,holder);
        auto* loader=r.Invoke(r.Method(go,"AddComponent","UnityEngine.Component",{"System.Type"}),
                              holder,{r.SystemType(image)});
        plateImage_.emplace(r,loader);
        auto mode=r.Enum(loadType,"ForceAsync");
        bool atlas=false;
        r.Invoke(r.Method(image,"LoadSprite",nothing,{"System.String",boolean,loadType,"System.Action"}),
                 loader,{r.String(path),&atlas,&mode,nullptr});
    }

    bool Plate(Runtime& r,Object* target) {
        if (!plate_) {
            constexpr auto sprite="UnityEngine.Sprite";
            auto* art=r.Invoke(r.Method("UnityEngine.UI.Image","get_sprite",sprite),plateImage_->Get());
            if (!art) return false;
            auto* tex=r.Invoke(r.Method(sprite,"get_texture","UnityEngine.Texture2D"),art);
            struct Area { float x,y,w,h; };
            auto rect=r.Value<Area>(r.Invoke(r.Method(sprite,"get_textureRect","UnityEngine.Rect"),art),"UnityEngine.Rect");
            const int w=r.Value<int>(r.Invoke(r.Method(texture,"get_width",integer),tex));
            const int h=r.Value<int>(r.Invoke(r.Method(texture,"get_height",integer),tex));
            if (!(rect.w>0 && rect.h>0 && rect.x>=0 && rect.y>=0 && rect.x+rect.w<=w && rect.y+rect.h<=h))
                throw std::runtime_error("invalid essence background rectangle");
            // Crop only scenery; the foreground always retains its entire pose.
            const float sw=std::min(rect.w,rect.h*aspect),sh=std::min(rect.h,rect.w/aspect);
            uvScale_[0]=sw/w; uvScale_[1]=sh/h;
            uvOffset_[0]=(rect.x+(rect.w-sw)/2)/w; uvOffset_[1]=(rect.y+(rect.h-sh)/2)/h;
            plate_.emplace(r,tex);
        }
        constexpr auto rt="UnityEngine.RenderTexture",v2="UnityEngine.Vector2";
        auto* blit=r.Method("UnityEngine.Graphics","Blit",nothing,{texture,rt,v2,v2},true);
        auto* restore=r.Method(rt,"set_active",nothing,{rt},true);
        auto* previous=r.Invoke(r.Method(rt,"get_active",rt,{},true));
        try { r.Invoke(blit,nullptr,{plate_->Get(),target,uvScale_,uvOffset_}); }
        catch (...) { r.Invoke(restore,nullptr,{previous}); throw; }
        r.Invoke(restore,nullptr,{previous});
        return true;
    }
    Clock::time_point start_{},updated_{};
    float duration_{};
    float span_{};

    static Object* Get(Runtime& r,Object* view,const char* name) {
        return r.Invoke(r.Method(sg,name,"@ref"),view);
    }
    static std::vector<Layer> Layers(Runtime& r,Object* view) {
        std::vector<Layer> layers;
        if (r.Read<bool>(view,"allowMultipleCanvasRenderers",boolean)) {
            auto meshes=r.Items(Get(r,view,"get_MeshesMultipleCanvasRenderers"),128);
            auto mats=r.Items(Get(r,view,"get_MaterialsMultipleCanvasRenderers"),128);
            auto maps=r.Items(Get(r,view,"get_TexturesMultipleCanvasRenderers"),128);
            for (std::size_t i=0;i<std::min({meshes.size(),mats.size(),maps.size()});++i)
                if (meshes[i] && mats[i] && maps[i]) layers.push_back({meshes[i],mats[i],maps[i]});
        } else {
            auto* mat=r.Invoke(r.Method(graphic,"get_material",material),view);
            auto* mesh=Get(r,view,"GetLastMesh");
            auto* map=Get(r,view,"get_mainTexture");
            if (mesh && mat && map) layers.push_back({mesh,mat,map});
        }
        if (layers.empty()) throw std::runtime_error("essence has no drawable mesh");
        return layers;
    }
    void Layout(Runtime& r,const std::vector<Layer>& layers) {
        // Freeze the initial view, not the bounding box of every pose.
        float l=1e8f,b=l,h=-l,t=-l;
        for (auto& layer:layers) {
            auto box=r.Value<Bounds>(r.Invoke(r.Method("UnityEngine.Mesh","get_bounds","UnityEngine.Bounds"),
                                               layer.mesh),"UnityEngine.Bounds");
            if (box.hx<=0 || box.hy<=0) continue;
            l=std::min(l,box.x-box.hx); h=std::max(h,box.x+box.hx);
            b=std::min(b,box.y-box.hy); t=std::max(t,box.y+box.hy);
        }
        if (!(h>l && t>b)) throw std::runtime_error("empty graphic bounds");
        float nearZ=-1000,farZ=1000;
        auto* proj=r.Invoke(r.Method(matrix,"Ortho",matrix,{real,real,real,real,real,real},true),nullptr,
                            {&l,&h,&b,&t,&nearZ,&farZ});
        bool intoTexture=true;
        projection_.emplace(r,r.Invoke(r.Method("UnityEngine.GL","GetGPUProjectionMatrix",matrix,
                                              {matrix,boolean},true),nullptr,{r.Payload(proj,sizeof(float)*16),&intoTexture}));
        identity_.emplace(r,r.Invoke(r.Method(matrix,"get_identity",matrix,{},true)));
        aspect=(h-l)/(t-b);
        span_=h-l;
    }
public:
    float aspect{};
    Object* Open(Runtime& r,Object* prefab,Object* owner,std::string_view path) {
        OpenPlate(r,path);
        if (!prefab || !r.Is(prefab,r.Class(go))) throw std::runtime_error("missing essence UI prefab");
        bool inactive=true,no=false;
        auto* source=r.Invoke(r.Method(go,"GetComponentInChildren","UnityEngine.Component",{"System.Type",boolean}),
                              prefab,{r.SystemType(sg),&inactive});
        if (!source) throw std::runtime_error("essence is not an animated graphic");
        r.Invoke(r.Method(go,"SetActive",nothing,{boolean}),owner,{&no});
        // Use a fresh component. A disabled prefab clone has serialized
        // CanvasRenderers but has never built the paired submesh list.
        // A clean playback instance also avoids the equip screen's scripts.
        auto* view=r.Invoke(r.Method(go,"AddComponent","UnityEngine.Component",{"System.Type"}),owner,{r.SystemType(sg)});
        if (!view) throw std::runtime_error("essence view unavailable");
        for (auto name:{"skeletonDataAsset","startingAnimation","initialSkinName",
                       "additiveMaterial","multiplyMaterial","screenMaterial"}) {
            auto* field=r.Field(r.Class(sg),name,"@ref");
            r.SetRef(view,field,r.Read<Object*>(source,field));
        }
        for (auto name:{"allowMultipleCanvasRenderers","initialFlipX","initialFlipY"})
            r.Set<bool>(view,name,boolean,r.Read<bool>(source,name,boolean));
        r.Set<bool>(view,"startingLoop",boolean,true);
        auto* mat=r.Invoke(r.Method(graphic,"get_material",material),source);
        r.Invoke(r.Method(graphic,"set_material",nothing,{material}),view,{mat});
        r.Invoke(r.Method(sg,"Initialize",nothing,{boolean}),view,{&no});
        if (!r.Value<bool>(r.Invoke(r.Method(sg,"get_IsValid",boolean),view)))
            throw std::runtime_error("essence skeleton unavailable");
        auto mode=r.Enum("Spine.Unity.UpdateMode","FullUpdate");
        r.Invoke(r.Method(sg,"set_UpdateMode",nothing,{"Spine.Unity.UpdateMode"}),view,{&mode});
        auto* state=Get(r,view,"get_AnimationState");
        int index=0;
        auto* track=r.Invoke(r.Method("Spine.AnimationState","GetCurrent","Spine.TrackEntry",{integer}),state,{&index});
        bool loop=true;
        if (!track) {
            auto* data=Get(r,view,"get_SkeletonData");
            auto list=r.Items(r.Invoke(r.Method("Spine.SkeletonData","get_Animations","@ref"),data),256);
            if (list.empty()) throw std::runtime_error("essence contains no tracks");
            track=r.Invoke(r.Method("Spine.AnimationState","SetAnimation","Spine.TrackEntry",
                                    {integer,"Spine.Animation",boolean}),state,{&index,list.front(),&loop});
        }
        r.Invoke(r.Method("Spine.TrackEntry","set_Loop",nothing,{boolean}),track,{&loop});
        duration_=r.Value<float>(r.Invoke(r.Method("Spine.TrackEntry","get_AnimationEnd",real),track));
        float zero=0.f;
        r.Invoke(r.Method(sg,"Update",nothing,{real}),view,{&zero});
        r.Invoke(r.Method(sg,"UpdateMesh",nothing),view);
        Layout(r,Layers(r,view));
        commands_.emplace(r,r.New(cb));
        block_.emplace(r,r.New(props));
        start_=updated_=Clock::now();
        return view;
    }
    bool Ended(Clock::time_point now) const {
        return duration_>0 && std::chrono::duration<float>(now-start_).count()>=duration_;
    }
    bool Draw(Runtime& r,Object* view,Object* target,Clock::time_point now,int width,int height) {
        float delta=std::chrono::duration<float>(now-updated_).count();
        updated_=now;
        r.Invoke(r.Method(sg,"Update",nothing,{real}),view,{&delta});
        r.Invoke(r.Method(sg,"UpdateMesh",nothing),view);
        auto layers=Layers(r,view);
        if (!target_) {
            if (!r.Value<bool>(r.Invoke(r.Method("UnityEngine.RenderTexture","Create",boolean),target)))
                throw std::runtime_error("essence texture unavailable");
            auto* id=r.New(targetId,false);
            r.Invoke(r.Method(targetId,".ctor",nothing,{texture}),id,{target});
            target_.emplace(r,id);
        }
        if (!Plate(r,target)) return false;
        auto* cmd=commands_->Get();
        r.Invoke(r.Method(cb,"Clear",nothing),cmd);
        r.Invoke(r.Method(cb,"SetRenderTarget",nothing,{targetId}),cmd,{r.Payload(target_->Get())});
        float bounds[]{0.f,0.f,float(width),float(height)};
        r.Invoke(r.Method(cb,"SetViewport",nothing,{"UnityEngine.Rect"}),cmd,{bounds});
        bool clear=true,color=false;
        float rgba[4]{0,0,0,0};
        r.Invoke(r.Method(cb,"ClearRenderTarget",nothing,{boolean,boolean,"UnityEngine.Color"}),cmd,{&clear,&color,rgba});
        auto* id=r.Payload(identity_->Get(),sizeof(float)*16);
        r.Invoke(r.Method(cb,"SetViewProjectionMatrices",nothing,{matrix,matrix}),cmd,
                 {id,id});
        auto* toClip=r.Payload(projection_->Get(),sizeof(float)*16);
        // The prefab's Canvas-only shader produces a completely blank
        // render target offscreen. Submit the same animated submeshes
        // and per-layer game textures with Unity's own UI material.
        auto* plain=r.Invoke(r.Method(graphic,"get_defaultGraphicMaterial",material,{},true));
        auto* block=block_->Get();
        const auto* bind=r.Method(props,"SetTexture",nothing,{"System.String",texture});
        const auto* draw=r.Method(cb,"DrawMesh",nothing,{"UnityEngine.Mesh",matrix,material,integer,integer,props});
        float white[]{1.f,1.f,1.f,1.f};
        r.Invoke(r.Method(props,"SetColor",nothing,{"System.String","UnityEngine.Color"}),
                 block,{r.String("_Color"),white});
        auto* main=r.String("_MainTex");
        int sub=0,pass=0;
        for (const auto& layer:layers) {
            r.Invoke(bind,block,{main,layer.tex});
            r.Invoke(draw,cmd,{layer.mesh,toClip,plain,&sub,&pass,block});
        }
        r.Invoke(r.Method("UnityEngine.Graphics","ExecuteCommandBuffer",nothing,{cb},true),nullptr,{cmd});
        return true;
    }
    std::string Describe(Runtime& r,Object* view) const {
        const auto layers=Layers(r,view);
        auto* shader=r.Invoke(r.Method(material,"get_shader","UnityEngine.Shader"),layers.front().mat);
        auto* name=r.Invoke(r.Method(object,"get_name","System.String"),shader);
        auto* colors=r.Invoke(r.Method("UnityEngine.Mesh","get_colors32","UnityEngine.Color32[]"),layers.front().mesh);
        std::uint32_t first=0;
        if (colors && r.Api().v1.il2cpp_array_length(colors))
            first=r.Value<std::uint32_t>(r.ArrayGet(colors,0),"UnityEngine.Color32");
        return r.View().ReadString(name,100).value_or("")+" color="+std::to_string(first)+
            " span="+std::to_string(span_)+" layers="+std::to_string(layers.size())+
            " verts="+std::to_string(r.Value<int>(r.Invoke(
                r.Method("UnityEngine.Mesh","get_vertexCount",integer),layers.front().mesh)))+
            " secs="+std::to_string(duration_);
    }
    void Release(Runtime& r) noexcept {
        if (commands_) try { r.Invoke(r.Method(cb,"Release",nothing),commands_->Get()); } catch (...) {}
        plate_.reset(); plateImage_.reset();
        if (plateOwner_) try {
            r.Invoke(r.Method(object,"Destroy",nothing,{object},true),nullptr,{plateOwner_->Get()});
        } catch (...) {}
        plateOwner_.reset();
        commands_.reset(); block_.reset(); target_.reset(); identity_.reset(); projection_.reset();
    }
};
} // namespace damage_stats
