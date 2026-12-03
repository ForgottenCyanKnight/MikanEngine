#pragma once
// Extracted from ForgottenCyanKnight/MikanEngine-ohos commit
// 26b899c040728b3ef3fc5af492f3d0b8d270b707, gameplay/save_session.inl.
// Only the renderer member-state/callback binding changed; all source drawing
// coordinates, labels, colors and ordering are preserved.
#include "../gameplay/source/progression.h"
#include <algorithm>
#include <cstdio>
namespace growth_ui {
struct Button {float cx,cy,hw,hh,r;};
inline Button Layout(int i,float w,float h){float m=std::min(w,h);if(i==0)return {w*.5f-m*.56f,h*.145f,m*.15f,m*.033f,m*.012f};return {w*.5f+m*.25f,h*(.36f+.14f*(i-1)),m*.12f,m*.042f,m*.012f};}
template<class Rect,class Text>
bool Draw(float w,float h,const progression::State& g,bool open,Rect rect,Text text){
    float m=std::min(w,h);const float white[4]={1,1,1,1},panel[4]={.08f,.13f,.19f,.98f},accent[4]={.16f,.33f,.45f,.96f};
    const auto draw=[&](const Button& b,const float* c){rect(b.cx,b.cy,b.hw,b.hh,b.r,c);};
    auto b=Layout(0,w,h);
    if(!open){draw(b,accent);text("角色加点",b.cx,b.cy,m*.025f,white);return false;}
    const float backdrop[4]={.02f,.035f,.055f,.6f};draw({w*.5f,h*.5f,w*.5f,h*.5f,0},backdrop);draw({w*.5f,h*.51f,std::min(w*.88f,m*1.65f)*.5f,h*.42f,m*.02f},panel);text("角色加点",w*.5f,h*.145f,m*.043f,white);draw(b,accent);text("返回背包",b.cx,b.cy,m*.025f,white);
    char label[128];std::snprintf(label,sizeof(label),"等级 %d    可用点数 %d",g.level,g.points);text(label,w*.5f,h*.22f,m*.04f,white);
    const char* names[]={"力量  攻击","防御  减伤","敏捷  移速"};const int values[]={g.strength,g.defense,g.agility};
    for(int i=0;i<3;++i){auto plus=Layout(i+1,w,h);std::snprintf(label,sizeof(label),"%s  %d  (+%d%%)",names[i],values[i],values[i]*(i==2?2:5));text(label,w*.5f-m*.18f,plus.cy,m*.028f,white);draw(plus,accent);text(g.points?"+1":"无点数",plus.cx,plus.cy,m*.025f,white);}
    text("每次升级获得3点 分配后在存档点保存",w*.5f,h*.86f,m*.025f,white);return true;
}
}
