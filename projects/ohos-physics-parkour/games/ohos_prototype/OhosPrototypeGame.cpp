#include "OhosPrototypeGame.h"
#include "OhosPrototypeEquipment.h"
#include "OhosPrototypeSettings.h"

#include "Core/AudioManager.h"
#include "Core/GamePointer.h"
#include "Core/InputGlobals.h"
#include "Core/PhysicsGlobals.h"
#include "Core/PlayerControllerSystem.h"
#include "Core/ProjectManager.h"
#include "Core/SaveSystem.h"
#include "Core/SceneManager.h"
#include "Core/ThirdPersonCameraSystem.h"
#include "ECS/Coordinator.h"
#include "ECS/SceneECS.h"
#include "Game/GameManager.h"
#include "json.hpp"

#include <algorithm>
#include <cmath>
#include <ctime>
#include <fstream>

namespace ohos_prototype {
namespace {

using ECS::Entity;
using ECS::INVALID_ENTITY;
using OhosPrototype::kNoItem;
using OhosPrototype::kPistol;
using OhosPrototype::kPotion;
using OhosPrototype::kSword;

ECS::SceneECS& EcsScene() {
    return ECS::SceneECS::GetInstance();
}

template<class Component>
Component* ComponentOf(Entity entity) {
    auto& coordinator = ECS::Coordinator::GetInstance();
    if (entity == INVALID_ENTITY || !coordinator.HasComponent<Component>(entity)) return nullptr;
    return &coordinator.GetComponent<Component>(entity);
}

int SettingIndex(Setting setting) {
    return static_cast<int>(setting);
}

int SettingMax(Setting setting) {
    switch (setting) {
    case Setting::Sensitivity: return 2;
    case Setting::RenderScale: return 3;
    case Setting::UiOpacity: return 4;
    case Setting::ShadowQuality: return 3;
    default: return 1;
    }
}

std::string DescribeSetting(Setting setting, int value) {
    switch (setting) {
    case Setting::Sensitivity: return std::to_string(50 << value) + "%";
    case Setting::RenderScale: return std::to_string(100 - 25 * value) + "%";
    case Setting::UiOpacity: return std::to_string(100 - 20 * value) + "%";
    case Setting::ShadowQuality: {
        constexpr const char* qualities[] = {"关闭", "低 1024", "中 2048", "高 4096"};
        return qualities[value];
    }
    default: return value ? "开启" : "关闭";
    }
}

std::string ItemEffect(int id) {
    if (id == kPistol) return "远程武器，消耗弹药";
    if (id == kPotion) return "恢复 30 血量";
    if (id == kSword) return "近战伤害 ×1.60，攻击距离 2.4";
    if (id == 1) return "防御 ×1.15";
    if (id == 2) return "防御 ×1.25，移速 ×1.05";
    return "攻防移速 ×1.10";
}

} // namespace

void PrototypeGame::OnSceneLoaded() {
    root_ = std::filesystem::u8path(ProjectManager::GetInstance().GetProjectRoot());
    if (running_) ui_.HideDocumentPreviews();
    if (pendingScene_) {
        scene_ = std::move(*pendingScene_);
        pendingScene_.reset();
        BindScene();
        return;
    }
    scene_ = {};
    for (const char* name : kSceneNames) {
        if (EcsScene().FindByName(std::string("OHOS Scene: ") + name) == INVALID_ENTITY) continue;
        try {
            scene_ = SceneData::Read(root_, name);
        } catch (const std::exception& error) {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "[OHOS Prototype] %s", error.what());
        }
        break;
    }
    BindScene();
}

