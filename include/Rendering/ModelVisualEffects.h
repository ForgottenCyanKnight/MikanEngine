#pragma once
#include "Rendering/SceneTypes.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>

namespace Rendering {
// A negative scalar signals RGB output without changing the instance ABI.
// Idempotent because cached indirect records can survive a profile switch.
template<class Instance> inline void ConfigureModelEmissionBuffer(Instance& instance,bool enabled){
    const float encoded=instance.materialData.w;
    const float intensity=std::isfinite(encoded)?(encoded<=-1.f?-encoded-1.f:std::max(encoded,0.f)):0.f;
    instance.materialData.w=enabled?-1.f-intensity:intensity;
}
// Reuse the instance's two reserved words, preserving its 192-byte GPU ABI.
// Marker RGB is UNORM8; strength is UNORM6. Source endpoint markers remain
// exact. Integer fetches preserve all bits in the indirect instance path.
inline glm::uvec2 PackModelVisualEffects(const RenderMaterialData* material){
    if(!material)return {0,0};
    const auto unit=[](float x){return std::isfinite(x)?std::clamp(x,0.f,1.f):0.f;};
    const auto byte=[&](float x){return uint32_t(std::lround(unit(x)*255.f));};
    const auto& marker=material->instanceMarker;
    const uint32_t packed=byte(marker.r)|(byte(marker.g)<<8)|(byte(marker.b)<<16)|
        (uint32_t(std::lround(unit(marker.a)*63.f))<<24)|(uint32_t(std::clamp(material->debugView,0,3))<<30);
    return {std::bit_cast<uint32_t>(unit(material->dissolve)),packed};
}
template<class Instance> inline void ApplyModelVisualEffects(Instance& instance,const RenderMaterialData* material){
    const auto packed=PackModelVisualEffects(material);instance.skinData.z=packed.x;instance.skinData.w=packed.y;
}
}
