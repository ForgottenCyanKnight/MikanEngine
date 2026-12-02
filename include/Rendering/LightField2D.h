#pragma once
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace Rendering2D {
// Positions and radii use caller-selected coordinates: world units or canvas
// pixels. Colors describe an additive authored sprite tint, not HDR radiance.
struct PointLight2D {
    glm::vec2 position{0};
    float radius=1;
    glm::vec3 color{1};
    float intensity=1;
    bool IsValid() const {
        return std::isfinite(position.x)&&std::isfinite(position.y)&&
            std::isfinite(radius)&&radius>0&&std::isfinite(intensity)&&intensity>0&&
            std::isfinite(color.r)&&std::isfinite(color.g)&&std::isfinite(color.b);
    }
};

class LightField2D {
public:
    std::vector<PointLight2D> lights;
    // Compact-support smoothstep: full contribution at the center, zero at
    // the radius, with zero derivative at both ends. Negative RGB is ignored.
    glm::vec3 Sample(glm::vec2 point) const {
        if(!Finite(point))return glm::vec3(0);
        glm::dvec3 sum(0);
        for(const auto& light:lights){
            if(!light.IsValid())continue;
            const double dx=(double(point.x)-light.position.x)/light.radius;
            const double dy=(double(point.y)-light.position.y)/light.radius;
            const double d2=dx*dx+dy*dy;
            if(d2>=1)continue;
            const double t=1-std::sqrt(d2),weight=t*t*(3-2*t)*light.intensity;
            sum+=glm::dvec3(glm::max(light.color,glm::vec3(0)))*weight;
        }
        return glm::vec3(glm::min(sum,glm::dvec3(std::numeric_limits<float>::max())));
    }
    bool IntersectsRect(glm::vec2 position,glm::vec2 size) const {
        const auto end=position+size;
        if(!Finite(position)||!Finite(size)||!Finite(end)||size.x==0||size.y==0)return false;
        const auto lo=glm::min(position,end),hi=glm::max(position,end);
        for(const auto& light:lights){
            if(!light.IsValid()||glm::all(glm::lessThanEqual(light.color,glm::vec3(0))))continue;
            const auto closest=glm::clamp(light.position,lo,hi);
            const double dx=(double(closest.x)-light.position.x)/light.radius;
            const double dy=(double(closest.y)-light.position.y)/light.radius;
            if(dx*dx+dy*dy<1)return true;
        }
        return false;
    }
private:
    static bool Finite(glm::vec2 p){return std::isfinite(p.x)&&std::isfinite(p.y);}
};
}
