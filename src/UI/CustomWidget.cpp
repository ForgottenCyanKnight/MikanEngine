#include "UI/CustomWidget.h"
#include "UI/Canvas2D.h"
#include <unordered_map>
#include <utility>
namespace UI {
namespace {
struct Registered{WidgetTypeToken token;CustomWidgetType type;};
std::unordered_map<std::string,Registered> types;
WidgetTypeToken nextToken=0;
}
WidgetTypeToken RegisterWidgetType(std::string name,CustomWidgetType type){
    if(name.empty())return 0;
    if(auto found=types.find(name);found!=types.end())UnregisterWidgetType(found->second.token);
    auto token=++nextToken;types.insert_or_assign(std::move(name),Registered{token,std::move(type)});return token;
}
void UnregisterWidgetType(WidgetTypeToken token){
    std::string name;for(const auto& [key,value]:types)if(value.token==token){name=key;break;}
    if(name.empty())return;
    Canvas2D::GetInstance().CancelWidgetCaptures(token);
    auto found=types.find(name);if(found!=types.end()&&found->second.token==token)types.erase(found);
}
void ClearWidgetTypes(){Canvas2D::GetInstance().CancelPointers();types.clear();}
bool FindWidgetType(const std::string& name,CustomWidgetType& type,WidgetTypeToken* token){
    auto i=types.find(name);if(i==types.end())return false;
    type=i->second.type;if(token)*token=i->second.token;return true;
}
WidgetEventResult ButtonPointerBehavior(const WidgetPointerEvent& event,bool activateOnPress){
    return {true,event.phase==CanvasPointerPhase::Down,
        event.inside&&((activateOnPress&&event.phase==CanvasPointerPhase::Down)||(!activateOnPress&&event.captured&&event.phase==CanvasPointerPhase::Up))};
}
}
