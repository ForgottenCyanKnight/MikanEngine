#include "Gameplay2D/StaticAabbIndex2D.h"
#include <cassert>
#include <iostream>
#include <random>

namespace {
using namespace Gameplay2D;
bool Near(float a,float b){return (!std::isfinite(a)&&!std::isfinite(b))||std::abs(a-b)<1e-5f;}
bool Overlaps(const Aabb2D& box,glm::vec2 lo,glm::vec2 hi) {
    const auto a=box.center-box.halfSize,b=box.center+box.halfSize;
    return b.x>=lo.x&&b.y>=lo.y&&a.x<=hi.x&&a.y<=hi.y;
}
}
int main() {
    using namespace Gameplay2D;
    std::vector<Aabb2D> boxes;
    for(float roomX:{0.f,41.f,82.f})for(int i=-8;i<=8;++i) {
        boxes.push_back({{roomX+i,-8},{.5f,.5f}});boxes.push_back({{roomX+i,8},{.5f,.5f}});
        boxes.push_back({{roomX-8,float(i)},{.5f,.5f}});boxes.push_back({{roomX+8,float(i)},{.5f,.5f}});
    }
    for(int x=9;x<=73;++x)for(float y:{-3.f,3.f})boxes.push_back({{float(x),y},{.5f,.5f}});
    boxes.push_back({{-4,-4},{.125f,2}});boxes.push_back({{74,.5f},{.5f,2.5f}});
    StaticAabbIndex2D index;index.Build(boxes,4);
    assert(index.BoxCount()==boxes.size()&&index.CellCount()>0);
    std::vector<uint32_t> ids,brute;
    std::vector<Aabb2D> candidates;
    std::mt19937 random(619);
    auto real=[&](float lo,float hi){return std::uniform_real_distribution<float>(lo,hi)(random);};
    size_t queried=0,totalCandidates=0;
    for(int query=0;query<5000;++query) {
        const glm::vec2 start(real(-12,95),real(-12,12)),end=start+glm::vec2(real(-8,8),real(-8,8));
        const glm::vec2 half(real(.01f,.8f),real(.01f,.8f));const float angle=real(-3.14159f,3.14159f);
        const glm::vec2 extent(std::abs(std::cos(angle))*half.x+std::abs(std::sin(angle))*half.y,
                               std::abs(std::sin(angle))*half.x+std::abs(std::cos(angle))*half.y);
        const auto lo=glm::min(start,end)-extent,hi=glm::max(start,end)+extent;
        index.QueryBounds(lo,hi,ids);brute.clear();
        for(uint32_t i=0;i<boxes.size();++i)if(Overlaps(boxes[i],lo,hi))brute.push_back(i);
        assert(ids==brute);totalCandidates+=ids.size();++queried;
        float indexed=INFINITY,linear=INFINITY;
        for(const auto i:ids)indexed=std::min(indexed,SweepObbAabb(start,end,half,angle,boxes[i]));
        for(const auto& box:boxes)linear=std::min(linear,SweepObbAabb(start,end,half,angle,box));
        assert(Near(indexed,linear));

        const float radius=real(.01f,.5f);const auto delta=end-start;
        index.QueryBounds(glm::min(start,end)-glm::vec2(radius),glm::max(start,end)+glm::vec2(radius),ids);
        candidates.clear();for(const auto i:ids)candidates.push_back(boxes[i]);
        const auto a=MoveCircleAabbs(start,radius,delta,candidates.data(),candidates.size());
        const auto b=MoveCircleAabbs(start,radius,delta,boxes.data(),boxes.size());
        assert(glm::distance(a,b)<1e-5f);

        index.QueryBounds(glm::min(start,end),glm::max(start,end),ids);indexed=linear=INFINITY;
        for(const auto i:ids)indexed=std::min(indexed,SweepPointAabb(start,end,boxes[i]));
        for(const auto& box:boxes)linear=std::min(linear,SweepPointAabb(start,end,box));
        assert(Near(indexed,linear));
    }
    // Rebuilding after a gate changes must remove stale solids from the grid.
    const Aabb2D gate{{100,0},{.5f,2.5f}};index.Build(std::span(&gate,1),4);
    index.QueryBounds({99,0},{101,0},ids);assert(ids.size()==1&&ids[0]==0);
    index.Build({},4);index.QueryBounds({99,0},{101,0},ids);assert(ids.empty());
    const std::vector<Aabb2D> boundaries{{{-4,-4},{0,0}},{{0,0},{4,4}},{{4,4},{0,0}}};index.Build(boundaries,4);
    index.QueryBounds({-4,-4},{-4,-4},ids);assert((ids==std::vector<uint32_t>{0,1}));
    index.QueryBounds({4,4},{4,4},ids);assert((ids==std::vector<uint32_t>{1,2}));
    // Huge sparse extents use a bounded-memory, correct fallback.
    const std::vector<Aabb2D> sparse{{{-1000000,-1000000},{1,1}},{{1000000,1000000},{1,1}}};index.Build(sparse,1);
    assert(index.CellCount()==0);index.QueryBounds({999999,999999},{1000001,1000001},ids);assert((ids==std::vector<uint32_t>{1}));
    std::cout<<"5000 broad-phase candidates and unchanged circle/OBB/LOS results; "
             <<double(totalCandidates)/queried<<" mean candidates vs "<<boxes.size()<<" static boxes\n";
}
