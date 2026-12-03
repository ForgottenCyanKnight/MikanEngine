#pragma once
// Extracted from ForgottenCyanKnight/MikanEngine-ohos commit
// 26b899c040728b3ef3fc5af492f3d0b8d270b707, gameplay/save_session.inl.
// Renderer member-state/callback bindings become explicit parameters; all
// source coordinates, labels, colors, draw ordering and visibility remain.
#include "../gameplay/source/save_store.h"
#include <algorithm>
#include <string>
#include <vector>
namespace save_ui {
struct Button {float cx,cy,hw,hh,r;};
inline Button Layout(int i,float w,float h){
    float m=std::min(w,h);
    if(i==7)return {w-m*.12f,m*.09f,m*.08f,m*.035f,m*.014f};
    if(i<3)return {w*.5f,h*(.31f+.16f*i),m*.48f,m*.065f,m*.016f};
    if(i==3)return {w*.5f,h*.83f,m*.24f,m*.052f,m*.024f};
    if(i==4)return {m*.12f,m*.09f,m*.08f,m*.035f,m*.014f};
    return {w*.5f+(i==5?-1:1)*m*.35f,h*.83f,m*.07f,m*.042f,m*.014f};
}
inline bool Visible(int i,int recordCount,int page,bool deleteMode,unsigned deleteId){
    if(deleteId)return i==3||i==4;
    if(i>=0&&i<3)return page*3+i<recordCount;
    if(i==3)return !deleteMode;
    if(i==4||i==7)return true;
    if(i==5)return page>0;
    if(i==6)return (page+1)*3<recordCount;
    return false;
}
template<class Rect,class Text>
void Draw(float w,float h,const std::vector<saves::Record>& records,int page,bool deleteMode,unsigned deleteId,const std::string& message,Rect rect,Text text){
    float m=std::min(w,h);
    const float white[4]={1,1,1,.96f},panel[4]={.07f,.13f,.21f,.85f},accent[4]={.12f,.42f,.55f,.95f};
    const float danger[4]={.65f,.16f,.18f,.95f};
    const auto draw=[&](const Button& b,const float* c){rect(b.cx,b.cy,b.hw,b.hh,b.r,c);};
    if(deleteId){
        text("删除存档",w*.5f,h*.12f,m*.054f,white);
        const std::string prompt="确认删除存档 "+std::to_string(deleteId)+"？";
        text(prompt.c_str(),w*.5f,h*.40f,m*.038f,white);
        text("删除后无法恢复",w*.5f,h*.50f,m*.028f,white);
        auto confirm=Layout(3,w,h);draw(confirm,danger);
        text("确认删除",confirm.cx,confirm.cy,m*.027f,white);
        auto cancel=Layout(4,w,h);draw(cancel,panel);
        text("取消",cancel.cx,cancel.cy,m*.027f,white);
        if(!message.empty())text(message.c_str(),w*.5f,h*.72f,m*.025f,white);
        return;
    }
    auto remove=Layout(7,w,h);draw(remove,deleteMode?danger:panel);
    text(deleteMode?"完成":"删除",remove.cx,remove.cy,m*.027f,white);
    if(deleteMode)text("点击要删除的存档",w*.5f,h*.20f,m*.027f,white);
    text("选择存档",w*.5f,h*.12f,m*.054f,white);
    if(records.empty())text("没有存档请创建新游戏",w*.5f,h*.43f,m*.035f,white);
    for(int i=0;i<3;++i){int at=page*3+i;if(at>=int(records.size()))break;
        const auto& r=records[at];auto b=Layout(i,w,h);draw(b,panel);
        const char* place=r.scene=="scenes/main.json"?"主场景":(r.scene=="scenes/forest_test.json"?"森林场景":"跑酷场景");
        std::string title="存档 "+std::to_string(r.id)+"  "+place;
        text(title.c_str(),b.cx,b.cy-b.hh*.4f,m*.029f,white);
        std::string date="最后保存 "+saves::Date(r.savedAt);
        text(date.c_str(),b.cx,b.cy+b.hh*.45f,m*.024f,white);
    }
    for(int i=3;i<=6;++i){
        if(i==3&&deleteMode)continue;
        if((i==5&&page==0)||(i==6&&(page+1)*3>=int(records.size())))continue;
        auto b=Layout(i,w,h);draw(b,i==3?accent:panel);
        text(i==3?"创建新游戏":(i==4?"返回":(i==5?"上页":"下页")),b.cx,b.cy,m*.027f,white);
    }
    std::string pageLabel=std::to_string(page+1)+" / "+std::to_string(std::max(1,(int(records.size())+2)/3));
    text(pageLabel.c_str(),w*.5f,h*.94f,m*.023f,white);
    if(!message.empty())text(message.c_str(),w*.5f,h*.72f,m*.025f,white);
}
}
