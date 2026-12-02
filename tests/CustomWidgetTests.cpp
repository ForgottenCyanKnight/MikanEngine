#include "UI/CustomWidget.h"
#include "UI/UiDocument.h"
#include "UI/Canvas2D.h"
#include "Core/SceneSerializer.h"
#include "ECS/Coordinator.h"
#include "ECS/SceneECS.h"
#include <iostream>
#include <stdexcept>
#include <vector>
static void Check(bool value,const char* what){if(!value)throw std::runtime_error(what);}
int main()try{
    auto& scene=ECS::SceneECS::GetInstance();scene.Init();auto& ecs=ECS::Coordinator::GetInstance();auto& canvas=UI::Canvas2D::GetInstance();canvas.SetViewport(1000,600);
    UI::UiDocument doc;std::string error;
    Check(UI::ParseUiDocument(R"({"formatVersion":1,"canvas":{"width":1000,"height":600},"nodes":[{"id":"back","sprite":{"type":"button","width":600,"height":400,"layer":0}},{"id":"panel","position":[100,100],"sprite":{"width":200,"height":100},"widget":{"clipChildren":true,"raycastTarget":false},"children":[{"id":"pick","position":[150,10],"action":"pick","sprite":{"type":"button","width":120,"height":40,"layer":4},"widget":{"painter":"test.button"}}]}]})",doc,&error),error.c_str());
    auto root=UI::InstantiateUiDocument(doc);auto target=UI::FindUiDocumentNode(root,"pick"),panel=UI::FindUiDocumentNode(root,"panel"),back=UI::FindUiDocumentNode(root,"back");
    int clicks=0,background=0,cancels=0;std::vector<UI::WidgetPointerEvent> events;
    ecs.GetComponent<ECS::Sprite2DComponent>(target).onClick=[&]{++clicks;};ecs.GetComponent<ECS::Sprite2DComponent>(back).onClick=[&]{++background;};
    UI::CustomWidgetType type;type.pointer=[&](const auto& event){events.push_back(event);cancels+=event.phase==UI::CanvasPointerPhase::Cancel;return UI::ButtonPointerBehavior(event);};
    auto token=UI::RegisterWidgetType("test.button",type);
    const UI::CanvasPointerId first{7,1},second{7,2};
    auto point=[&](auto id,auto phase,float x,float y){return canvas.UpdatePointer(id,glm::vec2(x,y)/glm::vec2(1000,600),phase);};
    using Phase=UI::CanvasPointerPhase;
    canvas.BeginInputFrame();point(first,Phase::Down,330,120);point(first,Phase::Up,330,120);canvas.EndInputFrame();
    Check(events.empty()&&background==1,"clipped child intercepts an invisible area");
    canvas.BeginInputFrame();Check(point(first,Phase::Down,270,120),"custom down not consumed");Check(canvas.IsPointerCaptured(first),"missing pointer capture");
    point(first,Phase::Move,700,500);point(first,Phase::Up,700,500);canvas.EndInputFrame();
    Check(!events.back().inside&&events.back().captured&&events.back().phase==Phase::Up,"outside release not routed to captured widget");
    Check(clicks==0&&background==1&&!canvas.IsPointerCaptured(first),"outside release clicked through or retained capture");
    canvas.BeginInputFrame();point(first,Phase::Down,270,120);point(second,Phase::Down,275,120);
    Check(canvas.IsPointerCaptured(first)&&canvas.IsPointerCaptured(second),"multi-touch captures are not independent");
    point(first,Phase::Cancel,0,0);Check(!canvas.IsPointerCaptured(first)&&canvas.IsPointerCaptured(second),"cancel releases another pointer");
    point(second,Phase::Up,280,125);canvas.EndInputFrame();
    Check(cancels==1&&clicks==1&&canvas.WasActionPressed("pick"),"activation/cancel/action dispatch mismatch");
    // Stationary fingers still refresh their captured widget after a layout
    // change; they must not require a stream of OS finger-motion events.
    canvas.BeginInputFrame();point(first,Phase::Down,270,120);canvas.EndInputFrame();
    Check(events.back().phase==Phase::Move&&events.back().inside&&canvas.IsActionHeld("pick"),"stationary hold was not refreshed");
    ecs.GetComponent<ECS::TransformComponent>(panel).position.x+=100;
    canvas.BeginInputFrame();canvas.EndInputFrame();
    Check(events.back().phase==Phase::Move&&!events.back().inside&&!canvas.IsActionHeld("pick"),"stationary hold ignored moved layout");
    ecs.GetComponent<ECS::TransformComponent>(panel).position.x-=100;
    point(first,Phase::Up,270,120);
    Check(clicks==2,"stationary hold/release did not activate");
    canvas.BeginInputFrame();point(first,Phase::Down,270,120);scene.SetVisible(panel,false);canvas.EndInputFrame();
    Check(!canvas.IsPointerCaptured(first)&&cancels==2,"hidden ancestor retains pointer capture");scene.SetVisible(panel,true);point(first,Phase::Up,0,0);
    canvas.BeginInputFrame();point(first,Phase::Down,270,120);UI::UnregisterWidgetType(token);
    Check(!canvas.IsPointerCaptured(first)&&cancels==3,"unregister did not cancel capture");point(first,Phase::Up,0,0);
    token=UI::RegisterWidgetType("test.button",type);auto replacement=UI::RegisterWidgetType("test.button",type);UI::UnregisterWidgetType(token);
    UI::CustomWidgetType found;Check(UI::FindWidgetType("test.button",found),"stale token removed a replacement provider");
    std::string serialized;Check(UI::SerializeUiDocument(root,serialized,&error),error.c_str());UI::UiDocument restored;
    Check(UI::ParseUiDocument(serialized,restored,&error),error.c_str());Check(restored.nodes[1].widget->clipChildren&&restored.nodes[1].children[0].widget->painter=="test.button","widget data lost in UI save");
    canvas.BeginInputFrame();point(first,Phase::Down,270,120);scene.DestroyEntity(target);Check(!canvas.IsPointerCaptured(first)&&cancels==4,"destroyed entity retains capture");
    // A custom draw-only button retains the native click behavior.
    ecs.AddComponent(back,ECS::UiWidgetComponent{"test.draw"});
    UI::CustomWidgetType drawOnly;drawOnly.draw=[](const auto&){};UI::RegisterWidgetType("test.draw",drawOnly);point(first,Phase::Up,0,0);
    canvas.BeginInputFrame();point(first,Phase::Down,50,50);point(first,Phase::Up,50,50);Check(background==2,"draw-only widget lost native input");
    ECS::SceneSerializer serializer;auto snapshot=serializer.SerializePlaySnapshot();Check(!snapshot.empty(),"widget scene snapshot failed");
    Check(snapshot.find("uiWidget")!=std::string::npos,"native widget component not serialized");
    UI::CustomWidgetType removeOnClick;removeOnClick.pointer=[&](const auto& event){if(event.phase==Phase::Down)scene.DestroyEntity(event.target.entity);return UI::WidgetEventResult{true,false,true};};
    UI::RegisterWidgetType("test.draw",removeOnClick);canvas.BeginInputFrame();point(first,Phase::Down,50,50);point(first,Phase::Up,50,50);
    Check(background==2,"destroyed callback target activated stale onClick");
    UI::ClearWidgetTypes();Check(!UI::FindWidgetType("test.button",found),"project callbacks survive registry clear");
    std::cout<<"PASS: clipped hits, capture/outside release, multi-touch, cancellation, destruction, registrations, native fallback and serialization\n";
    return 0;
}catch(const std::exception& e){std::cerr<<"FAIL: "<<e.what()<<'\n';return 1;}
