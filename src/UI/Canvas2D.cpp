// Canvas2D.cpp - 2D 场景图实现
#include "UI/Canvas2D.h"
#include "UI/UiDocument.h"
#include "Core/Log.h"
#include "Core/Camera2DSystem.h"
#include "Rendering/TextRenderer.h"
#include "Core/TilemapSystem.h"
#include "Core/Physics2DSystem.h"
#include "Core/RenderGlobals.h"
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>
#include <limits>

namespace UI {

namespace {

glm::vec4 ApplyCanvasOpacity(glm::vec4 color, bool uiPass)
{
    if (uiPass) color.a *= GetUIOpacity();
    return color;
}

glm::vec2 MeasureTextBounds(const std::string& text, float fontSize, bool bitmap)
{
    TextRenderer& renderer = TextRenderer::GetInstance();
    const float width = std::max(0.0f, renderer.MeasureString(text, fontSize));
    float height = bitmap
        ? renderer.GetLineHeight(fontSize)
        : renderer.GetSdfLineHeight(fontSize);
    if (height <= 0.0f) height = std::max(fontSize, 0.0f);
    return glm::vec2(width, height);
}

struct Bounds {
    glm::vec2 position;
    glm::vec2 size;
    float referenceScale = 1.0f;
};

template <class Sprite, class Text, class Button, class Slice9>
Bounds LayoutNode(const Bounds& parent, glm::vec2 offset, glm::vec2 scale,
                  const Sprite* sprite, const Text* text, const Button* button, const Slice9* slice)
{
    offset *= parent.referenceScale;
    Bounds bounds{offset, parent.size, parent.referenceScale};
    if (sprite && sprite->isUI) {
        Canvas2D::ComputeAnchorLayout(parent.size, sprite->anchorMin, sprite->anchorMax,
                                     offset, glm::vec2(sprite->width, sprite->height) * parent.referenceScale,
                                     bounds.position, bounds.size);
        bounds.size *= scale;
    } else if (text && text->isUI) {
        const auto size = MeasureTextBounds(text->text,
                                            std::max(0.0f, text->fontSize * scale.x * parent.referenceScale),
                                            text->renderMode == decltype(text->renderMode)::Bitmap);
        Canvas2D::ComputeAnchorLayout(parent.size, text->anchorMin, text->anchorMax,
                                     offset, size, bounds.position, bounds.size, text->pivot);
    } else if (button && button->isUI) {
        Canvas2D::ComputeAnchorLayout(parent.size, button->anchorMin, button->anchorMax,
                                     offset, glm::vec2(button->width, button->height) * parent.referenceScale,
                                     bounds.position, bounds.size);
        bounds.size *= scale;
        bounds.position -= bounds.size * button->pivot;
    } else if (slice && slice->isUI) {
        bounds.size = glm::vec2(slice->width, slice->height) * scale * parent.referenceScale;
    }
    bounds.position += parent.position;
    return bounds;
}

template<class T>
T* Component(ECS::Coordinator& coordinator, ECS::Entity entity)
{
    return coordinator.HasComponent<T>(entity) ? &coordinator.GetComponent<T>(entity) : nullptr;
}

Bounds LiveBounds(ECS::Coordinator& coordinator, ECS::Entity entity, const Bounds& parent)
{
    const auto* transform = Component<ECS::TransformComponent>(coordinator, entity);
    return LayoutNode(parent, transform ? glm::vec2(transform->position) : glm::vec2(0.0f),
                      transform ? glm::vec2(transform->scale) : glm::vec2(1.0f),
                      Component<ECS::Sprite2DComponent>(coordinator, entity),
                      Component<ECS::TextComponent>(coordinator, entity),
                      Component<ECS::ButtonComponent>(coordinator, entity),
                      Component<ECS::Slice9Component>(coordinator, entity));
}

template<class Canvas>
Bounds CanvasBounds(const Canvas& canvas, glm::vec2 viewport,
                    glm::vec2 safeMinUv, glm::vec2 safeMaxUv)
{
    const glm::vec2 offset = canvas.respectSafeArea ? viewport * safeMinUv : glm::vec2(0.0f);
    const glm::vec2 available = canvas.respectSafeArea ? viewport * (safeMaxUv - safeMinUv) : viewport;
    const glm::vec2 reference(canvas.width, canvas.height);
    float scale = 1.0f;
    if (canvas.scaleWithViewport && canvas.width > 0.0f && canvas.height > 0.0f) {
        scale = std::min(available.x / canvas.width, available.y / canvas.height);
    }
    return {offset, canvas.stretchToViewport ? available : reference * scale, scale};
}

bool Contains(const Bounds& bounds, glm::vec2 point)
{
    const glm::vec2 begin = glm::min(bounds.position, bounds.position + bounds.size);
    const glm::vec2 end = glm::max(bounds.position, bounds.position + bounds.size);
    return point.x >= begin.x && point.x < end.x && point.y >= begin.y && point.y < end.y;
}

struct CanvasHit {
    ECS::Entity entity = ECS::INVALID_ENTITY;
    int layer = std::numeric_limits<int>::min();
    bool sprite=false,custom=false;
};

bool WidgetVisible(ECS::Entity entity){
    auto& ecs=ECS::Coordinator::GetInstance();auto& scene=ECS::SceneECS::GetInstance();
    if(!ecs.IsAlive(entity)||!scene.IsVisible(entity))return false;
    if(auto* widget=Component<ECS::UiWidgetComponent>(ecs,entity)){
        CustomWidgetType type;if(FindWidgetType(widget->painter,type)&&type.visible&&!type.visible(entity))return false;
    }return true;
}

glm::vec2 LocalPointer(ECS::Entity entity,const Bounds& bounds,glm::vec2 point){
    auto& ecs=ECS::Coordinator::GetInstance();const auto center=bounds.position+bounds.size*.5f;
    const auto delta=point-center;float angle=0;
    if(auto* transform=Component<ECS::TransformComponent>(ecs,entity))angle=glm::radians(-transform->GetEulerAngles().z);
    return bounds.size*.5f+glm::vec2(delta.x*std::cos(angle)-delta.y*std::sin(angle),delta.x*std::sin(angle)+delta.y*std::cos(angle));
}

struct WidgetInfo {
    Bounds bounds;
    Rendering2D::ClipRect clip;
    CustomWidgetType type;
    WidgetTypeToken token=0;
    bool interactive=true,valid=false;
};
WidgetInfo PointerInfo(ECS::Entity entity,glm::vec2 viewport,glm::vec2 safeMin,glm::vec2 safeMax){
    auto& ecs=ECS::Coordinator::GetInstance();auto& scene=ECS::SceneECS::GetInstance();
    WidgetInfo out;std::vector<ECS::Entity> chain;auto root=entity;
    while(ecs.IsAlive(root)&&chain.size()<=32&&!ecs.HasComponent<ECS::Canvas2DComponent>(root)){chain.push_back(root);root=scene.GetParent(root);}
    if(!ecs.IsAlive(root)||!ecs.HasComponent<ECS::Canvas2DComponent>(root))return out;
    const auto& canvas=ecs.GetComponent<ECS::Canvas2DComponent>(root);if(canvas.moduleRendering)return out;
    out.bounds=CanvasBounds(canvas,viewport,safeMin,safeMax);out.clip=Rendering2D::ClipRect::FromRect({0,0},viewport);
    out.interactive=WidgetVisible(root);
    for(auto i=chain.rbegin();i!=chain.rend();++i){
        auto e=*i;out.interactive=out.interactive&&WidgetVisible(e);out.bounds=LiveBounds(ecs,e,out.bounds);
        if(auto* widget=Component<ECS::UiWidgetComponent>(ecs,e)){
            CustomWidgetType type;WidgetTypeToken token=0;
            const bool known=FindWidgetType(widget->painter,type,&token);
            if(known&&type.inputEnabled&&!type.inputEnabled(e))out.interactive=false;
            if(e==entity){out.type=std::move(type);out.token=token;out.valid=known;
                out.interactive=out.interactive&&widget->raycastTarget;
                if(widget->clipSelf)out.clip=out.clip.Intersect(Rendering2D::ClipRect::FromRect(out.bounds.position,out.bounds.size));
            }else if(widget->clipChildren)out.clip=out.clip.Intersect(Rendering2D::ClipRect::FromRect(out.bounds.position,out.bounds.size));
        }
    }return out;
}
WidgetPointerEvent PointerEvent(ECS::Entity entity,CanvasPointerId id,CanvasPointerPhase phase,glm::vec2 point,const WidgetInfo& info,bool captured){
    WidgetPointerEvent event;event.target=ECS::Coordinator::GetInstance().GetEntityHandle(entity);event.id=id;event.phase=phase;
    event.position=point;event.localPosition=LocalPointer(entity,info.bounds,point);event.size=info.bounds.size;
    event.referenceScale=info.bounds.referenceScale;event.clip=info.clip;event.captured=captured;
    event.inside=info.interactive&&info.clip.Contains(point)&&Contains({{0,0},event.size},event.localPosition);return event;
}
WidgetEventResult Dispatch(const CustomWidgetType& type,const WidgetPointerEvent& event){
    if(!type.pointer)return {true,false,false};
    try{return type.pointer(event);}catch(const std::exception& e){LOGE("[CustomUI] Pointer callback failed: %s",e.what());return {true,false,false};}
    catch(...){LOGE("[CustomUI] Pointer callback failed");return {true,false,false};}
}

void FindCanvasHit(ECS::Entity entity,const Bounds& parent,Rendering2D::ClipRect clip,glm::vec2 mouse,int depth,CanvasHit& hit){
    if(depth>32||!WidgetVisible(entity))return;
    auto& ecs=ECS::Coordinator::GetInstance();auto& scene=ECS::SceneECS::GetInstance();
    const auto bounds=LiveBounds(ecs,entity,parent);const auto* widget=Component<ECS::UiWidgetComponent>(ecs,entity);
    CustomWidgetType type;const bool known=widget&&FindWidgetType(widget->painter,type);
    if(known&&type.inputEnabled&&!type.inputEnabled(entity))return;
    auto ownClip=clip;
    if(widget&&widget->clipSelf)ownClip=clip.Intersect(Rendering2D::ClipRect::FromRect(bounds.position,bounds.size));
    const auto* sprite=Component<ECS::Sprite2DComponent>(ecs,entity);const auto* text=Component<ECS::TextComponent>(ecs,entity);
    const auto* button=Component<ECS::ButtonComponent>(ecs,entity);
    const bool spriteButton=sprite&&sprite->isUI&&sprite->type==ECS::Sprite2DComponent::Type::Button;
    const bool buttonNode=(!sprite||!sprite->isUI)&&(!text||!text->isUI)&&button&&button->isUI;
    const bool target=!widget||widget->raycastTarget;
    int layer=sprite?sprite->layer:button?button->layer:text?text->layer:0;
    if(target&&(known||spriteButton||buttonNode)&&layer>=hit.layer&&ownClip.Contains(mouse)&&Contains({{0,0},bounds.size},LocalPointer(entity,bounds,mouse)))
        hit={entity,layer,bool(sprite),known&&(bool(type.pointer)||(!spriteButton&&!buttonNode))};
    if(widget&&widget->clipChildren)clip=clip.Intersect(Rendering2D::ClipRect::FromRect(bounds.position,bounds.size));
    if(clip.Empty()||!clip.Contains(mouse))return;
    for(auto child:scene.GetChildren(entity))FindCanvasHit(child,bounds,clip,mouse,depth+1,hit);
}

CanvasHit HitTest(glm::vec2 point,glm::vec2 viewport,glm::vec2 safeMin,glm::vec2 safeMax){
    CanvasHit hit;auto clip=Rendering2D::ClipRect::FromRect({0,0},viewport);if(!clip.Contains(point))return hit;
    auto& scene=ECS::SceneECS::GetInstance();auto& ecs=ECS::Coordinator::GetInstance();
    for(auto entity:scene.GetRootEntities()){
        const auto* canvas=Component<ECS::Canvas2DComponent>(ecs,entity);
        if(!canvas||canvas->moduleRendering||!WidgetVisible(entity))continue;
        const auto parent=CanvasBounds(*canvas,viewport,safeMin,safeMax);
        for(auto child:scene.GetChildren(entity))FindCanvasHit(child,parent,clip,point,0,hit);
    }return hit;
}

void RememberAction(std::vector<std::string>& actions, ECS::Entity entity)
{
    auto action = GetUiDocumentAction(entity);
    if (!action.empty() && std::find(actions.begin(), actions.end(), action) == actions.end()) {
        actions.push_back(std::move(action));
    }
}

} // namespace

// ===== Canvas2D =====
Canvas2D& Canvas2D::GetInstance() {
    static Canvas2D instance;
    return instance;
}

void Canvas2D::SetViewport(uint32_t width, uint32_t height) {
    m_Width = width;
    m_Height = height;
    // UI：画布坐标(左下原点, y 向下, 顶部=0)。glm::ortho 为 GL 约定(y 向上),
    // 但 Vulkan NDC y 相反且此处未 proj[1][1]*=-1 → 实际显示 y 向下,与画布约定一致。
    // 输入(屏幕像素 y 向下)与画布同向,无需翻转(下方 Update 中 node 树的翻转仅服务遗留死代码)。
    m_UIViewProj = glm::ortho(0.0f, (float)width, 0.0f, (float)height);
    // 世界：以 m_WorldCenter 为中心，zoom 缩放（同上, 显示 y 向下）
    float halfW = (float)width * 0.5f / m_WorldZoom;
    float halfH = (float)height * 0.5f / m_WorldZoom;
    if (m_WorldRotationRadians == 0.0f) {
        // Retain the exact legacy matrix for every existing unrotated camera.
        m_WorldViewProj = glm::ortho(m_WorldCenter.x - halfW, m_WorldCenter.x + halfW,
                                   m_WorldCenter.y - halfH, m_WorldCenter.y + halfH);
    } else {
        m_WorldViewProj = glm::ortho(-halfW, halfW, -halfH, halfH) *
            glm::rotate(glm::mat4(1), -m_WorldRotationRadians, glm::vec3(0, 0, 1)) *
            glm::translate(glm::mat4(1), glm::vec3(-m_WorldCenter, 0));
    }
}

void Canvas2D::SetWorldCamera(glm::vec2 center, float zoom, float rotationRadians) {
    m_WorldCenter = center;
    m_WorldZoom = std::max(zoom, 0.01f);
    m_WorldRotationRadians = std::isfinite(rotationRadians) ? rotationRadians : 0.0f;
    SetViewport(m_Width, m_Height);  // 重建矩阵
}

void Canvas2D::SyncCameraFromScene() {
    auto& coordinator = ECS::Coordinator::GetInstance();
    // Camera2DSystem 是 active camera 选择的唯一来源；这里不再复制一套场景树遍历规则。
    const ECS::Entity found = Camera2DSystem::GetInstance().GetActiveCamera();

    if (found != ECS::INVALID_ENTITY) {
        auto& c = coordinator.GetComponent<ECS::Camera2DComponent>(found);
        SetWorldCamera(c.center, c.zoom, c.rotationRadians);
    } else {
        SetWorldCamera(glm::vec2(0.0f), 1.0f); // 无组件:默认(与旧行为一致)
    }
}

void Canvas2D::Clear() {
    CancelPointers();
}

void Canvas2D::SetSafeArea(glm::vec2 minUv, glm::vec2 maxUv)
{
    m_SafeMinUv = glm::clamp(minUv, glm::vec2(0.0f), glm::vec2(1.0f));
    m_SafeMaxUv = glm::clamp(maxUv, m_SafeMinUv, glm::vec2(1.0f));
}

void Canvas2D::ClearHovered()
{
    auto& coordinator = ECS::Coordinator::GetInstance();
    for (const auto& hovered : m_HoveredButtons) {
        if (!coordinator.IsAlive(hovered)) continue;
        if (auto* sprite = Component<ECS::Sprite2DComponent>(coordinator, hovered.entity)) sprite->hovered = false;
        if (auto* button = Component<ECS::ButtonComponent>(coordinator, hovered.entity)) button->hovered = false;
    }
    m_HoveredButtons.clear();
}

void Canvas2D::MarkHovered(ECS::Entity entity,bool sprite){
    auto& ecs=ECS::Coordinator::GetInstance();
    if(!(sprite&&ecs.HasComponent<ECS::Sprite2DComponent>(entity))&&!ecs.HasComponent<ECS::ButtonComponent>(entity))return;
    auto handle=ecs.GetEntityHandle(entity);if(std::find(m_HoveredButtons.begin(),m_HoveredButtons.end(),handle)!=m_HoveredButtons.end())return;
    m_HoveredButtons.push_back(handle);
    if(sprite&&ecs.HasComponent<ECS::Sprite2DComponent>(entity))ecs.GetComponent<ECS::Sprite2DComponent>(entity).hovered=true;
    else ecs.GetComponent<ECS::ButtonComponent>(entity).hovered=true;
}

void Canvas2D::BeginInputFrame(){m_PressedActions.clear();m_ConsumedPointers.clear();}

bool Canvas2D::UpdatePointer(CanvasPointerId id,glm::vec2 uv,CanvasPointerPhase phase){
    auto find=[&](){return std::find_if(m_Pointers.begin(),m_Pointers.end(),[&](const auto& p){return p.id==id;});};
    auto pointer=find();const bool mouse=id==CanvasPointerId{};
    if(phase==CanvasPointerPhase::Cancel){bool consumed=pointer!=m_Pointers.end()&&pointer->captured.IsValid();CancelCapture(id);
        std::erase_if(m_Pointers,[&](const auto& p){return p.id==id;});if(consumed)m_ConsumedPointers.push_back(id);return consumed;
    }
    if(pointer==m_Pointers.end()){
        if(!mouse&&phase!=CanvasPointerPhase::Down)return false;
        pointer=m_Pointers.insert(m_Pointers.end(),PointerState{id,uv});
    }
    pointer->uv=uv;
    if(phase==CanvasPointerPhase::Down&&pointer->down)return false;
    if(phase==CanvasPointerPhase::Down)pointer->down=true;
    if(phase==CanvasPointerPhase::Up)pointer->down=false;
    auto captured=pointer->captured;auto captureType=pointer->captureType;
    if(captured.IsValid()){
        auto info=PointerInfo(captured.entity,GetViewportSize(),m_SafeMinUv,m_SafeMaxUv);
        if(!ECS::Coordinator::GetInstance().IsAlive(captured)||!info.valid||!info.interactive||info.token!=captureType){CancelCapture(id);captured={};}
    }
    const auto hit=captured.IsValid()?CanvasHit{captured.entity,0,true,true}:HitTest(uv*GetViewportSize(),GetViewportSize(),m_SafeMinUv,m_SafeMaxUv);
    bool handled=captured.IsValid();
    if(hit.entity!=ECS::INVALID_ENTITY){
        if(hit.custom){
            auto info=PointerInfo(hit.entity,GetViewportSize(),m_SafeMinUv,m_SafeMaxUv);
            auto event=PointerEvent(hit.entity,id,phase,uv*GetViewportSize(),info,captured.IsValid());
            // Clear before an Up callback so a handler can remove itself safely.
            if(phase==CanvasPointerPhase::Up){pointer=find();if(pointer!=m_Pointers.end()){pointer->captured={};pointer->captureType=0;}}
            auto result=Dispatch(info.type,event);handled=handled||result.handled;
            if(result.activate&&ECS::Coordinator::GetInstance().IsAlive(event.target)){
                RememberAction(m_PressedActions,hit.entity);auto& ecs=ECS::Coordinator::GetInstance();std::function<void()> click;
                if(ecs.HasComponent<ECS::Sprite2DComponent>(hit.entity))click=ecs.GetComponent<ECS::Sprite2DComponent>(hit.entity).onClick;
                else if(ecs.HasComponent<ECS::ButtonComponent>(hit.entity))click=ecs.GetComponent<ECS::ButtonComponent>(hit.entity).onClick;
                if(click)click();
            }
            if(result.capture&&phase==CanvasPointerPhase::Down){
                auto next=PointerInfo(hit.entity,GetViewportSize(),m_SafeMinUv,m_SafeMaxUv);pointer=find();
                if(pointer!=m_Pointers.end()&&ECS::Coordinator::GetInstance().IsAlive(event.target)&&next.valid&&next.interactive&&next.token==info.token){pointer->captured=event.target;pointer->captureType=info.token;}
                else {event.phase=CanvasPointerPhase::Cancel;event.inside=false;Dispatch(info.type,event);}
            }
        }else if(phase==CanvasPointerPhase::Down){
            handled=true;MarkHovered(hit.entity,hit.sprite);RememberAction(m_PressedActions,hit.entity);
            auto& ecs=ECS::Coordinator::GetInstance();auto callback=hit.sprite?ecs.GetComponent<ECS::Sprite2DComponent>(hit.entity).onClick:ecs.GetComponent<ECS::ButtonComponent>(hit.entity).onClick;if(callback)callback();
        }
    }
    if(handled&&std::find(m_ConsumedPointers.begin(),m_ConsumedPointers.end(),id)==m_ConsumedPointers.end())m_ConsumedPointers.push_back(id);
    if(!mouse&&phase==CanvasPointerPhase::Up)std::erase_if(m_Pointers,[&](const auto& p){return p.id==id;});
    return handled;
}

void Canvas2D::EndInputFrame(){
    ClearHovered();m_HeldActions.clear();
    const auto pointers=m_Pointers;
    for(const auto& pointer:pointers){
        if(pointer.captured.IsValid()){
            auto info=PointerInfo(pointer.captured.entity,GetViewportSize(),m_SafeMinUv,m_SafeMaxUv);
            if(!ECS::Coordinator::GetInstance().IsAlive(pointer.captured)||!info.valid||!info.interactive||info.token!=pointer.captureType){CancelCapture(pointer.id);continue;}
            auto event=PointerEvent(pointer.captured.entity,pointer.id,CanvasPointerPhase::Move,pointer.uv*GetViewportSize(),info,true);
            // Capture is also a stationary hold. Refresh widget-local state
            // after layout/safe-area changes even without an OS motion event.
            Dispatch(info.type,event);
            const auto current=std::find_if(m_Pointers.begin(),m_Pointers.end(),[&](const auto& p){return p.id==pointer.id;});
            if(current==m_Pointers.end()||current->captured!=pointer.captured||
               !ECS::Coordinator::GetInstance().IsAlive(pointer.captured))continue;
            if(event.inside){auto& ecs=ECS::Coordinator::GetInstance();MarkHovered(pointer.captured.entity,ecs.HasComponent<ECS::Sprite2DComponent>(pointer.captured.entity));if(pointer.down)RememberAction(m_HeldActions,pointer.captured.entity);}
        }else{
            auto hit=HitTest(pointer.uv*GetViewportSize(),GetViewportSize(),m_SafeMinUv,m_SafeMaxUv);
            if(hit.entity==ECS::INVALID_ENTITY)continue;
            auto& ecs=ECS::Coordinator::GetInstance();if(ecs.HasComponent<ECS::Sprite2DComponent>(hit.entity)||ecs.HasComponent<ECS::ButtonComponent>(hit.entity))MarkHovered(hit.entity,hit.sprite);
            if(pointer.down&&!hit.custom)RememberAction(m_HeldActions,hit.entity);
        }
    }
}
void Canvas2D::CancelCapture(CanvasPointerId id){
    auto p=std::find_if(m_Pointers.begin(),m_Pointers.end(),[&](const auto& p){return p.id==id;});if(p==m_Pointers.end()||!p->captured.IsValid())return;
    auto target=p->captured;const auto token=p->captureType;const auto uv=p->uv;p->captured={};p->captureType=0;
    if(!ECS::Coordinator::GetInstance().IsAlive(target))return;
    auto info=PointerInfo(target.entity,GetViewportSize(),m_SafeMinUv,m_SafeMaxUv);
    if(info.valid&&info.token==token){auto event=PointerEvent(target.entity,id,CanvasPointerPhase::Cancel,uv*GetViewportSize(),info,true);event.inside=false;Dispatch(info.type,event);}
}
void Canvas2D::CancelPointerCaptures(ECS::Entity entity){
    std::vector<CanvasPointerId> ids;for(const auto& p:m_Pointers)if(p.captured.entity==entity)ids.push_back(p.id);for(auto id:ids)CancelCapture(id);
}
void Canvas2D::CancelWidgetCaptures(WidgetTypeToken token){
    std::vector<CanvasPointerId> ids;for(const auto& p:m_Pointers)if(p.captureType==token)ids.push_back(p.id);for(auto id:ids)CancelCapture(id);
}
void Canvas2D::CancelPointers(){
    std::vector<CanvasPointerId> ids;for(const auto& p:m_Pointers)ids.push_back(p.id);for(auto id:ids)CancelCapture(id);
    ClearHovered();m_Pointers.clear();m_HeldActions.clear();m_PressedActions.clear();m_ConsumedPointers.clear();
}
bool Canvas2D::IsPointerCaptured(CanvasPointerId id)const{
    for(const auto& p:m_Pointers)if(p.id==id)return p.captured.IsValid();return false;
}
bool Canvas2D::WasPointerConsumed(CanvasPointerId id)const{return std::find(m_ConsumedPointers.begin(),m_ConsumedPointers.end(),id)!=m_ConsumedPointers.end();}
bool Canvas2D::IsWidgetPressed(ECS::Entity entity)const{
    for(const auto& p:m_Pointers){
        if(!p.down)continue;
        if(p.captured.IsValid()){
            if(p.captured.entity!=entity)continue;
            auto info=PointerInfo(entity,GetViewportSize(),m_SafeMinUv,m_SafeMaxUv);
            if(info.valid&&PointerEvent(entity,p.id,CanvasPointerPhase::Move,p.uv*GetViewportSize(),info,true).inside)return true;
        }else if(HitTest(p.uv*GetViewportSize(),GetViewportSize(),m_SafeMinUv,m_SafeMaxUv).entity==entity)return true;
    }
    return false;
}

bool Canvas2D::IsActionHeld(std::string_view action) const
{
    return std::find(m_HeldActions.begin(), m_HeldActions.end(), action) != m_HeldActions.end();
}

bool Canvas2D::WasActionPressed(std::string_view action) const
{
    return std::find(m_PressedActions.begin(), m_PressedActions.end(), action) != m_PressedActions.end();
}

void Canvas2D::Update(glm::vec2 mouseScreenPos, bool mouseDown)
{
    BeginInputFrame();
    UpdatePointer({}, mouseScreenPos / glm::max(GetViewportSize(), glm::vec2(1.0f)),
                  mouseDown ? CanvasPointerPhase::Down : CanvasPointerPhase::Up);
    EndInputFrame();
}

bool Canvas2D::GetEntityLayout(ECS::Entity entity, glm::vec2& position, glm::vec2& size)
{
    return GetEntityLayout(entity, GetInstance().GetViewportSize(), position, size);
}

bool Canvas2D::GetEntityLayout(ECS::Entity entity, const glm::vec2& viewport,
                               glm::vec2& position, glm::vec2& size, float* referenceScale)
{
    auto& scene = ECS::SceneECS::GetInstance();
    auto& coordinator = ECS::Coordinator::GetInstance();
    std::vector<ECS::Entity> chain;
    while (coordinator.IsAlive(entity) && chain.size() <= 32) {
        if (const auto* canvas = Component<ECS::Canvas2DComponent>(coordinator, entity)) {
            if (chain.empty() || scene.GetParent(entity) != ECS::INVALID_ENTITY) return false;
            const auto& instance = GetInstance();
            Bounds bounds = CanvasBounds(*canvas, viewport, instance.m_SafeMinUv, instance.m_SafeMaxUv);
            for (auto it = chain.rbegin(); it != chain.rend(); ++it)
                bounds = LiveBounds(coordinator, *it, bounds);
            position = bounds.position;
            size = bounds.size;
            if (referenceScale) *referenceScale = bounds.referenceScale;
            return true;
        }
        chain.push_back(entity);
        entity = scene.GetParent(entity);
    }
    return false;
}

const Canvas2DRenderStats& Canvas2D::GetRenderStats() const {
    return m_RenderStats;
}

void Canvas2D::RenderWorld(Renderer2D& r2d, VkCommandBuffer cmd, const ::RenderWorld& world) {
    // 世界层（玩法：世界相机, 离屏管线, 与 3D 同受后处理）
    m_RenderingUI = false;
    m_RenderStats.worldRootCandidates = world.world2DRootIndices.size();
    m_RenderStats.worldSpriteCandidates = 0;
    m_RenderStats.culledWorldSprites = 0;
    r2d.BeginFrame(cmd, m_WorldViewProj, m_Width, m_Height, false);
    r2d.BeginWorldDebugCapture();
    RenderECSNodes(r2d, world, false);
    r2d.EndWorldDebugCapture();
    r2d.Flush();
}

void Canvas2D::RenderUI(Renderer2D& r2d, VkCommandBuffer cmd, const ::RenderWorld& world) {
    // UI 层（屏幕坐标）：与玩法层同一离屏 render pass 内渲染（当前无 bloom 时无差别）。
    // 注：未来实现 bloom 时，需为 UI 建独立 LOAD_OP_LOAD render pass 在 bloom 之后叠加，UI 才不受影响。
    m_RenderingUI = true;
    m_RenderStats.canvasRootCandidates = world.canvasRootIndices.size();
    m_RenderStats.uiNodesVisited = 0;
    r2d.BeginFrame(cmd, m_UIViewProj, m_Width, m_Height, false);
    RenderECSNodes(r2d, world, true);
    r2d.Flush();
    m_RenderingUI = false;
}

void Canvas2D::RenderECSNodes(Renderer2D& r2d, const ::RenderWorld& world, bool uiPass) {
    // Unity Canvas 模型：UI 实体作为 Canvas 父节点的子级（相对画布的屏幕坐标，支持嵌套层级累加）；
    // 世界层(isUI=false)实体作为根节点直接渲染（世界坐标）。
    const auto& roots = uiPass ? world.canvasRootIndices : world.world2DRootIndices;
    for (const std::size_t index : roots) {
        const RenderWorldEntity* node = &world.entities[index];
        const auto entity = node->entity;
        // 画布：UI 层渲染其子级（递归）
        if (node->hasCanvas) {
            if (uiPass) RenderCanvasChildren(r2d, world, entity);
            continue;
        }
        // 世界层 2D 实体：可见性已在 ECS -> RenderWorld 提取阶段求值。
        if (!node->visible) continue;
        const glm::vec2 absPos = node->hasTransform
            ? glm::vec2(node->transform.position.x, node->transform.position.y)
            : glm::vec2(0.0f);
        // 世界层实体（非 UI）：位置 = transform.position 世界坐标
        if (!uiPass && node->hasSprite && !node->sprite.isUI) {
            RenderSpriteEntity(r2d, *node, absPos);
        }
        // 世界层文本实体（isUI=false）
        if (!uiPass && node->hasText && !node->text.isUI) {
            RenderTextEntity(r2d, *node, absPos);
        }
        // 世界层按钮实体（isUI=false）
        if (!uiPass && node->hasButton && !node->button.isUI) {
            const auto scale = node->hasTransform ? glm::vec2(node->transform.scale) : glm::vec2(1.0f);
            RenderButtonEntity(r2d, *node, absPos, glm::vec2(node->button.width, node->button.height) * scale);
        }
        // 世界层九宫格实体（isUI=false）
        if (!uiPass && node->hasSlice9 && !node->slice9.isUI) {
            RenderSlice9Entity(r2d, *node, absPos);
        }
        // 瓦片地图(世界层; TMX 由 TilemapSystem 渲染, 与场景树 2D 实体同相机合批)
        if (!uiPass && node->hasTilemap) {
            TilemapSystem::GetInstance().Render(r2d, entity);
        }
    }

    // 2D 碰撞调试线框(T 键切换; 物理排错): 实体碰撞体(绿/青) + 瓦片碰撞体(红)
    if (!uiPass && g_ShowPhysics2DDebug) {
        Physics2DSystem::GetInstance().RenderDebug(r2d);
        TilemapSystem::GetInstance().RenderDebugColliders(r2d);
    }
}

void Canvas2D::RenderCanvasChildren(Renderer2D& r2d, const ::RenderWorld& world, ECS::Entity canvas) {
    const RenderWorldEntity* canvasNode = world.Find(canvas);
    if (!canvasNode || !canvasNode->visible || canvasNode->canvas.moduleRendering) return;
    const Bounds layout = CanvasBounds(canvasNode->canvas, GetViewportSize(), m_SafeMinUv, m_SafeMaxUv);
    for (const ECS::Entity child : canvasNode->children) {
        RenderCanvasNodeRecursive(r2d, world, child, layout.position, layout.size, layout.referenceScale, 0);
    }
}

void Canvas2D::RenderCanvasNodeRecursive(Renderer2D& r2d, const ::RenderWorld& world, ECS::Entity entity,
                                         glm::vec2 parentPos, glm::vec2 parentSize, float referenceScale, int depth) {
    if (depth > 32) return;  // 防御: 历史数据可能存在环, 限制深度避免死循环
    ++m_RenderStats.uiNodesVisited;
    // 可见性：实体或祖先被隐藏（SceneECS::SetVisible）→ 跳过自身与子树
    const RenderWorldEntity* node = world.Find(entity);
    if (node == nullptr || !node->visible) return;
    const glm::vec2 offset = node->hasTransform
        ? glm::vec2(node->transform.position.x, node->transform.position.y)
        : glm::vec2(0.0f);
    const auto bounds = LayoutNode({parentPos, parentSize, referenceScale}, offset,
        node->hasTransform ? glm::vec2(node->transform.scale) : glm::vec2(1.0f),
        node->hasSprite ? &node->sprite : nullptr,
        node->hasText ? &node->text : nullptr,
        node->hasButton ? &node->button : nullptr,
        node->hasSlice9 ? &node->slice9 : nullptr);
    CustomWidgetType custom;const bool registered=node->hasUiWidget&&FindWidgetType(node->uiWidget.painter,custom);
    if(registered&&custom.visible&&!custom.visible(entity))return;
    const auto state=r2d.SaveStateDepth();
    if(node->hasUiWidget&&node->uiWidget.clipSelf)r2d.PushClipRect(bounds.position,bounds.size);
    if(registered&&custom.draw){
        auto local=glm::mat3(1);const float angle=node->hasTransform?glm::radians(node->transform.eulerAngles.z):0;
        const glm::vec2 center=bounds.size*.5f;
        local[0]={std::cos(angle),std::sin(angle),0};local[1]={-std::sin(angle),std::cos(angle),0};
        local[2]=glm::vec3(bounds.position+center-glm::vec2(local*glm::vec3(center,0)),1);
        const auto transformDepth=r2d.SaveStateDepth();r2d.PushTransform(local);
        WidgetDrawContext context{r2d,*node,bounds.position,bounds.size,r2d.GetClipRect(),referenceScale,
            node->hasSprite?node->sprite.hovered:node->hasButton?node->button.hovered:false,IsWidgetPressed(entity)};
        try{custom.draw(context);}catch(const std::exception& error){LOGE("[CustomUI] Painter failed: %s",error.what());}
        catch(...){LOGE("[CustomUI] Painter failed");}
        r2d.RestoreStateDepth(transformDepth);
    }else if(node->hasSprite&&node->sprite.isUI)RenderSpriteEntityAt(r2d,*node,bounds.position,bounds.size,referenceScale);
    else if(node->hasText&&node->text.isUI)RenderTextEntity(r2d,*node,bounds.position,referenceScale);
    else{
        if(node->hasButton&&node->button.isUI)RenderButtonEntity(r2d,*node,bounds.position,bounds.size,referenceScale);
        if(node->hasSlice9&&node->slice9.isUI)RenderSlice9Entity(r2d,*node,bounds.position,referenceScale);
    }
    r2d.RestoreStateDepth(state);
    if(node->hasUiWidget&&node->uiWidget.clipChildren)r2d.PushClipRect(bounds.position,bounds.size);
    if(!r2d.GetClipRect().Empty())for(auto child:node->children)
        RenderCanvasNodeRecursive(r2d,world,child,bounds.position,bounds.size,referenceScale,depth+1);
    r2d.RestoreStateDepth(state);

}

void Canvas2D::RenderSpriteEntity(Renderer2D& r2d, const RenderWorldEntity& entity, glm::vec2 absPos) {
    if (!entity.hasSprite) return;
    const auto& s2d = entity.sprite;
    const glm::vec3 scale = entity.hasTransform ? entity.transform.scale : glm::vec3(1.0f);
    glm::vec2 size(s2d.width * scale.x, s2d.height * scale.y);
    RenderSpriteEntityAt(r2d, entity, absPos, size);
}

void Canvas2D::RenderSpriteEntityAt(Renderer2D& r2d, const RenderWorldEntity& entity, glm::vec2 pos,
                                    glm::vec2 size, float referenceScale) {
    if (!entity.hasSprite) return;
    const auto& s2d = entity.sprite;
    if (!m_RenderingUI) ++m_RenderStats.worldSpriteCandidates;
    // A Button may draw a label extending beyond its background. Let the
    // renderer test each of those primitives rather than cull the whole node.
    const bool canCullNode = !m_RenderingUI && s2d.type != RenderSpriteType::Button;
    const int materialMode = SpriteMaterialShaderMode(s2d.colorMode, s2d.blendMode);
    auto drawSprite = [&](glm::vec2 position, glm::vec2 extent, VkDescriptorSet texture,
                          glm::vec2 uv0, glm::vec2 uv1, glm::vec4 color) {
        Quad2D quad;
        quad.p0 = position;
        quad.p1 = position + glm::vec2(extent.x, 0);
        quad.p2 = position + extent;
        quad.p3 = position + glm::vec2(0, extent.y);
        quad.texture = texture;
        quad.uv0 = uv0; quad.uv1 = uv1; quad.color = color;
        quad.layer = s2d.layer; quad.shaderMode = materialMode;
        r2d.DrawQuad(quad);
    };

    // 2D 旋转(绕实体中心, z 轴)。旋转时手动构建四边形(四角旋转)。
    const float rotDeg = entity.hasTransform ? entity.transform.eulerAngles.z : 0.0f;
    if (fabsf(rotDeg) > 0.01f) {
        const float rad = glm::radians(rotDeg);
        const float cA = cosf(rad), sA = sinf(rad);
        const glm::vec2 c = pos + size * 0.5f;
        const glm::vec2 half = size * 0.5f;
        Quad2D q;
        glm::vec2 corners[4] = {
            glm::vec2(-half.x, -half.y), glm::vec2(half.x, -half.y),
            glm::vec2(half.x,  half.y),  glm::vec2(-half.x,  half.y)
        };
        for (int i = 0; i < 4; i++) {
            glm::vec2 r(corners[i].x * cA - corners[i].y * sA,
                        corners[i].x * sA + corners[i].y * cA);
            glm::vec2 v = c + r;
            if (i == 0) q.p0 = v; else if (i == 1) q.p1 = v;
            else if (i == 2) q.p2 = v; else q.p3 = v;
        }
        if (canCullNode && !r2d.IsQuadVisible(q.p0, q.p1, q.p2, q.p3)) {
            ++m_RenderStats.culledWorldSprites;
            return;
        }
        q.uv0 = s2d.uv0; q.uv1 = s2d.uv1;
        q.color = ApplyCanvasOpacity(
            (s2d.type == RenderSpriteType::Button && s2d.hovered)
                ? glm::vec4(0.25f, 0.30f, 0.45f, 1.0f) : s2d.color,
            m_RenderingUI);
        q.texture = s2d.texture.empty() ? r2d.GetWhiteTexture() : r2d.GetTexture(s2d.texture);
        q.layer = s2d.layer;
        q.shaderMode = materialMode;
        r2d.DrawQuad(q);
        return;
    }

    // Reject offscreen world tiles before a descriptor/name lookup or draw
    // collection. The renderer also clips direct callers, using the same VP.
    if (canCullNode && !r2d.IsQuadVisible(pos, pos + glm::vec2(size.x, 0),
                                          pos + size, pos + glm::vec2(0, size.y))) {
        ++m_RenderStats.culledWorldSprites;
        return;
    }
    const VkDescriptorSet tex = s2d.texture.empty() ? r2d.GetWhiteTexture() : r2d.GetTexture(s2d.texture);

    switch (s2d.type) {
    case RenderSpriteType::Rect:
        drawSprite(pos, size, r2d.GetWhiteTexture(), {0, 0}, {1, 1},
                   ApplyCanvasOpacity(s2d.color, m_RenderingUI));
        break;
    case RenderSpriteType::Sprite:
        drawSprite(pos, size, tex, s2d.uv0, s2d.uv1,
                   ApplyCanvasOpacity(s2d.color, m_RenderingUI));
        break;
    case RenderSpriteType::Button: {
        glm::vec4 c = s2d.hovered ? glm::vec4(0.25f, 0.30f, 0.45f, 1.0f) : s2d.color;
        drawSprite(pos, size, r2d.GetWhiteTexture(), {0, 0}, {1, 1},
                   ApplyCanvasOpacity(c, m_RenderingUI));
        if (!s2d.texture.empty()) {
            glm::vec2 iconSize = size * 0.6f;
            drawSprite(pos + (size - iconSize) * 0.5f, iconSize, tex,
                       s2d.uv0, s2d.uv1,
                       ApplyCanvasOpacity(glm::vec4(1.0f), m_RenderingUI));
        }
        // 按钮标签（SDF 渲染，居中；字号 0 = 自动取按钮高度 30%）
        if (!s2d.label.empty()) {
            TextRenderer& tr = TextRenderer::GetInstance();
            float fs = s2d.labelFontSize > 0.0f ? s2d.labelFontSize * referenceScale : size.y * 0.3f;
            float tw = tr.MeasureString(s2d.label, fs);
            // 水平居中；baseline 使字形视觉中心贴近按钮中心（近似：中心 + 行高补偿）
            float tx = pos.x + (size.x - tw) * 0.5f;
            float ty = pos.y + size.y * 0.5f + fs * 0.10f;
            tr.DrawStringSdf(s2d.label, tx, ty, fs,
                             ApplyCanvasOpacity(s2d.labelColor, m_RenderingUI),
                             s2d.layer + 1);
        }
        break;
    }
    }
}

void Canvas2D::RenderTextEntity(Renderer2D& r2d, const RenderWorldEntity& entity, glm::vec2 absPos,
                                float referenceScale) {
    if (!entity.hasText) return;
    (void)r2d;
    const auto& tc = entity.text;
    // 字号可被 Transform.scale.x 整体缩放（与 Sprite 的 scale 语义一致）
    float fontSize = tc.fontSize * referenceScale;
    if (entity.hasTransform) {
        fontSize *= entity.transform.scale.x;
        if (fontSize <= 0.0f) return;
    }

    // 测量（供命中测试/包围盒，渲染时更新）
    TextRenderer& tr = TextRenderer::GetInstance();
    switch (tc.renderMode) {
    case RenderTextMode::Msdf:
        (void)tr.GetSdfLineHeight(fontSize);  // SDF/MSDF 行高一致（基础字号行高×缩放）
        break;
    case RenderTextMode::Sdf:
        (void)tr.GetSdfLineHeight(fontSize);
        break;
    default:
        (void)tr.GetLineHeight(fontSize);
        break;
    }

    // 位置 = absPos（左下角 / baseline 起点，与 TextRenderer 的 x/y 语义一致）
    switch (tc.renderMode) {
    case RenderTextMode::Msdf:
        tr.DrawStringMsdf(tc.text, absPos.x, absPos.y, fontSize,
                          ApplyCanvasOpacity(tc.color, m_RenderingUI), tc.layer);
        break;
    case RenderTextMode::Sdf:
        tr.DrawStringSdf(tc.text, absPos.x, absPos.y, fontSize,
                         ApplyCanvasOpacity(tc.color, m_RenderingUI), tc.layer);
        break;
    default:
        tr.DrawString(tc.text, absPos.x, absPos.y, fontSize,
                      ApplyCanvasOpacity(tc.color, m_RenderingUI), tc.layer);
        break;
    }
}

void Canvas2D::RenderButtonEntity(Renderer2D& r2d, const RenderWorldEntity& entity, glm::vec2 absPos,
                                  glm::vec2 size, float referenceScale) {
    if (!entity.hasButton) return;
    const auto& bc = entity.button;
    // 填充矩形（hover 变色）
    glm::vec4 fill = bc.hovered ? bc.hoverColor : bc.fillColor;
    r2d.DrawRect(absPos, size, ApplyCanvasOpacity(fill, m_RenderingUI), bc.layer);
    // 按钮文字（SDF 渲染，居中；字号 0 = 自动取按钮高度 30%）
    if (!bc.text.empty()) {
        TextRenderer& tr = TextRenderer::GetInstance();
        float fs = bc.fontSize > 0.0f ? bc.fontSize * referenceScale : size.y * 0.3f;
        float tw = tr.MeasureString(bc.text, fs);
        float tx = absPos.x + (size.x - tw) * 0.5f;
        float ty = absPos.y + size.y * 0.5f + fs * 0.10f;
        tr.DrawStringSdf(bc.text, tx, ty, fs,
                         ApplyCanvasOpacity(bc.textColor, m_RenderingUI), bc.layer + 1);
    }
}

void Canvas2D::RenderSlice9Entity(Renderer2D& r2d, const RenderWorldEntity& entity, glm::vec2 absPos,
                                  float referenceScale) {
    if (!entity.hasSlice9) return;
    const auto& s9 = entity.slice9;
    // 尺寸可被 Transform.scale 缩放
    glm::vec2 size = glm::vec2(s9.width, s9.height) * referenceScale;
    if (entity.hasTransform) {
        size.x *= entity.transform.scale.x;
        size.y *= entity.transform.scale.y;
    }
    VkDescriptorSet tex = s9.texture.empty() ? r2d.GetWhiteTexture() : r2d.GetTexture(s9.texture);
    glm::vec2 srcSize(s9.texWidth, s9.texHeight);
    r2d.DrawSlice9(absPos, size, tex, s9.border, srcSize, s9.uv0, s9.uv1,
                   ApplyCanvasOpacity(s9.color, m_RenderingUI), s9.layer);
}

// ===== 锚点拉伸布局 =====
void Canvas2D::ComputeAnchorLayout(const glm::vec2& parentSize,
                                   const glm::vec2& anchorMin, const glm::vec2& anchorMax,
                                   const glm::vec2& posOffset, const glm::vec2& size,
                                   glm::vec2& outPos, glm::vec2& outSize,
                                   const glm::vec2& pivot) {
    outSize.x = parentSize.x * (anchorMax.x - anchorMin.x) + size.x;
    outSize.y = parentSize.y * (anchorMax.y - anchorMin.y) + size.y;
    // 保护：尺寸防止负值
    if (outSize.x < 0.0f) outSize.x = 0.0f;
    if (outSize.y < 0.0f) outSize.y = 0.0f;
    outPos.x = parentSize.x * anchorMin.x + posOffset.x - outSize.x * pivot.x;
    outPos.y = parentSize.y * anchorMin.y + posOffset.y - outSize.y * pivot.y;
}

} // namespace UI
