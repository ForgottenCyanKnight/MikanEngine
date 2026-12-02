// Asset-free executable example of the public custom widget API.
#include "Game/IGameModule.h"
#include "Game/PluginExport.h"
#include "UI/CustomWidget.h"
#include "Rendering/Renderer2D.h"
#include "Rendering/RenderWorld.h"
#include <vector>
namespace {
class Fixture:public Game::IGameModule{
    std::vector<UI::WidgetTypeToken> tokens;
public:
    const char* GetName()const override{return "custom-ui-test";}
    void OnSceneLoaded()override{
        auto add=[&](const char* name,auto draw){UI::CustomWidgetType type;type.draw=draw;tokens.push_back(UI::RegisterWidgetType(name,std::move(type)));};
        add("test.background",[](const UI::WidgetDrawContext& c){c.renderer.DrawRect({0,0},c.size,{.02,.02,.02,1},0);});
        add("test.wide",[](const UI::WidgetDrawContext& c){auto& r=c.renderer;float s=c.referenceScale;glm::mat3 m(1);m[0][0]=m[1][1]=s;r.PushTransform(m);
            r.PushClipRect(c.position,c.size);r.DrawRect({-60,-60},{320,270},{.1,.9,.1,1},5);
            // Intentionally leave local pushes: the engine restores callback scope.
        });
        add("test.triangle",[](const UI::WidgetDrawContext& c){float s=c.referenceScale;Tri2D t;t.p0={-80*s,-80*s};t.p1={300*s,-80*s};t.p2={-80*s,300*s};t.color={.95,.1,.1,1};t.layer=5;t.texture=c.renderer.GetWhiteTexture();c.renderer.DrawTriangle(t);});
        add("test.sequence",[](const UI::WidgetDrawContext& c){auto& r=c.renderer;float s=c.referenceScale;
            r.PushClipRect(c.position,{70*s,100*s});r.DrawRect({0,0},c.size,{.9,.1,.1,1},6);r.PopClipRect();
            r.PushClipRect(c.position+glm::vec2(130*s,0),{70*s,100*s});r.DrawRect({0,0},c.size,{.1,.1,.95,1},6);r.PopClipRect();
            r.DrawRect({85*s,0},{30*s,100*s},{.95,.9,.1,1},6);
        });
    }
    void OnGameStop()override{for(auto token:tokens)UI::UnregisterWidgetType(token);tokens.clear();}
    void OnUpdate(float)override{}void OnKey(SDL_Keycode)override{}
};
Fixture fixture;
}
extern "C" MIKAN_GAME_MODULE_EXPORT const char* GetGameModuleName(){return "custom-ui-test";}
extern "C" MIKAN_GAME_MODULE_EXPORT Game::IGameModule* CreateGameModule(){return &fixture;}