void PrototypeGame::OnGameStart() {
    running_ = true;
    ui_.HideDocumentPreviews();
    SetSceneCameraControlLocked(true);
    LoadSettings();
    if (testStarted_) return;
    ApplySettings(settings_);
    if (!saves_.Open()) Notify("存档读取失败");
    const auto legacy = root_ / "data" / "ohos" / "saves";
    constexpr const char* kImportedSavesMarker = "ohos_prototype_legacy_imported";
    if (!Save::Exists(kImportedSavesMarker) && std::filesystem::is_directory(legacy) &&
        saves_.ImportLegacy(legacy)) {
        Save::Save(kImportedSavesMarker, "true");
    }
    if (!audioLoaded_) {
        auto& audio = AudioManager::GetInstance();
        audio.LoadAudio("ohos_pistol", (root_ / "audio/pistol.wav").string());
        audio.LoadAudio("ohos_hit", (root_ / "audio/hit.wav").string());
        audio.LoadAudio("ohos_sword", (root_ / "sword.wav").string());
        audio.LoadAudio("ohos_splash", (root_ / "splash.wav").string());
        audioLoaded_ = true;
    }
    activeSave_ = 0;
    ui_.SetScreen(Screen::Title);
    SetPlayerEnabled(false);
}

void PrototypeGame::OnGameStop() {
    running_ = false;
    ui_.RestoreDocumentPreviews();
    testStarted_ = false;
    Game::GameManager::GetInstance().SetWorldPaused(false);
    SetSceneCameraControlLocked(false);
    ThirdPersonCameraSystem::GetInstance().SetAimOverride(false);
    RestoreSettings();
    ui_.SetScreen(Screen::Title);
    lastMouseDown_ = worldPress_ = false;
}

void PrototypeGame::OnGameplayTestStart() {
    testStarted_ = true;
    running_ = true;
    ui_.HideDocumentPreviews();
    StartSession(scene_.name.empty() ? "main" : scene_.name, true);
}

void PrototypeGame::BindScene() {
    player_ = EcsScene().FindByName("OHOS Player");
    if (player_ != INVALID_ENTITY)
        ECS::Coordinator::GetInstance().GetSystem<ECS::PlayerControllerSystem>()->EnableGroundRelativeMotion(player_);
    camera_ = EcsScene().FindByName("Main Camera");
    playerVisual_ = EcsScene().FindByName("OHOS Player Visual");
    if (playerVisual_ == INVALID_ENTITY) playerVisual_ = player_;
    const auto body = [this](unsigned id) -> Body {
        const auto name = scene_.EntityName(id);
        if (name.empty()) return {};
        const Entity entity = EcsScene().FindByName(name);
        return {entity, entity == INVALID_ENTITY ? glm::vec3(0.0f) : EcsScene().GetPosition(entity)};
    };
    crate_ = body(scene_.crate);
    gate_ = body(scene_.gate);
    lift_ = body(scene_.lift);
    platforms_.clear();
    for (const auto& platform : scene_.platforms) platforms_.push_back(body(platform.id));
    actors_ = {};
    for (std::size_t i = 0; i < actors_.size(); ++i) {
        Actor& actor = actors_[i];
        actor.entity = EcsScene().FindByName("OHOS Arena Enemy " + std::to_string(i + 1));
        if (actor.entity != INVALID_ENTITY) EcsScene().SetVisible(actor.entity, false);
    }
    ThirdPersonCameraSystem::GetInstance().Reset();
    ClearCourseState();
    SetPlayerEnabled(running_ && !ui_.IsModal());
    SDL_Log("[OHOS Prototype] scene=%s player=%u portals=%zu saves=%zu checkpoints=%zu platforms=%zu",
            scene_.name.c_str(), player_, scene_.portals.size(), scene_.savePoints.size(),
            scene_.parkour.checkpoints.size(), scene_.platforms.size());
}

bool PrototypeGame::ChangeScene(const std::string& name) {
    if (!SceneData::IsKnown(name)) return false;
    try {
        const auto path = SceneData::EnginePath(name);
        std::ifstream file(root_ / path);
        const auto converted = nlohmann::json::parse(file);
        if (converted.value("game", std::string{}) != GetName())
            throw std::runtime_error("Scene points to another gameplay module");
        pendingScene_ = SceneData::Read(root_, name);
        if (SceneManager::GetInstance().ChangeScene(path) && !pendingScene_ && player_ != INVALID_ENTITY)
            return true;
        pendingScene_.reset();
    } catch (const std::exception& error) {
        pendingScene_.reset();
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "[OHOS Prototype] could not open %s: %s",
                     name.c_str(), error.what());
    }
    Notify("场景加载失败");
    return false;
}

