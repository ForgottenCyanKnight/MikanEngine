// UI port of MikanEngine-ohos 26b899c040728b3ef3fc5af492f3d0b8d270b707.
// Source vulkan_sdl.cpp geometry/text helpers are retained in drawable pixels.
#include "PrototypeHud.h"
#include "SourceFontMetrics.h"
#include "ui_source/layout.h"
#include "ui_source/save_ui.h"
#include "ui_source/growth_ui.h"
#include "ui_source/minimap_ui.h"
#include "gameplay/SourceGameplay.h"
#include "Core/ProjectManager.h"
#include "Rendering/Renderer2D.h"
#include "Rendering/RenderWorld.h"
#include "Rendering/TexturePool.h"
#include "UI/Canvas2D.h"
#include "UI/UiDocument.h"
#include "ECS/Coordinator.h"
#include "ECS/SceneECS.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace OhosStudy {
namespace {
constexpr int ShapeSlots=512,TextSlots=128,IconSlots=4;
glm::vec4 Color(const float* c){return {c[0],c[1],c[2],c[3]};}
int Suffix(const std::string& id,size_t prefix){return std::atoi(id.c_str()+prefix);}
bool Hit(glm::vec2 point,const SourceBox& b){return source_ui::HitRect(point.x,point.y,{b.cx,b.cy,b.hw,b.hh,b.r});}
SourceBox ActionButton(int i,float w,float h){const float m=std::min(w,h),x=w-m*.17f,y=h-m*.16f;if(i==0)return {x,y,m*.090f,m*.090f,m*.090f};const float degrees[]={-90,-140,-190};const float a=degrees[i-1]*.01745329252f;return {x+std::cos(a)*m*.22f,y+std::sin(a)*m*.22f,m*.055f,m*.055f,m*.055f};}
SourceBox PistolButton(int i,float w,float h){const float m=std::min(w,h);if(i==0)return {w*.5f,h-m*.085f,m*.048f,m*.048f,m*.048f};return {w-m*(.68f-.18f*i),h-m*.61f,m*.052f,m*.052f,m*.052f};}
float TextWidth(const SourceText& t){float width=0;for(const char* cursor=t.text.c_str();*cursor;){auto* g=OhosFont::SdfFindGlyph(OhosFont::SdfNextCodepoint(&cursor));width+=(g&&g->w>0?g->advance:OhosFont::kSdfFontEm*.3f)*t.em/OhosFont::kSdfFontEm;}return width;}
glm::vec2 TextOrigin(const SourceText& t){if(t.pixels)return t.position;return t.position-glm::vec2(t.center?TextWidth(t)*.5f:0,45.f*t.em/OhosFont::kSdfFontEm*.5f);}
void Rounded(Renderer2D& r,glm::vec2 size,float radius,glm::vec4 color,int layer){
    radius=std::clamp(radius,0.f,std::min(size.x,size.y)*.5f);if(radius<.5f){r.DrawRect({0,0},size,color,layer);return;}
    r.DrawRect({radius,0},{size.x-2*radius,size.y},color,layer);r.DrawRect({0,radius},{radius,size.y-2*radius},color,layer);r.DrawRect({size.x-radius,radius},{radius,size.y-2*radius},color,layer);
    const glm::vec2 centers[]={{radius,radius},{size.x-radius,radius},{size.x-radius,size.y-radius},{radius,size.y-radius}};constexpr float Pi=3.14159265358979323846f;const float starts[]={Pi,Pi*1.5f,0,Pi*.5f};
    for(int corner=0;corner<4;++corner)for(int segment=0;segment<12;++segment){const float a=starts[corner]+Pi*.5f*segment/12,b=starts[corner]+Pi*.5f*(segment+1)/12;Tri2D t;t.p0=centers[corner];t.p1=t.p0+glm::vec2(std::cos(a),std::sin(a))*radius;t.p2=t.p0+glm::vec2(std::cos(b),std::sin(b))*radius;t.color=color;t.layer=layer;r.DrawTriangle(t);}
}
}

void Hud::Load(Renderer2D& r){
    if(loaded&&fontTexture&&r.GetTexture("ohos-prototype:font")==fontTexture)return;
    loaded=true;fontTexture={};actionTextures={};auto& project=ProjectManager::GetInstance();
    if(r.LoadTexture("ohos-prototype:font",project.ResolveAssetPath("assets/ui/SdfAtlas.png"),SamplerType::LinearClamp))fontTexture=r.GetTexture("ohos-prototype:font");
    const char* names[]={"attack","jump","sprint","crouch"};for(int i=0;i<4;++i){const std::string key=std::string("ohos-prototype:action:")+names[i];if(r.LoadTexture(key,project.ResolveAssetPath(std::string("assets/ui/actions/touch_")+names[i]+".png"),SamplerType::LinearClamp))actionTextures[i]=r.GetTexture(key);}
}

