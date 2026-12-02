// Full-engine authoring contract: live layout, editable data and play snapshot
// restoration. No GPU/device initialization and no private gameplay assets.
#include "Core/ProjectManager.h"
#include "Core/SceneSerializer.h"
#include "ECS/SceneECS.h"
#include "ECS/Coordinator.h"
#include "UI/Canvas2D.h"
#include "UI/UiDocument.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <json.hpp>
using namespace ECS;
static void Check(bool ok,const char* what){if(!ok)throw std::runtime_error(what);}
int main(int argc,char**argv)try{
    Check(argc==2,"Usage: UiDocumentAuthoringTests temporary-output-directory");
    const auto dir=std::filesystem::absolute(argv[1]);std::filesystem::create_directories(dir/"ui");
    std::ofstream(dir/"project.json")<<R"({"formatVersion":1,"resourceRoot":".","scene":"main.json","assets":["ui/main.ui.json"]})";
    auto& project=ProjectManager::GetInstance();Check(project.SetProjectRoot(dir.string()),"project open");
    auto& scene=SceneECS::GetInstance();scene.Init();auto& ecs=Coordinator::GetInstance();
    UI::UiDocument doc;std::string error;
    Check(UI::ParseUiDocument(R"({"formatVersion":1,"canvas":{"name":"Authoring","width":1000,"height":600,"scaleWithViewport":true,"moduleRendering":true},"nodes":[{"id":"panel","position":[20,30],"sprite":{"width":400,"height":200},"children":[{"id":"button","position":[12,14],"action":"pause","sprite":{"type":"button","width":120,"height":48,"label":"Pause","labelFontSize":18,"colorMode":"mask","blendMode":"additive"}}]}]})",doc,&error),error.c_str());
    auto canvas=UI::InstantiateUiDocument(doc,"ui/main.ui.json",&error);Check(canvas!=INVALID_ENTITY,error.c_str());
    auto button=UI::FindUiDocumentNode(canvas,"button");Check(button!=INVALID_ENTITY,"authored node missing");
    glm::vec2 pos,size;Check(UI::Canvas2D::GetEntityLayout(button,{2000,1200},pos,size),"layout unavailable");
    Check(glm::length(pos-glm::vec2(64,88))<.01f&&glm::length(size-glm::vec2(240,96))<.01f,"nested scaled layout mismatch");
    scene.SetPosition(button,{32,34,0});auto& sprite=ecs.GetComponent<Sprite2DComponent>(button);
    sprite.width=180;sprite.label="Edited";sprite.color={.2,.6,.3,1};
    Check(UI::SetUiDocumentAction(button,"scene.basin"),"action editing failed");
    Check(UI::Canvas2D::GetEntityLayout(button,{2000,1200},pos,size),"edited layout unavailable");
    Check(glm::length(pos-glm::vec2(104,128))<.01f&&size.x==360,"property edits do not affect live layout");
    Check(UI::SaveUiDocument(canvas,(dir/"ui/main.ui.json").string(),&error),error.c_str());
    ECS::SceneSerializer serializer;Check(serializer.SaveScene((dir/"main.json").string()),"scene save failed");
    sprite.label="Unsaved";sprite.width=181;
    const auto snapshot=serializer.SerializePlaySnapshot();Check(!snapshot.empty(),"snapshot missing");
    sprite.label="Runtime mutation";scene.SetPosition(button,{999,999,0});UI::SetUiDocumentAction(button,"changed");
    Check(serializer.DeserializePlaySnapshot(snapshot),"play snapshot restore failed");
    canvas=UI::FindUiDocumentByPath("ui/main.ui.json");button=UI::FindUiDocumentNode(canvas,"button");
    Check(ecs.GetComponent<Sprite2DComponent>(button).label=="Unsaved"&&ecs.GetComponent<Sprite2DComponent>(button).width==181,"stop lost unsaved authoring edits");
    Check(UI::GetUiDocumentAction(button)=="scene.basin","stop failed to restore action");
    Check(ecs.GetComponent<Canvas2DComponent>(canvas).moduleRendering,"custom renderer mode lost in snapshot");
    Check(serializer.LoadScene((dir/"main.json").string()),"saved scene reopen failed");
    canvas=UI::FindUiDocumentByPath("ui/main.ui.json");button=UI::FindUiDocumentNode(canvas,"button");
    const auto& restored=ecs.GetComponent<Sprite2DComponent>(button);
    Check(restored.width==180&&restored.label=="Edited"&&restored.color.y==.6f,"UI properties lost after reopening");
    Check(restored.colorMode==SpriteColorMode2D::Mask&&restored.blendMode==SpriteBlendMode2D::Additive,"UI material modes lost");
    Check(UI::GetUiDocumentAction(button)=="scene.basin","saved action lost");
    // Module-rendered canvases retain layout but cannot double-dispatch native
    // Canvas input on top of the module's own hit testing.
    auto& input=UI::Canvas2D::GetInstance();input.SetViewport(2000,1200);input.BeginInputFrame();
    input.UpdatePointer({},glm::vec2(130,150)/glm::vec2(2000,1200),UI::CanvasPointerPhase::Down);input.EndInputFrame();
    Check(!input.WasActionPressed("scene.basin"),"custom canvas double-dispatched native UI input");
    std::cout<<"PASS: live nested UI edits, actions, material modes, save/reopen, play snapshot restore and custom input ownership\n";
    return 0;
}catch(const std::exception&e){std::cerr<<"FAIL: "<<e.what()<<'\n';return 1;}
