#pragma once
#include "Platform/Export.h"
#include "ECS/Types.h"
#include "Rendering/ClipStack2D.h"
#include <functional>
#include <string>
#include <cstdint>

class Renderer2D;
struct RenderWorldEntity;
namespace UI {
struct CanvasPointerId {
    uint64_t device=0,contact=0;
    bool operator==(const CanvasPointerId&)const=default;
};
enum class CanvasPointerPhase {Move,Down,Up,Cancel};
struct WidgetPointerEvent {
    ECS::EntityHandle target;
    CanvasPointerId id;
    CanvasPointerPhase phase=CanvasPointerPhase::Move;
    glm::vec2 position{0},localPosition{0},size{0};
    Rendering2D::ClipRect clip;
    float referenceScale=1;
    bool inside=false,captured=false;
};
struct WidgetEventResult {
    bool handled=false,capture=false,activate=false;
};
struct WidgetDrawContext {
    Renderer2D& renderer;
    const RenderWorldEntity& node;
    // Callback draws in local target pixels; the engine installs origin/rotation.
    glm::vec2 position{0},size{0};
    Rendering2D::ClipRect clip;
    float referenceScale=1;
    bool hovered=false,pressed=false;
};
struct CustomWidgetType {
    std::function<void(const WidgetDrawContext&)> draw;
    std::function<WidgetEventResult(const WidgetPointerEvent&)> pointer;
    std::function<bool(ECS::Entity)> visible;
    std::function<bool(ECS::Entity)> inputEnabled;
};
// Project-owned registrations. A token only unregisters its own generation.
// The engine clears callbacks before unloading project libraries.
using WidgetTypeToken=uint64_t;
MIKAN_API WidgetTypeToken RegisterWidgetType(std::string name,CustomWidgetType type);
MIKAN_API void UnregisterWidgetType(WidgetTypeToken token);
MIKAN_API void ClearWidgetTypes();
MIKAN_API bool FindWidgetType(const std::string& name,CustomWidgetType& type,WidgetTypeToken* token=nullptr);
MIKAN_API WidgetEventResult ButtonPointerBehavior(const WidgetPointerEvent&,bool activateOnPress=false);
}
