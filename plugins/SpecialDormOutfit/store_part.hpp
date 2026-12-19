#pragma once
#include "runtime_helpers.hpp"
namespace special_dorm {
inline Object* StoreClothingPart(Runtime& r,Object* avatar){
 for(auto* part:r.Items(Invoke(r,avatar,"GetListPart","System.Collections.Generic.List<Lens.Gameplay.Managers.CostumeChangeManager.AvatarPart>"),32)){
  auto name=r.View().ReadString(r.Ref(part,"partName","System.String")).value_or("");
  if(name=="1_06_cloth_012"&&r.Value<bool>(Invoke(r,part,"get_isLoaded","System.Boolean")))return part;
 }return nullptr;
}
// Resolve the original clothing-table identity without changing outfit selection.
inline int StoreClothingId(Runtime& r){
  int hero=104001;
  auto* ids=r.Invoke(r.Method("Azur.Gameplay.Table.TDHeroClothingTable","GetClothingIdsByHeroId","@ref",{"System.Int32"},true),nullptr,{&hero});
  std::string candidates;bool errors=false;
  for(auto* value:r.Items(ids,64)){int id=r.Value<int>(value);if(id<=0)continue;
   // GetHeroClothingData takes a HERO id and selects its default row. It is
   // not the lookup for an individual clothing id from the catalog above.
   auto* row=r.Invoke(r.Method("Azur.Gameplay.Table.TDHeroClothingTable","GetData","Azur.Gameplay.Table.TDHeroClothing",{"System.Int32","System.Boolean"},true),nullptr,{&id,&errors});
   if(!row||r.Read<int>(row,"rowOffset","System.Int32")<=0)continue;
   int rowId=r.Value<int>(Invoke(r,row,"get_clothingid","System.Int32")),owner=r.Value<int>(Invoke(r,row,"get_hero","System.Int32")),unit=r.Value<int>(Invoke(r,row,"get_unitId","System.Int32"));
   candidates+=" "+std::to_string(rowId)+":"+std::to_string(unit);
   if(rowId==id&&owner==hero&&unit==104045){return id;}
  }
  Require(false,"Chiyo store costume catalog has no matching row; clothing:unit="+candidates);return 0;
 }

}