void Hud::Build(const HudState& s,glm::vec2 viewport){
    // Retain source command storage across frames and screen transitions.
    geometry.shapes.clear();geometry.texts.clear();geometry.icons.clear();geometry.hits.clear();geometry.viewport=viewport;const float w=viewport.x,h=viewport.y,m=std::min(w,h);if(w<=0||h<=0)return;
    const float white[]={1,1,1,.92f},panel[]={.30f,.32f,.36f,.55f},accent[]={.20f,.48f,.66f,1};
    const auto rect=[&](float x,float y,float hw,float hh,float radius,const float* color){geometry.shapes.push_back({{x,y,hw,hh,radius},Color(color)});};
    const auto box=[&](auto b,const float* color){rect(b.cx,b.cy,b.hw,b.hh,b.r,color);};
    const auto text=[&](const char* value,float x,float y,float em,const float* color,bool center=true,bool shadow=true){geometry.texts.push_back({value,{x,y},em,Color(color),center,shadow,false,s.glassEnabled&&std::string(value)=="MikanEngine"});};
    const auto center=[&](const char* value,float x,float y,float em,const float* color){text(value,x,y,em,color,true,true);};
    const auto hit=[&](std::string id,std::string action,auto b,bool press=false){geometry.hits.push_back({std::move(id),std::move(action),{b.cx,b.cy,b.hw,b.hh,b.r},press});};
    const auto menu=[&](source_ui::Screen screen,int i){return source_ui::MenuButtonLayout(screen,i,w,h,s.settingsScroll);};
    builtScreen=s.screen;gameplay=s.screen==Screen::Gameplay||s.screen==Screen::Complete;settings=s.screen==Screen::Settings||s.screen==Screen::Pause;
    opacity=s.uiOpacity;
    if(s.loadingScreen||s.screen==Screen::Loading){
        // Vulkan source: DrawLoadingScreen clamps progress, then the loading
        // branch of BuildUiGeometry emits exactly this label and these panels.
        // Unlike its separate GLES backend it keeps the previous scene/glass/
        // opacity settings, and does not add a title, subtitle or percentage.
        gameplay=settings=false;
        const float progress=std::clamp(s.loadingProgress,0.0f,1.0f);
        const float bg[]={.025f,.045f,.075f,1};
        rect(w*.5f,h*.5f,w*.5f,h*.5f,0,bg);
        center(s.loadingLabel.c_str(),w*.5f,h*.44f,m*.036f,white);
        rect(w*.5f,h*.56f,m*.32f,m*.018f,m*.009f,panel);
        if(progress>0)rect(w*.5f-m*.32f+m*.32f*progress,h*.56f,m*.32f*progress,m*.018f,m*.009f,accent);
        return;
    }
    if(s.screen==Screen::SaveSelect||(s.screen==Screen::Menu&&s.saveSelection)){
        static const std::vector<saves::Record> empty;const auto& records=s.saveRecords?*s.saveRecords:empty;
        save_ui::Draw(w,h,records,s.savePage,s.saveDeleteMode,s.saveDeleteId,s.status,rect,center);
        if(!s.pendingSaveLoad)for(int i=0;i<=7;++i)if(save_ui::Visible(i,int(records.size()),s.savePage,s.saveDeleteMode,s.saveDeleteId)){
            const std::string action=i<3?"select-save:"+std::to_string(i):i==3?(s.saveDeleteId?"confirm-delete":"new-game"):i==4?(s.saveDeleteId?"cancel-delete":"close-saves"):i==5?"save-prev":i==6?"save-next":"toggle-delete";
            hit("save"+std::to_string(i),action,save_ui::Layout(i,w,h));}
        return;
    }
    if(s.screen==Screen::Menu){text("MikanEngine",w*.5f,h*.20f,m*.105f,white,true,false);center("基于自研游戏引擎的鸿蒙系统客户端实例",w*.5f,h*.30f,m*.026f,white);auto start=menu(source_ui::Screen::MainMenu,0);box(start,accent);center("开始游戏",start.cx,start.cy,start.hh*.92f,white);hit("start","open-saves",start);auto set=menu(source_ui::Screen::MainMenu,1);box(set,panel);center("设置",set.cx,set.cy,set.hh*.85f,white);hit("settings","settings",set);return;}
    if(s.screen==Screen::GameOver){const float dim[]={.005f,.008f,.015f,.72f},danger[]={.72f,.16f,.12f,.88f};rect(w*.5f,h*.5f,w*.5f,h*.5f,0,dim);center("你死了",w*.5f,h*.36f,m*.085f,white);auto retry=menu(source_ui::Screen::GameplayRetry,0);box(retry,danger);center("重试",retry.cx,retry.cy,retry.hh*.88f,white);hit("retry","retry",retry);auto back=menu(source_ui::Screen::GameplayRetry,5);box(back,panel);center("菜单",back.cx,back.cy,back.hh*.52f,white);hit("menu","menu",back);return;}
    if(settings){char values[8][32]{};std::snprintf(values[0],32,"%s",s.settingFps?"开":"关");std::snprintf(values[1],32,"%.1f",s.lookSensitivityScale);std::snprintf(values[2],32,"%s",s.bloomEnabled?"开":"关");std::snprintf(values[3],32,"%.0f%%",s.renderScale*100);std::snprintf(values[4],32,"%.0f%%",s.uiOpacity*100);const char* quality[]={"关闭","低 1024","中 2048","高 4096"};std::snprintf(values[5],32,"%s",quality[std::clamp(s.shadowQuality,0,3)]);std::snprintf(values[6],32,"%s",s.glassEnabled?"开":"关");std::snprintf(values[7],32,"%s",s.fsr2Active?"FSR 2":(s.fxaaEnabled?"开":"关"));
        const char* fsr2=!s.fsr2Available?"不可用":s.fsr2Active?"开":s.fsr2Requested?"无法开启":"关";
        settings_ui::Draw(w,h,s.settingsScroll,values,fsr2,s.glassEnabled,rect,[&](const char* value,float x,float y,float em,const float* color,bool centered){text(value,x,y,em,color,centered,true);});
        for(int i=0;i<=12;++i)if(settings_ui::Visible(i,w,h,s.settingsScroll))hit("settings"+std::to_string(i),"settings"+std::to_string(i),settings_ui::Layout(i,w,h,s.settingsScroll));return;}
    if(s.screen==Screen::Inventory||s.screen==Screen::Growth){static const inventory::State empty;const auto& inventory=s.inventory?*s.inventory:empty;const bool growth=s.growthOpen||s.screen==Screen::Growth;
        if(!growth){inventory_ui::Draw(w,h,inventory,rect,center);hit("close","resume",inventory_ui::Layout(0,w,h));for(int i=0;i<4;++i)hit("equip"+std::to_string(i),"equip"+std::to_string(i),inventory_ui::Layout(i+1,w,h));for(int i=0;i<15;++i)hit("bag"+std::to_string(i),"bag"+std::to_string(i),inventory_ui::Layout(i+10,w,h));}
        growth_ui::Draw(w,h,inventory.growth,growth,rect,center);hit("growth","growth-toggle",growth_ui::Layout(0,w,h));if(growth)for(int i=0;i<3;++i)hit("growth"+std::to_string(i),"growth"+std::to_string(i),growth_ui::Layout(i+1,w,h));return;}
    if(s.screen==Screen::Shop){shop_ui::Draw(w,h,s.gold,rect,center);hit("close","resume",shop_ui::Layout(0,w,h));for(int i=0;i<5;++i)hit("buy"+std::to_string(i),"buy"+std::to_string(i),shop_ui::Layout(i+10,w,h));return;}
    if(!gameplay)return;
    if(!s.interactPrompt.empty()){auto b=source_ui::ChestButtonRect(w,h);box(b,accent);center(s.nearSavePoint?"保存游戏":"开启宝箱",b.cx,b.cy,b.hh*.52f,white);hit("interact","interact",b);}
    if(!s.status.empty())center(s.status.c_str(),w*.5f,m*.16f,m*.028f,white);

    const auto enemyBar=[&](const EnemyHealthBar& enemy){const float ratio=std::clamp(enemy.health/std::max(1.f,enemy.maxHealth),0.f,1.f),cy=enemy.head.y-m*.035f;const float frame[]={.035f,.045f,.060f,.90f},red[]={.92f,.18f,.18f,.96f};rect(enemy.head.x,cy,m*.090f,m*.010f,m*.007f,frame);if(ratio>0){const float hw=std::max(0.f,m*.090f-m*.004f)*ratio;rect(enemy.head.x-m*.090f+m*.004f+hw,cy,hw,std::max(0.f,m*.010f-m*.004f),std::max(0.f,m*.007f-m*.003f),red);}char label[32];std::snprintf(label,sizeof(label),"敌人 %.0f",enemy.health);center(label,enemy.head.x,cy-m*.022f,m*.020f,white);};
    if(s.arenaMode)for(const auto& enemy:s.enemyBars)enemyBar(enemy);
    if(s.arenaMode){char value[100];const float color[]={1,1,1,.96f};if(s.arenaComplete)std::snprintf(value,sizeof(value),"竞技场通关  4 / 4");else if(s.alive>0)std::snprintf(value,sizeof(value),"第 %d / 4 波  剩余 %d",s.wave,s.alive);else std::snprintf(value,sizeof(value),"第 %d / 4 波准备  %.0f",std::min(4,s.wave+1),std::ceil(s.arenaCountdown));center(value,w*.5f,m*.18f,m*.031f,color);}
    const float quick[]={.07f,.12f,.19f,.72f};rect(w*.5f,h-m*.085f,m*.185f,m*.064f,m*.025f,quick);
    if(s.swordAvailable){const SourceBox b{w*.5f-m*.12f,h-m*.085f,m*.048f,m*.048f,m*.048f};box(b,panel);center(inventory::kItemDefs[5].name,b.cx,b.cy,b.r*.55f,white);hit("sword","sword",b);}
    for(int i=0;i<(s.weaponAvailable?(s.pistolEquipped?4:1):0);++i){auto b=PistolButton(i,w,h);const float active[]={.22f,.48f,.68f,.75f};box(b,(i==0&&s.pistolEquipped)||(i==1&&s.aiming)?active:panel);const char* label=i==0?inventory::kItemDefs[0].name:i==1?"瞄准":i==2?"射击":"换弹";center(label,b.cx,b.cy,b.r*.55f,white);const char* ids[]={"pistol","aim","fire","reload"};hit(ids[i],i==2?"attack":ids[i],b);}
    const SourceBox potion{w*.5f+m*.12f,h-m*.085f,m*.048f,m*.048f,m*.048f};const float potionColor[]={.48f,.16f,.22f,.92f};box(potion,potionColor);char potionLabel[32];std::snprintf(potionLabel,sizeof(potionLabel),"药水×%d",s.potions);center(potionLabel,potion.cx,potion.cy,m*.018f,white);hit("potion","potion",potion);
    if(s.pistolEquipped){char ammo[64];std::snprintf(ammo,sizeof(ammo),s.reloading?"换弹中":"弹量 %d/%d 备弹 %d",s.ammo,s.capacity,s.reserve);center(ammo,w*.5f,h-m*.185f,m*.026f,white);}
    if(s.pistolEquipped&&s.aiming&&!s.playerSwimming){const float hitColor[]={1,.25f,.15f,1};center(s.pistolHitFlash>0?"×":"+",w*.5f,h*.5f,m*(s.pistolShotAge<.10f?.050f:.036f),s.pistolHitFlash>0?hitColor:white);}
    if(!s.portalLabel.empty()){const float gate[]={.06f,.24f,.29f,.85f};rect(w*.5f,m*.095f,m*.30f,m*.027f,m*.012f,gate);center(s.portalLabel.c_str(),w*.5f,m*.095f,m*.022f,white);}
    if(s.checkpointCount>0){char value[160];if(s.courseFinished)std::snprintf(value,sizeof(value),"COURSE CLEAR  |  %.1fs  |  FALLS %d  |  RETURN GATE AHEAD",s.courseTime,s.falls);else std::snprintf(value,sizeof(value),"PARKOUR  |  CHECKPOINT %d/%d  |  %.1fs  |  FALLS %d",s.checkpoint,s.checkpointCount-1,s.courseTime,s.falls);const float color[]={.98f,.80f,.35f,1};text(value,w*.5f,m*.15f,m*.025f,color,true,false);}
    if(!s.workshopStep.empty()){const float color[]={.4f,.85f,1,1};text(s.workshopStep.c_str(),w*.5f,m*(s.checkpointCount>0?.19f:.15f),m*.025f,color,true,false);}
    if(s.wireframe)center("WIREFRAME",w*.5f,m*.23f,m*.025f,white);if(!s.helmetLabel.empty())center(s.helmetLabel.c_str(),w*.5f,m*.27f,m*.024f,white);
    if(s.glassEnabled){const float tint[]={.10f,.20f,.27f,.60f};rect(m*.155f,m*.17f,m*.128f,m*.128f,m*.022f,tint);}
    static const minimap_ui::State defaultMap;const auto& map=s.minimap?*s.minimap:defaultMap;const auto enemy=s.enemyPositions.empty()?glm::vec3(0):s.enemyPositions.front();minimap_ui::Draw(w,h,s.position.x,s.position.z,s.yaw,enemy.x,enemy.z,!s.enemyPositions.empty(),map,rect,s.glassEnabled);
    const float ratio=std::clamp(s.health/std::max(1.f,s.maxHealth),0.f,1.f);const float frame[]={.035f,.045f,.060f,.86f},green[]={.20f,.82f,.32f,.94f},amber[]={.96f,.64f,.16f,.94f},red[]={.92f,.18f,.18f,.94f};rect(w*.5f,h-m*.060f,m*.145f,m*.018f,m*.012f,frame);if(ratio>0){const float hw=std::max(0.f,m*.145f-m*.004f)*ratio;rect(w*.5f-m*.145f+m*.004f+hw,h-m*.060f,hw,std::max(0.f,m*.018f-m*.004f),std::max(0.f,m*.012f-m*.003f),ratio>.5f?green:ratio>.25f?amber:red);}char health[32];std::snprintf(health,sizeof(health),"血量 %.0f",s.health);center(health,w*.5f,h-m*.060f,m*.030f,white);
    if(s.inventory){const auto& g=s.inventory->growth;char value[96];std::snprintf(value,sizeof(value),"Lv.%d EXP %d/%d +%d",g.level,g.xp,g.Required(),g.points);center(value,m*.46f,m*.129f,m*.020f,white);}
    if(!s.arenaMode)for(const auto& enemy:s.enemyBars)enemyBar(enemy);
    if(s.playerHitFlash>0){const float flash=std::min(s.playerHitFlash/.18f,1.f),color[]={.92f,.05f,.03f,.28f*flash*s.uiOpacity};rect(w*.5f,h*.5f,w*.5f+1,h*.5f+1,0,color);}
    const float radius=m*.11f;if(!stickActive)stickBase={w*.16f,h*.72f};const glm::vec2 knob=stickBase+glm::vec2(move.x,-move.y)*radius;
    const float stick[]={.30f,.32f,.36f,.40f},knobColor[]={stickActive?.78f:.60f,stickActive?.82f:.64f,stickActive?.90f:.72f,stickActive?.70f:.42f};rect(stickBase.x,stickBase.y,radius,radius,radius,stick);rect(knob.x,knob.y,radius*.55f,radius*.55f,radius*.55f,knobColor);hit("joystick","",SourceBox{stickBase.x,stickBase.y,radius*1.5f,radius*1.5f,radius*1.5f});
    const char* ids[]={"attack","jump","sprint","crouch"};for(int i=0;i<4;++i){auto b=ActionButton(i,w,h);const bool held=i==0?attackHeld:i==2?sprintHeld:i==3?crouchHeld:std::any_of(contacts.begin(),contacts.end(),[](const auto& p){return p.target=="jump";});const float color[]={held?.98f:.30f,held?.72f:.32f,held?.25f:.36f,held?.70f:.55f};rect(b.cx,b.cy,b.r+5,b.r+5,b.r+5,color);geometry.icons.push_back({{b.cx,b.cy},b.r,{held?1.f:.94f,held?.92f:.95f,held?.68f:.97f,held?.98f:.92f},i});hit(ids[i],ids[i],b,true);}
    if(s.settingFps){
        const auto& d=s.diagnostics;
        const auto timing=[](const auto& entries,uint32_t count,const char* name){
            for(uint32_t i=0;i<std::min(count,uint32_t(entries.size()));++i)
                if(std::strcmp(entries[i].name,name)==0)return entries[i].milliseconds;
            return -1.;
        };
        const auto cpu=[&](const char* name){return timing(d.cpu,d.cpuCount,name);};
        const auto gpu=[&](const char* name){return timing(d.gpu,d.gpuCount,name);};
        const auto number=[](double ms){char result[24];if(ms<0)std::snprintf(result,sizeof(result),"--");else std::snprintf(result,sizeof(result),"%.2f",ms);return std::string(result);};
        const float em=std::clamp(m*.027f,18.f,32.f);float y=24;
        const auto line=[&](const char* value,glm::vec4 color=glm::vec4(1,1,1,.97f)){
            geometry.texts.push_back({value,{24,y},em,color,false,true,true,false});y+=em*1.32f;
        };
        char value[180];
        std::snprintf(value,sizeof(value),"FPS %.1f  FRAME %.2f ms",s.fpsAvgMs>0?1000/s.fpsAvgMs:0,d.frameMs);line(value);
        std::snprintf(value,sizeof(value),"CPU UPDATE %.2f  RENDER WALL %.2f",d.updateMs,d.renderWallMs);line(value);
        std::snprintf(value,sizeof(value),"CPU LOGIC %s  SNAP %s  ANIM %s",number(cpu("cpu.logic")).c_str(),number(cpu("cpu.snapshot")).c_str(),number(cpu("cpu.animation")).c_str());line(value);
        std::snprintf(value,sizeof(value),"CPU PHYS %s  WORLD %s",number(cpu("cpu.physics")).c_str(),number(cpu("cpu.world")).c_str());line(value);
        const double frameFence=cpu("swapchain.frame_fence"),sharedFence=cpu("swapchain.offscreen_fence");
        const double fence=frameFence<0&&sharedFence<0?-1:std::max(0.,frameFence)+std::max(0.,sharedFence);
        std::snprintf(value,sizeof(value),"CPU PRESENT %.2f  FENCE %s  ACQ %s",d.presentMs,number(fence).c_str(),number(cpu("swapchain.acquire")).c_str());line(value,{1,.88f,.48f,.98f});
        std::snprintf(value,sizeof(value),"UI CPU COPY %s  DRAW %s",number(cpu("ui.capture.wall")).c_str(),number(cpu("ui.draw.wall")).c_str());line(value);
        if(d.gpuSupported&&d.gpuCount){
            std::snprintf(value,sizeof(value),"GPU FRAME %s ms  1/%u  AGE %.1fs",number(gpu("frame")).c_str(),d.gpuSampleIntervalFrames,d.gpuReadbackAgeMs*.001);line(value,{.55f,1,.78f,.98f});
            std::snprintf(value,sizeof(value),"GPU GEO %s  SHADOW %s  SKY %s",number(gpu("mobile.geometry")).c_str(),number(gpu("mobile.shadows")).c_str(),number(gpu("mobile.atmosphere")).c_str());line(value);
            std::snprintf(value,sizeof(value),"GPU BASE %s  SOURCE %s",number(gpu("mobile.native_lighting")).c_str(),number(gpu("pp.source_lighting")).c_str());line(value);
            double bloom=0;bool hasBloom=false;for(uint32_t i=0;i<d.gpuCount;++i)if(std::strncmp(d.gpu[i].name,"pp.bloom_",9)==0){bloom+=d.gpu[i].milliseconds;hasBloom=true;}
            std::snprintf(value,sizeof(value),"GPU SCENE %s  BLOOM %s  TONE %s  %s %s",number(gpu("pp.source_scene")).c_str(),number(hasBloom?bloom:-1).c_str(),number(gpu("pp.tonemap")).c_str(),s.fsr2Active?"FSR2":"AA",number(gpu(s.fsr2Active?"pp.fsr2":"pp.fxaa")).c_str());line(value);
            std::snprintf(value,sizeof(value),"GPU UI COPY %s  DRAW %s",number(gpu("ui.capture")).c_str(),number(gpu("ui.draw")).c_str());line(value);
        }else line("GPU TIMESTAMPS PENDING / UNAVAILABLE",{1,.88f,.48f,.98f});
        std::snprintf(value,sizeof(value),"SIZE G %ux%u  POST %ux%u",d.gameWidth,d.gameHeight,d.postWidth,d.postHeight);line(value);
        std::snprintf(value,sizeof(value),"UI DRAWS %u  VERTS %llu  VISIT %llu",s.uiDrawCalls,static_cast<unsigned long long>(s.uiVertices),static_cast<unsigned long long>(s.uiNodesVisited));line(value);
        std::snprintf(value,sizeof(value),"REBUILD/S %.1f  IDLE/S %.1f  TOTAL %llu/%llu",s.rebuildsPerSecond,s.idlesPerSecond,static_cast<unsigned long long>(d.swapchainRebuilds),static_cast<unsigned long long>(d.deviceIdleCalls));line(value);
        std::snprintf(value,sizeof(value),"IO OPEN/S %.1f  DECRYPT KB/S %.1f",s.assetOpensPerSecond,s.decryptKilobytesPerSecond);line(value);
        line(s.animationState.c_str(),{1,.88f,.48f,.98f});
    }
    auto set=menu(source_ui::Screen::Gameplay,0);box(set,panel);center("设置",set.cx,set.cy,set.hh*.58f,white);hit("pause","pause",set);auto bag=menu(source_ui::Screen::Gameplay,1);box(bag,panel);center("背包",bag.cx,bag.cy,bag.hh*.52f,white);hit("inventory","inventory",bag);auto shop=menu(source_ui::Screen::Gameplay,2);const float shopPanel[]={.55f,.42f,.12f,.60f};box(shop,shopPanel);center("商店",shop.cx,shop.cy,shop.hh*.52f,white);hit("shop","shop",shop);
}

