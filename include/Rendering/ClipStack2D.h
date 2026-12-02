#pragma once
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace Rendering2D {
// Target-pixel coordinates, independent of the current model/world transform.
struct ClipRect {
    glm::vec2 min{0},max{0};
    static ClipRect FromRect(glm::vec2 p,glm::vec2 size){
        if(!std::isfinite(p.x)||!std::isfinite(p.y)||!std::isfinite(size.x)||!std::isfinite(size.y))return {};
        return {glm::min(p,p+size),glm::max(p,p+size)};
    }
    bool Empty()const{return max.x<=min.x||max.y<=min.y;}
    bool Contains(glm::vec2 p)const{return p.x>=min.x&&p.y>=min.y&&p.x<max.x&&p.y<max.y;}
    ClipRect Intersect(ClipRect other)const{return {glm::max(min,other.min),glm::min(max,other.max)};}
    bool operator==(const ClipRect& b)const{return min==b.min&&max==b.max;}
    struct Pixels{int32_t x=0,y=0;uint32_t width=0,height=0;};
    Pixels ToPixels(uint32_t width,uint32_t height)const{
        if(Empty())return {};
        const auto lo=glm::clamp(glm::floor(min),glm::vec2(0),glm::vec2(width,height));
        const auto hi=glm::clamp(glm::ceil(max),lo,glm::vec2(width,height));
        return {int32_t(lo.x),int32_t(lo.y),uint32_t(hi.x-lo.x),uint32_t(hi.y-lo.y)};
    }
};
class ClipStack {
    std::vector<ClipRect> m_regions;
    std::vector<uint32_t> m_stack;
    uint32_t Append(ClipRect rect){m_regions.push_back(rect);return uint32_t(m_regions.size()-1);}
public:
    ClipStack(){Reset(0,0);}
    void Reset(uint32_t width,uint32_t height){m_regions.assign(1,ClipRect::FromRect({0,0},{width,height}));m_stack.assign(1,0);}
    const ClipRect& Current()const{return m_regions[m_stack.back()];}
    const ClipRect& Region(uint32_t id)const{return m_regions.at(id);}
    uint32_t Key()const{return m_stack.back();}
    size_t Depth()const{return m_stack.size();}
    void Push(glm::vec2 position,glm::vec2 size){m_stack.push_back(Append(Current().Intersect(ClipRect::FromRect(position,size))));}
    void Pop(){if(m_stack.size()>1){m_stack.pop_back();m_stack.back()=Append(Current());}}
    void RestoreDepth(size_t depth){while(m_stack.size()>std::max(size_t(1),depth))Pop();}
};
}
