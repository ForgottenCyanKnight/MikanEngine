#include "Core/CharacterMotor3D.h"
#include "Core/PhysicsManager.h"
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/NarrowPhaseQuery.h>
#include <Jolt/Physics/Body/BodyFilter.h>
#include <algorithm>
#include <cmath>

namespace Physics {
struct CharacterMotorGroup {JPH::CharacterVsCharacterCollisionSimple collision;};
namespace {
bool Finite(glm::vec3 p){return std::isfinite(p.x)&&std::isfinite(p.y)&&std::isfinite(p.z);}
glm::vec3 Vec(JPH::Vec3Arg p){return {p.GetX(),p.GetY(),p.GetZ()};}
glm::vec3 Position(JPH::RVec3Arg p){return {float(p.GetX()),float(p.GetY()),float(p.GetZ())};}
JPH::ShapeRefC Shape(float radius,float halfHeight){
    const auto capsule=JPH::CapsuleShapeSettings(halfHeight,radius).Create();if(!capsule.IsValid())return {};
    const auto shifted=JPH::RotatedTranslatedShapeSettings(JPH::Vec3(0,halfHeight+radius,0),JPH::Quat::sIdentity(),capsule.Get().GetPtr()).Create();
    return shifted.IsValid()?shifted.Get():JPH::ShapeRefC{};
}
}
struct CharacterMotor3D::Impl {
    PhysicsManager* world=nullptr;
    std::unique_ptr<JPH::CharacterVirtual> character;
    std::shared_ptr<CharacterMotorGroup> group;
    Settings settings;
    bool crouched=false,swimming=false;
    float surfaceY=0;
};
CharacterMotor3D::CharacterMotor3D():impl(std::make_unique<Impl>()){}
CharacterMotor3D::~CharacterMotor3D(){Shutdown();}
bool CharacterMotor3D::Initialize(PhysicsManager& world,glm::vec3 feet,const Settings& s){
    Shutdown();
    const float values[]={s.radius,s.halfHeight,s.padding,s.maxSlopeDegrees,s.stepUp,s.stepDown,s.jumpSpeed,s.gravityY,
        s.groundAcceleration,s.groundDeceleration,s.airAcceleration,s.crouchedHalfHeight};
    for(float value:values)if(!std::isfinite(value))return false;
    if(!world.physicsSystem||!world.tempAllocator||!Finite(feet)||s.radius<=0||s.halfHeight<=0||s.padding<0||
       s.maxSlopeDegrees<=0||s.maxSlopeDegrees>=90||s.stepUp<0||s.stepDown<0||s.jumpSpeed<0||
       s.groundAcceleration<0||s.groundDeceleration<0||s.airAcceleration<0||s.crouchedHalfHeight<=0||s.crouchedHalfHeight>s.halfHeight)return false;
    auto shape=Shape(s.radius,s.halfHeight);if(!shape)return false;
    JPH::CharacterVirtualSettings settings;settings.mShape=shape;settings.mUp=JPH::Vec3::sAxisY();
    settings.mMaxSlopeAngle=JPH::DegreesToRadians(s.maxSlopeDegrees);settings.mCharacterPadding=s.padding;
    settings.mPredictiveContactDistance=.1f;settings.mMaxCollisionIterations=5;settings.mPenetrationRecoverySpeed=1;
    settings.mInnerBodyLayer=PhysicsManager::MOVING;
    impl->world=&world;impl->settings=s;
    impl->character=std::make_unique<JPH::CharacterVirtual>(&settings,JPH::RVec3(feet.x,feet.y,feet.z),JPH::Quat::sIdentity(),world.physicsSystem);
    if(!world.m_characterGroup)world.m_characterGroup=std::make_shared<CharacterMotorGroup>();
    impl->group=world.m_characterGroup;
    impl->character->SetCharacterVsCharacterCollision(&impl->group->collision);impl->group->collision.Add(impl->character.get());
    world.m_characterMotors.push_back(this);
    Teleport(feet);return true;
}
void CharacterMotor3D::Shutdown(){
    if(impl->character){if(impl->group)impl->group->collision.Remove(impl->character.get());impl->character.reset();}
    if(impl->world)std::erase(impl->world->m_characterMotors,this);
    impl->world=nullptr;impl->group.reset();impl->crouched=impl->swimming=false;
}
void PhysicsManager::ShutdownCharacterMotors(){
    while(!m_characterMotors.empty())m_characterMotors.back()->Shutdown();
    m_characterGroup.reset();
}
bool CharacterMotor3D::IsReady()const{return impl->world&&impl->character&&impl->world->physicsSystem&&impl->world->tempAllocator;}
glm::vec3 CharacterMotor3D::GetPosition()const{return IsReady()?Position(impl->character->GetPosition()):glm::vec3(0);}
glm::vec3 CharacterMotor3D::GetVelocity()const{return IsReady()?Vec(impl->character->GetLinearVelocity()):glm::vec3(0);}
glm::vec3 CharacterMotor3D::GetGroundVelocity()const{return IsReady()?Vec(impl->character->GetGroundVelocity()):glm::vec3(0);}
bool CharacterMotor3D::IsGrounded()const{return IsReady()&&impl->character->IsSupported();}
bool CharacterMotor3D::IsCrouched()const{return impl->crouched;}
float CharacterMotor3D::GetHeight()const{return 2*(impl->settings.radius+(impl->crouched?impl->settings.crouchedHalfHeight:impl->settings.halfHeight));}
void CharacterMotor3D::SetSwimming(bool enabled,float surfaceY){impl->swimming=enabled&&std::isfinite(surfaceY);impl->surfaceY=std::isfinite(surfaceY)?surfaceY:0;}
void CharacterMotor3D::SetVelocity(glm::vec3 v){if(IsReady()&&Finite(v))impl->character->SetLinearVelocity(JPH::Vec3(v.x,v.y,v.z));}
void CharacterMotor3D::Teleport(glm::vec3 feet,bool clearVelocity){
    if(!IsReady()||!Finite(feet))return;auto& world=*impl->world;
    impl->character->SetPosition(JPH::RVec3(feet.x,feet.y,feet.z));if(clearVelocity)impl->character->SetLinearVelocity(JPH::Vec3::sZero());
    impl->character->RefreshContacts(world.physicsSystem->GetDefaultBroadPhaseLayerFilter(PhysicsManager::MOVING),
        world.physicsSystem->GetDefaultLayerFilter(PhysicsManager::MOVING),{}, {},*world.tempAllocator);
}
bool CharacterMotor3D::SetCrouched(bool crouched){
    if(!IsReady())return false;if(crouched==impl->crouched)return true;auto& world=*impl->world;
    auto shape=Shape(impl->settings.radius,crouched?impl->settings.crouchedHalfHeight:impl->settings.halfHeight);if(!shape)return false;
    if(!impl->character->SetShape(shape.GetPtr(),.02f,world.physicsSystem->GetDefaultBroadPhaseLayerFilter(PhysicsManager::MOVING),
        world.physicsSystem->GetDefaultLayerFilter(PhysicsManager::MOVING),{}, {},*world.tempAllocator))return false;
    impl->crouched=crouched;return true;
}
void CharacterMotor3D::Move(glm::vec2 desired,float dt,bool jump){
    if(!IsReady()||!std::isfinite(dt)||dt<=0||!std::isfinite(desired.x)||!std::isfinite(desired.y))return;
    dt=std::min(dt,.05f);auto& world=*impl->world;auto& character=*impl->character;const auto& s=impl->settings;
    auto velocity=character.GetLinearVelocity();const bool supported=character.IsSupported();character.UpdateGroundVelocity();
    const auto groundVelocity=character.GetGroundVelocity();const bool onGround=supported&&velocity.GetY()<=groundVelocity.GetY()+.1f;
    if(onGround&&!impl->swimming){velocity.SetX(velocity.GetX()-groundVelocity.GetX());velocity.SetZ(velocity.GetZ()-groundVelocity.GetZ());}
    if(s.smoothHorizontal&&!impl->swimming){
        const bool input=glm::dot(desired,desired)>.0001f;const bool coasting=!input&&(!onGround||jump);
        if(!coasting){const float acceleration=onGround?(input?s.groundAcceleration:s.groundDeceleration):s.airAcceleration;
            const glm::vec2 delta=desired-glm::vec2(velocity.GetX(),velocity.GetZ());const float length=glm::length(delta);
            const float factor=length>.0001f?std::min(1.f,acceleration*dt/length):1;
            velocity.SetX(velocity.GetX()+delta.x*factor);velocity.SetZ(velocity.GetZ()+delta.y*factor);}
    }else{velocity.SetX(desired.x);velocity.SetZ(desired.y);}
    if(onGround&&!impl->swimming){velocity.SetX(velocity.GetX()+groundVelocity.GetX());velocity.SetZ(velocity.GetZ()+groundVelocity.GetZ());}
    if(impl->swimming)velocity.SetY(std::clamp((impl->surfaceY-.95f-float(character.GetPosition().GetY()))*8.f,-2.f,3.f));
    else if(jump&&supported)velocity.SetY(s.jumpSpeed);
    else if(onGround)velocity.SetY(groundVelocity.GetY()-.1f);
    else velocity.SetY(velocity.GetY()+s.gravityY*dt);
    character.SetLinearVelocity(velocity);
    JPH::CharacterVirtual::ExtendedUpdateSettings update;
    update.mStickToFloorStepDown=JPH::Vec3(0,-(impl->swimming?.2f:s.stepDown),0);
    update.mWalkStairsStepUp=JPH::Vec3(0,impl->swimming?.35f:s.stepUp,0);
    character.ExtendedUpdate(dt,JPH::Vec3(0,impl->swimming?0:s.gravityY,0),update,
        world.physicsSystem->GetDefaultBroadPhaseLayerFilter(PhysicsManager::MOVING),world.physicsSystem->GetDefaultLayerFilter(PhysicsManager::MOVING),{}, {},*world.tempAllocator);
}

float PhysicsManager::CastSolidSphere(const glm::vec3& from,const glm::vec3& to,float radius,JPH::BodyID ignore)const{
    const auto delta=to-from;
    if(!physicsSystem||!Finite(from)||!Finite(to)||!std::isfinite(radius)||radius<=0||glm::dot(delta,delta)<1e-8f)return 1;
    class SolidFilter final:public JPH::IgnoreSingleBodyFilter{
    public:using JPH::IgnoreSingleBodyFilter::IgnoreSingleBodyFilter;
        bool ShouldCollideLocked(const JPH::Body& body)const override{return !body.IsSensor();}
    } filter(ignore);
    JPH::SphereShape sphere(radius);
    const JPH::RShapeCast cast(&sphere,JPH::Vec3::sOne(),JPH::RMat44::sTranslation(JPH::RVec3(from.x,from.y,from.z)),JPH::Vec3(delta.x,delta.y,delta.z));
    JPH::ShapeCastSettings settings;settings.SetBackFaceMode(JPH::EBackFaceMode::CollideWithBackFaces);settings.mReturnDeepestPoint=true;
    JPH::ClosestHitCollisionCollector<JPH::CastShapeCollector> hits;
    physicsSystem->GetNarrowPhaseQuery().CastShape(cast,settings,JPH::RVec3(from.x,from.y,from.z),hits,{}, {},filter);
    return hits.HadHit()?std::clamp(hits.mHit.mFraction,0.f,1.f):1;
}
}
