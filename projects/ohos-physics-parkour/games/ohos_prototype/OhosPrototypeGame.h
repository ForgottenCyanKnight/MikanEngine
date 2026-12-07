#pragma once

#include "OhosPrototypeScene.h"
#include "OhosPrototypeUi.h"

#include "ECS/Types.h"
#include "Game/IGameModule.h"

#include <array>
#include <optional>

namespace ohos_prototype {

class PrototypeGame final : public Game::IGameModule {
public:
    const char* GetName() const override { return "ohos_prototype"; }
    void OnSceneLoaded() override;
    void OnGameStart() override;
    void OnGameStop() override;
    void OnUpdate(float dt) override;
    void OnAlwaysUpdate(float dt) override;
    void OnKey(SDL_Keycode key) override;
    void OnRenderUI(Renderer2D& renderer, int width, int height) override;
    void OnGameplayTestStart() override;

private:
    struct Actor {
        ECS::Entity entity = ECS::INVALID_ENTITY;
        float health = 0.0f;
        float attackDelay = 0.0f;
        float hitDelay = 0.0f;
        float deathTime = 0.0f;
    };

    struct Body {
        ECS::Entity entity = ECS::INVALID_ENTITY;
        glm::vec3 start{0.0f};
    };

    void StartSession(const std::string& name, bool fresh);
    bool ChangeScene(const std::string& name);
    void BindScene();
    void ClearCourseState();
    void SetPlayerEnabled(bool enabled);
    void Teleport(const glm::vec3& position, float yaw = 0.0f);
    glm::vec3 PlayerPosition() const;
    bool Grounded() const;
    int NearbySavePoint() const;
    void SaveAtPoint();
    bool LoadSlot(unsigned id);
    void Retry();
    void Handle(Command command);
    View MakeView() const;
    void Notify(std::string message);
    void LoadSettings();
    void ChangeSetting(int setting, int direction);
    void UpdateWorkshop(float dt);
    void UpdateCombat(float dt);
    void SpawnWave(int count);
    void UpdateSceneGameplay(float dt);
    void SetAnimation(ECS::Entity entity, const char* clip, bool loop = true);
    void UpdatePlayerAnimation(float dt);
    void Sound(const char* name, float volume) const;

    std::filesystem::path root_;
    SceneData scene_;
    std::optional<SceneData> pendingScene_;
    ECS::Entity player_ = ECS::INVALID_ENTITY;
    ECS::Entity camera_ = ECS::INVALID_ENTITY;
    ECS::Entity playerVisual_ = ECS::INVALID_ENTITY;
    Body crate_;
    Body gate_;
    Body lift_;
    std::vector<Body> platforms_;
    std::array<Actor, 4> actors_;

    Ui ui_;
    OhosPrototype::Inventory inventory_;
    OhosPrototype::ParkourProgress progress_;
    OhosPrototype::ArenaWaves waves_;
    OhosPrototype::SaveStore saves_;
    unsigned activeSave_ = 0;
    float health_ = 100.0f;
    int gold_ = 0;
    int ammo_ = 12;
    int reserve_ = 24;
    int weapon_ = OhosPrototype::kNoItem;
    float portalDelay_ = 0.0f;
    float plateTime_ = 0.0f;
    float gateHeight_ = 0.0f;
    float workshopTime_ = 0.0f;
    float platformTime_ = 0.0f;
    float hitDelay_ = 0.0f;
    float attackInvulnerable_ = 0.0f;
    float attackDelay_ = 0.0f;
    float animationTime_ = 0.0f;
    float shotAge_ = 10.0f;
    float reloadRemaining_ = 0.0f;
    float deathHold_ = 0.0f;
    float fps_ = 0.0f;
    float messageTime_ = 0.0f;
    std::array<int, static_cast<int>(Setting::Count)> settings_{0, 1, 1, 0, 1, 2, 1, 1, 0};
    std::string message_;
    int displayWidth_ = 0;
    int displayHeight_ = 0;
    bool running_ = false;
    bool testStarted_ = false;
    bool aiming_ = false;
    bool sprint_ = false;
    bool crouch_ = false;
    bool attack_ = false;
    bool swimming_ = false;
    bool gateOpen_ = false;
    bool chestOpened_ = false;
    bool enemyDead_ = false;
    bool lastMouseDown_ = false;
    bool worldPress_ = false;
    bool settingsLoaded_ = false;
    bool audioLoaded_ = false;
};

} // namespace ohos_prototype
