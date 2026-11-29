#pragma once
// Shared lightweight 2D projectile data and swept queries. Coordinates use the
// same units/axes as the consuming ECS Transform; no physics body per bullet.
#include "ECS/Types.h"
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <limits>

namespace Gameplay2D {
struct Projectile2DComponent {
    glm::vec2 velocity{0}, previous{0}, collisionOffset{0}, halfSize{0};
    float angle=0;
    float radius=.05f, age=0, lifetime=5;
    int damage=1, team=0, critical=0;
    float repel=0;
    bool through=false;
    ECS::EntityHandle owner{};
};
struct Aabb2D { glm::vec2 center{0}, halfSize{0}; };
inline float SweepPointAabb(glm::vec2 start,glm::vec2 end,const Aabb2D& box,float radius=0) {
    const auto size=box.halfSize+glm::vec2(radius),lo=box.center-size,hi=box.center+size,d=end-start;
    float enter=0,exit=1;
    for(int axis=0;axis<2;++axis){
        if(std::abs(d[axis])<1e-8f){if(start[axis]<lo[axis]||start[axis]>hi[axis])return INFINITY;}
        else {float a=(lo[axis]-start[axis])/d[axis],b=(hi[axis]-start[axis])/d[axis];if(a>b)std::swap(a,b);enter=std::max(enter,a);exit=std::min(exit,b);if(enter>exit)return INFINITY;}
    }
    return enter>=0&&enter<=1?enter:INFINITY;
}
inline float SweepPointCircle(glm::vec2 start,glm::vec2 end,glm::vec2 center,float radius) {
    const auto offset=start-center,delta=end-start;const float c=glm::dot(offset,offset)-radius*radius;
    if(c<=0)return 0;const float a=glm::dot(delta,delta);if(a<1e-12f)return INFINITY;
    const float b=glm::dot(offset,delta),disc=b*b-a*c;if(disc<0)return INFINITY;
    const float t=(-b-std::sqrt(disc))/a;return t>=0&&t<=1?t:INFINITY;
}
inline float SweepObbAabb(glm::vec2 start,glm::vec2 end,glm::vec2 halfSize,float angle,const Aabb2D& box) {
    const glm::vec2 x(std::cos(angle),std::sin(angle)),y(-x.y,x.x),delta=end-start,offset=start-box.center;
    const glm::vec2 axes[4]={{1,0},{0,1},x,y};float enter=0,exit=1;
    for(const auto axis:axes){const float radius=std::abs(axis.x)*box.halfSize.x+std::abs(axis.y)*box.halfSize.y+std::abs(glm::dot(axis,x))*halfSize.x+std::abs(glm::dot(axis,y))*halfSize.y;const float point=glm::dot(offset,axis),speed=glm::dot(delta,axis);
        if(std::abs(speed)<1e-8f){if(std::abs(point)>radius)return INFINITY;}
        else{float a=(-radius-point)/speed,b=(radius-point)/speed;if(a>b)std::swap(a,b);enter=std::max(enter,a);exit=std::min(exit,b);if(enter>exit)return INFINITY;}
    }return enter>=0&&enter<=1?enter:INFINITY;
}
inline glm::vec2 MoveCircleAabbs(glm::vec2 position,float radius,glm::vec2 delta,
                                const Aabb2D* boxes,size_t count) {
    // Axis-separated sweeps keep the character sliding along walls instead of
    // disabling movement when its independent hurt receiver is invulnerable.
    for(int axis=0;axis<2;++axis){glm::vec2 end=position;end[axis]+=delta[axis];float fraction=1;
        for(size_t i=0;i<count;++i){
            // Existing contact at the expanded boundary may move away freely.
            const auto lo=boxes[i].center-boxes[i].halfSize-glm::vec2(radius);
            const auto hi=boxes[i].center+boxes[i].halfSize+glm::vec2(radius);
            if(position[1-axis]<=lo[1-axis]+1e-4f||position[1-axis]>=hi[1-axis]-1e-4f)continue;
            if((position[axis]<=lo[axis]+1e-4f&&delta[axis]<=0)||(position[axis]>=hi[axis]-1e-4f&&delta[axis]>=0))continue;
            const float hit=SweepPointAabb(position,end,boxes[i],radius);
            fraction=std::min(fraction,std::max(0.f,hit-1e-4f));
        }position[axis]+=delta[axis]*fraction;
    }return position;
}
}