void PrototypeGame::ClearCourseState() {
    progress_ = {};
    waves_ = {};
    portalDelay_ = 2.5f;
    plateTime_ = gateHeight_ = workshopTime_ = platformTime_ = 0.0f;
    hitDelay_ = attackDelay_ = attackInvulnerable_ = animationTime_ = reloadRemaining_ = deathHold_ = 0.0f;
    shotAge_ = 10.0f;
    aiming_ = sprint_ = crouch_ = attack_ = swimming_ = false;
    gateOpen_ = chestOpened_ = enemyDead_ = false;
}

void PrototypeGame::StartSession(const std::string& name, bool fresh) {
    if (testStarted_ && name == scene_.name) BindScene();
    else if (!ChangeScene(name)) return;

    if (fresh) {
        inventory_ = {};
        activeSave_ = 0;
        gold_ = 0;
        ammo_ = 12;
        reserve_ = 24;
        weapon_ = kNoItem;
    }
    health_ = 100.0f;
    ui_.SetScreen(Screen::Playing);
    Teleport(scene_.spawn);
    SetPlayerEnabled(true);
    Notify({});
}

void PrototypeGame::SetPlayerEnabled(bool enabled) {
    if (running_)
        Game::GameManager::GetInstance().SetWorldPaused(ui_.IsModal());
    if (auto* controller = ComponentOf<ECS::PlayerControllerComponent>(player_)) {
        if (controller->enabled && !enabled && g_PhysicsSystemPtr) {
            const auto velocity = g_PhysicsSystemPtr->GetLinearVelocity(player_);
            g_PhysicsSystemPtr->SetLinearVelocity(player_, {0.0f, velocity.y, 0.0f});
        }
        controller->enabled = enabled;
        controller->faceMoveDirection = false;
    }
    if (auto* camera = ComponentOf<ECS::CameraComponent>(camera_)) {
        const float sensitivity = enabled ? 0.5f * (1 << settings_[SettingIndex(Setting::Sensitivity)]) : 0.0f;
        camera->thirdPersonOrbitSensitivity = 0.12f * sensitivity;
        camera->thirdPersonAimSensitivity = 0.08f * sensitivity;
        camera->thirdPersonZoomSensitivity = enabled ? 1.0f : 0.0f;
        camera->thirdPersonAimEnabled = enabled && weapon_ == kPistol;
    }
    ThirdPersonCameraSystem::GetInstance().SetAimOverride(enabled && aiming_ && weapon_ == kPistol);
}

glm::vec3 PrototypeGame::PlayerPosition() const {
    if (player_ == INVALID_ENTITY) return scene_.spawn;
    return EcsScene().GetPosition(player_) + glm::vec3(0.0f, kVisualOrigin, 0.0f);
}

void PrototypeGame::Teleport(const glm::vec3& position, float yaw) {
    if (player_ == INVALID_ENTITY) return;
    const glm::vec3 feet = position - glm::vec3(0.0f, kVisualOrigin, 0.0f);
    EcsScene().SetPosition(player_, feet);
    if (g_PhysicsSystemPtr) {
        g_PhysicsSystemPtr->SetRigidBodyPosition(player_, feet + glm::vec3(0.0f, kBodyOrigin, 0.0f));
        g_PhysicsSystemPtr->SetLinearVelocity(player_, {});
        g_PhysicsSystemPtr->SetRigidBodyOrientation(player_, glm::quat(glm::vec3(0.0f, yaw, 0.0f)));
    }
    EcsScene().SetRotation(player_, glm::quat(glm::vec3(0.0f, yaw, 0.0f)));
    ThirdPersonCameraSystem::GetInstance().Reset();
}

bool PrototypeGame::Grounded() const {
    glm::vec3 supportVelocity;
    return ECS::Coordinator::GetInstance().GetSystem<ECS::PlayerControllerSystem>()->QueryGroundSupport(
        player_, supportVelocity);
}

