// Imported from ForgottenCyanKnight/MikanEngine-ohos commit 26b899c040728b3ef3fc5af492f3d0b8d270b707.
// Source geometry, labels, colors and draw ordering are preserved.
#pragma once
#include <algorithm>
#include <cmath>
namespace settings_ui {
struct Button {float cx,cy,hw,hh,r;};
inline float MaxScroll(float w,float h){float mn=std::min(w,h);return std::max(0.f,(10*.105f+.08f)*mn-(h*.78f-h*.28f));}
inline Button Layout(int i,float w,float h,float scroll){float mn=std::min(w,h);
    if(i==0)return {w*.5f+mn*.39f,h*.19f,mn*.042f,mn*.042f,mn*.018f};
    if(i==9)return {w*.5f,h*.86f,mn*.30f,mn*.040f,mn*.014f};
    if(i==12)i=9;
    return {w*.5f+mn*.23f,h*.28f+mn*.045f+(i-1)*mn*.105f-scroll,mn*.13f,mn*.035f,mn*.009f};
}
inline bool Visible(int i,float w,float h,float scroll){auto b=Layout(i,w,h,scroll);return i==0 || i==9 || (b.cy-b.hh>=h*.28f && b.cy+b.hh<=h*.78f);}
template<class Rect,class Text>
void Draw(float w,float h,float scroll,const char values[8][32],const char* fsr2,bool glass,Rect rect,Text text){
    float mn=std::min(w,h),left=w*.5f-mn*.36f;
    float panelCy=h*.5f+mn*.0125f,panelHalfHeight=mn*.4025f;
    const float bg[4]={.015f,.025f,.045f,.38f},rim[4]={.68f,.82f,.94f,.82f};
    const float panel[4]={.10f,.16f,.23f,.97f},row[4]={.12f,.20f,.28f,.82f};
    const float control[4]={.16f,.33f,.45f,.96f},white[4]={1,1,1,1};
    rect(w*.5f,h*.5f,w*.5f,h*.5f,0,bg);
    rect(w*.5f,panelCy,mn*.445f,panelHalfHeight,mn*.024f,rim);
    rect(w*.5f,panelCy,mn*.442f,panelHalfHeight-mn*.003f,mn*.022f,panel);
    text("设置",left,h*.19f,mn*.045f,white,false);
    auto close=Layout(0,w,h,scroll);rect(close.cx,close.cy,close.hw,close.hh,close.r,control);text("X",close.cx,close.cy,mn*.038f,white,true);
    static const char* labels[8]={"调试面板","视角灵敏度","泛光","渲染分辨率","UI透明度","阴影质量","液态玻璃","抗锯齿 (FXAA)"};
    for(int i=1;i<=8;i++)if(Visible(i,w,h,scroll)){
        auto b=Layout(i,w,h,scroll);rect(w*.5f,b.cy,mn*.405f,mn*.044f,mn*.010f,row);
        rect(b.cx,b.cy,b.hw,b.hh,b.r,control);
        text(labels[i-1],left,b.cy,mn*.028f,white,false);text(values[i-1],b.cx,b.cy,mn*.027f,white,true);
    }
    if(Visible(12,w,h,scroll)){
        const auto b=Layout(12,w,h,scroll);
        rect(w*.5f,b.cy,mn*.405f,mn*.044f,mn*.010f,row);
        rect(b.cx,b.cy,b.hw,b.hh,b.r,control);
        text("FSR 2",left,b.cy,mn*.028f,white,false);
        text(fsr2,b.cx,b.cy,mn*.027f,white,true);
    }
    if(Visible(10,w,h,scroll)){
        auto b=Layout(10,w,h,scroll);rect(w*.5f,b.cy,mn*.405f,mn*.044f,mn*.010f,row);
        rect(b.cx,b.cy,b.hw,b.hh,b.r,control);
        text("实验：HTML 小游戏",left,b.cy,mn*.028f,white,false);text("打开",b.cx,b.cy,mn*.027f,white,true);
    }
    if(Visible(11,w,h,scroll)){auto b=Layout(11,w,h,scroll);rect(w*.5f,b.cy,mn*.405f,mn*.044f,mn*.010f,row);rect(b.cx,b.cy,b.hw,b.hh,b.r,control);text("线框调试",left,b.cy,mn*.028f,white,false);text("切换",b.cx,b.cy,mn*.027f,white,true);}
    auto back=Layout(9,w,h,scroll);rect(back.cx,back.cy,back.hw,back.hh,back.r,control);text("返回主菜单",back.cx,back.cy,mn*.028f,white,true);
    float max=MaxScroll(w,h);
    if(max>0){float top=h*.28f,bottom=h*.78f,thumb=(bottom-top)*(bottom-top)/(bottom-top+max);
        rect(w*.5f+mn*.424f,(top+bottom)*.5f,mn*.0015f,(bottom-top)*.5f,0,row);
        rect(w*.5f+mn*.424f,top+thumb*.5f+(bottom-top-thumb)*scroll/max,mn*.002f,thumb*.5f,mn*.002f,white);}
}
}
