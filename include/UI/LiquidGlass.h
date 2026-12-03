#pragma once
#include "Rendering/Renderer2D.h"

namespace UI {
// Shared liquid-glass material for project-authored Canvas/custom widgets.
// The renderer captures the final scene before all UI. Tint opacity stays
// project-owned, so a group can fade panels, icons and text consistently.
struct LiquidGlassStyle {
    float radius=12.0f;
    glm::vec4 tint{.12f,.22f,.32f,.8f};
};
inline void DrawLiquidGlass(Renderer2D& renderer,glm::vec2 position,glm::vec2 size,
                            const LiquidGlassStyle& style,int layer=0){
    renderer.DrawGlassRect(position,size,style.radius,style.tint,layer);
}
}
