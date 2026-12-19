#pragma once
#include "runtime_helpers.hpp"
#include "cabbird/sdk/services/unity_method_hook.h"
#include <atomic>
#include <functional>

namespace special_dorm {
// Dorm ownership follows PR #255 (3df0e972): the synchronized HomeSync scene-item
// set, not inventory counts. The immutable per-login result is not persisted.
class OwnershipSupport {
public:
 struct Look {int hero{},unit{},item{};bool clothing{};std::string key;};
 std::vector<Look> looks;
 std::function<int(Runtime&)> clothingId;
 std::function<void(const std::string&)> log;
private:
 const CabbirdUnityMethodHookServiceV1* hooks_{};
 CabbirdUnityMethodHookInfoV1 hook_{sizeof(hook_)};
 const CabbirdMethodInfoV1* method_{};
 inline static std::atomic<OwnershipSupport*> active_{};
 inline static std::uintptr_t original_{};
 std::atomic<std::uint64_t> known_{},owned_{},epoch_{},revision_{};
 ManagedRef player_;std::uint32_t playerId_{};std::uint64_t seenEpoch_{};
 bool dormRead_{},clothingRead_{};
 static constexpr auto kWorld="Lens.Gameplay.Modules.Azur.AzurWorld";
 static Object* Table(Runtime& r,const std::string& table,int id){
  bool errors=false;auto* row=r.Invoke(r.Method("Azur.Gameplay.Table."+table+"Table","GetData","Azur.Gameplay.Table."+table,{"System.Int32","System.Boolean"},true),nullptr,{&id,&errors});
  return row&&r.Read<int>(row,"rowOffset","System.Int32")>0?row:nullptr;
 }
 void Invalidate(){known_.store(0,std::memory_order_release);owned_.store(0,std::memory_order_release);revision_.fetch_add(1,std::memory_order_acq_rel);}
 static void CABBIRD_CALL PlayerClear(Object* self,const CabbirdMethodInfoV1* method){
  auto original=reinterpret_cast<void(CABBIRD_CALL*)(Object*,const CabbirdMethodInfoV1*)>(original_);auto* owner=active_.load();
  if(!owner||((owner->hook_.flags&CABBIRD_UNITY_METHOD_HOOK_V1_INTERPRETED)&&method!=owner->method_)){if(original)original(self,method);return;}
  CabbirdGenerationHandleV1 lease{};if(!cabbird::sdk::Succeeded(owner->hooks_->begin_callback(owner->hooks_->user,owner->hook_.handle,&lease))){if(original)original(self,method);return;}
  struct End{const CabbirdUnityMethodHookServiceV1* service;CabbirdGenerationHandleV1 lease;~End(){static_cast<void>(service->end_callback(service->user,lease));}}end{owner->hooks_,lease};
  owner->Invalidate();owner->epoch_.fetch_add(1,std::memory_order_acq_rel);
  if(original)original(self,method);
 }
 void Install(Runtime& r){
  if(hook_.handle.id)return;using cabbird::sdk::StringView;
  method_=r.Method("Azur.Gameplay.PlayerModule.MyPlayerData","Clear","System.Void");
  CabbirdUnityMethodHookRequestV1 request{sizeof(request)};
  request.method={sizeof(request.method),CABBIRD_UNITY_METHOD_V1_INSTANCE,StringView("GameAssembly.dll"),StringView("Azur.Gameplay.PlayerModule.MyPlayerData"),StringView("Clear"),StringView("System.Void"),nullptr,0};
  request.detour=reinterpret_cast<void*>(PlayerClear);request.passthrough=&original_;request.label=StringView("cabbird.special-dorm-outfit.ownership-session");active_.store(this);
  auto status=hooks_->create(hooks_->user,&request,&hook_);if(!cabbird::sdk::Succeeded(status)){active_.store(nullptr);Require(false,"Ownership session callback unavailable");}
 }
 void Publish(std::uint64_t known,std::uint64_t owned){
  owned_.fetch_or(owned,std::memory_order_release);known_.fetch_or(known,std::memory_order_release);revision_.fetch_add(1,std::memory_order_acq_rel);
 }
 void ReadDorm(Runtime& r){
  auto* dorm=r.Invoke(r.Method(kWorld,"get_HomeDormMgr","Gameplay.Modules.HomeDorm.HomeDormManager",{},true));
  auto* store=dorm?Invoke(r,dorm,"GetHomeDormStore","Lens.Gameplay.UI.Home.HomeDormStore"):nullptr;
  auto* data=store?Invoke(r,store,"get_homeDormHeroBackGroundData","Lens.Gameplay.UI.Home.HomeDormHeroBackGroundData"):nullptr;
  if(!data||!r.Value<bool>(Invoke(r,data,"get_isHasInit","System.Boolean")))return;
  // Validate every configured item before taking the single ownership snapshot.
  for(const auto& look:looks)if(!look.clothing){
   auto* scene=Table(r,"TDHomeDormScene",look.hero);Require(scene,"Dorm ownership table is not ready");
   auto* mapping=Invoke(r,scene,"get_PajamasItemId2SpawnerIdDic","System.Collections.ObjectModel.ReadOnlyDictionary<System.Int32,System.Int32>");bool found=false;
   for(auto* value:r.Keys(mapping,64)){int item=r.Value<int>(value);if(item!=look.item)continue;int spawner=r.Value<int>(Invoke(r,mapping,"get_Item","System.Int32",{"System.Int32"},{&item}));auto* row=Table(r,"TDWorldSpawner",spawner);Require(row,"Dorm ownership spawner is unavailable");Require(r.Value<int>(Invoke(r,row,"get_resourceId","System.Int32"))==look.unit,"Dorm ownership item/model mapping differs");found=true;break;}
   Require(found&&look.item>0,"Special dorm ownership item is missing");
  }
  std::uint64_t known=0,owned=0;
  for(std::size_t i=0;i<looks.size();++i)if(!looks[i].clothing){auto item=static_cast<std::uint32_t>(looks[i].item);const auto bit=std::uint64_t{1}<<i;known|=bit;if(r.Value<bool>(Invoke(r,data,"GetIsHasSceneItem","System.Boolean",{"System.UInt32"},{&item})))owned|=bit;}
  dormRead_=true;Publish(known,owned);if(log)log("Dorm ownership: one HomeSync snapshot for this login; owned mask="+std::to_string(owned));
 }
 void ReadClothing(Runtime& r,Object* manager,Object* player){
  // Native player readiness avoids treating a not-yet-created avatar/roster as
  // a negative ownership result. The resulting cache is retained across maps.
  auto* unit=Invoke(r,manager,"get_myPlayerUnit","Azur.Gameplay.PlayerModule.MyPlayerUnit");
  if(!unit)return;
  auto* store=r.Ref(player,"heroData","Azur.Gameplay.PlayerModule.HeroStore");if(!store)return;
  auto* dictionary=r.Ref(store,"heroOwnedClothingDic");if(!dictionary)return;
  Require(bool(clothingId),"Clothing catalog resolver unavailable");const int required=clothingId(r);Require(required>0,"Store costume catalog is not ready");
  std::set<int> ids;int hero=104001;
  for(auto* value:r.Keys(dictionary,256)){int key=r.Value<int>(value);if(key!=hero)continue;auto* list=Invoke(r,dictionary,"get_Item","System.Collections.Generic.List<System.Int32>",{"System.Int32"},{&key});for(auto* id:r.Items(list,256))ids.insert(r.Value<int>(id));break;}
  std::uint64_t known=0,owned=0;for(std::size_t i=0;i<looks.size();++i)if(looks[i].clothing){const auto bit=std::uint64_t{1}<<i;known|=bit;if(ids.contains(required))owned|=bit;}
  clothingRead_=true;Publish(known,owned);if(log)log("Clothing ownership: one native HeroStore snapshot for this login; clothing="+std::to_string(required)+" owned="+std::to_string(ids.contains(required)));
 }
public:
 std::size_t Register(Look look){
  for(std::size_t i=0;i<looks.size();++i)if(looks[i].key==look.key){Require(looks[i].hero==look.hero&&looks[i].unit==look.unit&&looks[i].item==look.item,"Ownership catalog identity changed");return i;}
  Require(looks.size()<64,"Too many special outfit ownership entries");looks.push_back(std::move(look));return looks.size()-1;
 }
 bool OwnedKey(const std::string& key)const{for(std::size_t i=0;i<looks.size();++i)if(looks[i].key==key)return Owned(i);return false;}
 bool RequiresCleanup()const{return hook_.handle.id!=0||bool(player_);}
 void Bind(const CabbirdUnityMethodHookServiceV1* hooks){hooks_=hooks;}
 bool Known(std::size_t index)const{return (known_.load(std::memory_order_acquire)&(std::uint64_t{1}<<index))!=0;}
 bool Owned(std::size_t index)const{return Known(index)&&(owned_.load(std::memory_order_acquire)&(std::uint64_t{1}<<index))!=0;}
 std::uint64_t Revision()const{return revision_.load(std::memory_order_acquire);}
 void Poll(Runtime& r){
  Install(r);auto* manager=r.Invoke(r.Method(kWorld,"get_playerMgr","Azur.Gameplay.PlayerModule.PlayerManager",{},true));auto* player=manager?Invoke(r,manager,"get_myPlayerData","Azur.Gameplay.PlayerModule.MyPlayerData"):nullptr;
  auto id=manager?r.Value<std::uint32_t>(Invoke(r,manager,"get_myPlayerId","System.UInt32")):0;
  const auto epoch=epoch_.load(std::memory_order_acquire);
  if(epoch!=seenEpoch_){Invalidate();player_={};playerId_=0;seenEpoch_=epoch;dormRead_=false;clothingRead_=false;}
  // Missing world/player services while changing maps are not a logout.
  if(!player||!id)return;
  if(id!=playerId_){Invalidate();playerId_=id;dormRead_=false;clothingRead_=false;}
  if(player!=player_.Get(r))player_=ManagedRef(r,player);
  if(!clothingRead_)ReadClothing(r,manager,player);
  if(!dormRead_)ReadDorm(r);
 }
 void Clear(Runtime&){
  active_.store(nullptr);
  if(hook_.handle.id){auto status=hooks_->release(hooks_->user,hook_.handle);Require(cabbird::sdk::Succeeded(status)||status.code==CABBIRD_STATUS_V1_NOT_FOUND,"Ownership session callback release pending");hook_={sizeof(hook_)};}
  Invalidate();player_={};
 }
};
}
