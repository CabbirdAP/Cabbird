#pragma once
#include "display_retarget.hpp"
#include "outfit_profiles.hpp"
#include <functional>

namespace special_dorm {
class MeshPartitions {
 using Ref=ManagedRef;
 struct Part {Ref mesh,go,renderer,head;int blendShapes{};};
 struct SkinPoint {Vec3 position,normal;std::array<int,4> bones{};std::array<float,4> weights{};std::vector<Vec3> shapes;};
 struct ContactVertex {int index{};SkinPoint cloth;std::array<SkinPoint,3> skin;std::array<float,3> bary{};float margin{},maxPush{.015f},reach{};};
 struct Contact {
  Ref renderer,mesh,body;std::map<int,Ref> bones;std::vector<Matrix> binds,matrices;
  std::vector<Vec3> positions,scratch;std::vector<ContactVertex> vertices;
  std::vector<float> bodyWeights,clothWeights;ReadableMesh::PositionBuffer upload;bool changed{};
 };
 struct Entry {Ref renderer,original,keep,originalBones;std::vector<Part> parts;std::vector<Contact> contacts;};
 std::map<int,Entry> entries_;
 static void Destroy(Runtime& r,Ref& ref){auto* object=ref.Get(r);if(Alive(r,object))r.Invoke(r.Method("UnityEngine.Object","Destroy","System.Void",{"UnityEngine.Object"},true),nullptr,{object});ref={};}
 static Matrix World(Runtime& r,Object* object){return r.Value<Matrix>(Invoke(r,object,"get_localToWorldMatrix","UnityEngine.Matrix4x4"),"UnityEngine.Matrix4x4");}
 static void Release(Runtime& r,Entry& e){
  CleanupBatch cleanup;bool detached=false;
  cleanup.Step([&]{auto* renderer=e.renderer.Get(r);if(Alive(r,renderer)&&Invoke(r,renderer,"get_sharedMesh","UnityEngine.Mesh")==e.keep.Get(r))Invoke(r,renderer,"set_sharedMesh","System.Void",{"UnityEngine.Mesh"},{e.original.Get(r)});detached=true;});
  cleanup.Step([&]{if(e.originalBones&&Alive(r,e.renderer.Get(r))){Invoke(r,e.renderer.Get(r),"set_bones","System.Void",{"UnityEngine.Transform[]"},{e.originalBones.Get(r)});e.originalBones={};}});
  for(auto& p:e.parts){cleanup.Step([&]{if(!p.go&&Alive(r,p.renderer.Get(r)))p.go=Ref(r,Invoke(r,p.renderer.Get(r),"get_gameObject","UnityEngine.GameObject"));});cleanup.Step([&]{auto* go=p.go.Get(r);if(Alive(r,go)){bool no=false;Invoke(r,go,"SetActive","System.Void",{"System.Boolean"},{&no});}});cleanup.Step([&]{Destroy(r,p.go);});cleanup.Step([&]{Destroy(r,p.mesh);});}
  cleanup.Step([&]{if(detached)Destroy(r,e.keep);});cleanup.Finish();
 }
 static void Triangles(Runtime& r,Object* mesh,const std::vector<int>& indices){
  int zero=0;Require(indices.size()<=static_cast<std::size_t>(std::numeric_limits<int>::max()),"Partition is too large");
  auto* array=ReadableMesh::Buffer(r,"System.Int32",indices.size(),indices.data(),sizeof(int));
  Invoke(r,mesh,"SetTriangles","System.Void",{"System.Int32[]","System.Int32"},{array,&zero});
  Require(r.Value<std::uint32_t>(Invoke(r,mesh,"GetIndexCount","System.UInt32",{"System.Int32"},{&zero}))==indices.size(),"Mesh partition index write was rejected");
 }
 static void Fill(Runtime& r,Object* array,Object* value,int count){auto* method=r.Method("System.Array","SetValue","System.Void",{"System.Object","System.Int32"});for(int i=0;i<count;++i)r.Invoke(method,array,{value,&i});}
 static std::map<std::string,Object*> Bones(Runtime& r,Object* avatar){
  auto* data=Invoke(r,avatar,"get_bone","Lens.Gameplay.Managers.CostumeChangeManager.BoneSerializeData");auto* list=r.NewGeneric("System.Collections.Generic.List`1",{"UnityEngine.Transform"});Invoke(r,data,"GetAllBonesNoAlloc","System.Void",{"System.Collections.Generic.List<UnityEngine.Transform>"},{list});
  std::map<std::string,Object*> bones;std::set<std::string> ambiguous;for(auto* bone:r.Items(list,2048)){auto name=r.View().ReadString(Invoke(r,bone,"get_name","System.String")).value_or("");auto [it,added]=bones.emplace(name,bone);if(!added&&it->second!=bone)ambiguous.insert(name);}for(const auto& name:ambiguous)bones.erase(name);return bones;
 }
 static Object* Palette(Runtime& r,Object* avatar,const std::vector<std::string>& names){
  auto bones=Bones(r,avatar);auto* result=r.Array(r.Class("UnityEngine.Transform"),names.size());auto* set=r.Method("System.Array","SetValue","System.Void",{"System.Object","System.Int32"});
  for(int i=0;i<static_cast<int>(names.size());++i){Require(bones.contains(names[i]),"Fitted garment bone unavailable or ambiguous: "+names[i]);r.Invoke(set,result,{bones.at(names[i]),&i});}return result;
 }
 using Shapes=std::vector<std::map<int,Vec3>>;
 static Shapes ShapeData(const NativeMeshData& data){Shapes result;for(const auto& shape:data.frames){std::map<int,Vec3> points;for(std::size_t i=0;i<shape.indices.size();++i)points.emplace(shape.indices[i],shape.positions[i]);result.push_back(std::move(points));}return result;}
 static SkinPoint PointData(const NativeMeshData& data,int index,const Shapes& shapes,const std::vector<int>& remap){
  Require(index>=0&&static_cast<std::size_t>(index)<data.positions.size(),"Contact vertex reference differs");const auto& w=data.weights.at(index);SkinPoint point;point.position=data.positions.at(index);point.normal=data.normals.at(index);
  for(int k=0;k<4;++k){point.weights[k]=w.weights[k];point.bones[k]=w.indices[k];if(point.weights[k]>0){Require(point.bones[k]>=0&&static_cast<std::size_t>(point.bones[k])<remap.size()&&remap[point.bones[k]]>=0,"Torso contact palette differs from native skin");point.bones[k]=remap[point.bones[k]];}}
  for(const auto& shape:shapes){auto it=shape.find(index);point.shapes.push_back(it==shape.end()?Vec3{}:it->second);}return point;
 }
 static FittingRule FitBody(const NativeMeshData& cloth,const std::vector<int>& faces,const NativeMeshData& skin){
  using namespace garment_math;FittingRule f;f.margin=.008f;f.reach=.08f;constexpr float cell=.06f;
  auto key=[](Vec3 v){return std::array<int,3>{int(std::floor(v.x/cell)),int(std::floor(v.y/cell)),int(std::floor(v.z/cell))};};
  std::map<std::array<int,3>,std::vector<std::size_t>> grid;
  for(std::size_t i=0;i<skin.triangles.size();i+=3){auto a=skin.positions[skin.triangles[i]],b=skin.positions[skin.triangles[i+1]],c=skin.positions[skin.triangles[i+2]];grid[key(Scale(Add(Add(a,b),c),1.f/3))].push_back(i);}
  std::set<int> vertices(faces.begin(),faces.end());
  for(int index:vertices){auto point=cloth.positions.at(index);auto origin=key(point);float nearest=.18f*.18f;std::size_t best=skin.triangles.size();Vec3 closest;
   for(int x=-2;x<=2;++x)for(int y=-2;y<=2;++y)for(int z=-2;z<=2;++z){auto it=grid.find({origin[0]+x,origin[1]+y,origin[2]+z});if(it==grid.end())continue;for(auto offset:it->second){auto a=skin.positions[skin.triangles[offset]],b=skin.positions[skin.triangles[offset+1]],c=skin.positions[skin.triangles[offset+2]];auto q=Closest(point,a,b,c);auto delta=Sub(point,q);float distance=Dot(delta,delta);if(distance<nearest){nearest=distance;best=offset;closest=q;}}}
   if(best==skin.triangles.size())continue;std::array<int,3> t{skin.triangles[best],skin.triangles[best+1],skin.triangles[best+2]};auto a=skin.positions[t[0]],ab=Sub(skin.positions[t[1]],a),ac=Sub(skin.positions[t[2]],a),ap=Sub(closest,a);float aa=Dot(ab,ab),bb=Dot(ab,ac),cc=Dot(ac,ac),den=aa*cc-bb*bb;if(std::abs(den)<1e-12f)continue;float b=(cc*Dot(ap,ab)-bb*Dot(ap,ac))/den,c=(aa*Dot(ap,ac)-bb*Dot(ap,ab))/den;
   f.indices.push_back(index);f.triangles.push_back(t);f.barycentric.push_back({1-b-c,b,c});f.maxPush.push_back(point.y<1.05f?.30f:.12f);
  }return f;
 }
 // One continuous, symmetric field moves all native upper-shirt layers,
 // including UV seams and folded collars. Skin weights and topology stay native.
 // Normals/tangents and blend-shape deltas follow the same deformation once at
 // activation; the frame loop retains its existing pinned position buffer.
 static void UpperShell(NativeMeshData& data,float clearance){
  if(clearance<=0)return;using namespace garment_math;
  auto smooth=[](float v){v=std::clamp(v,0.f,1.f);return v*v*(3-2*v);};
  auto point=[&](Vec3 p){
   float weight=smooth((.34f-std::abs(p.x))/.08f)*smooth((p.y-1.12f)/.10f)*smooth((1.50f-p.y)/.05f);
   // Keep the front close to its native contour. The larger clearance is
   // concentrated at the chest sides and shoulder folds, with smooth joins.
   float side=smooth((std::abs(p.x)-.065f)/.065f);
   float shoulder=smooth((p.y-1.365f)/.045f);
   float local=.24f+.54f*side+.11f*(1-side)*smooth((p.z-.005f)/.035f);
   local=local+(1.10f-local)*shoulder;
   Vec3 outward{p.x*.65f,std::max(p.y-1.32f,0.f)*1.4f,(p.z-.005f)*1.25f};
   return Add(p,Scale(Normal(outward),clearance*weight*local));
  };
  auto jacobian=[&](Vec3 p){constexpr float h=.0001f;std::array<Vec3,3> j;for(int k=0;k<3;++k){Vec3 a=p,b=p;if(k==0){a.x+=h;b.x-=h;}else if(k==1){a.y+=h;b.y-=h;}else{a.z+=h;b.z-=h;}j[k]=Scale(Sub(point(a),point(b)),.5f/h);}return j;};
  auto normal=[](const std::array<Vec3,3>& j,Vec3 n){auto bc=Cross(j[1],j[2]),ca=Cross(j[2],j[0]),ab=Cross(j[0],j[1]);float det=Dot(j[0],bc);Require(det>1e-6f,"Upper shirt shell folded its tangent frame");return Normal(Add(Add(Scale(bc,n.x),Scale(ca,n.y)),Scale(ab,n.z)));};
  auto tangent=[](const std::array<Vec3,3>& j,Vec3 t,Vec3 n){auto v=Add(Add(Scale(j[0],t.x),Scale(j[1],t.y)),Scale(j[2],t.z));return Normal(Sub(v,Scale(n,Dot(n,v))));};
  const auto positions=data.positions,normals=data.normals;const auto tangents=data.tangents;
  for(std::size_t i=0;i<positions.size();++i){auto p=positions[i];auto q=point(p);if(Dot(Sub(p,q),Sub(p,q))<1e-14f)continue;auto j=jacobian(p);data.positions[i]=q;data.normals[i]=normal(j,normals[i]);
   if(!tangents.empty()){const auto& t=tangents[i];auto v=tangent(j,{t[0],t[1],t[2]},data.normals[i]);data.tangents[i]={v.x,v.y,v.z,t[3]};}
  }
  for(auto& frame:data.frames)for(std::size_t k=0;k<frame.indices.size();++k){auto i=static_cast<std::size_t>(frame.indices[k]);auto p=positions.at(i),shaped=Add(p,frame.positions[k]);if(Dot(Sub(point(p),p),Sub(point(p),p))+Dot(Sub(point(shaped),shaped),Sub(point(shaped),shaped))<1e-14f)continue;auto j=jacobian(shaped);auto n=normal(j,Add(normals.at(i),frame.normals[k]));frame.positions[k]=Sub(point(shaped),data.positions[i]);frame.normals[k]=Sub(n,data.normals[i]);
   if(!tangents.empty()){auto t=tangents[i];auto v=tangent(j,Add({t[0],t[1],t[2]},frame.tangents[k]),n);const auto& base=data.tangents[i];frame.tangents[k]=Sub(v,{base[0],base[1],base[2]});}
  }
 }
 static Contact BuildContact(Runtime& r,Object* renderer,Object* mesh,Object* body,const NativeMeshData& data,const NativeMeshData& skin,const FittingRule& fitting){
  Contact c;c.renderer=Ref(r,renderer);c.mesh=Ref(r,mesh);c.body=Ref(r,body);c.positions=data.positions;c.scratch=c.positions;c.upload.Initialize(r,c.positions.size());
  auto bones=r.Items(Invoke(r,body,"get_bones","UnityEngine.Transform[]"),2048),clothBones=r.Items(Invoke(r,renderer,"get_bones","UnityEngine.Transform[]"),2048);Require(bones.size()==skin.bindposes.size(),"Torso skin palette count differs");std::map<Object*,int> lookup;
  std::vector<int> identity,remap;for(int i=0;i<static_cast<int>(bones.size());++i){lookup[bones[i]]=i;identity.push_back(i);Matrix m;std::copy(skin.bindposes[i].begin(),skin.bindposes[i].end(),m.v);c.binds.push_back(m);}Require(clothBones.size()==data.bindposes.size(),"Cloth bind reference count differs");for(std::size_t i=0;i<clothBones.size();++i){auto* bone=clothBones[i];auto it=lookup.find(bone);bool same=it!=lookup.end();if(same)for(int k=0;k<16;++k)same=same&&std::abs(c.binds[it->second].v[k]-data.bindposes[i][k])<1e-6f;if(!same){int index=static_cast<int>(bones.size());lookup[bone]=index;bones.push_back(bone);Matrix m;std::copy(data.bindposes[i].begin(),data.bindposes[i].end(),m.v);c.binds.push_back(m);remap.push_back(index);}else remap.push_back(it->second);}
  auto skinShapes=ShapeData(skin),clothShapes=ShapeData(data);c.bodyWeights.resize(skinShapes.size());c.clothWeights.resize(clothShapes.size());c.matrices.resize(c.binds.size());std::set<int> used;
  for(std::size_t i=0;i<fitting.indices.size();++i){ContactVertex v;v.index=fitting.indices[i];v.reach=fitting.reach;v.cloth=PointData(data,v.index,clothShapes,remap);auto tri=fitting.triangles[i];v.bary=fitting.barycentric[i];v.margin=v.cloth.position.y<1.32f?.0035f:.0025f;if(fitting.decoration)v.margin+=.001f;if(fitting.margin>0)v.margin=fitting.margin;if(!fitting.margins.empty())v.margin=fitting.margins[i];if(!fitting.maxPush.empty())v.maxPush=fitting.maxPush[i];
   for(int k=0;k<3;++k)v.skin[k]=PointData(skin,tri[k],skinShapes,identity);
   auto collect=[&](const SkinPoint& p){for(int k=0;k<4;++k)if(p.weights[k]>0)used.insert(p.bones[k]);};collect(v.cloth);for(const auto& p:v.skin)collect(p);c.vertices.push_back(std::move(v));
  }
  for(int index:used)c.bones.emplace(index,Ref(r,bones.at(index)));return c;
 }
 static Vec3 Shaped(const SkinPoint& p,const std::vector<float>& weights){auto v=p.position;for(std::size_t i=0;i<weights.size();++i)v=garment_math::Add(v,garment_math::Scale(p.shapes[i],weights[i]/100.f));return v;}
 static Matrix Blend(const SkinPoint& p,const std::vector<Matrix>& matrices){Matrix m;for(int k=0;k<4;++k)if(p.weights[k]>0)for(int j=0;j<16;++j)m.v[j]+=matrices.at(p.bones[k]).v[j]*p.weights[k];return m;}
 // Only the inverse linear action on a displacement is needed, not a 4x4 inverse.
 static Vec3 InversePush(const Matrix& m,Vec3 p){using namespace garment_math;Vec3 a{m.At(0,0),m.At(1,0),m.At(2,0)},b{m.At(0,1),m.At(1,1),m.At(2,1)},c{m.At(0,2),m.At(1,2),m.At(2,2)};auto bc=Cross(b,c);float det=Dot(a,bc);Require(std::abs(det)>1e-9f,"Contact skin transform is singular");return {Dot(p,bc)/det,Dot(p,Cross(c,a))/det,Dot(p,Cross(a,b))/det};}
 static void ContactPose(Runtime& r,Contact& c,std::map<Object*,Matrix>& world){
  using namespace garment_math;auto* renderer=c.renderer.Get(r);auto* body=c.body.Get(r);if(!Alive(r,renderer)||!Alive(r,body)||Invoke(r,renderer,"get_sharedMesh","UnityEngine.Mesh")!=c.mesh.Get(r))return;auto* go=Invoke(r,renderer,"get_gameObject","UnityEngine.GameObject");if(!r.Value<bool>(Invoke(r,go,"get_activeInHierarchy","System.Boolean")))return;
  for(auto& [i,ref]:c.bones){auto* bone=ref.Get(r);auto it=world.find(bone);if(it==world.end())it=world.emplace(bone,World(r,bone)).first;c.matrices[i]=Multiply(it->second,c.binds[i]);}
  auto weights=[&](Object* source,std::vector<float>& dest){for(int i=0;i<static_cast<int>(dest.size());++i)dest[i]=r.Value<float>(Invoke(r,source,"GetBlendShapeWeight","System.Single",{"System.Int32"},{&i}));};weights(body,c.bodyWeights);weights(renderer,c.clothWeights);
  std::copy(c.positions.begin(),c.positions.end(),c.scratch.begin());bool changed=false;
  for(const auto& v:c.vertices){std::array<Vec3,3> skin;Vec3 guide{};for(int k=0;k<3;++k){auto m=Blend(v.skin[k],c.matrices);skin[k]=Point(m,Shaped(v.skin[k],c.bodyWeights));guide=Add(guide,Scale(Point(m,v.skin[k].normal,0),v.bary[k]));}auto m=Blend(v.cloth,c.matrices);auto current=Point(m,Shaped(v.cloth,c.clothWeights));auto push=SurfaceCorrection(current,skin[0],skin[1],skin[2],guide,v.margin,v.maxPush,v.reach);
   if(Dot(push,push)>1e-12f){c.scratch[v.index]=Add(v.cloth.position,InversePush(m,push));changed=true;}
  }
  if(changed||c.changed)c.upload.Upload(r,c.mesh.Get(r),c.scratch);c.changed=changed;
 }
 static void Rigid(Runtime& r,Part& p,Object* avatar,Object* originalRenderer,const PartitionPart& spec){auto all=Bones(r,avatar);Require(all.contains(spec.rigidBone),"Accessory head bone is unavailable or ambiguous");auto* head=all.at(spec.rigidBone);auto* root=Invoke(r,avatar,"get_transform","UnityEngine.Transform");auto inverseRoot=Inverse(World(r,root));Matrix nativeBind;bool found=false;
  auto* go=Invoke(r,avatar,"get_gameObject","UnityEngine.GameObject");bool inactive=true;
  auto* renderers=Invoke(r,go,"GetComponentsInChildren","UnityEngine.Component[]",{"System.Type","System.Boolean"},{r.SystemType("UnityEngine.SkinnedMeshRenderer"),&inactive});
  for(auto* body:r.Items(renderers,128)){if(r.View().ReadString(Invoke(r,body,"get_name","System.String")).value_or("")!="mesh_cloth")continue;
   auto* mesh=Invoke(r,body,"get_sharedMesh","UnityEngine.Mesh");auto bones=r.Items(Invoke(r,body,"get_bones","UnityEngine.Transform[]"),2048),binds=r.Items(Invoke(r,mesh,"get_bindposes","UnityEngine.Matrix4x4[]"),2048);Require(bones.size()==binds.size(),"Body bind reference count differs");
   for(std::size_t i=0;i<bones.size();++i)if(bones[i]==head){nativeBind=Multiply(r.Value<Matrix>(binds[i],"UnityEngine.Matrix4x4"),Multiply(Inverse(Multiply(inverseRoot,World(r,Invoke(r,body,"get_transform","UnityEngine.Transform")))),Multiply(inverseRoot,World(r,Invoke(r,originalRenderer,"get_transform","UnityEngine.Transform")))));found=true;break;}
   if(found)break;
  }
  Require(found,"Native head skin reference unavailable");for(int i=0;i<16;++i)Require(std::abs(nativeBind.v[i]-spec.rigidBind[i])<.002f,"Native head bind reference differs from mask rule");
  auto shift=Matrix::Identity();shift.At(0,3)=spec.clearance.x;shift.At(1,3)=spec.clearance.y;shift.At(2,3)=spec.clearance.z;auto bind=Multiply(nativeBind,shift);
  int count=1,vertexCount=r.Value<int>(Invoke(r,p.mesh.Get(r),"get_vertexCount","System.Int32"));Invoke(r,p.mesh.Get(r),"set_boneWeights","System.Void",{"UnityEngine.BoneWeight[]"},{ReadableMesh::RigidWeights(r,static_cast<std::size_t>(vertexCount))});
  auto* bones=r.Array(r.Class("UnityEngine.Transform"),1);Fill(r,bones,head,1);auto* poses=ReadableMesh::Buffer(r,"UnityEngine.Matrix4x4",1,&bind,sizeof(bind));
  Invoke(r,p.mesh.Get(r),"set_bindposes","System.Void",{"UnityEngine.Matrix4x4[]"},{poses});Invoke(r,p.renderer.Get(r),"set_bones","System.Void",{"UnityEngine.Transform[]"},{bones});
  auto actualBones=r.Items(Invoke(r,p.renderer.Get(r),"get_bones","UnityEngine.Transform[]"),2048),actualPoses=r.Items(Invoke(r,p.mesh.Get(r),"get_bindposes","UnityEngine.Matrix4x4[]"),2048);Require(actualBones.size()==static_cast<std::size_t>(count)&&actualPoses.size()==static_cast<std::size_t>(count),"Rigid mask palette write was rejected");
  Require(actualBones[0]==head,"Rigid mask still uses a cloth bone");auto m=r.Value<Matrix>(actualPoses[0],"UnityEngine.Matrix4x4");for(int j=0;j<16;++j)Require(std::abs(m.v[j]-bind.v[j])<1e-5f,"Rigid mask bind-pose write was rejected");p.head=Ref(r,head);
 }
public:
 std::map<int,PartitionProfile> profiles;std::string error;std::function<void(const std::string&)> log;
 std::size_t Count()const{return entries_.size();}
 void Clear(Runtime& r){CleanupBatch cleanup;for(auto it=entries_.begin();it!=entries_.end();){bool done=false;cleanup.Step([&]{Release(r,it->second);done=true;});if(done)it=entries_.erase(it);else ++it;}cleanup.Finish();error.clear();}
 void Update(Runtime& r,const std::map<int,std::pair<Object*,int>>& displays,const std::function<void()>& beforeSplit){
  struct Wanted{Object* renderer;Object* avatar;const PartitionRule* rule;};std::map<int,Wanted> wanted;bool inactive=true;
  for(const auto& [slot,target]:displays)if(profiles.contains(target.second)&&Alive(r,target.first)){auto* go=Invoke(r,target.first,"get_gameObject","UnityEngine.GameObject");auto* list=Invoke(r,go,"GetComponentsInChildren","UnityEngine.Component[]",{"System.Type","System.Boolean"},{r.SystemType("UnityEngine.SkinnedMeshRenderer"),&inactive});
   for(auto* renderer:r.Items(list,128)){
    auto name=r.View().ReadString(Invoke(r,renderer,"get_name","System.String")).value_or("");const auto& rules=profiles.at(target.second).rules;const PartitionRule* selected=nullptr;int variants=0;
    for(const auto& rule:rules)if(name==rule.renderer){selected=&rule;++variants;}
    if(!selected)continue;int id=r.Value<int>(Invoke(r,renderer,"GetInstanceID","System.Int32"));
    if(variants>1){auto* mesh=entries_.contains(id)?entries_.at(id).original.Get(r):Invoke(r,renderer,"get_sharedMesh","UnityEngine.Mesh");int count=r.Value<int>(Invoke(r,mesh,"get_vertexCount","System.Int32"));selected=nullptr;for(const auto& rule:rules)if(name==rule.renderer&&count==rule.vertexCount){selected=&rule;break;}Require(selected,"Active outfit mesh has no matching native variant");}
    wanted[id]={renderer,target.first,selected};
   }
  }
  CleanupBatch cleanup;for(auto it=entries_.begin();it!=entries_.end();){auto w=wanted.find(it->first);if(w!=wanted.end()&&w->second.renderer==it->second.renderer.Get(r)&&Invoke(r,w->second.renderer,"get_sharedMesh","UnityEngine.Mesh")==it->second.keep.Get(r)){++it;continue;}bool done=false;cleanup.Step([&]{Release(r,it->second);done=true;});if(done)it=entries_.erase(it);else ++it;}cleanup.Finish();error.clear();
  std::map<int,NativeMeshData> captured;
  auto native=[&](int id,const Wanted& w)->const NativeMeshData&{auto it=captured.find(id);if(it!=captured.end())return it->second;Object* mesh=entries_.contains(id)?entries_.at(id).original.Get(r):Invoke(r,w.renderer,"get_sharedMesh","UnityEngine.Mesh");auto data=ReadableMesh::Capture(r,mesh);Require(!w.rule->uvClasses.empty()||(data.positions.size()==static_cast<std::size_t>(w.rule->vertexCount)&&data.triangles.size()==static_cast<std::size_t>(w.rule->indexCount)),"Active outfit mesh differs from partition rule: "+w.rule->renderer+" vertices="+std::to_string(data.positions.size())+" indices="+std::to_string(data.triangles.size())+" expected="+std::to_string(w.rule->vertexCount)+"/"+std::to_string(w.rule->indexCount));return captured.emplace(id,std::move(data)).first->second;};
  for(const auto& [id,w]:wanted)if(!entries_.contains(id)){
   // Register the owner before allocating Unity resources, including partial parts.
   auto& e=entries_.try_emplace(id).first->second;e.renderer=Ref(r,w.renderer);auto* original=Invoke(r,w.renderer,"get_sharedMesh","UnityEngine.Mesh");e.original=Ref(r,original);auto rule=*w.rule;
   try{
    Require(r.Value<int>(Invoke(r,original,"get_subMeshCount","System.Int32"))==1,"Special outfit submesh layout differs");
    auto data=native(id,w);rule.Classify(data);rule.edits.Apply(data);UpperShell(data,rule.upperShell);beforeSplit();e.keep=Ref(r,ReadableMesh::Create(r,original,data));Triangles(r,e.keep.Get(r),rule.keep.Resolve(data.triangles));
    auto* parent=Invoke(r,Invoke(r,w.renderer,"get_transform","UnityEngine.Transform"),"get_parent","UnityEngine.Transform");bool keep=false;
    std::vector<NativeMeshData> partData;partData.reserve(rule.parts.size());
    for(const auto& spec:rule.parts){auto& p=e.parts.emplace_back();partData.push_back(spec.nativeBase?native(id,w):data);auto& part=partData.back();spec.edits.Apply(part);
     p.mesh=Ref(r,ReadableMesh::Create(r,original,part,spec.normalOffset));Triangles(r,p.mesh.Get(r),spec.faces.Resolve(data.triangles));
     auto* clone=r.Invoke(r.Method("UnityEngine.Object","Instantiate","UnityEngine.Object",{"UnityEngine.Object","UnityEngine.Transform","System.Boolean"},true),nullptr,{w.renderer,parent,&keep});p.renderer=Ref(r,clone);p.go=Ref(r,Invoke(r,clone,"get_gameObject","UnityEngine.GameObject"));
     Invoke(r,p.go.Get(r),"set_name","System.Void",{"System.String"},{r.String(spec.renderer)});Invoke(r,clone,"set_sharedMesh","System.Void",{"UnityEngine.Mesh"},{p.mesh.Get(r)});
     if(!spec.rigidBone.empty())Rigid(r,p,w.avatar,w.renderer,spec);else p.blendShapes=static_cast<int>(part.frames.size());
    }
    if(!rule.bones.empty()){e.originalBones=Ref(r,Invoke(r,w.renderer,"get_bones","UnityEngine.Transform[]"));Invoke(r,w.renderer,"set_bones","System.Void",{"UnityEngine.Transform[]"},{Palette(r,w.avatar,rule.bones)});}
    Invoke(r,w.renderer,"set_sharedMesh","System.Void",{"UnityEngine.Mesh"},{e.keep.Get(r)});
    auto skin=std::find_if(wanted.begin(),wanted.end(),[&](const auto& row){return row.second.avatar==w.avatar&&row.second.rule->renderer==rule.skinRenderer;});
    if(rule.fitting||std::any_of(rule.parts.begin(),rule.parts.end(),[](const auto& part){return part.fitting.has_value()||part.fitBody;})){
     Require(skin!=wanted.end(),"Torso contact skin unavailable");auto body=native(skin->first,skin->second);skin->second.rule->edits.Apply(body);body.triangles=skin->second.rule->keep.Resolve(body.triangles);
     if(rule.fitting)e.contacts.push_back(BuildContact(r,w.renderer,e.keep.Get(r),skin->second.renderer,data,body,*rule.fitting));
     for(std::size_t i=0;i<e.parts.size();++i){const auto& spec=rule.parts[i];if(spec.fitting)e.contacts.push_back(BuildContact(r,e.parts[i].renderer.Get(r),e.parts[i].mesh.Get(r),skin->second.renderer,partData[i],body,*spec.fitting));else if(spec.fitBody){auto fitting=FitBody(partData[i],spec.faces.Resolve(data.triangles),body);e.contacts.push_back(BuildContact(r,e.parts[i].renderer.Get(r),e.parts[i].mesh.Get(r),skin->second.renderer,partData[i],body,fitting));}}
    }
   }catch(const std::exception& ex){error=ex.what();try{Release(r,e);entries_.erase(id);}catch(...){error+="; partial partition cleanup pending";}if(log)log("Mesh partition: "+error);throw;}
  }
 }
 void AfterPose(Runtime& r){
  // Production pose synchronization only. No periodic BakeMesh/get_vertices probe.
  for(auto& [id,e]:entries_)if(Alive(r,e.renderer.Get(r)))for(auto& p:e.parts)if(!p.head&&Alive(r,p.renderer.Get(r)))for(int index=0;index<p.blendShapes;++index){float weight=r.Value<float>(Invoke(r,e.renderer.Get(r),"GetBlendShapeWeight","System.Single",{"System.Int32"},{&index}));Invoke(r,p.renderer.Get(r),"SetBlendShapeWeight","System.Void",{"System.Int32","System.Single"},{&index,&weight});}
  std::map<Object*,Matrix> world;for(auto& [id,e]:entries_)for(auto& contact:e.contacts)try{ContactPose(r,contact,world);}catch(const std::exception& ex){error=ex.what();}
 }
};
}
