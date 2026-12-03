#pragma once
// Extracted verbatim geometry from ForgottenCyanKnight/MikanEngine-ohos
// commit 26b899c040728b3ef3fc5af492f3d0b8d270b707, vulkan_sdl.cpp:
// MenuButtonLayout, ChestButtonRect and HitRect. Explicit arguments replace
// the original renderer members; the source drawable-surface coordinates stay.
#include "settings_ui.h"
#include "inventory_ui.h"
#include "shop_ui.h"
#include <cmath>
namespace source_ui {
struct Button {float cx,cy,hw,hh,r;};
enum class Screen {MainMenu,Settings,Gameplay,GameplaySettings,GameplayRetry,GameplayInventory,GameplayShop};
inline Button MenuButtonLayout(Screen screen,int index,float w,float h,float settingsScroll=0){
    const float mn=w<h?w:h;
    if(screen==Screen::Settings||screen==Screen::GameplaySettings){auto b=settings_ui::Layout(index,w,h,settingsScroll);return {b.cx,b.cy,b.hw,b.hh,b.r};}
    if(screen==Screen::GameplayRetry){
        if(index==0)return {w*.5f,h*.62f,mn*.22f,mn*.072f,mn*.072f};
        return {w*.95f,h*.085f,mn*.040f,mn*.040f,mn*.040f};
    }
    if(screen==Screen::Gameplay){
        const float r=mn*.055f;
        if(index==0)return {w-mn*.075f,mn*.085f,r,r,r};
        if(index==1)return {w-mn*.225f,mn*.085f,r,r,r};
        return {w-mn*.375f,mn*.085f,r,r,r};
    }
    if(screen==Screen::GameplayInventory){auto b=inventory_ui::Layout(index,w,h);return {b.cx,b.cy,b.hw,b.hh,b.r};}
    if(screen==Screen::GameplayShop){auto b=shop_ui::Layout(index,w,h);return {b.cx,b.cy,b.hw,b.hh,b.r};}
    if(screen==Screen::MainMenu){
        if(index==0)return {w*.5f,h*.60f,mn*.24f,mn*.072f,mn*.072f};
        return {w*.5f,h*.83f,mn*.24f,mn*.062f,mn*.062f};
    }
    static const float kRowY[4]={.26f,.40f,.54f,.68f};
    switch(index){
    case 0:return {w*.28f,h*kRowY[0],mn*.10f,mn*.055f,mn*.055f};
    case 1:return {w*.28f,h*kRowY[1],mn*.10f,mn*.055f,mn*.055f};
    case 2:return {w*.28f,h*kRowY[2],mn*.10f,mn*.055f,mn*.055f};
    case 3:return {w*.28f,h*kRowY[3],mn*.10f,mn*.055f,mn*.055f};
    default:return {w*.93f,h*.085f,mn*.048f,mn*.048f,mn*.048f};
    }
}
inline Button ChestButtonRect(float w,float h){const float mn=w<h?w:h;return {w*.5f,h-mn*.36f,mn*.095f,mn*.036f,mn*.036f};}
inline bool HitRect(float x,float y,const Button& button){
    const float ex=std::fabs(x-button.cx),ey=std::fabs(y-button.cy);
    if(ex>button.hw||ey>button.hh)return false;
    const float dx=ex-(button.hw-button.r)>0?ex-(button.hw-button.r):0;
    const float dy=ey-(button.hh-button.r)>0?ey-(button.hh-button.r):0;
    return dx*dx+dy*dy<=button.r*button.r;
}
}
