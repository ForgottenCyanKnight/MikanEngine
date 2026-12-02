#pragma once
#include "Rendering/LightField2D.h"
#include "Rendering/Renderer2D.h"
#include <array>

namespace Rendering2D {
// Opt-in sprite lighting through the existing vertex-color bitmap pipeline.
// Light coordinates are the same pre-transform canvas units as pos/size. No
// descriptors, global state or shader variants are introduced. Empty fields
// retain the exact ordinary sprite submission path.
inline void DrawLitSprite(Renderer2D& renderer,glm::vec2 position,glm::vec2 size,
    VkDescriptorSet texture,glm::vec2 uv0,glm::vec2 uv1,glm::vec4 baseColor,
    const LightField2D& field,int layer=0,float illuminationScale=1,float spacing=8){
    const auto ordinary=[&]{renderer.DrawSprite(position,size,texture,uv0,uv1,baseColor,layer);};
    if(!std::isfinite(illuminationScale)||illuminationScale<=0||
        !field.IntersectsRect(position,size)){ordinary();return;}
    const auto clip=renderer.GetClipRect();
    if(clip.Empty())return;
    glm::vec2 lo=glm::min(position,position+size),hi=glm::max(position,position+size);
    // The clipping scope is in target pixels. Map its corners back to the
    // current canvas conservatively; rotation/shear still clip in the GPU.
    const auto transform=renderer.GetDrawState().transform;
    const float determinant=glm::determinant(transform);
    if(!std::isfinite(determinant)||std::abs(determinant)<1e-8f){ordinary();return;}
    const auto inverse=glm::inverse(transform);
    glm::vec2 clipLo(std::numeric_limits<float>::max()),clipHi(-std::numeric_limits<float>::max());
    for(const auto corner:std::array<glm::vec2,4>{clip.min,{clip.max.x,clip.min.y},clip.max,{clip.min.x,clip.max.y}}){
        const auto p=glm::vec2(inverse*glm::vec3(corner,1));
        clipLo=glm::min(clipLo,p);clipHi=glm::max(clipHi,p);
    }
    lo=glm::max(lo,clipLo);hi=glm::min(hi,clipHi);
    if(hi.x<=lo.x||hi.y<=lo.y)return;
    if(!field.IntersectsRect(lo,hi-lo)){ordinary();return;}
    const auto a=(lo-position)/size,b=(hi-position)/size;
    const auto t0=glm::min(a,b),t1=glm::max(a,b);
    if(!std::isfinite(spacing)||spacing<=0)spacing=8;
    // Limit worst-case submissions. Only visible portions are subdivided;
    // a giant offscreen transparent atlas canvas cannot explode the mesh.
    constexpr int MaximumSegments=64;
    const int columns=std::clamp(int(std::min(float(MaximumSegments),std::ceil((hi.x-lo.x)/spacing))),1,MaximumSegments);
    const int rows=std::clamp(int(std::min(float(MaximumSegments),std::ceil((hi.y-lo.y)/spacing))),1,MaximumSegments);
    const auto point=[&](int x,int y){return position+size*glm::mix(t0,t1,glm::vec2(float(x)/columns,float(y)/rows));};
    const auto uv=[&](int x,int y){const auto t=glm::mix(t0,t1,glm::vec2(float(x)/columns,float(y)/rows));
        return glm::vec2(glm::mix(uv0.x,uv1.x,t.x),glm::mix(uv1.y,uv0.y,t.y));};
    const auto tint=[&](glm::vec2 p){return glm::vec4(glm::clamp(glm::vec3(baseColor)+field.Sample(p)*illuminationScale,glm::vec3(0),glm::vec3(1)),1);};
    std::array<glm::vec4,MaximumSegments+1> upper,lower;
    for(int x=0;x<=columns;++x)upper[x]=tint(point(x,0));
    // The renderer retains mixed quad/triangle submission order for equal
    // material/layer/clip keys. Subdivision introduces no batching barrier.
    for(int y=0;y<rows;++y){
        for(int x=0;x<=columns;++x)lower[x]=tint(point(x,y+1));
        for(int x=0;x<columns;++x){
            Tri2D triangle;triangle.texture=texture;triangle.layer=layer;
            triangle.color={1,1,1,baseColor.a};
            triangle.p0=point(x,y);triangle.p1=point(x+1,y);triangle.p2=point(x+1,y+1);
            triangle.uv0=uv(x,y);triangle.uv1=uv(x+1,y);triangle.uv2=uv(x+1,y+1);
            triangle.vertexColors[0]=upper[x];triangle.vertexColors[1]=upper[x+1];triangle.vertexColors[2]=lower[x+1];
            renderer.DrawTriangle(triangle);
            triangle.p1=triangle.p2;triangle.uv1=triangle.uv2;triangle.vertexColors[1]=triangle.vertexColors[2];
            triangle.p2=point(x,y+1);triangle.uv2=uv(x,y+1);triangle.vertexColors[2]=lower[x];
            renderer.DrawTriangle(triangle);
        }
        upper.swap(lower);
    }
}
}
