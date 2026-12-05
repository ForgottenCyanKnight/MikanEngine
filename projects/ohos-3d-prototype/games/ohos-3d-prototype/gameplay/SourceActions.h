#pragma once
// Logic port of vulkan_sdl.cpp state machines and weapon_gameplay.h at the
// source-lock.json revision; no rendering or platform runtime is imported.
#include "SourceGameplay.h"
#include <array>
#include <cstring>
#include <optional>

namespace ohos_port {
enum class BodyAction {Idle,Walk,Sprint,Crouch,SwimIdle,SwimForward,Attack,JumpStart,JumpLoop,JumpLand,Hit,Death};
struct PlayerActionInput {
    bool alive=true,hitLocked=false,swimming=false,moving=false,sprinting=false,crouching=false;
    bool attackAccepted=false,jumpPressed=false,swordDrawn=false;
    float attackDuration=.8666667f;
};
struct SourcePlayerActions {
    BodyAction state=BodyAction::Idle;
    float stateAge=0,clipTime=0;
    unsigned revision=0;
    bool swordAttack=false;
    void Reset(){const auto next=revision+1;*this={};revision=next;}
    static BodyAction Grounded(const PlayerActionInput& in){
        if(in.swimming)return in.moving?BodyAction::SwimForward:BodyAction::SwimIdle;
        if(in.crouching)return BodyAction::Crouch;
        return !in.moving?BodyAction::Idle:(in.sprinting?BodyAction::Sprint:BodyAction::Walk);
    }
    bool Jumping()const{return state==BodyAction::JumpStart||state==BodyAction::JumpLoop||state==BodyAction::JumpLand;}
    void Enter(BodyAction next,bool restart=false){
        if(state==next&&!restart)return;
        state=next;stateAge=clipTime=0;++revision;
    }
    void Tick(float dt,const PlayerActionInput& in){
        if(!std::isfinite(dt)||dt<=0)return;
        dt=std::min(dt,.1f);stateAge+=dt;clipTime+=dt;
        if(!in.alive){Enter(BodyAction::Death);return;}
        if(in.hitLocked){Enter(BodyAction::Hit);return;}
        if(in.swimming){Enter(Grounded(in));return;}
        if(state==BodyAction::SwimIdle||state==BodyAction::SwimForward)Enter(Grounded(in));
        if(in.attackAccepted){swordAttack=in.swordDrawn;Enter(BodyAction::Attack,true);}
        if(in.jumpPressed&&state==Grounded(in))Enter(BodyAction::JumpStart);
        if(state==BodyAction::Idle||state==BodyAction::Walk||state==BodyAction::Sprint||state==BodyAction::Crouch)Enter(Grounded(in));
        switch(state){
        case BodyAction::Attack:if(stateAge>=in.attackDuration)Enter(Grounded(in));break;
        case BodyAction::JumpStart:if(stateAge>=.35f)Enter(BodyAction::JumpLoop);break;
        case BodyAction::JumpLoop:if(stateAge>=.5f)Enter(BodyAction::JumpLand);break;
        case BodyAction::JumpLand:if(stateAge>=.45f)Enter(Grounded(in));break;
        case BodyAction::Hit:Enter(Grounded(in));break;
        default:break;
        }
    }
    const char* Clip()const{
        switch(state){
        case BodyAction::Walk:return "Walk_Loop";case BodyAction::Sprint:return "Sprint_Loop";
        case BodyAction::Crouch:return "Crouch_Idle_Loop";case BodyAction::SwimIdle:return "Swim_Idle_Loop";
        case BodyAction::SwimForward:return "Swim_Fwd_Loop";case BodyAction::Attack:return swordAttack?"Sword_Attack":"Punch_Jab";
        case BodyAction::JumpStart:return "Jump_Start";case BodyAction::JumpLoop:return "Jump_Loop";
        case BodyAction::JumpLand:return "Jump_Land";case BodyAction::Hit:return "Hit_Chest";
        case BodyAction::Death:return "Death01";default:return "Idle_Loop";
        }
    }
    bool Loop()const{
        return state!=BodyAction::Attack&&state!=BodyAction::JumpStart&&state!=BodyAction::JumpLand&&state!=BodyAction::Hit&&state!=BodyAction::Death;
    }
    float Transition()const{
        using T=animation::Transition;
        switch(state){
        case BodyAction::Crouch:return animation::Duration(T::Crouch);
        case BodyAction::SwimIdle:case BodyAction::SwimForward:return animation::Duration(T::Swim);
        case BodyAction::JumpStart:case BodyAction::JumpLoop:case BodyAction::JumpLand:return animation::Duration(T::Jump);
        case BodyAction::Attack:return animation::Duration(T::Attack);case BodyAction::Hit:return animation::Duration(T::Hit);
        case BodyAction::Death:return animation::Duration(T::Death);default:return animation::Duration(T::Locomotion);
        }
    }
};
struct WeaponPose {
    const char* primary=nullptr;
    float time=0;
    const char* secondary=nullptr;
    float secondaryWeight=0,transition=.14f;
};
inline WeaponPose SourceWeaponPose(const SourcePlayerActions& body,const PlayerActionInput& input,const gameplay::PistolState& pistol,const gameplay::SwordState& sword,float pitch){
    WeaponPose pose;
    if(!input.alive||input.hitLocked||input.swimming)return pose;
    if(pistol.equipped){
        if(pistol.reloading){pose.primary="Pistol_Reload";pose.time=std::min(pistol.reloadAge,pistol.reloadDuration);pose.transition=.07f;}
        else if(pistol.shotAge<.30f){pose.primary="Pistol_Shoot";pose.time=pistol.shotAge;if(pistol.fired)pose.transition=.035f;}
        else if(!pistol.aiming)pose.primary="Pistol_Idle_Loop";
        else{pose.primary="Pistol_Aim_Neutral";pose.secondary=pitch>=0?"Pistol_Aim_Down":"Pistol_Aim_Up";pose.secondaryWeight=std::min(1.f,std::abs(pitch));}
    }else if(sword.drawn&&!body.Jumping()&&body.state!=BodyAction::Attack)pose.primary="Sword_Idle";
    return pose;
}

struct SourceSettings {
    bool debug=false,bloom=true,glass=true,fxaa=true,wireframe=false,fsr2=false;
    int sensitivityIndex=1,resolutionIndex=0,opacityIndex=1,shadowQuality=2;
    static constexpr float Sensitivities[3]={.5f,1,2},Scales[4]={1,.75f,.5f,.25f},Opacities[5]={1,.8f,.6f,.4f,.2f};
    float Sensitivity()const{return Sensitivities[sensitivityIndex];}
    float RenderScale()const{return Scales[resolutionIndex];}
    float UiOpacity()const{return Opacities[opacityIndex];}
    unsigned ShadowResolution()const{return shadowQuality==1?1024:(shadowQuality==3?4096:2048);}
    bool Shadows()const{return shadowQuality!=0;}
    // Returns true when render-target dimensions/quality changed.
    bool Cycle(int sourceIndex){
        switch(sourceIndex){
        case 1:debug=!debug;break;case 2:sensitivityIndex=(sensitivityIndex+1)%3;break;
        case 3:bloom=!bloom;break;case 4:resolutionIndex=(resolutionIndex+1)%4;return true;
        case 5:opacityIndex=(opacityIndex+1)%5;break;case 6:shadowQuality=(shadowQuality+1)%4;return true;
        case 7:glass=!glass;break;case 8:fxaa=!fxaa;break;case 11:wireframe=!wireframe;break;
        case 12:fsr2=!fsr2;break;
        default:break;
        }
        return false;
    }
};

struct SourceWorldActions {
    bool chestOpened=false;
    void Reset(){chestOpened=false;}
    static bool ChestNear(Vec3 player,Vec3 chest){const float dx=chest.x-player.x,dz=chest.z-player.z;return dx*dx+dz*dz<=2.2f*2.2f;}
    bool OpenChest(Vec3 player,const std::optional<Vec3>& chest,int& gold){
        if(chestOpened||!chest||!ChestNear(player,*chest))return false;
        chestOpened=true;gold+=100;return true;
    }
    static bool PortalTriggered(Vec3 player,Vec3 portal,float radius){
        const float dx=player.x-portal.x,dz=player.z-portal.z;
        return dx*dx+dz*dz<=radius*radius&&std::abs(player.y-portal.y)<=1.5f;
    }
    static bool PortalHint(Vec3 player,Vec3 portal){const float dx=player.x-portal.x,dz=player.z-portal.z;return dx*dx+dz*dz<64;}
};

struct GunfireParticle {Vec3 position{};float radius=0;Vec3 radiance{};bool visible=false;};
// Exact seven-particle muzzle burst from shaders/scene_water.frag. A host
// renderer still depth-tests the particles against the opaque scene.
inline std::array<GunfireParticle,7> SourceGunfireParticles(Vec3 origin,float age){
    std::array<GunfireParticle,7> particles{};
    if(!std::isfinite(age)||age<0||age>.18f)return particles;
    for(int i=0;i<7;++i){auto& particle=particles[i];const float seed=float(i);
        if(i==0&&age>.055f)continue;
        const Vec3 velocity{std::sin(seed*13.1f),std::cos(seed*7.7f)*.6f+.6f,std::sin(seed*5.3f+1.7f)};
        particle.position={origin.x+velocity.x*age*2.2f,origin.y+velocity.y*age*2.2f,origin.z+velocity.z*age*2.2f};
        particle.radius=i==0?.055f+(.014f-.055f)*std::clamp(age/.055f,0.f,1.f):.009f;
        const float intensity=18*(1-age/.18f);particle.radiance={intensity,.48f*intensity,.10f*intensity};particle.visible=true;
    }
    return particles;
}

// Original follow rig: a delayed, exponential focus follows the character,
// retracts through the existing shared obstruction helper, and retains the
// same requested distance while aiming. Center denotes the render origin.
struct SourceFollowCamera {
    float yaw=0,pitch=0,distance=2.8f;
    camera::Vec3 follow{};
    camera::ObstructionCamera obstruction;
    void Reset(Vec3 center,bool parkour=false){
        yaw=0;pitch=parkour?.38f:0;distance=parkour?4.2f:2.8f;
        follow={center.x,center.y+.72f,center.z};obstruction.Reset();
    }
    void Look(float dx,float dy,float zoomPixels,float sensitivity=1){
        yaw+=dx*.0055f*sensitivity;pitch=std::clamp(pitch+dy*.0055f*sensitivity,-1.35f,1.35f);
        distance=std::clamp(distance-zoomPixels*.004f,1.2f,6.f);
    }
    Vec3 ViewDirection()const{return {std::sin(yaw)*std::cos(pitch),-std::sin(pitch),-std::cos(yaw)*std::cos(pitch)};}
    template<class Sweep>
    camera::Placement Resolve(Vec3 center,bool alive,bool aiming,bool gameplay,bool menu,float dt,
                              float nearPlane,float fov,float aspect,Sweep sweep){
        dt=std::isfinite(dt)?std::clamp(dt,0.f,.1f):0;
        if(menu)yaw+=dt*.12f;
        if(!alive)follow.y+=(center.y-.4f-follow.y)*(1-std::exp(-5*dt));
        const float offset=aiming?.55f:0;
        const camera::Vec3 desired{follow.x+std::cos(yaw)*offset,follow.y+(aiming?.25f:0),follow.z+std::sin(yaw)*offset};
        const auto view=ViewDirection();const camera::Vec3 backward{-view.x,-view.y,-view.z};
        camera::Placement placement;placement.focus=desired;placement.distance=distance;
        placement.eye={desired.x+backward.x*distance,desired.y+backward.y*distance,desired.z+backward.z*distance};
        if(!menu)placement=obstruction.Resolve({center.x,center.y+(alive?.72f:-.4f)+(aiming?.25f:0),center.z},desired,backward,distance,camera::CollisionRadius(nearPlane,fov,aspect),dt,sweep);
        if(gameplay&&alive){const float blend=1-std::exp(-8*dt);
            follow.x+=(center.x-follow.x)*blend;follow.y+=(center.y+.72f-follow.y)*blend;follow.z+=(center.z-follow.z)*blend;
        }
        return placement;
    }
};

struct CourseGuide {
    bool workshop=false,gateOpen=false,swimming=false;
    Vec3 player{},plate{},poolCenter{},poolHalfExtents{};
};
inline const char* SourceWorkshopGuide(const ParkourCourse& course,const CourseGuide& state){
    if(!state.workshop)return "";
    if(!course.enabled||course.checkpoints.size()<5)return !state.gateOpen?"1  PUSH CRATE ONTO THE GOLD PLATE":(state.player.y>4.5f?"3  UPPER DECK - RETURN GATE AHEAD":"2  GATE OPEN - BOARD THE LIFT");
    const auto& points=course.checkpoints;
    return state.player.z>points[1].spawn.z+2?"1  JUMP THE THREE STATIC BRICKS":
        (state.player.z>points[2].spawn.z+2?"2  TIME THE FORWARD MOVING PLATFORM":
        (state.player.z>state.plate.z+9?"3  CROSS THE THREE SIDE-MOVING BRICKS":
        (!state.gateOpen?"4  PUSH CRATE ONTO THE GOLD PLATE":
        (state.player.y<points[4].spawn.y-.3f?"5  RIDE LIFT TO THE UPPER DECK":
        (state.player.z>state.poolCenter.z+state.poolHalfExtents.z?"6  ENTER THE POOL AND SWIM":
        (state.swimming?"7  SWIM TO THE EXIT STAIRS":"8  FINISH - CLAIM 100 GOLD"))))));
}
} // namespace ohos_port