void Hud::SyncLayout(const HudState& state){
    auto viewport=UI::Canvas2D::GetInstance().GetViewportSize();if(viewport.x<=0||viewport.y<=0)viewport={1280,720};Build(state,viewport);const auto root=UI::FindUiDocumentByPath("ui/hud.ui.json");if(root==ECS::INVALID_ENTITY)return;
    auto& ecs=ECS::Coordinator::GetInstance();if(!ecs.IsAlive(document)||document.entity!=root){authoredNodes.clear();document=ecs.GetEntityHandle(root);for(const auto entity:ECS::SceneECS::GetInstance().GetChildren(root))authoredNodes.emplace(UI::GetUiDocumentNodeId(entity),ecs.GetEntityHandle(entity));}
    const auto update=[&](const std::string& id,glm::vec2 p,glm::vec2 size){
        const auto found=authoredNodes.find(id);if(found==authoredNodes.end()||!ecs.IsAlive(found->second))return;
        const auto entity=found->second.entity;const auto next=glm::vec3(p.x,p.y,0);
        // Incremental RenderWorld capture keys transforms by their revision.
        // Keep the Canvas snapshot and the live hit geometry in agreement.
        if(ecs.GetComponent<ECS::TransformComponent>(entity).position!=next)
            ECS::SceneECS::GetInstance().SetPosition(entity,next);
        auto& sprite=ecs.GetComponent<ECS::Sprite2DComponent>(entity);sprite.width=size.x;sprite.height=size.y;sprite.anchorMin=sprite.anchorMax={0,0};
    };
    for(size_t i=0;i<geometry.shapes.size()&&i<ShapeSlots;++i){const auto& b=geometry.shapes[i].box;update("shape"+std::to_string(i),{b.cx-b.hw,b.cy-b.hh},{b.hw*2,b.hh*2});}
    for(size_t i=0;i<geometry.texts.size()&&i<TextSlots;++i){const auto& t=geometry.texts[i];update("text"+std::to_string(i),TextOrigin(t),{std::max(1.f,TextWidth(t)),t.em});}
    for(size_t i=0;i<geometry.icons.size()&&i<IconSlots;++i){const auto& icon=geometry.icons[i];const auto half=glm::vec2(icon.radius*.39f);update("icon"+std::to_string(i),icon.position-half,half*2.f);}
    update("look",{0,0},viewport);for(const auto& hit:geometry.hits)update(hit.id,{hit.box.cx-hit.box.hw,hit.box.cy-hit.box.hh},{hit.box.hw*2,hit.box.hh*2});
}

