#pragma once
#include <glm/glm.hpp>
#include <algorithm>

namespace Gameplay2D {
// A receiver is independent of the solid body. Disabling damage reception must
// not make the character walk through walls during its invulnerability period.
struct Hurtbox2DComponent {
    glm::vec2 offset{0},halfSize{.25f};
    float radius=0;
    int team=0;
    bool enabled=true;
};
struct HealthArmor2DComponent {
    int hp=1,maxHp=1,armor=0,maxArmor=0,energy=0,maxEnergy=0;
    float invulnerable=0,invulnerabilityDuration=0,armorDelay=2,armorInterval=.4f,armorClock=0;
    bool reloading=false;
};
inline bool ReceiveDamage(HealthArmor2DComponent& target,int damage) {
    if(target.hp<=0||target.invulnerable>0||damage<=0)return false;
    target.armorClock=0;target.reloading=false;
    const int absorbed=std::min(target.armor,damage);target.armor-=absorbed;
    target.hp=std::max(0,target.hp-(damage-absorbed));
    if(target.hp>0)target.invulnerable=target.invulnerabilityDuration;
    return true;
}
inline void AdvanceHealth(HealthArmor2DComponent& target,float dt) {
    target.invulnerable=std::max(0.f,target.invulnerable-dt);
    if(target.hp<=0||target.armor>=target.maxArmor)return;
    target.armorClock+=dt;
    if(!target.reloading){if(target.armorClock>=target.armorDelay){target.reloading=true;target.armorClock=0;}}
    else if(target.armorClock>=target.armorInterval){target.armor=std::min(target.maxArmor,target.armor+1);target.armorClock=0;}
}
}
