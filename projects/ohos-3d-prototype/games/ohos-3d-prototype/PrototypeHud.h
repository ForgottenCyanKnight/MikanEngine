#pragma once
#include "UI/CustomWidget.h"
#include "Core/RuntimeDiagnostics.h"
#include <glm/glm.hpp>
#include <vulkan/vulkan.h>
#include <array>
#include <string>
#include <vector>
#include <unordered_map>

namespace inventory { struct State; }
namespace saves { struct Record; }
namespace minimap_ui { struct State; }
namespace OhosStudy {
// Pause is the source GameplaySettings screen. Settings is its MainMenu variant.
enum class Screen { Menu, Gameplay, Pause, Inventory, Shop, GameOver, Complete, Settings, SaveSelect, Growth, Loading };
struct EnemyHealthBar {glm::vec2 head{0};float health=100,maxHealth=100;};
struct HudState {
    Screen screen=Screen::Menu;
    std::string area="HALL",interactPrompt,status;
    float health=100,maxHealth=100,stamina=1;
    int gold=100,level=1,wave=0,alive=0,ammo=12,reserve=24,potions=3;
    bool pistolEquipped=false,swordDrawn=false,aiming=false,sprint=false,crouched=false;
    const inventory::State* inventory=nullptr;
    glm::vec3 position{0};
    float yaw=0,courseTime=0; // Radians / seconds, as in the source renderer.
    int checkpoint=0,checkpointCount=0,falls=0;
    bool courseFinished=false;
    std::vector<glm::vec3> enemyPositions;
    // Exact original settings values; root owns application and persistence.
    bool glassEnabled=true,settingFps=false,bloomEnabled=true,fxaaEnabled=true,wireframe=false;
    bool fsr2Available=false,fsr2Requested=false,fsr2Active=false;
    float lookSensitivityScale=1,renderScale=1,uiOpacity=.8f,settingsScroll=0,fpsAvgMs=0;
    int shadowQuality=2;
    bool weaponAvailable=true,swordAvailable=true,reloading=false,playerSwimming=false;
    int capacity=12;
    float pistolHitFlash=0,pistolShotAge=10,playerHitFlash=0;
    std::string animationState="Idle",portalLabel,workshopStep,helmetLabel;
    bool arenaMode=false,arenaComplete=false;
    float arenaCountdown=0;
    std::vector<EnemyHealthBar> enemyBars; // Original projection of local head (0,1.28,0).
    const minimap_ui::State* minimap=nullptr;
    bool nearSavePoint=false,growthOpen=false,saveSelection=false,pendingSaveLoad=false;
    const std::vector<saves::Record>* saveRecords=nullptr;
    int savePage=0;
    bool saveDeleteMode=false;
    unsigned saveDeleteId=0;
    bool loadingScreen=false;
    std::string loadingLabel="加载场景";
    float loadingProgress=0;
    Core::RuntimeDiagnosticsSnapshot diagnostics;
    uint32_t uiDrawCalls=0;
    uint64_t uiVertices=0,uiNodesVisited=0;
    double assetOpensPerSecond=0,decryptKilobytesPerSecond=0;
    double rebuildsPerSecond=0,idlesPerSecond=0;
};
struct SourceBox {float cx=0,cy=0,hw=0,hh=0,r=0;};
struct SourceShape {SourceBox box;glm::vec4 color{1};};
struct SourceText {std::string text;glm::vec2 position{0};float em=20;glm::vec4 color{1};bool center=true,shadow=true,pixels=false,glassTitle=false;};
struct SourceIcon {glm::vec2 position{0};float radius=0;glm::vec4 color{1};int index=0;};
struct SourceHit {std::string id,action;SourceBox box;bool press=false;};
struct SourceGeometry {glm::vec2 viewport{1280,720};std::vector<SourceShape> shapes;std::vector<SourceText> texts;std::vector<SourceIcon> icons;std::vector<SourceHit> hits;};
class Hud {
public:
    glm::vec2 move{0},lookDelta{0};
    float zoomDelta=0,scrollDelta=0; // Consume/reset each frame like original CameraInput.
    std::vector<std::string> actions;
    bool attackHeld=false,sprintHeld=false,crouchHeld=false;
    // Build original source geometry and synchronize authored ECS widget nodes.
    // Call once after RefreshHud, before Canvas input/render; never per widget.
    void SyncLayout(const HudState&);
    const SourceGeometry& Geometry()const{return geometry;}
    void Draw(const UI::WidgetDrawContext&,const HudState&);
    UI::WidgetEventResult Pointer(const UI::WidgetPointerEvent&);
    bool Visible(ECS::Entity,const HudState&)const;
    void ClearInput();
private:
    struct Contact {UI::CanvasPointerId id;std::string target;glm::vec2 point{0},last{0},down{0};bool drag=false;};
    std::vector<Contact> contacts;
    SourceGeometry geometry;
    ECS::EntityHandle document;
    std::unordered_map<std::string,ECS::EntityHandle> authoredNodes;
    bool loaded=false,gameplay=true,settings=false,sprintEnabled=false,pinching=false;
    float pinchDistance=0,opacity=.8f;
    glm::vec2 stickBase{0};bool stickActive=false;
    Screen builtScreen=Screen::Menu;
    VkDescriptorSet fontTexture{};
    std::array<VkDescriptorSet,4> actionTextures{};
    void Load(Renderer2D&);
    void Build(const HudState&,glm::vec2 viewport);
    void SyncHeld();
    void UpdateCameraContacts(bool accumulate);
    void Text(Renderer2D&,const SourceText&,glm::vec2 origin,int layer);
};
}
