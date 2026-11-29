#include "Core/PhysicsManager.h"
#include <cmath>
#include <iostream>
#include <stdexcept>
void Check(bool value,const char* message){if(!value)throw std::runtime_error(message);}
int main(){
    Physics::PhysicsManager first;first.Initialize();first.SetFixedTimeStep(.02f);
    Check(!first.SetFixedTimeStep(0)&&!first.SetFixedTimeStep(NAN),"Invalid fixed-step accepted");
    Physics::PhysicsManager::RigidBodyInfo dynamic;dynamic.position={0,3,2};dynamic.size={.2f,.2f,.2f};dynamic.restitution=0;dynamic.allowedDOFs=JPH::EAllowedDOFs::TranslationX|JPH::EAllowedDOFs::TranslationY;
    auto body=first.CreateRigidBody(dynamic);Check(!body.IsInvalid(),"Could not create dynamic body");
    {
        Physics::PhysicsManager second;second.Initialize();auto other=second.CreateRigidBody(dynamic);Check(!other.IsInvalid(),"Second world failed");second.Update(.02f);second.Shutdown();second.Shutdown();
    }
    // Destroying an independent world must not unregister types used by first.
    auto floor=dynamic;floor.type=Physics::PhysicsManager::RigidBodyInfo::Type::Static;floor.position={0,-.1f,2};floor.size={4,.2f,4};auto ground=first.CreateRigidBody(floor);Check(!ground.IsInvalid(),"Type factory was released while a world remained");
    first.SetLinearVelocity(body,{0,0,5});for(int i=0;i<100;i++)first.Update(.02f);
    const auto p=first.GetRigidBodyPosition(body);std::cout<<"settled position "<<p.x<<","<<p.y<<","<<p.z<<std::endl;Check(std::abs(p.z-2)<.0001f,"XY body escaped its locked plane");Check(std::abs(p.y-.1f)<.025f,"Body did not settle within Jolt's contact slop at original-height ground");
    Check(first.CastSolidRay({1,1,2},{1,-1,2},body)<1,"Solid ray missed floor");
    first.Shutdown();first.Initialize();Check(!first.CreateRigidBody(dynamic).IsInvalid(),"Jolt types could not be reacquired");first.Shutdown();
    std::cout<<"Independent Jolt worlds, shutdown/restart, 50Hz and planar constraints passed\n";
}
