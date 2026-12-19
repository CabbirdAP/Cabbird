#pragma once
#include "runtime_helpers.hpp"
#include "outfit_profiles.hpp"
#include <cmath>
#include <algorithm>
#include <array>
#include <cstdint>
namespace special_dorm {
// Private renderer material + texture copies. Never edits a shared source asset.
class SkinToneSupport {
    using Ref=ManagedRef;
    struct AuxiliaryPixel {std::uint32_t index{},mask{};};
    struct Auxiliary {std::vector<std::uint8_t> scratch;std::vector<AuxiliaryPixel> active;Ref original,texture;int propertyId{},width{},height{};std::vector<std::uint8_t> pixels;std::array<float,4> skin{};bool detached{};};
    struct Entry{
        Ref renderer,original,material,texture,block,originalTexture;std::vector<Auxiliary> auxiliary;
        std::string property;int propertyId{},fadeAlphaId{},fadeClipId{},width{},height{};
        std::vector<std::uint8_t> pixels,scratch;std::vector<std::uint32_t> active;bool prepared{},painted{};std::array<std::vector<std::uint8_t>,4> masks;
        std::array<float,3> tone{},stockingTone{};bool layered{},paintedBra{},braAuxiliaryOnly{},footStockings{};std::uint8_t skinClass{255};std::array<float,4> opacity{{-1,-1,-1,-1}};
    };
    std::map<int,Entry> entries_;
    static void Destroy(Runtime& r,Object* o){if(Alive(r,o))r.Invoke(r.Method("UnityEngine.Object","Destroy","System.Void",{"UnityEngine.Object"},true),nullptr,{o});}
    static void Release(Runtime& r,Entry& e){
        CleanupBatch cleanup;bool materialDetached=false,textureDetached=false;
        cleanup.Step([&]{auto* renderer=e.renderer.Get(r);
            if(Alive(r,renderer)&&Invoke(r,renderer,"get_sharedMaterial","UnityEngine.Material")==e.material.Get(r))
                Invoke(r,renderer,"set_sharedMaterial","System.Void",{"UnityEngine.Material"},{e.original.Get(r)});
            materialDetached=true;
        });
        cleanup.Step([&]{auto* renderer=e.renderer.Get(r);if(Alive(r,renderer)&&e.block&&e.originalTexture){
            auto* block=e.block.Get(r);Invoke(r,renderer,"GetPropertyBlock","System.Void",{"UnityEngine.MaterialPropertyBlock"},{block});
            Invoke(r,block,"SetTexture","System.Void",{"System.Int32","UnityEngine.Texture"},{&e.propertyId,e.originalTexture.Get(r)});
            Invoke(r,renderer,"SetPropertyBlock","System.Void",{"UnityEngine.MaterialPropertyBlock"},{block});
        }textureDetached=true;});
        for(auto& aux:e.auxiliary){
            cleanup.Step([&]{auto* renderer=e.renderer.Get(r);if(Alive(r,renderer)){auto* block=e.block.Get(r);Invoke(r,renderer,"GetPropertyBlock","System.Void",{"UnityEngine.MaterialPropertyBlock"},{block});Invoke(r,block,"SetTexture","System.Void",{"System.Int32","UnityEngine.Texture"},{&aux.propertyId,aux.original.Get(r)});Invoke(r,renderer,"SetPropertyBlock","System.Void",{"UnityEngine.MaterialPropertyBlock"},{block});}aux.detached=true;});
            cleanup.Step([&]{if(aux.detached)Destroy(r,aux.texture.Get(r));});
        }
        cleanup.Step([&]{if(materialDetached)Destroy(r,e.material.Get(r));});cleanup.Step([&]{if(textureDetached)Destroy(r,e.texture.Get(r));});cleanup.Finish();
    }
    Object* Texture(Runtime& r,Object* source,Entry& e,bool dataLinear=false){
        auto width=r.Value<int>(Invoke(r,source,"get_width","System.Int32")),height=r.Value<int>(Invoke(r,source,"get_height","System.Int32"));
        Require(width>0&&height>0&&width<=8192&&height<=8192,"Unsupported source texture size");
        auto format=r.Enum("UnityEngine.TextureFormat","RGBA32");bool mip=false,linear=dataLinear;
        auto* copy=r.New("UnityEngine.Texture2D",false);e.texture=Ref(r,copy);
        r.Invoke(r.Method("UnityEngine.Texture2D",".ctor","System.Void",{"System.Int32","System.Int32","UnityEngine.TextureFormat","System.Boolean","System.Boolean"}),copy,{&width,&height,&format,&mip,&linear});
        Object* temporary{};auto* previous=r.Invoke(r.Method("UnityEngine.RenderTexture","get_active","UnityEngine.RenderTexture",{},true));
        try {
            int depth=0;auto rtFormat=r.Enum("UnityEngine.RenderTextureFormat","ARGB32");
            if(dataLinear){auto readWrite=r.Enum("UnityEngine.RenderTextureReadWrite","Linear");temporary=r.Invoke(r.Method("UnityEngine.RenderTexture","GetTemporary","UnityEngine.RenderTexture",{"System.Int32","System.Int32","System.Int32","UnityEngine.RenderTextureFormat","UnityEngine.RenderTextureReadWrite"},true),nullptr,{&width,&height,&depth,&rtFormat,&readWrite});}else temporary=r.Invoke(r.Method("UnityEngine.RenderTexture","GetTemporary","UnityEngine.RenderTexture",{"System.Int32","System.Int32","System.Int32","UnityEngine.RenderTextureFormat"},true),nullptr,{&width,&height,&depth,&rtFormat});
            r.Invoke(r.Method("UnityEngine.Graphics","Blit","System.Void",{"UnityEngine.Texture","UnityEngine.RenderTexture"},true),nullptr,{source,temporary});
            auto* set=r.Method("UnityEngine.RenderTexture","set_active","System.Void",{"UnityEngine.RenderTexture"},true);
            r.Invoke(set,nullptr,{temporary});
            struct Rect{float x,y,width,height;} rect{0,0,float(width),float(height)};int zero=0;
            Invoke(r,copy,"ReadPixels","System.Void",{"UnityEngine.Rect","System.Int32","System.Int32","System.Boolean"},{&rect,&zero,&zero,&mip});
            r.Invoke(set,nullptr,{previous});
            r.Invoke(r.Method("UnityEngine.RenderTexture","ReleaseTemporary","System.Void",{"UnityEngine.RenderTexture"},true),nullptr,{temporary});temporary=nullptr;
            auto* raw=Invoke(r,copy,"GetRawTextureData","System.Byte[]");int length=width*height*4;
            Require(r.Api().v1.il2cpp_array_length(raw)==static_cast<std::size_t>(length),"Unexpected RGBA texture byte count");
            std::vector<std::uint8_t> pixels(length);auto address=reinterpret_cast<std::intptr_t>(pixels.data());
            r.Invoke(r.Method("System.Runtime.InteropServices.Marshal","Copy","System.Void",{"System.Byte[]","System.Int32","System.IntPtr","System.Int32"},true),nullptr,{raw,&zero,&address,&length});
            e.width=width;e.height=height;
            for(auto& mask:e.masks)mask.resize(static_cast<std::size_t>(width)*height);
            for(const auto& triangle:profile.triangles){
                const int group=static_cast<int>(triangle[9]);Require(group>=0&&group<4,"Tone mask group must be between 0 and 3");auto& mask=e.masks[static_cast<std::size_t>(group)];
                float x[3],y[3];for(int i=0;i<3;++i){x[i]=triangle.at(i*2)*width;y[i]=triangle.at(i*2+1)*height;}
                const float determinant=(y[1]-y[2])*(x[0]-x[2])+(x[2]-x[1])*(y[0]-y[2]);if(std::abs(determinant)<1e-5f)continue;
                int x0=std::clamp(int(std::floor(std::min({x[0],x[1],x[2]})))-1,0,width-1),x1=std::clamp(int(std::ceil(std::max({x[0],x[1],x[2]})))+1,0,width-1);
                int y0=std::clamp(int(std::floor(std::min({y[0],y[1],y[2]})))-1,0,height-1),y1=std::clamp(int(std::ceil(std::max({y[0],y[1],y[2]})))+1,0,height-1);
                for(int yy=y0;yy<=y1;++yy)for(int xx=x0;xx<=x1;++xx){
                    float a=((y[1]-y[2])*(xx+.5f-x[2])+(x[2]-x[1])*(yy+.5f-y[2]))/determinant;
                    float b=((y[2]-y[0])*(xx+.5f-x[2])+(x[0]-x[2])*(yy+.5f-y[2]))/determinant;
                    if(a>=-.005f&&b>=-.005f&&a+b<=1.005f){
                        float alpha=a*triangle.at(6)+b*triangle.at(7)+(1-a-b)*triangle.at(8);
                        auto& old=mask[static_cast<std::size_t>(yy)*width+xx];old=std::max(old,static_cast<std::uint8_t>(std::round(std::clamp(alpha,0.f,1.f)*255)));
                    }
                }
            }
            auto tone=profile.tone;
            std::array<std::vector<float>,3> samples;std::vector<std::uint8_t> classifications;
            for(const auto& uv:profile.samples){
                int x=std::clamp(int(uv.at(0)*width),0,width-1),y=std::clamp(int(uv.at(1)*height),0,height-1);
                auto* p=pixels.data()+(static_cast<std::size_t>(y)*width+x)*4;
                if(*std::min_element(p,p+3)>90){for(int c=0;c<3;++c)samples[c].push_back(p[c]/255.f);classifications.push_back(p[3]);}
            }
            for(int c=0;c<3;++c)if(!samples[c].empty()){
                auto& values=samples[c];auto mid=values.begin()+values.size()/2;std::nth_element(values.begin(),mid,values.end());tone[c]=*mid;
            }
            if(!classifications.empty()){auto middle=classifications.begin()+classifications.size()/2;std::nth_element(classifications.begin(),middle,classifications.end());e.skinClass=*middle;}
            e.tone=tone;e.layered=profile.layered;e.braAuxiliaryOnly=profile.braAuxiliaryOnly;e.footStockings=profile.footStockings;e.paintedBra=std::any_of(e.masks[3].begin(),e.masks[3].end(),[](auto value){return value!=0;});e.stockingTone=profile.stockingTone;
            if(e.layered&&profile.underwearRect){const auto& bounds=*profile.underwearRect;for(int y=0;y<height;++y)for(int x=0;x<width;++x){const auto i=static_cast<std::size_t>(y)*width+x;float u=(x+.5f)/width,v=(y+.5f)/height;auto a=pixels[i*4+3];e.masks[1][i]=(u>=bounds[0]&&u<=bounds[2]&&v>=bounds[1]&&v<=bounds[3]&&a>=100&&a<=130)?255:0;}}
            if(e.layered&&!profile.underwearOutline.empty())for(int y=0;y<height;++y)for(int x=0;x<width;++x){
                auto i=static_cast<std::size_t>(y)*width+x;float u=(x+.5f)/width,v=(y+.5f)/height;bool inside=false;const auto& polygon=profile.underwearOutline;
                for(std::size_t a=0,b=polygon.size()-1;a<polygon.size();b=a++){const auto& pa=polygon[a];const auto& pb=polygon[b];if((pa[1]>v)!=(pb[1]>v)&&u<(pb[0]-pa[0])*(v-pa[1])/(pb[1]-pa[1])+pa[0])inside=!inside;}
                auto surface=pixels[i*4+3];e.masks[1][i]=inside&&surface>=100&&surface<=130?255:0;
            }
            if(e.layered&&profile.detailEllipse){const auto& detail=*profile.detailEllipse;for(int y=0;y<height;++y)for(int x=0;x<width;++x){float dx=((x+.5f)/width-detail[0])/detail[2],dy=((y+.5f)/height-detail[1])/detail[3];float radius=std::sqrt(dx*dx+dy*dy);if(radius>=1)continue;auto i=static_cast<std::size_t>(y)*width+x;float preserve=1-std::clamp((radius-.6f)/.4f,0.f,1.f);e.masks[2][i]=static_cast<std::uint8_t>(std::round(e.masks[2][i]*(1-preserve)));}}
            e.pixels=std::move(pixels);
            return copy;
        }catch(...){
            auto failure=std::current_exception();CleanupBatch cleanup;
            cleanup.Step([&]{r.Invoke(r.Method("UnityEngine.RenderTexture","set_active","System.Void",{"UnityEngine.RenderTexture"},true),nullptr,{previous});});
            cleanup.Step([&]{if(temporary)r.Invoke(r.Method("UnityEngine.RenderTexture","ReleaseTemporary","System.Void",{"UnityEngine.RenderTexture"},true),nullptr,{temporary});});
            cleanup.Step([&]{Destroy(r,copy);});std::rethrow_exception(failure);
        }
    }
    static void PreparePaint(Entry& e){
        if(e.prepared)return;e.scratch=e.pixels;
        for(std::size_t i=0;i<e.masks[0].size();++i){
            bool active=e.layered?(e.masks[1][i]||e.masks[2][i]||(!e.braAuxiliaryOnly&&e.masks[3][i])):(e.masks[0][i]||e.masks[1][i]||e.masks[2][i]||e.masks[3][i]);
            if(active)e.active.push_back(static_cast<std::uint32_t>(i));
        }
        for(auto& aux:e.auxiliary){aux.scratch=aux.pixels;
            for(int y=0;y<aux.height;++y)for(int x=0;x<aux.width;++x){auto mi=static_cast<std::size_t>(y*e.height/aux.height)*e.width+x*e.width/aux.width;
                if(e.masks[2][mi]||e.masks[3][mi])aux.active.push_back({static_cast<std::uint32_t>(static_cast<std::size_t>(y)*aux.width+x),static_cast<std::uint32_t>(mi)});
            }
        }e.prepared=true;
    }
    static void ShadeAlbedo(Entry& e,const std::array<float,4>& opacity){
        const float stocking=opacity[2]/100.f,underwear=opacity[1]/100.f,bra=opacity[3]/100.f,foot=opacity[0]/100.f;
        for(auto index:e.active){const auto i=static_cast<std::size_t>(index);auto* pixel=e.scratch.data()+i*4;const auto* source=e.pixels.data()+i*4;std::copy_n(source,4,pixel);
            if(e.layered){
                const float s=e.masks[2][i]/255.f,u=e.masks[1][i]/255.f,b=e.braAuxiliaryOnly?0.f:e.masks[3][i]/255.f;
                const float sa=std::max(stocking,e.footStockings?e.masks[0][i]/255.f*foot:0.f),ua=underwear,ba=bra;
                if(sa>=1&&ua>=1&&ba>=1)continue;
                for(int c=0;c<3;++c){float original=source[c]/255.f;float hosiery=original*(1-u)+e.stockingTone[c]*u;
                    float value=original*(1-s)+((1-sa)*e.tone[c]+sa*hosiery)*s;
                    value=value*(1-u*ua)+original*u*ua;value=value*(1-b)+((1-ba)*e.tone[c]+ba*original)*b;
                    pixel[c]=static_cast<std::uint8_t>(std::clamp(value*255.f,0.f,255.f));
                }
                if(std::max({s*sa,u*ua,b*ba})<.0001f)pixel[3]=e.skinClass;
            }else{
                float alpha=std::max({e.masks[0][i]*(1-opacity[0]/100.f),e.masks[1][i]*(1-opacity[1]/100.f),e.masks[2][i]*(1-opacity[2]/100.f),e.masks[3][i]*(1-opacity[3]/100.f)})/255.f;
                if(alpha<=0)continue;if(alpha>.5f)pixel[3]=e.skinClass;
                for(int c=0;c<3;++c)pixel[c]=static_cast<std::uint8_t>(std::clamp(source[c]*(1-alpha)+e.tone[c]*255*alpha,0.f,255.f));
            }
        }
    }
    static void ShadeAuxiliary(Entry& e,Auxiliary& aux,const std::array<float,4>& opacity){
        const float stocking=opacity[2]/100.f,underwear=opacity[1]/100.f,bra=opacity[3]/100.f,foot=opacity[0]/100.f;
        for(const auto& value:aux.active){auto i=static_cast<std::size_t>(value.index),mi=static_cast<std::size_t>(value.mask);auto* pixel=aux.scratch.data()+i*4;const auto* source=aux.pixels.data()+i*4;
            float alpha=std::max(e.masks[2][mi]/255.f*(1-std::max(stocking,e.footStockings?e.masks[0][mi]/255.f*foot:0.f))*(1-e.masks[1][mi]/255.f*underwear),e.masks[3][mi]/255.f*(1-bra));
            for(int c=0;c<4;++c)pixel[c]=alpha<=0?source[c]:static_cast<std::uint8_t>(std::clamp(source[c]*(1-alpha)+aux.skin[c]*alpha,0.f,255.f));
        }
    }
    static std::array<bool,2> PaintChanges(const Entry& e,const std::array<float,4>& opacity){
        if(!e.painted)return {true,true};if(e.opacity==opacity)return {false,false};if(!e.layered)return {true,false};
        bool lower=e.opacity[1]!=opacity[1]||e.opacity[2]!=opacity[2]||(e.footStockings&&e.opacity[0]!=opacity[0]);
        bool bra=e.paintedBra&&e.opacity[3]!=opacity[3];return {lower||(bra&&!e.braAuxiliaryOnly),lower||bra};
    }
    static void Paint(Runtime& r,Entry& e,const std::array<float,4>& opacity){
        auto changed=PaintChanges(e,opacity);if(!changed[0]&&!changed[1]){e.opacity=opacity;return;}PreparePaint(e);bool no=false;
        auto upload=[&](Object* texture,const std::vector<std::uint8_t>& pixels){auto address=reinterpret_cast<std::intptr_t>(pixels.data());int length=static_cast<int>(pixels.size());Invoke(r,texture,"LoadRawTextureData","System.Void",{"System.IntPtr","System.Int32"},{&address,&length});Invoke(r,texture,"Apply","System.Void",{"System.Boolean","System.Boolean"},{&no,&no});};
        if(changed[0]){ShadeAlbedo(e,opacity);upload(e.texture.Get(r),e.scratch);}
        if(changed[1])for(auto& aux:e.auxiliary){ShadeAuxiliary(e,aux,opacity);upload(aux.texture.Get(r),aux.scratch);}
        e.opacity=opacity;e.painted=true;
    }

public:
    SkinProfile profile;std::string error;
    std::size_t Count()const{return entries_.size();}
    void Refresh(Runtime& r){
        for(auto& [id,e]:entries_)try{
            auto* renderer=e.renderer.Get(r);if(!Alive(r,renderer))continue;auto* block=e.block.Get(r);
            Invoke(r,renderer,"GetPropertyBlock","System.Void",{"UnityEngine.MaterialPropertyBlock"},{block});
            Invoke(r,block,"SetTexture","System.Void",{"System.Int32","UnityEngine.Texture"},{&e.propertyId,e.texture.Get(r)});
            for(auto& aux:e.auxiliary)Invoke(r,block,"SetTexture","System.Void",{"System.Int32","UnityEngine.Texture"},{&aux.propertyId,aux.texture.Get(r)});
            for(int property:{e.fadeAlphaId,e.fadeClipId}){float opaque=1;Invoke(r,block,"SetFloat","System.Void",{"System.Int32","System.Single"},{&property,&opaque});}
            Invoke(r,renderer,"SetPropertyBlock","System.Void",{"UnityEngine.MaterialPropertyBlock"},{block});
        }catch(const std::exception& ex){error=ex.what();}
    }
    void Clear(Runtime& r){CleanupBatch cleanup;for(auto it=entries_.begin();it!=entries_.end();){bool done=false;cleanup.Step([&]{Release(r,it->second);done=true;});if(done)it=entries_.erase(it);else ++it;}cleanup.Finish();error.clear();}
    void Update(Runtime& r,const std::map<int,std::pair<Object*,int>>& displays,bool enabled,const std::array<float,5>& levels){
        if(profile.triangles.empty()){if(!entries_.empty())Clear(r);return;}
        std::array<float,4> opacity{100,100,100,100};if(enabled||profile.layered){if(profile.opacityDriven)for(std::size_t i=0;i<4;++i)opacity[i]=std::clamp(levels[i+1],0.f,100.f);else opacity.fill(0);}
        if(displays.empty()){Clear(r);return;}
        error.clear();std::map<int,Object*> wanted;bool inactive=true;
        for(const auto& [slot,target]:displays)if(target.second==profile.unit&&Alive(r,target.first)){
            auto* go=Invoke(r,target.first,"get_gameObject","UnityEngine.GameObject");
            auto* list=Invoke(r,go,"GetComponentsInChildren","UnityEngine.Component[]",{"System.Type","System.Boolean"},{r.SystemType("UnityEngine.SkinnedMeshRenderer"),&inactive});
            for(auto* renderer:r.Items(list,128))if(r.View().ReadString(Invoke(r,renderer,"get_name","System.String")).value_or("")==profile.renderer)
                wanted[r.Value<int>(Invoke(r,renderer,"GetInstanceID","System.Int32"))]=renderer;
        }
        for(auto it=entries_.begin();it!=entries_.end();){
            auto found=wanted.find(it->first);
            if(found!=wanted.end()&&found->second==it->second.renderer.Get(r)&&Invoke(r,found->second,"get_sharedMaterial","UnityEngine.Material")==it->second.material.Get(r)){try{Paint(r,it->second,opacity);}catch(const std::exception& ex){error=ex.what();}++it;continue;}
            Release(r,it->second);it=entries_.erase(it);
        }
        for(auto [id,renderer]:wanted)if(!entries_.contains(id)){
            auto& e=entries_.try_emplace(id).first->second;e.renderer=Ref(r,renderer);
            try{
                auto* original=Invoke(r,renderer,"get_sharedMaterial","UnityEngine.Material");Require(Alive(r,original),"Native body material is not loaded");
                const auto name=r.View().ReadString(Invoke(r,original,"get_name","System.String")).value_or("");

                e.original=Ref(r,original);auto* material=r.New("UnityEngine.Material",false);
                e.material=Ref(r,material);r.Invoke(r.Method("UnityEngine.Material",".ctor","System.Void",{"UnityEngine.Material"}),material,{original});
                auto* block=r.New("UnityEngine.MaterialPropertyBlock");e.block=Ref(r,block);
                Invoke(r,renderer,"GetPropertyBlock","System.Void",{"UnityEngine.MaterialPropertyBlock"},{block});
                Object* source{};
                for(const auto* candidate:{"_DiffuseMap","_BaseMap","_MainTex"}){
                    auto* key=r.String(candidate);
                    if(!r.Value<bool>(Invoke(r,original,"HasProperty","System.Boolean",{"System.String"},{key})))continue;
                    source=Invoke(r,block,"GetTexture","UnityEngine.Texture",{"System.String"},{key});
                    if(!Alive(r,source))source=Invoke(r,original,"GetTexture","UnityEngine.Texture",{"System.String"},{key});
                    if(Alive(r,source)&&r.Value<int>(Invoke(r,source,"get_width","System.Int32"))>32){e.property=candidate;break;}
                    source=nullptr;
                }
                Require(source!=nullptr,"Body material has no supported albedo texture: "+name);
                auto propertyId=[&](const char* name){return r.Value<int>(r.Invoke(r.Method("UnityEngine.Shader","PropertyToID","System.Int32",{"System.String"},true),nullptr,{r.String(name)}));};
                e.propertyId=propertyId(e.property.c_str());e.fadeAlphaId=propertyId("_FadeAlpha");e.fadeClipId=propertyId("_FadeClip");
                auto* property=r.String(e.property);e.originalTexture=Ref(r,source);
                auto* texture=Texture(r,source,e);e.texture=Ref(r,texture);
                if(profile.layered)for(const char* candidate:{"_ILMMap","_NormalMap"}){
                    auto* key=r.String(candidate);if(!r.Value<bool>(Invoke(r,original,"HasProperty","System.Boolean",{"System.String"},{key})))continue;
                    auto* sourceAux=Invoke(r,block,"GetTexture","UnityEngine.Texture",{"System.String"},{key});if(!Alive(r,sourceAux))sourceAux=Invoke(r,original,"GetTexture","UnityEngine.Texture",{"System.String"},{key});if(!Alive(r,sourceAux)||r.Value<int>(Invoke(r,sourceAux,"get_width","System.Int32"))<=32)continue;
                    auto& aux=e.auxiliary.emplace_back();aux.original=Ref(r,sourceAux);aux.propertyId=propertyId(candidate);Entry temporary;
                    Object* copy{};try{copy=Texture(r,sourceAux,temporary,true);}catch(...){aux.texture=std::move(temporary.texture);throw;}aux.texture=std::move(temporary.texture);aux.width=temporary.width;aux.height=temporary.height;aux.pixels=std::move(temporary.pixels);
                    std::array<std::vector<float>,4> samples;for(const auto& uv:profile.samples){int x=std::clamp(int(uv[0]*aux.width),0,aux.width-1),y=std::clamp(int(uv[1]*aux.height),0,aux.height-1);auto i=(static_cast<std::size_t>(y)*aux.width+x)*4;for(int c=0;c<4;++c)samples[c].push_back(aux.pixels[i+c]);}
                    for(int c=0;c<4;++c){auto& values=samples[c];Require(!values.empty(),"Auxiliary skin reference is unavailable");auto mid=values.begin()+values.size()/2;std::nth_element(values.begin(),mid,values.end());aux.skin[c]=*mid;}
                    Invoke(r,material,"SetTexture","System.Void",{"System.Int32","UnityEngine.Texture"},{&aux.propertyId,copy});
                }
                Paint(r,e,opacity);
                Invoke(r,material,"SetTexture","System.Void",{"System.String","UnityEngine.Texture"},{property,texture});
                Invoke(r,renderer,"set_sharedMaterial","System.Void",{"UnityEngine.Material"},{material});
                error.clear();
            }catch(const std::exception& ex){error=ex.what();try{Release(r,e);entries_.erase(id);}catch(...){error+="; skin cleanup pending";}throw;}
        }
    }
};
}
