#include "Core/CharacterMotor3D.h"
#include "Core/PhysicsManager.h"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
void Need(bool value,const char* message){if(!value)throw std::runtime_error(message);}
JPH::BodyID Box(Physics::PhysicsManager& world,glm::vec3 position,glm::vec3 size,bool sensor=false){
    Physics::PhysicsManager::RigidBodyInfo info;info.type=Physics::PhysicsManager::RigidBodyInfo::Type::Static;
    info.position=position;info.size=size;info.restitution=0;info.isTrigger=sensor;return world.CreateRigidBody(info);
}
void Advance(Physics::PhysicsManager& world,Physics::CharacterMotor3D& motor,int frames,glm::vec2 velocity={0,0}){
    for(int i=0;i<frames;++i){world.Update(1.f/60);motor.Move(velocity,1.f/60);}
}
}
int main()try{
    Physics::PhysicsManager world;world.Initialize();world.SetFixedTimeStep(1.f/60);
    Need(!Box(world,{0,-.1f,0},{20,.2f,20}).IsInvalid(),"Floor creation failed");
    Physics::CharacterMotor3D motor;Need(motor.Initialize(world,{0,1,0}),"Motor creation failed");
    Advance(world,motor,120);Need(motor.IsGrounded()&&std::abs(motor.GetPosition().y)<.07f,"Capsule did not settle at foot-space floor");
    Advance(world,motor,60,{1.3f,0});Need(motor.GetPosition().x>1.1f,"Ground movement failed");
    const float before= motor.GetPosition().x;motor.Move({1.3f,0},1.f/60,true);
    Advance(world,motor,12);Need(motor.GetPosition().y>.4f&&motor.GetPosition().x>before+.15f,"Jump lost its takeoff momentum");
    Advance(world,motor,100);Need(motor.IsGrounded(),"Jump failed to land");
    const auto step=Box(world,{2,.1f,-3},{.7f,.2f,2});Need(!step.IsInvalid(),"Step creation failed");
    motor.Teleport({1,0,-3});float highest=0;
    for(int i=0;i<90;++i){Advance(world,motor,1,{1.3f,0});highest=std::max(highest,motor.GetPosition().y);}
    Need(highest>.13f&&motor.GetPosition().x>2.5f,"Character did not climb the .2m stair");
    const auto wall=Box(world,{2.5f,1,0},{.2f,3,2});const auto trigger=Box(world,{.8f,1,0},{.1f,2,2},true);
    Need(!wall.IsInvalid()&&!trigger.IsInvalid(),"Query fixtures failed");
    const float ray=world.CastSolidRay({0,1,0},{4,1,0}),sphere=world.CastSolidSphere({0,1,0},{4,1,0},.24f);
    Need(ray>.5f&&ray<.7f&&sphere>.4f&&sphere<ray-.04f,"Camera sphere sweep missed wall or collided with a sensor");
    Need(world.CastSolidSphere({0,1,0},{4,1,0},0)==1,"Invalid sphere radius accepted");
    Need(motor.SetCrouched(true),"Crouch failed");motor.Teleport({0,.02f,0});
    const auto ceiling=Box(world,{0,1.55f,0},{2,.2f,2});Need(!ceiling.IsInvalid(),"Ceiling creation failed");
    Advance(world,motor,5);Need(!motor.SetCrouched(false),"Standing up penetrated low ceiling");
    motor.Teleport({-4,.02f,0});Need(motor.SetCrouched(false),"Standing remained blocked after leaving ceiling");
    motor.Teleport({-1,0,4});Physics::CharacterMotor3D other;Need(other.Initialize(world,{1,0,4}),"Second motor failed");
    for(int i=0;i<100;++i){world.Update(1.f/60);motor.Move({1.3f,0},1.f/60);other.Move({-1.3f,0},1.f/60);}
    Need(other.GetPosition().x-motor.GetPosition().x>.6f,"Shared virtual characters passed through each other");
    world.Shutdown();Need(!motor.IsReady()&&!other.IsReady(),"World shutdown left live character pointers");
    world.Initialize();Need(motor.Initialize(world,{0,0,0}),"Motor failed after world restart");world.Shutdown();
    std::cout<<"PASS: swept feet capsule, ground support, jump momentum, stairs, solid sphere camera query, crouch clearance, character collision and lifetime\n";
    return 0;
}catch(const std::exception& e){std::cerr<<"FAIL: "<<e.what()<<'\n';return 1;}