int PrototypeGame::NearbySavePoint() const {
    for (std::size_t i = 0; i < scene_.savePoints.size(); ++i)
        if (InCylinder(PlayerPosition(), scene_.savePoints[i], 1.5f, 0.45f)) return static_cast<int>(i);
    return -1;
}

void PrototypeGame::SaveAtPoint() {
    const int index = NearbySavePoint();
    if (ui_.GetScreen() != Screen::Playing || health_ <= 0.0f || index < 0 || !Grounded()) return;
    const auto anchor = scene_.savePoints[index];
    OhosPrototype::SaveRecord record;
    record.id = activeSave_ != 0 ? activeSave_ : saves_.NextId();
    record.savedAt = static_cast<long long>(std::time(nullptr));
    record.scene = "scenes/" + scene_.name + ".json";
    record.x = anchor.x;
    record.y = anchor.y;
    record.z = anchor.z;
    if (const auto* transform = ComponentOf<ECS::TransformComponent>(player_)) {
        const glm::vec3 facing = transform->rotation * glm::vec3(0.0f, 0.0f, 1.0f);
        record.yaw = std::atan2(facing.x, facing.z);
    }
    record.health = health_;
    record.gold = gold_;
    record.ammo = ammo_;
    record.reserve = reserve_;
    record.weapon = weapon_ == kSword ? 1 : weapon_;
    record.inventory = inventory_;
    record.seconds = progress_.seconds;
    record.checkpoint = static_cast<int>(progress_.checkpoint);
    record.falls = progress_.falls;
    record.courseRevision = scene_.parkour.enabled ? scene_.parkour.revision : 0;
    record.parkourRewardClaimed = progress_.rewardClaimed;
    record.gateOpen = gateOpen_;
    record.chestOpened = chestOpened_;
    record.enemyDead = enemyDead_;
    if (!saves_.Put(record)) {
        Notify("保存失败");
        return;
    }
    activeSave_ = record.id;
    Notify("已保存");
    SDL_Log("[OHOS Prototype] save slot=%u scene=%s", record.id, scene_.name.c_str());
}

bool PrototypeGame::LoadSlot(unsigned id) {
    const auto* slot = saves_.Find(id);
    if (!slot) return false;
    const auto record = *slot;
    if (!ChangeScene(SceneData::SourceName(record.scene))) return false;

    activeSave_ = id;
    inventory_ = record.inventory;
    health_ = std::clamp(record.health, 1.0f, 100.0f);
    gold_ = record.gold;
    ammo_ = record.ammo;
    reserve_ = record.reserve;
    weapon_ = record.weapon == 0 && inventory_.HasPistol() ? kPistol :
              record.weapon == 1 && inventory_.HasSword() ? kSword : kNoItem;
    chestOpened_ = record.chestOpened;
    enemyDead_ = record.enemyDead;
    glm::vec3 anchor(record.x, record.y, record.z);
    if (scene_.parkour.enabled && scene_.parkour.revision != record.courseRevision) {
        anchor = scene_.spawn;
        Notify("赛道已更新，已从起点恢复");
    } else {
        gateOpen_ = record.gateOpen;
        gateHeight_ = gateOpen_ ? 3.8f : 0.0f;
        if (scene_.parkour.enabled) {
            progress_.checkpoint = std::min(static_cast<std::size_t>(std::max(0, record.checkpoint)),
                                            scene_.parkour.checkpoints.size() - 1);
            progress_.seconds = record.seconds;
            progress_.falls = record.falls;
            progress_.finished = progress_.checkpoint + 1 == scene_.parkour.checkpoints.size();
            progress_.rewardClaimed = record.parkourRewardClaimed || progress_.finished;
        }
        Notify("已读取存档");
    }
    Teleport(anchor, record.yaw);
    ui_.SetScreen(Screen::Playing);
    SetPlayerEnabled(true);
    SDL_Log("[OHOS Prototype] restored slot=%u scene=%s", id, scene_.name.c_str());
    return true;
}

