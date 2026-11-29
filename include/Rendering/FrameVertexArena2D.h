#pragma once
#include <algorithm>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <vector>

namespace Rendering2D {
// CPU plan for persistently mapped vertex pages. BeginFrame may be called by
// several views/passes: only a new renderer serial can rewind a fence-safe slot.
class FrameVertexArena {
public:
    struct Allocation { uint32_t page, first, count, capacity; bool resize; };
    explicit FrameVertexArena(uint32_t initialCapacity = 98304) : m_initial(std::max(1u,initialCapacity)) {}
    void BeginFrame(uint32_t slot, uint64_t serial) {
        if(slot>=3) throw std::out_of_range("2D vertex frame slot");
        m_slot=slot;
        if(m_slots[slot].serial!=serial) {
            auto& frame=m_slots[slot];frame.serial=serial;
            for(auto& lane:frame.lanes) {lane.page=0;for(auto& page:lane.pages)page.used=0;}
        }
    }
    Allocation Allocate(bool secondary, uint32_t count) {
        if(!count) throw std::invalid_argument("Empty 2D vertex allocation");
        auto& lane=m_slots[m_slot].lanes[secondary?1:0];
        if(lane.pages.empty())lane.pages.push_back({});
        if(count>lane.pages[lane.page].capacity-lane.pages[lane.page].used && lane.pages[lane.page].used) {
            ++lane.page;
            if(lane.page==lane.pages.size())lane.pages.push_back({});
        }
        auto& page=lane.pages[lane.page];
        const bool resize=count>page.capacity;
        if(resize) {
            uint64_t capacity=std::max(m_initial,page.capacity);
            while(capacity<count)capacity*=2;
            if(capacity>std::numeric_limits<uint32_t>::max())throw std::length_error("2D vertex page too large");
            page.capacity=uint32_t(capacity);
        }
        const Allocation allocation{lane.page,page.used,count,page.capacity,resize};
        page.used+=count;
        return allocation;
    }
    void Clear() {for(auto& slot:m_slots)slot=Slot{};m_slot=0;}
private:
    struct Page {uint32_t capacity=0,used=0;};
    struct Lane {std::vector<Page> pages;uint32_t page=0;};
    struct Slot {uint64_t serial=std::numeric_limits<uint64_t>::max();Lane lanes[2];};
    Slot m_slots[3];
    uint32_t m_slot=0,m_initial;
};
} // namespace Rendering2D
