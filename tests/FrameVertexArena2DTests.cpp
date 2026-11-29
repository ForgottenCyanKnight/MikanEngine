#include "Rendering/FrameVertexArena2D.h"
#include "Core/Utf8.h"
#include <cassert>
#include <iostream>
int main() {
    Rendering2D::FrameVertexArena arena(12);
    arena.BeginFrame(0,1);
    auto a=arena.Allocate(false,9);assert(a.page==0 && a.first==0 && a.capacity==12 && a.resize);
    // A second pass cannot overwrite bytes already referenced in this frame.
    arena.BeginFrame(0,1);
    auto b=arena.Allocate(false,6);assert(b.page==1 && b.first==0);
    auto c=arena.Allocate(false,6);assert(c.page==1 && c.first==6 && !c.resize);
    auto separate=arena.Allocate(true,9);assert(separate.page==0 && separate.first==0);
    auto large=arena.Allocate(false,1000000);assert(large.page==2 && large.capacity>=1000000);
    arena.BeginFrame(1,2);assert(arena.Allocate(false,9).first==0);
    arena.BeginFrame(0,4);a=arena.Allocate(false,9);assert(a.page==0 && a.first==0 && !a.resize);
    b=arena.Allocate(false,6);assert(b.page==1 && b.first==0 && !b.resize);
    // Same swapchain image acquired twice in a row is still a new physical frame.
    arena.BeginFrame(0,5);assert(arena.Allocate(false,3).first==0);
    arena.BeginFrame(0,5);assert(arena.Allocate(false,3).first==3);
    assert(Core::DecodeUtf8("+1 2x × −")==std::vector<uint32_t>({43,49,32,50,120,32,215,32,8722}));
    assert(Core::DecodeUtf8("\xC0\xAF")==std::vector<uint32_t>({0xFFFD,0xFFFD}));
    assert(Core::DecodeUtf8("\xED\xA0\x80")==std::vector<uint32_t>({0xFFFD,0xFFFD,0xFFFD}));
    assert(Core::DecodeUtf8("\xF4\x90\x80\x80").front()==0xFFFD);
    assert(Core::DecodeUtf8("\xE2")==std::vector<uint32_t>({0xFFFD}));
    std::cout<<"Frame pages, repeated passes, slot reuse, million-vertex growth and UTF-8 passed\n";
}
