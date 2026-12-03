// Real project HUD -> ECS -> reused RenderWorld boundary, without a GPU/window.
#include "PrototypeHud.h"
#include "Core/ProjectManager.h"
#include "ECS/SceneECS.h"
#include "Rendering/RenderWorldBuilder.h"
#include "UI/Canvas2D.h"
#include "UI/UiDocument.h"
#include <filesystem>
#include <iostream>
#include <stdexcept>

namespace {
void Check(bool ok,const std::string& what){if(!ok)throw std::runtime_error(what);}
bool Near(glm::vec2 a,glm::vec2 b){return glm::length(a-b)<.02f;}
void CheckNode(const RenderWorld& world,ECS::Entity root,const std::string& id,
               glm::vec2 viewport,glm::vec2 expectedPosition,glm::vec2 expectedSize,
               const std::string& phase){
    const auto entity=UI::FindUiDocumentNode(root,id);
    const auto* snapshot=world.Find(entity);
    Check(snapshot&&snapshot->hasTransform&&snapshot->hasSprite,phase+": missing "+id);
    glm::vec2 livePosition,liveSize,renderPosition,renderSize;
    Check(UI::Canvas2D::GetEntityLayout(entity,viewport,livePosition,liveSize),phase+": no live bounds for "+id);
    Check(Near(livePosition,expectedPosition)&&Near(liveSize,expectedSize),phase+": source/live bounds differ for "+id);
    // Same anchor calculation used by RenderCanvasNodeRecursive, from immutable
    // snapshot data. This must agree with the independently queried live input.
    UI::Canvas2D::ComputeAnchorLayout(viewport,snapshot->sprite.anchorMin,snapshot->sprite.anchorMax,
        glm::vec2(snapshot->transform.position),{snapshot->sprite.width,snapshot->sprite.height},renderPosition,renderSize);
    renderSize*=glm::vec2(snapshot->transform.scale);
    if(!Near(renderPosition,livePosition)||!Near(renderSize,liveSize)){
        std::cerr<<phase<<" "<<id<<": snapshot ("<<renderPosition.x<<","<<renderPosition.y
                 <<") vs live ("<<livePosition.x<<","<<livePosition.y<<")\n";
        throw std::runtime_error(phase+": stale rendered layout for "+id);
    }
}
void CheckGeometry(const OhosStudy::Hud& hud,const RenderWorld& world,ECS::Entity root,const std::string& phase){
    const auto& g=hud.Geometry();
    for(size_t i=0;i<g.shapes.size();++i){const auto& b=g.shapes[i].box;
        CheckNode(world,root,"shape"+std::to_string(i),g.viewport,{b.cx-b.hw,b.cy-b.hh},{b.hw*2,b.hh*2},phase);}
    for(size_t i=0;i<g.icons.size();++i){const auto& icon=g.icons[i];const glm::vec2 half(icon.radius*.39f);
        CheckNode(world,root,"icon"+std::to_string(i),g.viewport,icon.position-half,half*2.f,phase);}
    for(const auto& hit:g.hits){const auto& b=hit.box;
        CheckNode(world,root,hit.id,g.viewport,{b.cx-b.hw,b.cy-b.hh},{b.hw*2,b.hh*2},phase);}
}
}

int main(int argc,char**argv)try{
    Check(argc==2,"Usage: MikanOhosHudLayoutSnapshotTests project-directory");
    const auto project=std::filesystem::absolute(argv[1]);
    Check(ProjectManager::GetInstance().SetProjectRoot(project.string()),"project root unavailable");
    ECS::SceneECS::GetInstance().Init();
    UI::UiDocument document;std::string error;
    Check(UI::LoadUiDocument((project/"ui/hud.ui.json").string(),document,&error),error);
    Check(!document.canvas.scaleWithViewport&&document.canvas.stretchToViewport&&!document.canvas.respectSafeArea,
          "test requires the source drawable-pixel canvas contract");
    const auto root=UI::InstantiateUiDocument(document,"ui/hud.ui.json",&error);
    Check(root!=ECS::INVALID_ENTITY,error);
    auto& canvas=UI::Canvas2D::GetInstance();OhosStudy::Hud hud;OhosStudy::HudState state;
    RenderWorld world;
    const auto capture=[&]{RenderWorldBuilder::Capture(world);RenderWorldBuilder::Finalize(world);};
    canvas.SetViewport(1280,720);hud.SyncLayout(state);capture();
    CheckGeometry(hud,world,root,"initial menu");
    const auto sceneVersion=world.entitySetVersion;
    const auto initialCount=world.entities.size();
    // Reuse this exact world and scene, as the mobile renderer does. No scene
    // recreation or full-capture flag is allowed to hide a missing revision.
    canvas.SetViewport(1280,856);hud.SyncLayout(state);capture();
    Check(world.incrementalCaptureUsed&&world.reusedTransformCount>0,"phone resize did not exercise capture reuse");
    CheckGeometry(hud,world,root,"phone-sized menu");
    canvas.SetViewport(2412,1084);hud.SyncLayout(state);capture();
    Check(world.incrementalCaptureUsed&&world.reusedTransformCount>0,"resize did not exercise capture reuse");
    CheckGeometry(hud,world,root,"resized menu");
    state.screen=OhosStudy::Screen::Gameplay;hud.SyncLayout(state);capture();
    Check(world.incrementalCaptureUsed&&world.reusedTransformCount>0,"screen switch did not exercise capture reuse");
    Check(hud.Geometry().icons.size()==4,"gameplay action icons missing from test");
    CheckGeometry(hud,world,root,"menu to gameplay");
    hud.SyncLayout(state);capture();
    Check(world.incrementalCaptureUsed&&world.reusedTransformCount>0&&world.recomputedTransformCount==0,
          "stable layout should reuse its transforms");
    CheckGeometry(hud,world,root,"stable gameplay");
    Check(world.entitySetVersion==sceneVersion&&world.entities.size()==initialCount,
          "test accidentally recreated the scene");
    std::cout<<"PASS: real HUD resize/screen switch matches rendered and live Canvas bounds; "
             <<world.reusedTransformCount<<" stable transforms reused, no GPU/window initialized\n";
    return 0;
}catch(const std::exception& e){std::cerr<<"FAIL: "<<e.what()<<'\n';return 1;}