void PrototypeGame::Retry() {
    if (activeSave_ && saves_.Find(activeSave_)) {
        LoadSlot(activeSave_);
        return;
    }
    StartSession(scene_.name, false);
}

void PrototypeGame::Notify(std::string message) {
    message_ = std::move(message);
    messageTime_ = 3.0f;
}

void PrototypeGame::LoadSettings() {
    if (settingsLoaded_) return;
    settingsLoaded_ = true;
    if (const auto saved = Save::Load("ohos_prototype_settings")) {
        const auto data = nlohmann::json::parse(*saved, nullptr, false);
        if (!data.is_array()) return;
        for (std::size_t i = 0; i < std::min(settings_.size(), data.size()); ++i) {
            if (data[i].is_number_integer())
                settings_[i] = std::clamp(data[i].get<int>(), 0, SettingMax(static_cast<Setting>(i)));
        }
    }
}

void PrototypeGame::ChangeSetting(int index, int direction) {
    if (index < 0 || static_cast<std::size_t>(index) >= settings_.size()) return;
    int& value = settings_[index];
    const int count = SettingMax(static_cast<Setting>(index)) + 1;
    value = (value + direction + count) % count;
    Save::Save("ohos_prototype_settings", nlohmann::json(settings_).dump());
    ApplySettings(settings_);
}

void PrototypeGame::Handle(Command command) {
    using namespace OhosPrototype;
    const int value = command.value;
    switch (command.action) {
    case Action::NewGame: {
        OhosPrototype::SaveRecord fresh;
        fresh.id = saves_.NextId();
        fresh.savedAt = static_cast<long long>(std::time(nullptr));
        fresh.x = 0.0f;
        fresh.y = 0.02f;
        fresh.z = 3.0f;
        if (saves_.Put(fresh)) LoadSlot(fresh.id);
        else Notify("新存档创建失败");
        break;
    }
    case Action::LoadSave: LoadSlot(static_cast<unsigned>(value)); break;
    case Action::DeleteSave:
        if (saves_.Remove(static_cast<unsigned>(value))) {
            if (activeSave_ == static_cast<unsigned>(value)) activeSave_ = 0;
            Notify("存档已删除");
        } else {
            Notify("删除失败");
        }
        break;
    case Action::Retry: Retry(); break;
    case Action::ReturnToTitle:
        if (scene_.name == "main" || ChangeScene("main")) {
            ui_.SetScreen(Screen::Title);
            activeSave_ = 0;
        }
        break;
    case Action::SaveAtPoint: SaveAtPoint(); break;
    case Action::UsePotion:
        if (inventory_.UsePotion(health_, 100.0f)) Notify("生命 +30");
        break;
    case Action::ToggleSword:
        if (inventory_.HasSword()) {
            if (weapon_ != kSword) inventory_.EquipSword();
            weapon_ = weapon_ == kSword ? kNoItem : kSword;
            aiming_ = false;
            reloadRemaining_ = 0.0f;
        }
        break;
    case Action::TogglePistol:
        if (inventory_.HasPistol()) {
            if (weapon_ != kPistol) inventory_.EquipPistol();
            weapon_ = weapon_ == kPistol ? kNoItem : kPistol;
            aiming_ = false;
            reloadRemaining_ = 0.0f;
        }
        break;
    case Action::EquipItem:
        for (std::size_t cell = 0; cell < inventory_.bag.size(); ++cell) {
            if (inventory_.bag[cell].defId != value) continue;
            if (value == kPotion) inventory_.UsePotion(health_, 100.0f);
            else inventory_.TapBag(static_cast<int>(cell));
            break;
        }
        break;
    case Action::UnequipItem:
        for (std::size_t slot = 0; slot < inventory_.equipped.size(); ++slot) {
            if (inventory_.equipped[slot] != value || !inventory_.TapEquip(static_cast<int>(slot))) continue;
            if (weapon_ == value) {
                weapon_ = kNoItem;
                aiming_ = false;
                reloadRemaining_ = 0.0f;
            }
            break;
        }
        break;
    case Action::BuyItem: {
        const auto result = BuyItem(inventory_, gold_, reserve_, value);
        if (result == PurchaseResult::Purchased) Notify("购买成功");
        if (result == PurchaseResult::NotEnoughGold) Notify("金币不足");
        if (result == PurchaseResult::BagFull) Notify("背包已满");
        break;
    }
    case Action::SpendPoint: inventory_.growth.Spend(value); break;
    case Action::AdjustSetting: ChangeSetting(value, command.direction); break;
    case Action::Attack: attack_ = true; break;
    case Action::Jump:
        if (player_ != INVALID_ENTITY)
            ECS::Coordinator::GetInstance().GetSystem<ECS::PlayerControllerSystem>()->RequestJump(player_);
        break;
    case Action::Sprint: sprint_ = !sprint_; crouch_ = false; break;
    case Action::Crouch: crouch_ = !crouch_; sprint_ = false; break;
    case Action::Aim: if (weapon_ == kPistol) aiming_ = !aiming_; break;
    case Action::Reload:
        if (weapon_ == kPistol && reloadRemaining_ <= 0.0f && ammo_ < 12 && reserve_ > 0)
            reloadRemaining_ = 1.666667f;
        break;
    case Action::Interact:
        if (NearbySavePoint() >= 0) SaveAtPoint();
        else Handle({Action::OpenChest});
        break;
    case Action::OpenMinigames:
        if (!OpenMinigames(root_)) Notify("小游戏页面打开失败");
        break;
    case Action::OpenChest:
        if (scene_.chest && !chestOpened_ && InCylinder(PlayerPosition(), *scene_.chest, 2.2f, 3.0f)) {
            chestOpened_ = true;
            gold_ += 50;
            Notify("打开宝箱 · 金币 +50");
        }
        break;
    case Action::None: break;
    }
}

