#define GLM_ENABLE_EXPERIMENTAL
#include "Game/IGameModule.h"
#include "Game/IEditorGameModule.h"
#include "Game/GameManager.h"
#include "Game/PluginExport.h"
#include "Core/CharacterMotor3D.h"
#include "Core/PhysicsGlobals.h"
#include "Core/ProjectManager.h"
#include "Core/SceneSerializer.h"
#include "Core/AssetIO.h"
#include "Core/InputSystem.h"
#include "Core/AudioManager.h"
#include "Core/RunMode.h"
#include "Core/RuntimeDiagnostics.h"
#include "Platform/BundledWebPage.h"
#include "ECS/SceneECS.h"
#include "Rendering/SceneRenderer.h"
#include "Rendering/ModelRenderer.h"
#include "Rendering/TexturePool.h"
#include "Rendering/Renderer2D.h"
#include "Rendering/PostProcessChain.h"
#include "Core/RenderGlobals.h"
#include "UI/CustomWidget.h"
#include "UI/Canvas2D.h"
#include "PrototypeHud.h"
#include "PrototypeWorkshop.h"
#include "PrototypeGeneratedScene.h"
#include "PrototypeMinimap.h"
#include "gameplay/NativeCombat.h"
#include "gameplay/SourceSession.h"
#include "ui_source/settings_ui.h"
#include "json.hpp"
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <glm/gtx/matrix_decompose.hpp>
#include <algorithm>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <filesystem>
#include <memory>
#include <unordered_map>
#include <utility>

