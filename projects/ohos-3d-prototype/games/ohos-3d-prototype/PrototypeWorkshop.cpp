#include "PrototypeWorkshop.h"
#include "Core/PhysicsGlobals.h"
#include "ECS/Coordinator.h"
#include "ECS/SceneECS.h"
#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace OhosStudy {
namespace {
using Json=nlohmann::json;
glm::vec3 Vec(const Json& value,glm::vec3 fallback={0,0,0}){
    if(!value.is_array()||value.size()!=3)return fallback;
    for(const auto& component:value)if(!component.is_number())return fallback;
    glm::vec3 result{value[0].get<float>(),value[1].get<float>(),value[2].get<float>()};
    return std::isfinite(result.x)&&std::isfinite(result.y)&&std::isfinite(result.z)?result:fallback;
}
bool Alive(ECS::EntityHandle entity){return ECS::Coordinator::GetInstance().IsAlive(entity);}
glm::vec3 BodyPosition(ECS::Entity entity){
    if(g_PhysicsSystemPtr){const auto id=g_PhysicsSystemPtr->GetRigidBodyId(entity);
        if(!id.IsInvalid())return g_PhysicsManager.GetRigidBodyPosition(id);}
    return ECS::SceneECS::GetInstance().GetWorldPosition(entity);
}
}

const PrototypeWorkshop::Body* PrototypeWorkshop::Find(std::uint32_t id)const{
    for(const auto& body:bodies)if(body.sourceId==id&&Alive(body.entity))return &body;
    return nullptr;
}
bool PrototypeWorkshop::Load(const Json& source,const Json& index){
    *this=PrototypeWorkshop{};
    if(!source.is_object()||!index.is_object())return false;
    const auto& gameplay=source.contains("gameplay")?source["gameplay"]:source;
    if(!gameplay.is_object())return false;
    std::unordered_map<std::uint32_t,ECS::Entity> entities;
    auto& scene=ECS::SceneECS::GetInstance();auto& coordinator=ECS::Coordinator::GetInstance();
    if(index.contains("entities")&&index["entities"].is_array())for(const auto& entry:index["entities"]){
        if(!entry.is_object()||entry.value("role",std::string{})!="source"||!entry.contains("sourceId"))continue;
        const auto id=entry["sourceId"].get<std::uint32_t>();
        const auto entity=scene.FindByName(entry.value("name",std::string{}));
        if(entity==ECS::INVALID_ENTITY||!coordinator.IsAlive(entity))continue;
        entities[id]=entity;
        const auto type=entry.value("bodyType",std::string{});
        if(type=="dynamic"||type=="kinematic"){
            bodies.push_back({id,coordinator.GetEntityHandle(entity),scene.GetWorldPosition(entity),
                std::abs(scene.GetScale(entity).y),type=="kinematic"});
        }
    }
    if(gameplay.contains("workshop")&&gameplay["workshop"].is_object()){
        const auto& workshop=gameplay["workshop"];
        crateId=workshop.value("crateId",0u);gateId=workshop.value("gateId",0u);liftId=workshop.value("liftId",0u);
        plate=Vec(workshop.value("plate",Json::array()));liftTravel=std::clamp(workshop.value("liftTravel",4.f),1.f,8.f);
        enabled=Find(crateId)&&Find(gateId)&&Find(liftId);
        if(workshop.contains("movingPlatforms")&&workshop["movingPlatforms"].is_array())
            for(const auto& value:workshop["movingPlatforms"]){
                if(!value.is_object())continue;
                const auto id=value.value("entityId",0u);if(!Find(id))continue;
                platforms.push_back({id,Vec(value.value("travel",Json::array())),std::clamp(value.value("period",12.f),4.f,60.f)});
            }
    }
    if(source.contains("entities")&&source["entities"].is_array())for(const auto& entry:source["entities"]){
        if(!entry.is_object()||!entry.contains("motionParent"))continue;
        const auto id=entry.value("id",0u),parent=entry["motionParent"].get<std::uint32_t>();
        const auto found=entities.find(id);
        if(found!=entities.end()&&Find(parent))decorations.push_back({coordinator.GetEntityHandle(found->second),parent,scene.GetPosition(found->second)});
    }
    Reset();
    return !gameplay.contains("workshop")||enabled;
}

