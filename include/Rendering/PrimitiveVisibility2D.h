#pragma once
// Conservative submission-time visibility for the Renderer2D vertex shader.
// The shader projects vec4(position.xy, 0, 1), then forces clip.z=0, so only
// homogeneous X/Y planes (and positive W) apply. Do not use a 3D Z frustum.
#include <glm/glm.hpp>
#include <array>
#include <cmath>
#include <cstddef>
#include <span>

namespace Rendering2D {
enum class PrimitiveVisibility { Visible, Outside, Degenerate, Invalid };

class PrimitiveVisibility2D {
public:
    void SetView(const glm::mat4& viewProjection, unsigned width, unsigned height) {
        // Keep one raster pixel of overscan. Border rounding cannot remove a
        // sample that the GPU would retain when the camera rolls or shakes.
        const float marginX=2.f/float(width?width:1),marginY=2.f/float(height?height:1);
        const glm::vec3 x{viewProjection[0][0],viewProjection[1][0],viewProjection[3][0]};
        const glm::vec3 y{viewProjection[0][1],viewProjection[1][1],viewProjection[3][1]};
        const glm::vec3 w{viewProjection[0][3],viewProjection[1][3],viewProjection[3][3]};
        m_Planes={w*(1+marginX)+x,w*(1+marginX)-x,
                  w*(1+marginY)+y,w*(1+marginY)-y,w};
        m_Valid=true;
        for(const auto& plane:m_Planes)for(int axis=0;axis<3;++axis)
            m_Valid=m_Valid&&std::isfinite(plane[axis]);
    }

    PrimitiveVisibility Classify(std::span<const glm::vec2> points,bool clip=true) const {
        if(points.size()<3)return PrimitiveVisibility::Degenerate;
        for(const auto point:points)if(!std::isfinite(point.x)||!std::isfinite(point.y))
            return PrimitiveVisibility::Invalid;
        // Match the actual triangle fan: a circle segment is submitted as a
        // quad with two equal corners, and must retain its nonzero triangle.
        bool hasArea=false;
        for(size_t i=1;i+1<points.size();++i){
            const auto a=points[i]-points[0],b=points[i+1]-points[0];
            hasArea=hasArea||(a.x*b.y-a.y*b.x)!=0;
        }
        if(!hasArea)return PrimitiveVisibility::Degenerate;
        // Invalid camera data must fail open; it cannot justify hiding a
        // valid primitive. Vertex positions themselves still need be finite.
        if(!clip||!m_Valid)return PrimitiveVisibility::Visible;
        unsigned outside=31;
        for(const auto point:points){
            unsigned code=0;
            for(size_t plane=0;plane<m_Planes.size();++plane){
                const auto& p=m_Planes[plane];
                const float distance=p.x*point.x+p.y*point.y+p.z;
                // W=0 has no finite projected area. XY boundary points are
                // retained. Small FP error is absorbed by raster overscan.
                if(plane==4?distance<=0:distance<0)code|=1u<<plane;
            }
            outside&=code;
            if(!outside)return PrimitiveVisibility::Visible;
        }
        return PrimitiveVisibility::Outside;
    }

private:
    std::array<glm::vec3,5> m_Planes{};
    bool m_Valid=false;
};
}