namespace {
using Json=nlohmann::json;
using OhosStudy::Screen;
auto& Scene(){return ECS::SceneECS::GetInstance();}
auto& Ecs(){return ECS::Coordinator::GetInstance();}
std::string Resolve(const std::string& path){return ProjectManager::GetInstance().ResolveAssetPath(path);}
Json Read(const std::string& path){
    size_t size=0;std::unique_ptr<void,decltype(&SDL_free)> bytes(Core::AssetIO::LoadFile(Resolve(path).c_str(),&size),SDL_free);
    if(!bytes)throw std::runtime_error("Missing prototype resource: "+path);
    return Json::parse(static_cast<char*>(bytes.get()),static_cast<char*>(bytes.get())+size);
}
glm::vec3 V3(const Json& a,glm::vec3 fallback={0,0,0}){return a.is_array()&&a.size()==3?glm::vec3(a[0],a[1],a[2]):fallback;}
camera::Vec3 CV(glm::vec3 v){return {v.x,v.y,v.z};}
ohos_port::Vec3 OV(glm::vec3 v){return {v.x,v.y,v.z};}
glm::vec3 GV(camera::Vec3 v){return {v.x,v.y,v.z};}
struct Actor {
    ECS::EntityHandle root{},mesh{};
    std::unique_ptr<Physics::CharacterMotor3D> motor;
    float yaw=0;
    int clip=-1;
};
class Prototype final:public Game::IGameModule,public Game::IEditorGameModule {
    OhosStudy::Hud hud;
    OhosStudy::HudState display;
    UI::WidgetTypeToken widget=0;
    Actor player;
    std::vector<Actor> enemies;
    ECS::EntityHandle cameraEntity{},weapon{};
    Json source,index,actorInfo,normalization;
    std::unordered_map<std::string,int> clips;
    gameplay::ParkourProgress course;
    ohos_port::ParkourCourse courseDef;
    ohos_port::SourceFollowCamera followCamera;
    camera::ObstructionCamera& orbit=followCamera.obstruction;
    ohos_port::NativeCombat combat;
    inventory::State& inventory=combat.inventory;
    gameplay::PistolState& pistol=combat.pistol;
    gameplay::SwordState& sword=combat.sword;
    OhosStudy::PrototypeWorkshop workshop;
    OhosStudy::PrototypeGeneratedScene generated;
    OhosStudy::PrototypeMinimap minimap;
    ohos_port::SourceSettings settings;
    ohos_port::SourceSession session;
    ohos_port::SourceWorldActions worldActions;
    saves::Store saves;
    std::string area="main",pendingArea,status;
    std::string editorStartScene;
    Screen screen=Screen::Menu;
    float& health=combat.health;
    int& gold=combat.gold;
    float &camYaw=followCamera.yaw,&camPitch=followCamera.pitch,&camDistance=followCamera.distance;
    float elapsed=0,portalCooldown=2.5f,statusUntil=0;
    float actionTime=0,attackCooldown=0;
    int frame=0;
    bool loaded=false,editor=false,jumpRequested=false,attackRequested=false,interactRequested=false;
    bool audioLoaded=false,wasMouse=false,swimming=false;
    glm::vec2 lastMouse{0};
    glm::vec3 eye{0},viewDirection{0,0,-1};
    glm::vec3 muzzle{0};bool muzzleValid=false;
    glm::mat4 weaponMount{1};
    std::optional<saves::Record> pendingLoad;
    int loadingDelay=0,loadingFinish=0,sceneMode=1;
    bool crouchToggle=false;float settingsScroll=0;
    std::vector<ohos_port::Vec3> savePoints;
    std::optional<ohos_port::Vec3> chest;
    int nearSavePoint=-1;
public:
    const char* GetName()const override{return "ohos-3d-prototype";}
    void OnSceneLoaded()override{
        ReleaseActors();
        // Editor stop restores preview entities with new generations. Remove
        // those restored runtime roots before binding fresh character motors.
        const auto restoredRoots=Scene().GetRootEntities();
        for(auto e:restoredRoots){const auto name=Scene().GetName(e);
            if(name=="Prototype player"||name=="Equipped weapon"||name.starts_with("Arena enemy ")||name.starts_with("Source helmet display ")||name=="Source legacy demo ground"||name=="Source red activity light"||name=="Source blue spawn light"||name=="Source green healing light")Scene().DestroyEntityHierarchy(e);}
        if(widget)UI::UnregisterWidgetType(widget);
        actorInfo=Read("assets/actor.json");normalization=Read("assets/model-normalization.json").at("models");index=Read("assets/scene-index.json");
        clips.clear();for(const auto& c:actorInfo.at("animations"))clips[c.at("name")]=c.at("index");
        editor=g_RunMode==RunMode::Editor;
        UI::CustomWidgetType type;
        type.draw=[this](const UI::WidgetDrawContext& c){hud.Draw(c,display);};
        type.pointer=[this](const UI::WidgetPointerEvent& e){return hud.Pointer(e);};
        type.visible=[this](ECS::Entity e){return hud.Visible(e,display);};
        widget=UI::RegisterWidgetType("ohos.prototype",std::move(type));
        if(const char* path=std::getenv("MIKAN_OHOS_SAVE_ROOT")){std::filesystem::create_directories(path);saves.Open(std::string(path)+"/");}
        else if(char* path=SDL_GetPrefPath("MikanEngine","Ohos3DPrototype")){saves.Open(path);SDL_free(path);}
        BindInput();InitAudio();
        if(const char* diagnostic=std::getenv("MIKAN_OHOS_DIAGNOSTICS"))settings.debug=diagnostic[0]=='1';
        ApplySettings();Renderer2D::GetInstance().SetBackdropEnabled(settings.glass);
        area="main";
        for(const auto& entry:index.items())if(ProjectManager::GetInstance().GetActiveScenePath().find("/"+entry.key()+".json")!=std::string::npos)area=entry.key();
        SetupArea();ChangeScreen(std::getenv("MIKAN_OHOS_AUTOSTART")?Screen::Gameplay:Screen::Menu);RefreshHud();hud.SyncLayout(display);
        if(const char* testArea=std::getenv("MIKAN_OHOS_AREA"))pendingArea=testArea;
    }
    void OnUpdate(float)override{}
    void OnAlwaysUpdate(float dt)override{Update(dt,true);}
    void OnEditorUpdate(float dt,bool playing,bool paused)override{editor=true;Update(dt,playing&&!paused);}
    void OnGameStart()override{editorStartScene=ProjectManager::GetInstance().GetActiveScenePath();}
    void OnEditorStop()override{hud.ClearInput();screen=Screen::Menu;if(!editorStartScene.empty())ProjectManager::GetInstance().SetActiveScenePath(editorStartScene);}
    void OnGamePause()override{hud.ClearInput();}
    void OnGameStop()override{
        Core::SetRuntimeDiagnosticsEnabled(false);
        hud.ClearInput();ReleaseActors();loaded=false;
        if(widget)UI::UnregisterWidgetType(widget);widget=0;
        for(const char* key:{"ohos.music","ohos.hit","ohos.pistol","ohos.spring"})AudioManager::GetInstance().UnloadAudio(key);
        audioLoaded=false;Game::GameManager::GetInstance().SetWorldPaused(false);SetGameGraphicsOverrides({});
        Renderer2D::GetInstance().SetBackdropEnabled(false);if(g_TexturePool)g_TexturePool->RestoreDefaultEnvironment();
    }
    void OnKey(SDL_Keycode key)override{
        if(key==SDLK_ESCAPE||key==SDLK_P)hud.actions.push_back(screen==Screen::Gameplay?"pause":"resume");
        if(key==SDLK_I)hud.actions.push_back(screen==Screen::Inventory?"resume":"inventory");
        if(key==SDLK_B)hud.actions.push_back(screen==Screen::Shop?"resume":"shop");
        if(key==SDLK_F5)hud.actions.push_back("save");if(key==SDLK_F9)hud.actions.push_back("load");
        if(key==SDLK_E)hud.actions.push_back("interact");if(key==SDLK_Q)hud.actions.push_back("potion");
        if(key==SDLK_1)hud.actions.push_back("sword");if(key==SDLK_2)hud.actions.push_back("pistol");
        if(key==SDLK_R)hud.actions.push_back("reload");if(key==SDLK_RETURN&&screen==Screen::Menu)hud.actions.push_back("open-saves");
    }
private:
    void BindInput(){auto& i=Input::InputSystem::GetInstance();
        i.BindKey("ohos.left",SDLK_A);i.BindKey("ohos.left",SDLK_LEFT);i.BindKey("ohos.right",SDLK_D);i.BindKey("ohos.right",SDLK_RIGHT);
        i.BindKey("ohos.forward",SDLK_W);i.BindKey("ohos.forward",SDLK_UP);i.BindKey("ohos.back",SDLK_S);i.BindKey("ohos.back",SDLK_DOWN);
        i.BindKey("ohos.jump",SDLK_SPACE);i.BindKey("ohos.sprint",SDLK_LSHIFT);i.BindKey("ohos.crouch",SDLK_LCTRL);
        i.BindKey("ohos.attack",SDLK_J);i.BindMouseButton("ohos.attack",SDL_BUTTON_LEFT);
    }
    void InitAudio(){if(audioLoaded)return;auto& a=AudioManager::GetInstance();
        a.LoadAudio("ohos.hit",Resolve("assets/audio/hit.wav"));a.LoadAudio("ohos.pistol",Resolve("assets/audio/pistol.wav"));
        audioLoaded=true;
    }
    void InitEnvironment(){
        if(!g_TexturePool)return;
        const std::string raw="ohos-prototype-skybox",prefilter="ohos-prototype:prefilter",irradiance="ohos-prototype:irradiance",brdf="ohos-prototype:brdf";
        if(!g_TexturePool->GetTexture(raw)&&!g_TexturePool->LoadCubemapFromFaces(raw,Resolve("assets/skybox"),true))throw std::runtime_error("Cannot load source skybox");
        const auto data=Read("assets/skybox/ibl/source-ibl.json");
        for(const auto& item:data.at("textures").items()){
            const auto& spec=item.value();const std::string name=item.key()=="irradiance"?irradiance:prefilter;if(g_TexturePool->GetTexture(name))continue;
            size_t count=0;std::unique_ptr<void,decltype(&SDL_free)> bytes(Core::AssetIO::LoadFile(Resolve(spec.at("path")).c_str(),&count),SDL_free);
            if(!bytes)throw std::runtime_error("Cannot load source environment mip data");
            std::vector<CubemapMipLevel> levels;
            for(const auto& level:spec.at("levels")){CubemapMipLevel mip;mip.width=level.at("width");mip.height=level.at("height");for(size_t face=0;face<6;++face)mip.faceOffsets[face]=level.at("offset").get<VkDeviceSize>()+face*VkDeviceSize(mip.width)*mip.height*8;levels.push_back(mip);}
            std::vector<float> sh;if(spec.contains("shIrradiance27"))sh=spec.at("shIrradiance27").get<std::vector<float>>();
            if(!g_TexturePool->UploadCubemapMipChain(name,VK_FORMAT_R16G16B16A16_SFLOAT,std::span<const uint8_t>(static_cast<const uint8_t*>(bytes.get()),count),levels,sh.size()==27?sh.data():nullptr))throw std::runtime_error("Source environment upload failed");
        }
        if(!g_TexturePool->SetEnvironmentMap(prefilter,irradiance,raw,3.14159265358979323846f))throw std::runtime_error("Source environment selection failed");
        if(!g_TexturePool->GetTexture(brdf)&&!g_TexturePool->LoadTexture2D(brdf,Resolve("assets/BrdfLut.png"),SamplerType::LinearEnvironmentNoMip,false))throw std::runtime_error("Source BRDF LUT load failed");
        g_TexturePool->SetEnvironmentBrdfTexture(brdf);
    }
    void ReleaseActor(Actor& a){if(a.motor)a.motor->Shutdown();a.motor.reset();if(Ecs().IsAlive(a.root))Scene().DestroyEntityHierarchy(a.root.entity);a.root={};a.mesh={};}
    void ReleaseActors(){generated.Clear();ReleaseActor(player);for(auto& a:enemies)ReleaseActor(a);enemies.clear();
        if(Ecs().IsAlive(weapon))Scene().DestroyEntityHierarchy(weapon.entity);weapon={};muzzleValid=false;}
    Actor MakeActor(const std::string& name,glm::vec3 feet,float yaw){
        Actor a;a.yaw=yaw;auto root=Scene().CreateEmpty(name);a.root=Ecs().GetEntityHandle(root);
        auto mesh=Scene().CreateEmpty(name+" mesh");a.mesh=Ecs().GetEntityHandle(mesh);Scene().SetParent(mesh,root);
        ECS::MeshComponent m;m.type=ECS::MeshType::Model;m.modelPath=actorInfo.at("modelPath");Ecs().AddComponent(mesh,m);
        Ecs().AddComponent(mesh,ECS::RenderComponent{});ECS::AnimatorComponent anim;anim.clipIndex=clips.at("Idle_Loop");anim.transitionDuration=.15f;Ecs().AddComponent(mesh,anim);
        Scene().SetPosition(mesh,V3(actorInfo.at("rawModelTranslationAtFeet")));Scene().SetScale(mesh,glm::vec3(actorInfo.at("rawModelUniformScale").get<float>()));
        a.motor=std::make_unique<Physics::CharacterMotor3D>();Physics::CharacterMotor3D::Settings settings;settings.smoothHorizontal=!name.starts_with("Arena enemy ");
        if(!a.motor->Initialize(g_PhysicsManager,feet,settings))throw std::runtime_error("Character motor initialization failed");
        SyncActor(a);return a;
    }
    void SyncActor(Actor& a){if(!a.motor||!Ecs().IsAlive(a.root))return;Scene().SetPosition(a.root.entity,a.motor->GetPosition());Scene().SetRotation(a.root.entity,glm::angleAxis(a.yaw,glm::vec3(0,1,0)));}
    void Animate(Actor& a,const std::string& clip,bool loop=true,bool restart=false,float transition=.18f){
        if(!Ecs().IsAlive(a.mesh)||!clips.count(clip))return;auto& anim=Ecs().GetComponent<ECS::AnimatorComponent>(a.mesh.entity);
        const int next=clips.at(clip);if(a.clip!=next||restart){anim.clipIndex=next;anim.time=0;anim.loop=loop;anim.transitionDuration=transition;++anim.requestRevision;a.clip=next;}
        anim.playing=screen==Screen::Gameplay;
    }
    void SetupArea(){
        source=Read("assets/source-scenes/"+area+".source");if(!source.contains("gameplay"))source["gameplay"]=Json::object();
        if(!source["gameplay"].contains("playerSpawn"))source["gameplay"]["playerSpawn"]={0,3,3};const auto& game=source.at("gameplay");
        InitEnvironment();
        auto center=V3(game.value("playerSpawn",Json::array({0,.02,3})));player=MakeActor("Prototype player",center-glm::vec3(0,.96,0),0);
        cameraEntity={};for(auto e:Scene().GetHierarchyEntities())if(Ecs().HasComponent<ECS::CameraComponent>(e)){
            auto& camera=Ecs().GetComponent<ECS::CameraComponent>(e);camera.thirdPersonEnabled=false;
            if(camera.isMainCamera)cameraEntity=Ecs().GetEntityHandle(e);
        }
        if(!Ecs().IsAlive(cameraEntity)){auto e=Scene().CreateCamera("Prototype follow camera");cameraEntity=Ecs().GetEntityHandle(e);}
        auto& camera=Ecs().GetComponent<ECS::CameraComponent>(cameraEntity.entity);camera.isMainCamera=true;camera.fov=60;camera.nearPlane=.1f;camera.farPlane=400;camera.enableHiZCulling=false;
        followCamera.Reset(OV(center),area.find("parkour")!=std::string::npos);
        orbit.Reset();course={};courseDef={};swimming=false;crouchToggle=false;portalCooldown=2.5f;actionTime=attackCooldown=0;health=std::max(health,1.f);
        if(game.contains("parkour")){const auto& p=game.at("parkour");courseDef.enabled=p.value("enabled",true);courseDef.fallY=p.value("fallY",0.f);courseDef.revision=p.value("revision",1);courseDef.completionReward=p.value("completionReward",0);
            for(const auto& c:p.value("checkpoints",Json::array())){auto pos=V3(c.at("spawn"));auto half=V3(c.at("halfExtents"));courseDef.checkpoints.push_back({OV(pos),OV(half)});}}
        if(g_PhysicsSystemPtr)g_PhysicsSystemPtr->Update(0);
        std::vector<ohos_port::Vec3> gates;if(game.contains("arena"))for(const auto& g:game.at("arena").value("spawnGates",Json::array()))gates.push_back(OV(V3(g)));
        combat.ResetEncounter(game.contains("arena"),gates,game.value("enemyEnabled",false));combat.enemyDeathClipDuration=2.4f;enemies.resize(4);
        workshop.Load(source,index.at(area));generated.Generate(source,normalization);minimap.Load(source,index.at(area));
        savePoints.clear();for(const auto& point:game.value("savePoints",Json::array()))savePoints.push_back(OV(V3(point)));chest.reset();
        for(const auto& e:source.value("entities",Json::array()))if(e.contains("mesh")&&e.at("mesh").value("modelPath",std::string()).find("Chest")!=std::string::npos)chest=OV(V3(e.at("transform").at("position")));
        loaded=true;ApplySettings();UpdateCamera(.016f);RefreshHud();hud.SyncLayout(display);
    }
    void EnterArea(std::string next){
        if(next.starts_with("scenes/"))next=next.substr(7);if(next.ends_with(".json"))next.resize(next.size()-5);
        if(!index.contains(next)){status="Unknown area";return;}
        const auto savedPistol=pistol;const auto savedSword=sword;const float savedHealth=health;
        ReleaseActors();hud.ClearInput();
        ECS::SceneSerializer serializer;auto path=Resolve("scenes/"+next+".json");
        if(!serializer.LoadScene(path))throw std::runtime_error("Cannot enter area: "+next);
        ProjectManager::GetInstance().SetActiveScenePath(path);area=next;SetupArea();pistol=savedPistol;sword=savedSword;health=savedHealth;ChangeScreen(Screen::Gameplay);
    }
    void ChangeScreen(Screen next){if(next!=screen){hud.ClearInput();screen=next;}if(next!=Screen::Loading)sceneMode=next==Screen::Menu||next==Screen::Settings||next==Screen::SaveSelect?1:2;Game::GameManager::GetInstance().SetWorldPaused(next!=Screen::Gameplay);const bool animate=next==Screen::Gameplay||next==Screen::Menu||next==Screen::Settings||next==Screen::SaveSelect;
        if(Ecs().IsAlive(player.mesh))Ecs().GetComponent<ECS::AnimatorComponent>(player.mesh.entity).playing=animate;for(auto& a:enemies)if(Ecs().IsAlive(a.mesh))Ecs().GetComponent<ECS::AnimatorComponent>(a.mesh.entity).playing=animate;}
    void Message(const std::string& text){status=text;statusUntil=SDL_GetTicks()/1000.f+3.5f;}
    void ApplySettings(){GameGraphicsOverrides graphics;graphics.renderScale=settings.RenderScale();graphics.directionalShadowSize=int(settings.ShadowResolution());graphics.bloom=settings.bloom;graphics.fxaa=settings.fxaa;graphics.wireframe=settings.wireframe;graphics.fsr2=settings.fsr2;SetGameGraphicsOverrides(graphics);
        Core::SetRuntimeDiagnosticsEnabled(settings.debug);
        Renderer2D::GetInstance().SetBackdropEnabled(settings.glass);
        for(auto e:Scene().GetHierarchyEntities())if(Ecs().HasComponent<ECS::LightComponent>(e)){auto& l=Ecs().GetComponent<ECS::LightComponent>(e);if(l.type==ECS::LightComponent::Type::Directional)l.castShadow=settings.Shadows();}}
    void BeginLoad(const saves::Record& record){session.activeSaveId=record.id;pendingLoad=record;pendingArea=record.scene;loadingDelay=2;loadingFinish=0;ChangeScreen(Screen::Loading);}
    void Action(const std::string& id){
        if(id=="open-saves"){session.Open(saves);ChangeScreen(Screen::SaveSelect);return;}
        if(id=="close-saves"){session.Close();ChangeScreen(Screen::Menu);return;}
        if(id=="toggle-delete"){session.ToggleDelete(saves);return;}if(id=="cancel-delete"){session.CancelDelete();return;}
        if(id=="confirm-delete"){if(!session.ConfirmDelete(saves))Message("删除失败请重试");return;}
        if(id=="save-prev"){session.PreviousPage();return;}if(id=="save-next"){session.NextPage(saves);return;}
        if(id=="new-game"){if(auto record=session.NewGame(saves,std::time(nullptr)))BeginLoad(*record);else Message("创建失败请重试");return;}
        if(id.starts_with("select-save:")){if(auto record=session.Select(saves,std::atoi(id.c_str()+12)))BeginLoad(*record);return;}
        if(id=="settings"){settingsScroll=0;ChangeScreen(Screen::Settings);return;}
        if(id=="menu"){session.Close();ChangeScreen(Screen::Menu);settingsScroll=0;return;}
        if(id.starts_with("settings")){const int i=std::atoi(id.c_str()+8);if(i==0){ChangeScreen(screen==Screen::Pause?Screen::Gameplay:Screen::Menu);settingsScroll=0;}else if(i==9){ChangeScreen(Screen::Menu);settingsScroll=0;}else if(i==10){Platform::OpenBundledWebPage("assets/html/index.html");hud.ClearInput();}else if(i!=12||Rendering::IsRasterFsr2Supported()){settings.Cycle(i);ApplySettings();}return;}
        if(id=="growth-toggle"){ChangeScreen(screen==Screen::Growth?Screen::Inventory:Screen::Growth);return;}
        if(id.starts_with("growth")&&id.size()==7){inventory.growth.Spend(std::atoi(id.c_str()+6));return;}
        if(id=="resume"){ChangeScreen(Screen::Gameplay);return;}
        if(id=="pause"){ChangeScreen(Screen::Pause);return;}
        if(id=="inventory"){ChangeScreen(Screen::Inventory);return;}
        if(id=="shop"){ChangeScreen(Screen::Shop);return;}
        if(id=="hub"){pendingArea="main";return;}if(id=="arena"){pendingArea="arena";return;}if(id=="parkour"){pendingArea="physics_parkour";return;}
        if(id=="retry"){if(const auto* record=session.Current(saves)){BeginLoad(*record);}else{health=100;pistol.Reset();sword.Holster();pendingArea=area;}return;}if(id=="save"){Save();return;}if(id=="load"){Load();return;}
        if(id.starts_with("buy")){const int at=std::atoi(id.c_str()+3);ohos_port::Buy(at,gold,inventory,pistol);return;}
        if(id.starts_with("stat")){inventory.growth.Spend(std::atoi(id.c_str()+4));return;}
        if(id.starts_with("bag")){int i=std::atoi(id.c_str()+3);const auto* d=inventory.DefOf(i);if(d&&d->slot!=inventory::SlotType::Count)inventory.TapBag(i);CheckEquipment();return;}
        if(id.starts_with("equip")){inventory.TapEquip(std::atoi(id.c_str()+5));CheckEquipment();return;}
        if(screen!=Screen::Gameplay)return;
        if(id=="crouch")crouchToggle=!crouchToggle;
        if(id=="jump")jumpRequested=true;if(id=="attack")attackRequested=true;if(id=="interact")interactRequested=true;
        if(id=="potion")inventory.UsePotion(health,100);
        if(id=="pistol"){if(pistol.equipped)pistol.Holster();else{inventory.EquipPistol();if(inventory.HasPistol()){pistol.equipped=true;sword.Holster();}}}
        if(id=="sword"){if(sword.drawn)sword.Holster();else{inventory.EquipSword();if(inventory.HasSword()){sword.drawn=true;pistol.Holster();}}}
        if(id=="aim")pistol.Button(1);if(id=="reload")pistol.pendingReload=true;
    }
    void CheckEquipment(){if(!inventory.HasPistol())pistol.Holster();if(!inventory.HasSword())sword.Holster();}
    void Update(float dt,bool simulate){
        if(!loaded)return;dt=std::clamp(dt,0.f,.05f);++frame;
        DriveValidation();
        auto actions=std::move(hud.actions);hud.actions.clear();for(const auto& id:actions)Action(id);
        if(screen==Screen::Settings||screen==Screen::Pause){auto size=UI::Canvas2D::GetInstance().GetViewportSize();settingsScroll=std::clamp(settingsScroll+std::exchange(hud.scrollDelta,0.f),0.f,settings_ui::MaxScroll(size.x,size.y));}
        if(!pendingArea.empty()){
            if(loadingDelay>0)--loadingDelay;
            else{const bool loading=screen==Screen::Loading;const int previousMode=sceneMode;auto target=std::exchange(pendingArea,{});auto record=std::exchange(pendingLoad,std::nullopt);EnterArea(target);if(record)ApplyRecord(*record);if(loading){ChangeScreen(Screen::Loading);sceneMode=previousMode;loadingFinish=3;}}
        }
        if(loadingFinish>0&&--loadingFinish==0)ChangeScreen(Screen::Gameplay);
        generated.SetSceneMode(sceneMode);generated.Update(simulate?dt:0);
        if(!simulate||screen!=Screen::Gameplay){hud.lookDelta={0,0};hud.zoomDelta=0;if(simulate)UpdateCamera(dt);RefreshHud();hud.SyncLayout(display);Probe();return;}
        elapsed+=dt;portalCooldown=std::max(0.f,portalCooldown-dt);
        auto& input=Input::InputSystem::GetInstance();
        auto look=std::exchange(hud.lookDelta,glm::vec2(0));if(health<=0)look={0,0};
        const auto mouse=input.GetMousePosition();bool orbitMouse=input.IsMouseDown(SDL_BUTTON_RIGHT);
        if(health>0&&orbitMouse&&wasMouse)look+=mouse-lastMouse;lastMouse=mouse;wasMouse=orbitMouse;
        followCamera.Look(look.x,look.y,std::exchange(hud.zoomDelta,0.f)+input.GetScrollDelta().y*75.f,settings.Sensitivity());
        glm::vec2 move=hud.move+glm::vec2(input.GetAxis("ohos.left","ohos.right"),input.GetAxis("ohos.back","ohos.forward"));
        if(health<=0)move={0,0};
        if(glm::length(move)>1)move=glm::normalize(move);
        if(glm::length(move)<=.15f)move={0,0};
        const bool crouch=health>0&&(crouchToggle||input.IsDown("ohos.crouch"));
        player.motor->SetCrouched(crouch);
        const bool sprint=!player.motor->IsCrouched()&&(hud.sprintHeld||input.IsDown("ohos.sprint"));
        glm::vec3 direction=glm::vec3(std::cos(camYaw),0,std::sin(camYaw))*move.x+glm::vec3(std::sin(camYaw),0,-std::cos(camYaw))*move.y;
        const int active=pistol.equipped?0:(sword.drawn?5:-1);const auto stats=inventory.Stats(active);
        const bool wasSwimming=swimming;swimming=false;const auto water=source.value("water",Json::object());
        if(water.value("enabled",false)){auto wCenter=V3(water.value("center",Json::array({0,0,0})));auto ext=V3(water.value("halfExtents",Json::array({water.value("size",10.f)*.5f,0,water.value("size",10.f)*.5f})));const auto p=player.motor->GetPosition();
            const float fallback=water.value("size",10.f)*.5f;if(ext.x<=0)ext.x=fallback;if(ext.z<=0)ext.z=fallback;
            swimming=std::abs(p.x-wCenter.x)<=ext.x&&std::abs(p.z-wCenter.z)<=ext.z&&p.y<water.value("height",0.f)-(wasSwimming?.65f:.85f);}
        player.motor->SetSwimming(swimming,water.value("height",0.f));
        const float speed=(sprint?2.6f:1.3f)*stats.speed;
        if(glm::length(direction)>.01f){float desired=std::atan2(direction.x,direction.z);float delta=std::remainder(desired-player.yaw,6.2831853f);player.yaw+=std::clamp(delta,-12*dt,12*dt);}
        if(pistol.equipped&&pistol.aiming)player.yaw=std::atan2(std::sin(camYaw),-std::cos(camYaw));
        bool jump=(jumpRequested||input.IsPressed("ohos.jump"))&&!combat.playerActions.Jumping()&&combat.playerActions.state!=ohos_port::BodyAction::Attack;jumpRequested=false;
        if(!combat.PlayerCanMove())direction={0,0,0};
        workshop.Update(dt);minimap.Update();
        player.motor->Move(glm::vec2(direction.x,direction.z)*speed,dt,jump&&combat.PlayerCanMove());SyncActor(player);
        auto position=player.motor->GetPosition();const auto center=position+glm::vec3(0,.96f,0);
        if(course.Update(courseDef,OV(center),player.motor->IsGrounded(),dt)&&!courseDef.checkpoints.empty()){
            const auto p=courseDef.checkpoints[course.checkpoint].spawn;player.motor->Teleport(glm::vec3(p.x,p.y-.96f,p.z));SyncActor(player);followCamera.follow={p.x,p.y+.72f,p.z};orbit.Reset();combat.playerActions.Reset();}
        const int courseReward=course.ClaimCompletionReward(courseDef);gold+=courseReward;inventory.growth.Gain(courseReward);
        if(!courseDef.enabled&&position.y<-30){player.motor->Teleport(V3(source.at("gameplay").at("playerSpawn"))-glm::vec3(0,.96f,0));orbit.Reset();}
        if(source.at("gameplay").value("demoPropsEnabled",true))health=gameplay::HealNearLight(health,100,center.x,center.y,center.z,dt);
        UpdateCamera(dt);
        UpdateCombat(dt,direction,sprint,jump);
        CheckPortals();UpdateWeapon();RefreshHud();hud.SyncLayout(display);Probe();
    }
    void UpdateCamera(float dt){if(!Ecs().IsAlive(cameraEntity)||!player.motor)return;
        const auto center=player.motor->GetPosition()+glm::vec3(0,.96f,0);auto size=UI::Canvas2D::GetInstance().GetViewportSize();const float aspect=size.y>0?size.x/size.y:16.f/9;
        const bool menu=screen==Screen::Menu||screen==Screen::Settings||screen==Screen::SaveSelect;
        auto placement=followCamera.Resolve(OV(center),health>0,pistol.equipped&&pistol.aiming,screen==Screen::Gameplay,menu,dt,.1f,60,aspect,
            [](float x,float y,float z,float dx,float dy,float dz,float distance,float radius){glm::vec3 start{x,y,z};return g_PhysicsManager.CastSolidSphere(start,start+glm::vec3(dx,dy,dz)*distance,radius)*distance;});
        const auto direction=followCamera.ViewDirection();viewDirection={direction.x,direction.y,direction.z};
        eye=GV(placement.eye);auto target=GV(placement.focus);
        if(glm::distance(eye,target)<.001f)target=eye+viewDirection;
        Scene().SetPosition(cameraEntity.entity,eye);Scene().SetRotation(cameraEntity.entity,glm::quat_cast(glm::inverse(glm::lookAt(eye,target,glm::vec3(0,1,0)))));
    }
    void UpdateCombat(float dt,glm::vec3 move,bool sprint,bool jump){
        ohos_port::CombatInput input;input.playerCenter=OV(player.motor->GetPosition()+glm::vec3(0,.96f,0));input.playerYaw=player.yaw;
        input.cameraEye=OV(eye);input.rayDirection=OV(viewDirection);input.muzzle=OV(muzzle);input.muzzleValid=muzzleValid;input.moving=glm::length(move)>.1f;input.sprinting=sprint;
        input.grounded=player.motor->IsGrounded();input.jumpPressed=jump;input.crouching=player.motor->IsCrouched();input.swimming=swimming;
        input.attackPressed=attackRequested||Input::InputSystem::GetInstance().IsPressed("ohos.attack");
        attackRequested=false;
        combat.attackClipDuration=sword.drawn?1.5333333f:.8666667f;
        for(size_t i=0;i<enemies.size();++i)if(enemies[i].motor){input.enemyCenters[i]=OV(enemies[i].motor->GetPosition()+glm::vec3(0,.96f,0));input.enemyCentersMask|=1u<<i;}
        combat.Tick(dt,input,[](const ohos_port::Vec3& a,const ohos_port::Vec3& b){return g_PhysicsManager.CastSolidRay({a.x,a.y,a.z},{b.x,b.y,b.z});});
        for(const auto& spawn:combat.spawnRequests){auto& a=enemies.at(spawn.index);ReleaseActor(a);a=MakeActor("Arena enemy "+std::to_string(spawn.index),glm::vec3(spawn.center.x,spawn.center.y-.96f,spawn.center.z),0);}
        for(size_t i=0;i<enemies.size();++i){auto& a=enemies[i];const auto& e=combat.enemies[i];
            if(!e.visible){ReleaseActor(a);continue;}
            if(!Ecs().IsAlive(a.root))a=MakeActor("Arena enemy "+std::to_string(i),glm::vec3(e.center.x,e.center.y-.96f,e.center.z),e.yaw);
            if(a.motor&&e.alive){a.motor->Move({e.desiredVelocity.x,e.desiredVelocity.z},dt);a.yaw=e.yaw;SyncActor(a);}
            else if(a.motor){a.motor->Shutdown();a.motor.reset();}
            Animate(a,e.clip,e.clipLoop,e.alive&&e.attackAge==0,e.transition);
            ECS::MaterialComponent visual;if(Ecs().HasComponent<ECS::MaterialComponent>(a.mesh.entity))visual=Ecs().GetComponent<ECS::MaterialComponent>(a.mesh.entity);
            visual.overrideSurface=false;visual.dissolve=e.dissolve;visual.instanceMarker={1,0,0,1};
            if(Ecs().HasComponent<ECS::MaterialComponent>(a.mesh.entity))Ecs().GetComponent<ECS::MaterialComponent>(a.mesh.entity)=visual;else Ecs().AddComponent(a.mesh.entity,visual);
        }
        for(const auto& e:combat.events){if(e.kind==ohos_port::CombatEventKind::Shot){AudioManager::GetInstance().PlayAudio("ohos.pistol",.65f);generated.PistolShot(weaponMount);}
            if(e.kind==ohos_port::CombatEventKind::EnemyHit)AudioManager::GetInstance().PlayAudio("ohos.hit",.55f);
            if(e.kind==ohos_port::CombatEventKind::PlayerHit)AudioManager::GetInstance().PlayAudio("ohos.hit",.7f);
            if(e.kind==ohos_port::CombatEventKind::PlayerDied&&!combat.arena)AudioManager::GetInstance().PlayAudio("ohos.hit",.95f);
        }
        std::string clip=combat.playerClip;
        Animate(player,clip,combat.playerClipLoop,combat.attackAccepted,combat.playerTransition);
        auto& anim=Ecs().GetComponent<ECS::AnimatorComponent>(player.mesh.entity);anim.overlayClipIndex=-1;
        ohos_port::PlayerActionInput poseInput;poseInput.alive=health>0;poseInput.hitLocked=combat.hitLock>0;poseInput.swimming=swimming;
        const auto pose=ohos_port::SourceWeaponPose(combat.playerActions,poseInput,pistol,sword,camPitch);
        anim.overlayTransitionDuration=pose.transition;if(pistol.fired)++anim.overlayRequestRevision;
        anim.overlaySecondaryClipIndex=-1;anim.overlaySecondaryWeight=0;
        if(pose.primary){anim.overlayRootBone="DEF-spine.001";anim.overlayWeight=1;anim.overlayClipIndex=clips.at(pose.primary);anim.overlayTime=pose.time;
            if(pose.secondary){anim.overlaySecondaryClipIndex=clips.at(pose.secondary);anim.overlaySecondaryTime=0;anim.overlaySecondaryWeight=pose.secondaryWeight;}}
        if(health<=0&&combat.playerClipTime>2.7f)ChangeScreen(Screen::GameOver);
    }
    void CheckPortals(){
        const auto center=player.motor->GetPosition()+glm::vec3(0,.96f,0);const auto& game=source.at("gameplay");
        Json portals=game.value("portals",Json::array());if(game.contains("portal"))portals.push_back(game.at("portal"));
        display.interactPrompt.clear();display.portalLabel.clear();float closestPortal=64;for(const auto& p:portals){if(!p.contains("position"))continue;const auto point=OV(V3(p.at("position")));const float dx=center.x-point.x,dz=center.z-point.z,distance=dx*dx+dz*dz;
            if(distance<closestPortal){closestPortal=distance;display.portalLabel=p.value("label",std::string("ENTER"));}
            if(health>0&&portalCooldown<=0&&ohos_port::SourceWorldActions::PortalTriggered(OV(center),point,p.value("radius",.85f))){pendingArea=p.at("target");loadingDelay=2;ChangeScreen(Screen::Loading);}}
        nearSavePoint=ohos_port::NearSavePoint(OV(center),health,player.motor->IsGrounded(),savePoints);
        if(nearSavePoint>=0&&session.activeSaveId){display.interactPrompt="保存游戏";if(interactRequested)Save();}
        else if(chest&&!worldActions.chestOpened&&ohos_port::SourceWorldActions::ChestNear(OV(center),*chest)){display.interactPrompt="开启宝箱";if(interactRequested)worldActions.OpenChest(OV(center),chest,gold);}
        interactRequested=false;
    }
    void UpdateWeapon(){
        muzzleValid=false;
        const bool visible=(pistol.equipped||sword.drawn)&&health>0&&!swimming;
        if(!visible){if(Ecs().IsAlive(weapon))Scene().SetVisible(weapon.entity,false);return;}
        std::string key;for(const auto& item:normalization.items()){const auto path=item.key();if(path.find(pistol.equipped?"pistol":"sword")!=std::string::npos){key=path;break;}}
        if(key.empty())return;
        if(!Ecs().IsAlive(weapon)){auto e=Scene().CreateEmpty("Equipped weapon");weapon=Ecs().GetEntityHandle(e);ECS::MeshComponent mesh;mesh.type=ECS::MeshType::Model;Ecs().AddComponent(e,mesh);Ecs().AddComponent(e,ECS::RenderComponent{});}
        auto& mesh=Ecs().GetComponent<ECS::MeshComponent>(weapon.entity);mesh.modelPath=key;
        const auto actorPath=actorInfo.at("modelPath").get<std::string>();
        auto* renderer=SceneRenderer::GetInstance()->GetModelRendererForKey(actorPath+"#entity:"+std::to_string(player.mesh.entity));
        if(!renderer)renderer=SceneRenderer::GetInstance()->GetModelRendererForKey(Resolve(actorPath)+"#entity:"+std::to_string(player.mesh.entity));
        if(!renderer){Scene().SetVisible(weapon.entity,false);return;}
        auto asset=renderer->GetAnimationAsset();const auto& palette=renderer->GetBoneMatrices();if(!asset)return;
        size_t hand=asset->bindBones.size();for(size_t i=0;i<asset->bindBones.size();++i)if(asset->bindBones[i].name=="DEF-hand.R"){hand=i;break;}
        if(hand>=asset->bindBones.size()||hand>=palette.size()){Scene().SetVisible(weapon.entity,false);return;}
        glm::mat4 handMatrix=palette[hand]*glm::inverse(asset->bindBones[hand].offsetMatrix);
        glm::mat4 n=glm::make_mat4(actorInfo.at("normalization").at("matrix").get<std::vector<float>>().data());
        glm::mat4 actor=glm::translate(glm::mat4(1),player.motor->GetPosition()+glm::vec3(0,.96f,0))*glm::rotate(glm::mat4(1),player.yaw,glm::vec3(0,1,0));
        glm::mat4 mounted(1);if(pistol.equipped)gameplay::PistolMount(glm::value_ptr(actor),glm::value_ptr(n),glm::value_ptr(handMatrix),glm::value_ptr(mounted));else gameplay::SwordMount(glm::value_ptr(actor),glm::value_ptr(n),glm::value_ptr(handMatrix),glm::value_ptr(mounted));
        weaponMount=mounted;
        mounted*=glm::make_mat4(normalization.at(key).at("matrix").get<std::vector<float>>().data());
        glm::vec3 scale,translation,skew;glm::quat rotation;glm::vec4 perspective;glm::decompose(mounted,scale,rotation,translation,skew,perspective);
        Scene().SetPosition(weapon.entity,translation);Scene().SetRotation(weapon.entity,rotation);Scene().SetScale(weapon.entity,scale);Scene().SetVisible(weapon.entity,true);
        muzzle=glm::vec3(weaponMount[3]);
        muzzleValid=pistol.equipped;
    }
    void RefreshHud(){display.screen=screen;display.area=area=="main"?"HALL":area=="physics_parkour"?"PHYSICS + PARKOUR":area=="arena"?"ARENA":area;
        if(settings.debug){
            display.diagnostics=Core::GetRuntimeDiagnosticsSnapshot();
            const auto& ui=Renderer2D::GetInstance().GetPreviousFrameStatistics();
            display.uiDrawCalls=ui.drawCalls;display.uiVertices=ui.vertices;
            display.uiNodesVisited=UI::Canvas2D::GetInstance().GetRenderStats().uiNodesVisited;
            static uint64_t sampledAt=0,previousRebuilds=0,previousIdles=0;static Core::AssetIO::Stats previous;
            const auto now=SDL_GetTicks();const auto io=Core::AssetIO::GetStats();
            if(!sampledAt){sampledAt=now;previous=io;previousRebuilds=display.diagnostics.swapchainRebuilds;previousIdles=display.diagnostics.deviceIdleCalls;}
            else if(now-sampledAt>=500){const double seconds=(now-sampledAt)*.001;
                display.assetOpensPerSecond=double(io.opens>=previous.opens?io.opens-previous.opens:0)/seconds;
                display.decryptKilobytesPerSecond=double(io.decryptedBytes>=previous.decryptedBytes?io.decryptedBytes-previous.decryptedBytes:0)/1024./seconds;
                display.rebuildsPerSecond=double(display.diagnostics.swapchainRebuilds-previousRebuilds)/seconds;
                display.idlesPerSecond=double(display.diagnostics.deviceIdleCalls-previousIdles)/seconds;
                previousRebuilds=display.diagnostics.swapchainRebuilds;previousIdles=display.diagnostics.deviceIdleCalls;
                previous=io;sampledAt=now;}
        }
        display.health=health;display.maxHealth=100;display.gold=gold;display.level=inventory.growth.level;display.inventory=&inventory;
        if(statusUntil>0&&SDL_GetTicks()/1000.f>statusUntil){status.clear();statusUntil=0;}
        display.pistolEquipped=pistol.equipped;display.swordDrawn=sword.drawn;display.aiming=pistol.aiming;display.ammo=pistol.ammo;display.reserve=pistol.reserve;display.potions=inventory.PotionCount();display.status=status;
        display.settingFps=settings.debug;display.glassEnabled=settings.glass;display.bloomEnabled=settings.bloom;display.fxaaEnabled=settings.fxaa;display.wireframe=settings.wireframe;
        if(screen==Screen::Settings||screen==Screen::Pause)display.fsr2Available=Rendering::IsRasterFsr2Supported();
        display.fsr2Requested=settings.fsr2;
        display.fsr2Active=g_SwapChain.IsFsr2Active() || g_GameChain.IsFsr2Active();
        display.lookSensitivityScale=settings.Sensitivity();display.renderScale=settings.RenderScale();display.uiOpacity=settings.UiOpacity();display.settingsScroll=settingsScroll;display.shadowQuality=settings.shadowQuality;display.fpsAvgMs=g_FPS>0?1000.f/g_FPS:0;
        display.weaponAvailable=inventory.HasPistol()||inventory.PistolInBag();display.swordAvailable=inventory.HasSword()||inventory.SwordInBag();display.reloading=pistol.reloading;
        display.playerSwimming=swimming;display.playerHitFlash=combat.hitFlash;display.pistolHitFlash=pistol.hitFlash;display.pistolShotAge=pistol.shotAge;display.animationState=combat.playerClip;
        display.saveRecords=&saves.records;display.savePage=session.page;display.saveDeleteMode=session.deleteMode;display.saveDeleteId=session.deleteId;display.saveSelection=session.selection;display.pendingSaveLoad=pendingLoad.has_value();display.growthOpen=screen==Screen::Growth;
        display.nearSavePoint=nearSavePoint>=0&&session.activeSaveId;display.loadingScreen=screen==Screen::Loading;display.loadingLabel=loadingDelay>0?"Loading scene resources":loadingFinish==1?"Ready":"Preparing scene collisions";display.loadingProgress=loadingDelay>0?.1f:loadingFinish==1?1.f:.9f;
        display.arenaMode=combat.arena;display.arenaComplete=combat.waves.complete;display.arenaCountdown=combat.waves.countdown;display.minimap=&minimap.State();
        display.wave=combat.waves.wave;display.alive=combat.AliveCount();display.enemyPositions.clear();for(const auto& e:combat.enemies)if(e.alive)display.enemyPositions.push_back({e.center.x,e.center.y,e.center.z});
        display.checkpoint=int(course.checkpoint);display.checkpointCount=int(courseDef.checkpoints.size());display.falls=course.falls;display.courseTime=course.seconds;display.courseFinished=course.finished;
        if(player.motor){display.position=player.motor->GetPosition()+glm::vec3(0,.96f,0);display.yaw=player.yaw;display.crouched=player.motor->IsCrouched();display.sprint=hud.sprintHeld&&!display.crouched;}
        display.helmetLabel=generated.HelmetLabel(display.position);
        ohos_port::CourseGuide guide;guide.workshop=workshop.IsEnabled();guide.gateOpen=workshop.GateOpen();guide.swimming=swimming;guide.player=OV(display.position);
        const auto& game=source.at("gameplay");if(game.contains("workshop"))guide.plate=OV(V3(game.at("workshop").at("plate")));
        const auto water=source.value("water",Json::object());guide.poolCenter=OV(V3(water.value("center",Json::array({0,0,0}))));guide.poolHalfExtents=OV(V3(water.value("halfExtents",Json::array({0,0,0}))));display.workshopStep=ohos_port::SourceWorkshopGuide(courseDef,guide);
        display.enemyBars.clear();if(Ecs().IsAlive(cameraEntity)){const auto size=UI::Canvas2D::GetInstance().GetViewportSize();if(size.x>0&&size.y>0){const auto& c=Ecs().GetComponent<ECS::CameraComponent>(cameraEntity.entity);const auto& t=Ecs().GetComponent<ECS::TransformComponent>(cameraEntity.entity);const auto matrix=c.GetProjectionMatrix(size.x/size.y)*c.GetViewMatrix(t.position,t.rotation);
            for(const auto& e:combat.enemies)if(e.alive){const auto clip=matrix*glm::vec4(e.center.x,e.center.y+1.28f,e.center.z,1);if(clip.w>.001f){const glm::vec2 point=(glm::vec2(clip)/clip.w*glm::vec2(.5f,-.5f)+.5f)*size;display.enemyBars.push_back({point,e.health,100});}}}}
    }
    void Save(){const auto path="scenes/"+area+".json";if(health<=0){status="Cannot save after defeat";return;}
        const auto p=player.motor->GetPosition()+glm::vec3(0,.96f,0);const int point=ohos_port::NearSavePoint(OV(p),health,player.motor->IsGrounded(),savePoints);
        if(screen!=Screen::Gameplay||point<0||!session.activeSaveId)return;
        saves::Record r;r.id=session.activeSaveId;r.savedAt=std::time(nullptr);r.scene=path;ohos_port::CaptureSavePoint(r,savePoints.at(point));r.yaw=player.yaw;r.health=health;r.gold=gold;r.ammo=pistol.ammo;r.reserve=pistol.reserve;r.weapon=pistol.equipped?0:sword.drawn?1:-1;r.inventory=inventory;
        r.checkpoint=int(course.checkpoint);r.falls=course.falls;r.seconds=course.seconds;r.parkourRewardClaimed=course.rewardClaimed;r.courseRevision=courseDef.enabled?courseDef.revision:0;
        r.gateOpen=workshop.GateOpen();r.chestOpened=worldActions.chestOpened;r.enemyDead=!combat.arena&&source.at("gameplay").value("enemyEnabled",false)&&!combat.enemies[0].alive;
        Message(session.SaveCurrent(saves,r)?"存档成功":"存档失败请重试");
    }
    void Load(){if(saves.records.empty()){Message("没有存档");return;}BeginLoad(saves.records.front());}
    void ApplyRecord(const saves::Record& r){
        player.motor->Teleport(glm::vec3(r.x,r.y-.96f,r.z));player.yaw=r.yaw;health=r.health;gold=r.gold;inventory=r.inventory;pistol.Reset();pistol.ammo=r.ammo;pistol.reserve=r.reserve;pistol.Holster();sword.Holster();
        pistol.equipped=r.weapon==0&&inventory.HasPistol();sword.drawn=r.weapon==1&&inventory.HasSword();
        const bool revised=ohos_port::RestoreCourse(r,courseDef,course);
        if(revised){player.motor->Teleport(V3(source.at("gameplay").at("playerSpawn"))-glm::vec3(0,.96f,0));Message("路线已更新 从起点开始");}
        worldActions.chestOpened=r.chestOpened;if(r.enemyDead){combat.enemies[0].health=0;combat.enemies[0].alive=combat.enemies[0].visible=false;}
        workshop.RestoreGateProgress(r.gateOpen&&!revised);session.activeSaveId=r.id;SyncActor(player);followCamera.Reset(OV(player.motor->GetPosition()+glm::vec3(0,.96f,0)),courseDef.enabled);UpdateCamera(.016f);ChangeScreen(Screen::Gameplay);
    }
    void Probe(){
#ifndef __ANDROID__
        if(std::getenv("MIKAN_OHOS_VALIDATE"))return;
        const char* path=std::getenv("MIKAN_OHOS_REPORT");if(!path||frame<120)return;
        Json report={{"area",area},{"loaded",loaded},{"position",{display.position.x,display.position.y,display.position.z}},{"grounded",player.motor&&player.motor->IsGrounded()},{"actor",actorInfo.at("modelPath")},{"sourceEntities",index.at(area).at("sourceEntities")},{"checkpointCount",courseDef.checkpoints.size()},{"gold",gold},{"health",health}};
        std::ofstream(path)<<report.dump(2);SDL_Event quit{};quit.type=SDL_EVENT_QUIT;SDL_PushEvent(&quit);
#endif
    }
#include "PrototypeValidation.inl"
};
Prototype instance;
}
#if defined(__ANDROID__) || defined(MIKAN_OPENHARMONY)
namespace {const bool registered=[](){Game::GameManager::GetInstance().Register("ohos-3d-prototype",[]{return &instance;});return true;}();}
#else
extern "C" MIKAN_GAME_MODULE_EXPORT const char* GetGameModuleName(){return "ohos-3d-prototype";}
extern "C" MIKAN_GAME_MODULE_EXPORT Game::IGameModule* CreateGameModule(){return &instance;}
#endif