void PrototypeWorkshop::Reset(){
    workshopTime=platformTime=plateTime=gateHeight=0;gateLatched=platePressed=false;
    auto& scene=ECS::SceneECS::GetInstance();
    for(const auto& body:bodies)if(Alive(body.entity)){
        scene.SetPosition(body.entity.entity,body.initial);scene.SetRotation(body.entity.entity,glm::quat(1,0,0,0));
        if(g_PhysicsSystemPtr){g_PhysicsSystemPtr->SetRigidBodyPosition(body.entity.entity,body.initial);
            g_PhysicsSystemPtr->SetRigidBodyOrientation(body.entity.entity,glm::quat(1,0,0,0));
            g_PhysicsSystemPtr->SetLinearVelocity(body.entity.entity,{0,0,0});
            g_PhysicsManager.SetAngularVelocity(g_PhysicsSystemPtr->GetRigidBodyId(body.entity.entity),{0,0,0});}
    }
    for(const auto& child:decorations)if(Alive(child.entity))scene.SetPosition(child.entity.entity,child.initial);
}

void PrototypeWorkshop::Update(float dt){
    if(!std::isfinite(dt)||dt<=0||!g_PhysicsSystemPtr||!enabled)return;
    dt=std::min(dt,.05f);platformTime+=dt;
    if(const auto* crate=Find(crateId)){
        const auto position=BodyPosition(crate->entity.entity);
        platePressed=std::abs(position.x-plate.x)<.55f&&std::abs(position.z-plate.z)<.65f&&
            std::abs(position.y-crate->halfHeight-plate.y)<.2f;
        if(position.y<-5){Reset();return;}
    }else platePressed=false;
    plateTime=platePressed?plateTime+dt:0;
    if(plateTime>=.6f)gateLatched=true;
    if(gateLatched){gateHeight=std::min(3.8f,gateHeight+1.8f*dt);workshopTime+=dt;}
    const float phase=std::fmod(std::max(0.f,workshopTime-3.f),2*liftTravel+2);
    const float height=phase<1?0:(phase<1+liftTravel?phase-1:(phase<2+liftTravel?liftTravel:2+2*liftTravel-phase));
    for(const auto& body:bodies)if(body.kinematic&&Alive(body.entity)){
        auto target=body.initial;
        if(body.sourceId==gateId)target.y+=gateHeight;
        else if(body.sourceId==liftId)target.y+=height;
        else for(const auto& platform:platforms)if(platform.sourceId==body.sourceId){
            const float half=platform.period*.5f,phase=std::fmod(platformTime,platform.period);
            const float blend=phase<half?std::clamp((phase-1)/(half-1),0.f,1.f):1-std::clamp((phase-half-1)/(half-1),0.f,1.f);
            target+=platform.travel*blend;break;
        }
        g_PhysicsSystemPtr->MoveKinematic(body.entity.entity,target,dt);
    }
    SynchronizeDecorations();
}

void PrototypeWorkshop::SynchronizeDecorations(){
    auto& scene=ECS::SceneECS::GetInstance();
    for(const auto& child:decorations)if(Alive(child.entity))if(const auto* parent=Find(child.parentId))
        scene.SetPosition(child.entity.entity,child.initial+BodyPosition(parent->entity.entity)-parent->initial);
}
void PrototypeWorkshop::RestoreGateProgress(bool open){
    if(!enabled||!open)return;
    gateLatched=true;gateHeight=3.8f;
    if(const auto* gate=Find(gateId)){
        auto target=gate->initial;target.y+=gateHeight;
        if(g_PhysicsSystemPtr)g_PhysicsSystemPtr->SetRigidBodyPosition(gate->entity.entity,target);
        ECS::SceneECS::GetInstance().SetPosition(gate->entity.entity,target);
    }
}
float PrototypeWorkshop::LiftHeight()const{
    const auto* lift=Find(liftId);return lift?BodyPosition(lift->entity.entity).y-lift->initial.y:0;
}
}
