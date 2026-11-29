#pragma once
#include "Gameplay2D/Projectile2D.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <vector>

namespace Gameplay2D {
// Broad phase for an infrequently changed collection of static AABBs. Query
// returns original box indices in original order, so existing narrow-phase
// hit/slide/tie handling can stay unchanged. Queries are const and use caller
// scratch storage; there is no shared mutable query cache.
class StaticAabbIndex2D {
public:
    void Build(std::span<const Aabb2D> boxes,float cellSize=128.f) {
        if(!std::isfinite(cellSize)||cellSize<=0)throw std::invalid_argument("2D AABB index requires a positive finite cell size");
        m_boxes.assign(boxes.begin(),boxes.end());m_cells.clear();m_width=m_height=0;m_cellSize=cellSize;
        if(m_boxes.empty())return;
        m_minimum=glm::vec2(INFINITY);m_maximum=glm::vec2(-INFINITY);
        for(const auto& box:m_boxes) {
            if(!std::isfinite(box.center.x)||!std::isfinite(box.center.y)||!std::isfinite(box.halfSize.x)||!std::isfinite(box.halfSize.y)||box.halfSize.x<0||box.halfSize.y<0)
                throw std::invalid_argument("2D AABB index requires finite boxes with nonnegative half sizes");
            m_minimum=glm::min(m_minimum,box.center-box.halfSize);m_maximum=glm::max(m_maximum,box.center+box.halfSize);
        }
        const double width=std::floor((double(m_maximum.x)-m_minimum.x)/cellSize)+1;
        const double height=std::floor((double(m_maximum.y)-m_minimum.y)/cellSize)+1;
        // Sparse, very large worlds retain a correct linear fallback instead
        // of allocating an enormous empty grid. Small room maps use the grid.
        if(width*height>65536)return;
        m_width=int(width);m_height=int(height);m_cells.resize(size_t(m_width)*m_height);
        for(uint32_t index=0;index<m_boxes.size();++index) {
            const auto& box=m_boxes[index];const auto lo=Cell(box.center-box.halfSize),hi=Cell(box.center+box.halfSize);
            for(int y=lo.y;y<=hi.y;++y)for(int x=lo.x;x<=hi.x;++x)m_cells[size_t(y)*m_width+x].push_back(index);
        }
    }

    void QueryBounds(glm::vec2 first,glm::vec2 second,std::vector<uint32_t>& result) const {
        result.clear();if(m_boxes.empty())return;
        const auto minimum=glm::min(first,second),maximum=glm::max(first,second);
        if(maximum.x<m_minimum.x||maximum.y<m_minimum.y||minimum.x>m_maximum.x||minimum.y>m_maximum.y)return;
        auto overlaps=[&](uint32_t index) {
            const auto& box=m_boxes[index];const auto lo=box.center-box.halfSize,hi=box.center+box.halfSize;
            return hi.x>=minimum.x&&hi.y>=minimum.y&&lo.x<=maximum.x&&lo.y<=maximum.y;
        };
        if(m_cells.empty()) {
            for(uint32_t index=0;index<m_boxes.size();++index)if(overlaps(index))result.push_back(index);
            return;
        }
        const auto lo=Cell(glm::max(minimum,m_minimum)),hi=Cell(glm::min(maximum,m_maximum));
        for(int y=lo.y;y<=hi.y;++y)for(int x=lo.x;x<=hi.x;++x) {
            const auto& cell=m_cells[size_t(y)*m_width+x];result.insert(result.end(),cell.begin(),cell.end());
        }
        std::sort(result.begin(),result.end());result.erase(std::unique(result.begin(),result.end()),result.end());
        result.erase(std::remove_if(result.begin(),result.end(),[&](uint32_t index){return !overlaps(index);}),result.end());
    }
    size_t BoxCount() const{return m_boxes.size();}
    size_t CellCount() const{return m_cells.size();}
    float CellSize() const{return m_cellSize;}
private:
    glm::ivec2 Cell(glm::vec2 point)const {
        return {std::clamp(int(std::floor((point.x-m_minimum.x)/m_cellSize)),0,m_width-1),
                std::clamp(int(std::floor((point.y-m_minimum.y)/m_cellSize)),0,m_height-1)};
    }
    glm::vec2 m_minimum{0},m_maximum{0};
    float m_cellSize=128;
    int m_width=0,m_height=0;
    std::vector<Aabb2D> m_boxes;
    std::vector<std::vector<uint32_t>> m_cells;
};
}