View PrototypeGame::MakeView() const {
    using namespace OhosPrototype;
    View view;
    view.sceneTitle = SceneData::Title(scene_.name);
    if (messageTime_ > 0.0f) view.message = message_;
    const auto stats = inventory_.Stats(weapon_);
    view.hp = health_;
    view.gold = gold_;
    view.ammo = ammo_;
    view.reserve = reserve_;
    view.potions = inventory_.PotionCount();
    view.seconds = progress_.seconds;
    view.falls = progress_.falls;
    view.checkpoint = static_cast<int>(progress_.checkpoint) + 1;
    view.checkpointCount = static_cast<int>(scene_.parkour.checkpoints.size());
    view.courseFinished = progress_.finished;
    view.swordAvailable = inventory_.HasSword();
    view.swordDrawn = weapon_ == kSword;
    view.pistolAvailable = inventory_.HasPistol();
    view.pistolEquipped = weapon_ == kPistol;
    view.aiming = aiming_;
    view.nearSave = ui_.GetScreen() == Screen::Playing && health_ > 0.0f &&
                    NearbySavePoint() >= 0 && Grounded();
    view.chestAvailable = scene_.chest && !chestOpened_ &&
                          InCylinder(PlayerPosition(), *scene_.chest, 2.2f, 3.0f);
    view.attackMultiplier = stats.attack;
    view.defenseMultiplier = stats.defense;
    view.speedMultiplier = stats.speed;
    view.level = inventory_.growth.level;
    view.xp = inventory_.growth.xp;
    view.xpRequired = inventory_.growth.Required();
    view.points = inventory_.growth.points;
    view.strength = inventory_.growth.strength;
    view.defense = inventory_.growth.defense;
    view.agility = inventory_.growth.agility;
    view.fps = settings_[SettingIndex(Setting::Fps)] ? static_cast<int>(std::round(fps_)) : 0;
    view.uiOpacity = 1.0f - 0.20f * settings_[SettingIndex(Setting::UiOpacity)];
    view.pistolReloading = reloadRemaining_ > 0.0f;
    view.glassEnabled = settings_[SettingIndex(Setting::Glass)] != 0;
    view.hitFlash = std::clamp((hitDelay_ - 0.30f) / 0.15f, 0.0f, 1.0f);
    view.mapVisible = player_ != INVALID_ENTITY;
    const auto position = PlayerPosition();
    view.mapPlayerX = position.x;
    view.mapPlayerZ = position.z;
    if (const auto* transform = ComponentOf<ECS::TransformComponent>(player_)) {
        const auto forward = transform->rotation * glm::vec3(0, 0, 1);
        view.mapPlayerYaw = std::atan2(forward.x, forward.z);
    }
    for (const auto& point : scene_.savePoints) view.mapMarkers.push_back({point.x, point.z, MapMarkerKind::Save});
    for (const auto& portal : scene_.portals)
        view.mapMarkers.push_back({portal.position.x, portal.position.z, MapMarkerKind::Portal});
    for (const auto& point : scene_.parkour.checkpoints)
        view.mapMarkers.push_back({point.spawn.x, point.spawn.z, MapMarkerKind::Checkpoint});
    for (const auto& box : scene_.footprints)
        view.mapFootprints.push_back({box.position.x, box.position.z, box.size.x, box.size.z});
    for (const auto& actor : actors_) {
        if (actor.health <= 0.0f) continue;
        const auto position = EcsScene().GetPosition(actor.entity);
        view.mapMarkers.push_back({position.x, position.z, MapMarkerKind::Enemy});
    }
    if (!scene_.arenaGates.empty()) {
        view.wave = waves_.wave;
        view.waveCount = 4;
        for (const auto& actor : actors_) view.enemiesRemaining += actor.health > 0.0f;
        if (waves_.complete) view.objective = "竞技场完成 · 返回中央广场";
        else if (view.enemiesRemaining == 0)
            view.objective = "下一波 " + std::to_string(static_cast<int>(std::ceil(waves_.countdown))) + " 秒";
    } else if (scene_.gate) {
        if (gateOpen_) view.objective = "乘升降台前往高处";
        else if (plateTime_ > 0.0f) view.objective = "让木箱停留在压力板上";
        else if (scene_.name == "workshop" || progress_.checkpoint >= 3)
            view.objective = "把木箱推到金色压力板上";
    }
    for (const auto& portal : scene_.portals) {
        if (InCylinder(PlayerPosition(), portal.position, 2.25f, 1.65f)) {
            view.objective = portal.label;
            break;
        }
    }
    for (const auto& slot : saves_.records) {
        view.saves.push_back({static_cast<int>(slot.id), SceneData::Title(SceneData::SourceName(slot.scene)),
                              FormatSaveDate(slot.savedAt)});
    }
    for (std::size_t slot = 0; slot < inventory_.equipped.size(); ++slot) {
        const int id = inventory_.equipped[slot];
        if (const auto* item = inventory_.EquippedDef(static_cast<int>(slot)))
            view.items.push_back({id, item->name, 1, 0, true, static_cast<int>(slot), -1, ItemEffect(id)});
    }
    for (std::size_t cell = 0; cell < inventory_.bag.size(); ++cell) {
        const auto& entry = inventory_.bag[cell];
        if (const auto* item = inventory_.DefOf(static_cast<int>(cell)))
            view.items.push_back({entry.defId, item->name, entry.count, 0, false,
                                  static_cast<int>(item->slot), static_cast<int>(cell), ItemEffect(entry.defId)});
    }
    for (int i = 0; i < kShopItemCount; ++i) {
        const auto& item = kShopItems[i];
        view.shop.push_back({i, item.name, 0, item.price, false, -1, -1, item.description});
    }
    for (std::size_t i = 0; i < settings_.size(); ++i)
        view.settings[i] = DescribeSetting(static_cast<Setting>(i), settings_[i]);
    return view;
}