bool Hud::Visible(ECS::Entity entity,const HudState&)const{const auto id=UI::GetUiDocumentNodeId(entity);if(id.starts_with("shape"))return Suffix(id,5)<int(geometry.shapes.size());if(id.starts_with("text"))return Suffix(id,4)<int(geometry.texts.size());if(id.starts_with("icon"))return Suffix(id,4)<int(geometry.icons.size());if(id=="look")return true;return std::any_of(geometry.hits.begin(),geometry.hits.end(),[&](const auto& h){return h.id==id;});}

void Hud::Text(Renderer2D& r,const SourceText& text,glm::vec2 origin,int layer){
    if(!fontTexture||text.text.empty()||text.em<=0)return;const float scale=text.em/OhosFont::kSdfFontEm;const glm::vec2 pen=TextOrigin(text)-origin;constexpr float pad=(OhosFont::kSdfCellSize-OhosFont::kSdfFontEm)*.5f;
    const auto draw=[&](glm::vec2 offset,glm::vec4 tint,int atLayer){tint.a*=opacity;float x=pen.x;for(const char* cursor=text.text.c_str();*cursor;){const auto* g=OhosFont::SdfFindGlyph(OhosFont::SdfNextCodepoint(&cursor));if(!g||g->w<=0){x+=text.em*.3f;continue;}const auto p=glm::vec2(x+g->offsetX*scale,pen.y+g->offsetY*scale)+offset;Quad2D q;q.p0=p;q.p1=p+glm::vec2(g->w*scale,0);q.p2=p+glm::vec2(g->w,g->h)*scale;q.p3=p+glm::vec2(0,g->h*scale);q.uv0={(g->cellX+pad)/OhosFont::kSdfAtlasWidth,1-(g->cellY+pad+g->h)/OhosFont::kSdfAtlasHeight};q.uv1={(g->cellX+pad+g->w)/OhosFont::kSdfAtlasWidth,1-(g->cellY+pad)/OhosFont::kSdfAtlasHeight};q.texture=fontTexture;q.color=tint;q.layer=atLayer;q.shaderMode=text.glassTitle?SHADER_MODE_GLASS_SDF:SHADER_MODE_SDF;q.screenPxRange=OhosFont::kSdfPxRange*scale*(text.glassTitle?-1.f:1.f);r.DrawQuad(q);x+=g->advance*scale;}};
    if(text.shadow)draw({2,2},{0,0,0,.60f},layer);draw({0,0},text.color,layer+1);
}
void Hud::Draw(const UI::WidgetDrawContext& c,const HudState& state){const auto id=UI::GetUiDocumentNodeId(c.node.entity);auto& r=c.renderer;
    if(id.starts_with("shape")){const int i=Suffix(id,5);if(i<0||i>=int(geometry.shapes.size()))return;const auto& shape=geometry.shapes[i];auto color=shape.color;color.a*=opacity;r.DrawGlassRect({0,0},c.size,shape.box.r,color,100+i);return;}
    if(id.starts_with("text")){const int i=Suffix(id,4);if(i<0||i>=int(geometry.texts.size()))return;Load(r);Text(r,geometry.texts[i],c.position,2000+i*2);return;}
    if(id.starts_with("icon")){const int i=Suffix(id,4);if(i<0||i>=int(geometry.icons.size()))return;Load(r);const auto& icon=geometry.icons[i];if(actionTextures[icon.index]){auto color=icon.color;color.a*=opacity;r.DrawSprite({0,0},c.size,actionTextures[icon.index],{0,0},{1,1},color,1000+i);}return;}
}

