#include "Gameplay2D/ConvexQuery2D.h"
#include "Gameplay2D/Projectile2D.h"
#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <iostream>
#include <vector>

namespace {
glm::vec2 Transform(glm::vec2 point,float angle,glm::vec2 scale,glm::vec2 offset) {
    point*=scale;const float c=std::cos(angle),s=std::sin(angle);
    return offset+glm::vec2(c*point.x-s*point.y,s*point.x+c*point.y);
}
}
int main() {
    using namespace Gameplay2D;
    const std::array<glm::vec2,4> thinWall={glm::vec2(-.1f,-3),{.1f,-3},{.1f,3},{-.1f,3}};
    const float hit=SweepObbConvexPolygon({-10,0},{10,0},{.4f,.3f},0,thinWall);
    assert(std::abs(hit-.475f)<1e-5f);
    assert(OverlapObbConvexPolygon({0,0},{.4f,.3f},0,thinWall));
    assert(!OverlapObbConvexPolygon({-.6f,0},{.4f,.3f},0,thinWall));

    // A bounding rectangle would incorrectly include this empty triangle corner.
    const std::array<glm::vec2,3> triangle={glm::vec2(0,0),{2,0},{0,2}};
    assert(!OverlapObbConvexPolygon({1.8f,1.8f},{.1f,.1f},0,triangle));
    assert(OverlapObbConvexPolygon({.4f,.4f},{.1f,.1f},.7f,triangle));

    const std::array<glm::vec2,6> source={glm::vec2(.3610903621f,1.0268243551f),
        {-.5407338142f,1.2945594788f},{-.5355521441f,-1.4461975098f},
        {.3135263324f,-1.2375400066f},{1.0111422539f,-.6472727656f},{.9525778294f,.4791374207f}};
    const float original=SweepObbConvexPolygon({-5,0},{5,0},{.04f,.02f},0,source);
    assert(std::isfinite(original));
    for(const float mirror:{1.f,-1.f}) {
        constexpr float angle=.71f;const glm::vec2 scale{1.5f*mirror,1.5f},offset{41,-19};
        std::vector<glm::vec2> polygon;
        for(const auto point:source)polygon.push_back(Transform(point,angle,scale,offset));
        const auto start=Transform({-5,0},angle,scale,offset),end=Transform({5,0},angle,scale,offset);
        const float rotated=SweepObbConvexPolygon(start,end,{.06f,.03f},angle,polygon);
        assert(std::abs(rotated-original)<1e-5f);
        std::reverse(polygon.begin(),polygon.end());
        assert(std::abs(SweepObbConvexPolygon(start,end,{.06f,.03f},angle,polygon)-rotated)<1e-5f);
    }

    // Swept contacts can be compared with wall/body fractions, so a sword
    // beyond an earlier wall cannot cancel a projectile through that wall.
    const float earlierWall=SweepObbAabb({-10,0},{10,0},{.4f,.3f},0,{{-5,0},{.1f,3}});
    assert(earlierWall<hit&&std::min(hit,earlierWall)==earlierWall);
    const std::array<glm::vec2,3> degenerate={glm::vec2(0,0),{1,1},{2,2}};
    assert(!std::isfinite(SweepObbConvexPolygon({-1,0},{1,0},{.1f,.1f},0,degenerate)));
    std::cout<<"Convex SAT: exact corners, mirrored/rotated source polygon, continuous hits and contact ordering passed\n";
}