void PrototypeGame::OnKey(SDL_Keycode key) {
    if (!running_ || (g_RunMode == RunMode::Editor && !g_EditorPlayViewActive)) return;
    Handle(ui_.Key(key, MakeView()));
    SetPlayerEnabled(!ui_.IsModal() && health_ > 0.0f);
}

void PrototypeGame::OnAlwaysUpdate(float dt) {
    if (!running_) return;
    dt = std::clamp(dt, 0.0f, 0.1f);
    if (dt > 0.0f) fps_ = fps_ > 0.0f ? 0.92f * fps_ + 0.08f / dt : 1.0f / dt;
    messageTime_ = std::max(0.0f, messageTime_ - dt);
    if (displayWidth_ > 0 && displayHeight_ > 0 && !testStarted_) {
        glm::vec2 uv(-1.0f);
        float x = 0.0f;
        float y = 0.0f;
        SDL_GetMouseState(&x, &y);
        if (g_RunMode == RunMode::Editor && g_EditorPlayViewActive) {
            uv = g_EditorGamePointerUv;
        } else if (g_RunMode == RunMode::Game) {
            int width = 0;
            int height = 0;
            if (SDL_Window* window = SDL_GetMouseFocus();
                window && SDL_GetWindowSize(window, &width, &height) && width > 0 && height > 0)
                uv = {x / width, y / height};
        }
        const auto isInside = [](glm::vec2 point) {
            return point.x >= 0.0f && point.y >= 0.0f && point.x < 1.0f && point.y < 1.0f;
        };
        const auto dispatch = [this](glm::vec2 point, bool down) {
            return ui_.Pointer(point.x * displayWidth_, point.y * displayHeight_, down, MakeView());
        };
        for (const auto& edge : Input::GetGamePointerEdges()) {
            if (edge.down && isInside(edge.uv)) {
                dispatch(edge.uv, true);
                lastMouseDown_ = true;
                worldPress_ = !ui_.CapturesPointer();
            } else if (!edge.down && lastMouseDown_) {
                const auto command = dispatch(edge.uv, false);
                if (isInside(edge.uv) && worldPress_ && command.action == Action::None && !ui_.IsModal())
                    attack_ = true;
                lastMouseDown_ = false;
                worldPress_ = false;
                Handle(command);
            }
        }
        if (isInside(uv) || lastMouseDown_) dispatch(uv, lastMouseDown_);
    }
    if (ui_.GetScreen() == Screen::Settings) ui_.Scroll(g_InputController.ConsumeMouseWheel());
    SetPlayerEnabled(!ui_.IsModal() && health_ > 0.0f);
}

