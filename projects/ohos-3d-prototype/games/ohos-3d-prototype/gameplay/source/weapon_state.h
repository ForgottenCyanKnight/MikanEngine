// Portable portions imported from ForgottenCyanKnight/MikanEngine-ohos at 26b899c040728b3ef3fc5af492f3d0b8d270b707.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstring>
namespace gameplay {
struct WeaponButton { float x,y,r; };
inline WeaponButton PistolButton(int index,float w,float h) {
    const float mn=std::min(w,h);
    if(index==0)return {w*.5f,h-mn*.085f,mn*.048f};
    return {w-mn*(.68f-.18f*index),h-mn*.61f,mn*.052f};
}
inline WeaponButton ActionButton(int index,float w,float h) {
    const float mn=std::min(w,h);
    const float attackX=w-mn*.17f,attackY=h-mn*.16f;
    if(index==0)return {attackX,attackY,mn*.090f};
    // Jump above, sprint upper-left, crouch lower-left. Equal orbit radius
    // and 50-degree spacing keep all three secondary actions equally near.
    const float angleDegrees[3]={-90.f,-140.f,-190.f};
    const float angle=angleDegrees[index-1]*.01745329252f;
    const float orbit=mn*.22f;
    return {attackX+std::cos(angle)*orbit,attackY+std::sin(angle)*orbit,mn*.055f};
}
inline int HitPistolButton(float x,float y,float w,float h,bool equipped,bool available=true) {
    if(!available)return -1;
    for(int i=0;i<(equipped?4:1);++i) {
        auto b=PistolButton(i,w,h);float dx=x-b.x,dy=y-b.y;
        if(dx*dx+dy*dy<=b.r*b.r)return i;
    }
    return -1;
}
inline WeaponButton PotionButton(float w,float h){float mn=std::min(w,h);return {w*.5f+mn*.12f,h-mn*.085f,mn*.048f};}
// Bottom-centre quickbar: melee, ranged, potion. Shared draw/hit geometry.
inline WeaponButton SwordButton(float w,float h) {
    const float mn=std::min(w,h);return {w*.5f-mn*.12f,h-mn*.085f,mn*.048f};
}
inline bool HitSwordButton(float x,float y,float w,float h) {
    auto b=SwordButton(w,h);float dx=x-b.x,dy=y-b.y;
    return dx*dx+dy*dy<=b.r*b.r;
}
inline bool HitPotionButton(float x,float y,float w,float h){auto b=PotionButton(w,h);return (x-b.x)*(x-b.x)+(y-b.y)*(y-b.y)<=b.r*b.r;}
// Chest interaction prompt (wide capsule, bottom-centre).  The renderer only
// shows it near a closed chest; touch claims the press only while active.
inline bool HitChestButton(float x,float y,float w,float h){
    float mn=std::min(w,h);
    return std::fabs(x-w*.5f)<=mn*.14f && std::fabs(y-(h-mn*.36f))<=mn*.055f;
}
struct PistolState {
    static constexpr int capacity=12;
    bool equipped=false,aiming=false,pendingFire=false,fired=false,hit=false,reloading=false,pendingReload=false;
    int ammo=capacity;
    // Reserve magazines bought from the shop; a reload consumes from here and
    // may end partially filled once the reserve runs dry.
    int reserve=24;
    float cooldown=0,shotAge=10,hitFlash=0,reloadAge=0,reloadDuration=1.6666667f;
    void Reset(){*this=PistolState{};}
    void Holster(){equipped=aiming=pendingFire=pendingReload=reloading=false;shotAge=10;reloadAge=0;}
    void Button(int i){
        if(i==0){if(equipped)Holster();else equipped=true;}
        else if(equipped && i==1 && !reloading)aiming=!aiming;
        else if(equipped && i==2)pendingFire=true;
        else if(equipped && i==3)pendingReload=true;
    }
    void Tick(float dt,bool allowed){
        cooldown=std::max(0.f,cooldown-dt);shotAge+=dt;hitFlash=std::max(0.f,hitFlash-dt);fired=hit=false;
        if(!equipped){pendingFire=pendingReload=false;return;}
        if(!reloading && allowed && ammo<capacity && reserve>0 && (pendingReload || (ammo==0 && shotAge>=.30f))){reloading=true;reloadAge=0;shotAge=10;}
        pendingReload=false;
        if(reloading){if(allowed)reloadAge+=dt;if(reloadAge>=reloadDuration){int need=capacity-ammo;int take=need<reserve?need:reserve;ammo+=take;reserve-=take;reloading=false;reloadAge=0;}pendingFire=false;return;}
        if(pendingFire && allowed && cooldown<=0 && ammo>0){--ammo;fired=true;cooldown=.35f;shotAge=0;}
        pendingFire=false;
    }
};
inline void WeaponMultiply(const float* a,const float* b,float* out) {
    float t[16]{};for(int c=0;c<4;++c)for(int row=0;row<4;++row)
        for(int k=0;k<4;++k)t[c*4+row]+=a[k*4+row]*b[c*4+k];
    std::memcpy(out,t,sizeof(t));
}
inline void PistolMount(const float* player,const float* normalise,const float* hand,float* out) {
    float pose[16],world[16];WeaponMultiply(normalise,hand,pose);
    // Preserve the hand position, removing inherited rig scale from the grip.
    for(int c=0;c<3;++c){float n=std::sqrt(pose[c*4]*pose[c*4]+pose[c*4+1]*pose[c*4+1]+pose[c*4+2]*pose[c*4+2]);
        if(n>1e-6f)for(int row=0;row<3;++row)pose[c*4+row]/=n;}
    // Calibrated from DEF-hand.R in Pistol_Aim_Neutral. +X barrel -> +Z forward.
    const float mount[16]={0.029999288f,0.982385913f,-0.184439476f,0.000000000f,-0.041918582f,0.185596763f,0.981731483f,0.000000000f,0.998670554f,-0.021720015f,0.046747986f,0.000000000f,0.000813600f,0.096766587f,0.027578364f,1.000000000f};
    WeaponMultiply(pose,mount,world);
    for(int c=0;c<3;++c)for(int row=0;row<3;++row)world[c*4+row]*=.18f;
    WeaponMultiply(player,world,out);
}
// Melee sword: the shared melee pipeline (attack button -> AnimState::Attack
// -> damage within reach) drives the swing; this state only tracks whether
// the blade is currently drawn in the right hand.
struct SwordState {
    bool drawn=false;
    void Holster(){drawn=false;}
};
inline void SwordMount(const float* player,const float* normalise,const float* hand,float* out) {
    float pose[16],world[16];WeaponMultiply(normalise,hand,pose);
    // Preserve the hand position, removing inherited rig scale from the grip.
    for(int c=0;c<3;++c){float n=std::sqrt(pose[c*4]*pose[c*4]+pose[c*4+1]*pose[c*4+1]+pose[c*4+2]*pose[c*4+2]);
        if(n>1e-6f)for(int row=0;row<3;++row)pose[c*4+row]/=n;}
    // The glTF node rotation is baked into static vertices: blade +Y.
    // The normalised wood grip is (0,-.675,0). Map blade +Y to hand +X
    // and align the grip with this rig's calibrated palm, not the wrist.
    const float mount[16]={0.f,0.f,-1.f,0.f, 1.f,0.f,0.f,0.f, 0.f,-1.f,0.f,0.f,
        0.2235636f,0.096766587f,0.027578364f,1.f};
    WeaponMultiply(pose,mount,world);
    for(int c=0;c<3;++c)for(int row=0;row<3;++row)world[c*4+row]*=.33f;
    WeaponMultiply(player,world,out);
}
// Ray versus the actual vertical character capsule, returns nearest positive t.
inline float RaySphere(float ox,float oy,float oz,float dx,float dy,float dz,
    float cx,float cy,float cz,float radius,float limit) {
    float x=ox-cx,y=oy-cy,z=oz-cz,b=x*dx+y*dy+z*dz,c=x*x+y*y+z*z-radius*radius;
    float disc=b*b-c;if(disc<0)return limit;
    float t=-b-std::sqrt(disc);if(t<0)t=-b+std::sqrt(disc);
    return t>=0 && t<limit?t:limit;
}
inline float RayEnemy(float ox,float oy,float oz,float dx,float dy,float dz,
    float x,float visualY,float z,float limit=60.f) {
    const float radius=.35f, lo=visualY-.96f+radius, hi=visualY+.92f-radius;
    float best=RaySphere(ox,oy,oz,dx,dy,dz,x,lo,z,radius,limit);
    best=RaySphere(ox,oy,oz,dx,dy,dz,x,hi,z,radius,best);
    float a=dx*dx+dz*dz,b=(ox-x)*dx+(oz-z)*dz,c=(ox-x)*(ox-x)+(oz-z)*(oz-z)-radius*radius;
    float disc=b*b-a*c;
    if(a>1e-8f && disc>=0){for(int i=0;i<2;++i){float t=(-b+(i?1.f:-1.f)*std::sqrt(disc))/a;
        float y=oy+t*dy;if(t>=0 && t<best && y>=lo && y<=hi)best=t;}}
    return best;
}
}
