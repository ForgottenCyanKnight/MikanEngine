#pragma once
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <span>

namespace Gameplay2D {

// Ordered convex vertices may use either winding, including a mirrored shape.
// Coordinates and angles share the consuming Transform's axes/units. The
// polygon stays fixed while the oriented box translates start -> end; return
// the first contact fraction in [0,1], or infinity when the shapes never meet.
inline float SweepObbConvexPolygon(glm::vec2 start,glm::vec2 end,glm::vec2 halfSize,
                                  float angle,std::span<const glm::vec2> polygon) {
    if(polygon.size()<3)return INFINITY;
    float area=0;
    for(size_t i=0;i<polygon.size();++i) {
        const auto a=polygon[i]-polygon.front(),b=polygon[(i+1)%polygon.size()]-polygon.front();
        area+=a.x*b.y-a.y*b.x;
    }
    if(std::abs(area)<1e-8f)return INFINITY;
    halfSize=glm::abs(halfSize);
    const glm::vec2 boxX(std::cos(angle),std::sin(angle)),boxY(-boxX.y,boxX.x),delta=end-start;
    float enter=0,exit=1;
    auto separated=[&](glm::vec2 axis) {
        const float length=glm::length(axis);if(length<1e-8f)return false;axis/=length;
        float lo=INFINITY,hi=-INFINITY;
        for(const auto point:polygon){const float projected=glm::dot(point,axis);lo=std::min(lo,projected);hi=std::max(hi,projected);}
        const float radius=std::abs(glm::dot(axis,boxX))*halfSize.x+std::abs(glm::dot(axis,boxY))*halfSize.y;
        lo-=radius;hi+=radius;
        const float origin=glm::dot(start,axis),speed=glm::dot(delta,axis);
        if(std::abs(speed)<1e-8f)return origin<lo||origin>hi;
        float first=(lo-origin)/speed,last=(hi-origin)/speed;if(first>last)std::swap(first,last);
        enter=std::max(enter,first);exit=std::min(exit,last);return enter>exit;
    };
    if(separated(boxX)||separated(boxY))return INFINITY;
    for(size_t i=0;i<polygon.size();++i) {
        const auto edge=polygon[(i+1)%polygon.size()]-polygon[i];
        if(separated({-edge.y,edge.x}))return INFINITY;
    }
    return enter>=0&&enter<=1?enter:INFINITY;
}

inline bool OverlapObbConvexPolygon(glm::vec2 center,glm::vec2 halfSize,float angle,
                                    std::span<const glm::vec2> polygon) {
    return std::isfinite(SweepObbConvexPolygon(center,center,halfSize,angle,polygon));
}

} // namespace Gameplay2D