void PrototypeGame::OnUpdate(float dt) {
    if (!running_ || scene_.name.empty() || ui_.IsModal() || player_ == INVALID_ENTITY) return;
    dt = std::clamp(dt, 0.0f, 0.1f);
    if (health_ <= 0.0f) {
        deathHold_ += dt;
        SetAnimation(playerVisual_, "Death01", false);
        if (deathHold_ >= 1.35f) ui_.SetScreen(Screen::Retry);
        return;
    }
    const bool running = sprint_ || g_InputController.IsKeyDown(SDL_SCANCODE_LCTRL);
    const auto bonuses = inventory_.Stats(weapon_);
    if (auto* controller = ComponentOf<ECS::PlayerControllerComponent>(player_))
        controller->moveSpeed = (crouch_ ? 0.7f : running ? 2.6f : 1.3f) * bonuses.speed;
    UpdateWorkshop(dt);
    UpdateCombat(dt);
    UpdatePlayerAnimation(dt);
    UpdateEquipment(player_, weapon_, inventory_.equipped[static_cast<int>(OhosPrototype::SlotType::Helmet)] != kNoItem);
    UpdateSceneGameplay(dt);
}

void PrototypeGame::OnRenderUI(Renderer2D& renderer, int width, int height) {
    if (!running_) return;
    displayWidth_ = width;
    displayHeight_ = height;
    ui_.Draw(renderer, width, height, MakeView());
}

} // namespace ohos_prototype

extern "C" __declspec(dllexport) const char* GetGameModuleName() {
    return "ohos_prototype";
}

extern "C" __declspec(dllexport) Game::IGameModule* CreateGameModule() {
    static ohos_prototype::PrototypeGame instance;
    return &instance;
}