void Hud::ClearInput(){contacts.clear();move=lookDelta={0,0};zoomDelta=scrollDelta=0;attackHeld=sprintHeld=crouchHeld=false;stickActive=pinching=false;pinchDistance=0;}
void Hud::SyncHeld(){attackHeld=crouchHeld=false;sprintHeld=sprintEnabled;move={0,0};stickActive=false;const float radius=std::max(1.f,std::min(geometry.viewport.x,geometry.viewport.y)*.11f);for(const auto& p:contacts){if(p.target=="attack")attackHeld=true;if(p.target=="crouch")crouchHeld=true;if(p.target=="joystick"){stickActive=true;auto d=(p.point-stickBase)/radius;const float len=glm::length(d);if(len>1)d/=len;move={d.x,-d.y};}}}
void Hud::UpdateCameraContacts(bool accumulate){std::vector<Contact*> camera;for(auto& p:contacts)if(p.target=="look")camera.push_back(&p);if(camera.size()>=2){const float distance=glm::length(camera[0]->point-camera[1]->point);if(!pinching){pinching=true;pinchDistance=distance;lookDelta={0,0};}else if(accumulate){zoomDelta+=distance-pinchDistance;pinchDistance=distance;}for(auto* p:camera)p->last=p->point;return;}if(pinching){pinching=false;pinchDistance=0;lookDelta={0,0};for(auto* p:camera)p->last=p->point;return;}if(accumulate&&!camera.empty()){auto* p=camera.front();lookDelta+=glm::clamp(p->point-p->last,glm::vec2(-50),glm::vec2(50));p->last=p->point;}}
UI::WidgetEventResult Hud::Pointer(const UI::WidgetPointerEvent& e){const auto id=UI::GetUiDocumentNodeId(e.target.entity);auto it=std::find_if(contacts.begin(),contacts.end(),[&](const auto& p){return p.id==e.id;});
    if(e.phase==UI::CanvasPointerPhase::Down){if(!gameplay&&!contacts.empty())return {true,false,false};if(it!=contacts.end())contacts.erase(it);std::string target=id;auto h=std::find_if(geometry.hits.begin(),geometry.hits.end(),[&](const auto& item){return item.id==id;});if(h==geometry.hits.end()||!Hit(e.position,h->box))target=gameplay?"look":"background";
        if(target=="joystick"&&stickActive)target="look";if(target=="joystick")stickBase=e.position;contacts.push_back({e.id,target,e.position,e.position,e.position,false});if(h!=geometry.hits.end()&&target==id&&h->press){if(target=="sprint")sprintEnabled=!sprintEnabled;actions.push_back(h->action);}SyncHeld();UpdateCameraContacts(false);return {true,true,false};}
    if(it==contacts.end())return {true,false,false};
    if(e.phase==UI::CanvasPointerPhase::Move){it->point=e.position;if(settings){if(std::abs(e.position.y-it->down.y)>geometry.viewport.y*.012f||it->drag){it->drag=true;scrollDelta+=it->last.y-e.position.y;}it->last=e.position;}UpdateCameraContacts(true);SyncHeld();return {true,true,false};}
    const auto target=it->target;const auto down=it->down;const bool dragged=it->drag;contacts.erase(it);UpdateCameraContacts(false);SyncHeld();
    if(e.phase==UI::CanvasPointerPhase::Up&&!dragged){const auto at=gameplay?e.position:down;for(const auto& h:geometry.hits){if(h.press||h.id=="joystick")continue;if(Hit(at,h.box)){if(!gameplay||(target!="look"&&target!="joystick"&&target!="attack"&&target!="jump"&&target!="sprint"&&target!="crouch"))actions.push_back(h.action);break;}}}return {true,false,false};
}
}
