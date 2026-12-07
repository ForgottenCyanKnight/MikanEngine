// ParkourGame.cpp - OHOS physics_parkour 玩法反向移植(桌面 game 插件)
//
// 数据与规则来源: projects/ohos-physics-parkour/reference/physics_parkour.ohos.json
// 与 ohosEngine ohos-project/.../application/{gameplay,physics,scene}:
//   - ParkourProgress: 7 个检查点、fallY 跌落回档、计时、通关奖励
//   - CreateWorkshop/StepWorkshop: 压力板→闸门锁存→升降台三角波、双 shuttle
//   - portals: 起点"RETURN TO HUB"(=重开) 与终点"COURSE CLEAR"
//
// 引擎侧约定(参照 third-person-navigation/games/cesiumwalk 样板):
//   - 玩家 = 场景实体 "Parkour Player"(Dynamic Capsule, 物理驱动 transform)
//   - 运动学机关(gate/lift/shuttle) syncWithModel=true, 模块写 transform, 物理跟随
//   - 第三人称相机由引擎 ThirdPersonCameraSystem 驱动(scene camera thirdPersonEnabled)
#include "Game/IGameModule.h"
#include "Game/GameManager.h"
#include "ECS/Types.h"
#include "ECS/SceneECS.h"
#include "ECS/Coordinator.h"
#include "ECS/Components.h"
#include "Core/PhysicsGlobals.h"   // g_PhysicsSystemPtr (Game.dll 导出)
#include "Core/InputController.h"  // SetSceneCameraControlLocked: 玩法接管场景相机
#include "Core/RuntimeCapabilities.h"
#include "Rendering/Renderer2D.h"
#include "Rendering/TextRenderer.h"

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace {

// ===== 玩法常量(reference/physics_parkour.ohos.json 的 gameplay 块) =====

constexpr float kFallY = 1.0f;              // 脚底低于此高度判定跌落
// OHOS checkpoint spawn.y 采用"胶囊中心"约定 = 平台顶面 + 0.98;
// 桌面玩家实体 origin 即脚底(平台顶面), 故换算 feet = spawnY - kOhosCenterOffset
constexpr float kOhosCenterOffset = 0.98f;

struct CheckpointSpec {
    glm::vec3 spawnFeet;
    glm::vec3 halfExtents;
};

// OHOS parkour.checkpoints: 7 段检查点(脚底坐标 + AABB 半尺寸)
constexpr CheckpointSpec kCheckpoints[] = {
    {glm::vec3(0.0f, 6.98f - kOhosCenterOffset, 0.0f),    glm::vec3(2.4f, 0.2f, 2.4f)},
    {glm::vec3(0.0f, 7.98f - kOhosCenterOffset, -15.05f), glm::vec3(2.0f, 0.2f, 2.0f)},
    {glm::vec3(0.0f, 8.93f - kOhosCenterOffset, -29.6f),  glm::vec3(2.0f, 0.2f, 2.0f)},
    {glm::vec3(0.0f, 9.88f - kOhosCenterOffset, -44.0f),  glm::vec3(2.3f, 0.2f, 2.0f)},
    {glm::vec3(0.0f, 13.88f - kOhosCenterOffset, -64.0f), glm::vec3(2.8f, 0.2f, 2.2f)},
    {glm::vec3(0.0f, 13.88f - kOhosCenterOffset, -81.8f), glm::vec3(2.8f, 0.2f, 1.5f)},
    {glm::vec3(0.0f, 13.88f - kOhosCenterOffset, -99.0f), glm::vec3(2.8f, 0.2f, 1.9f)},
};
constexpr int kCheckpointCount =
    static_cast<int>(sizeof(kCheckpoints) / sizeof(kCheckpoints[0]));
constexpr int kCompletionReward = 120; // OHOS course.completionReward

// OHOS workshop: 压力板位置/闸门行程/升降台行程
constexpr glm::vec3 kWorkshopPlate(0.0f, 8.94f, -53.2f);
constexpr float kGateRiseHeight = 3.8f;   // 闸门上滑最大高度
constexpr float kGateRiseSpeed = 1.8f;    // 闸门上升速度(单位/秒)
constexpr float kPlateLatchTime = 0.6f;   // 压板持续时间阈值(秒)
constexpr float kLiftTravel = 4.0f;       // 升降台行程

// OHOS movingPlatforms(entityId 11000/11001) -> 场景命名实体
struct ShuttleSpec {
    const char* entityName;
    glm::vec3 travel;
    float period;
};
constexpr ShuttleSpec kShuttles[] = {
    {"Longitudinal shuttle", glm::vec3(0.0f, 0.0f, -2.0f), 10.0f},
    {"Lateral shuttle",      glm::vec3(3.6f, 0.0f, 0.0f),  12.0f},
};

// OHOS portals(均 target scenes/main.json = 重开语义):
//   起点回程传送门 / 通关传送门(脚底坐标 + 触发半径)
constexpr glm::vec3 kStartPortalPos(0.0f, 6.98f, 1.4f);
constexpr glm::vec3 kFinishPortalPos(0.0f, 13.88f, -100.0f);
constexpr float kPortalRadius = 0.8f;
constexpr float kPortalHeightBand = 1.6f;  // y 方向触发容差

constexpr const char* kPlayerName = "Parkour Player";

// ===== 工具 =====

bool EntityValid(ECS::Entity e) { return e != ECS::INVALID_ENTITY; }

// OHOS StepWorkshop 的 shuttle 缓动: 周期三角波, 两端各 1 秒停留
float ShuttleBlend(float time, float period) {
    const float half = period * 0.5f;
    if (half <= 1.0f) return 0.0f;
    const float phase = std::fmod(std::max(0.0f, time), period);
    const float blend = phase < half
        ? glm::clamp((phase - 1.0f) / (half - 1.0f), 0.0f, 1.0f)
        : 1.0f - glm::clamp((phase - half - 1.0f) / (half - 1.0f), 0.0f, 1.0f);
    return blend;
}

// OHOS StepWorkshop 的升降台: 锁存后延迟 3 秒, 行程三角波, 两端 1 秒停留
float LiftHeight(float workshopTime, float travel) {
    const float phase = std::fmod(std::max(0.0f, workshopTime - 3.0f), 2.0f * travel + 2.0f);
    if (phase < 1.0f) return 0.0f;
    if (phase < 1.0f + travel) return phase - 1.0f;
    if (phase < 2.0f + travel) return travel;
    return 2.0f + 2.0f * travel - phase;
}

std::string FormatTime(float seconds) {
    if (seconds < 0.0f) seconds = 0.0f;
    char buf[32];
    snprintf(buf, sizeof(buf), "%02d:%05.2f",
             static_cast<int>(seconds) / 60, std::fmod(seconds, 60.0f));
    return buf;
}

} // namespace

namespace Game {

class ParkourGame : public IGameModule {
public:
    static ParkourGame& GetInstance() {
        static ParkourGame instance;
        return instance;
    }

    const char* GetName() const override { return "parkour"; }

    void OnSceneLoaded() override;
    void OnUpdate(float deltaTime) override;
    void OnKey(SDL_Keycode key) override;
    void OnRenderUI(Renderer2D& r2d, int viewWidth, int viewHeight) override;
    void OnGameStop() override;
    // 无头回归:确定性脚本(检查点推进/通关/压力板-闸门-升降台链路)
    void OnGameplayTestStart() override;

private:
    struct WorkshopEntity {
        ECS::Entity entity = ECS::INVALID_ENTITY;
        glm::vec3 initialPosition = glm::vec3(0.0f);
    };

    void ResetRun(bool resetWorkshop);
    void ResetWorkshop();
    void RespawnAtCheckpoint();
    void UpdateParkourRules(float dt);
    void UpdateWorkshop(float dt);
    void UpdateShuttles(float dt);
    void UpdatePortals();
    void UpdateTestScenario(float dt);
    void TeleportPlayerFeet(const glm::vec3& feet);
    void TeleportCrate(const glm::vec3& center);
    bool IsPlayerGrounded() const;
    glm::vec3 PlayerFeet() const;

    // 场景实体缓存(OnSceneLoaded 时解析; 场景重载后重新解析)
    ECS::Entity m_Player = ECS::INVALID_ENTITY;
    ECS::Entity m_Crate = ECS::INVALID_ENTITY;
    WorkshopEntity m_Gate;
    WorkshopEntity m_Lift;
    WorkshopEntity m_Shuttles[2];
    glm::vec3 m_CrateInitial = glm::vec3(0.0f);
    glm::vec3 m_PlayerSpawn = glm::vec3(0.0f);

    // 跑酷进度(ParkourProgress 语义)
    int m_Checkpoint = 0;
    int m_Falls = 0;
    float m_Seconds = 0.0f;
    bool m_Finished = false;
    bool m_RewardClaimed = false;

    // workshop 状态(StepWorkshop 语义)
    float m_PlatformTime = 0.0f;
    float m_WorkshopTime = 0.0f;
    float m_PlateTime = 0.0f;
    float m_GateHeight = 0.0f;
    bool m_GateLatched = false;
    bool m_PlatePressed = false;

    bool m_Ready = false;
    bool m_WarnedMissing = false;

    // ===== 无头确定性测试(MikanTestRunner --auto-start-game 触发)=====
    bool m_TestMode = false;
    float m_TestTime = 0.0f;
    int m_TestStep = 0;
    int m_TestFailures = 0;
    bool m_TestCratePlaced = false;
};

// ===== 生命周期 =====

void ParkourGame::OnSceneLoaded() {
    auto& scene = ECS::SceneECS::GetInstance();
    auto& coordinator = ECS::Coordinator::GetInstance();

    m_Ready = true;
    m_WarnedMissing = false;

    m_Player = scene.FindByName(kPlayerName);
    m_Crate = scene.FindByName("Workshop push crate");
    m_Gate.entity = scene.FindByName("Workshop sliding gate");
    m_Lift.entity = scene.FindByName("Workshop lift");
    m_Shuttles[0].entity = scene.FindByName(kShuttles[0].entityName);
    m_Shuttles[1].entity = scene.FindByName(kShuttles[1].entityName);

    const auto cacheInitial = [&](WorkshopEntity& we) {
        if (EntityValid(we.entity) &&
            coordinator.HasComponent<ECS::TransformComponent>(we.entity)) {
            we.initialPosition =
                coordinator.GetComponent<ECS::TransformComponent>(we.entity).position;
        }
    };
    cacheInitial(m_Gate);
    cacheInitial(m_Lift);
    cacheInitial(m_Shuttles[0]);
    cacheInitial(m_Shuttles[1]);
    if (EntityValid(m_Crate) &&
        coordinator.HasComponent<ECS::TransformComponent>(m_Crate)) {
        m_CrateInitial = coordinator.GetComponent<ECS::TransformComponent>(m_Crate).position;
    }

    if (!EntityValid(m_Player)) {
        m_Ready = false;
        if (!m_WarnedMissing) {
            m_WarnedMissing = true;
            printf("[ParkourGame] WARN: '%s' entity missing in scene\n", kPlayerName);
        }
    } else {
        if (coordinator.HasComponent<ECS::TransformComponent>(m_Player)) {
            m_PlayerSpawn =
                coordinator.GetComponent<ECS::TransformComponent>(m_Player).position;
        }
        // 运行时补挂 3D 玩家控制器(场景 JSON 不序列化该组件)
        if (!coordinator.HasComponent<ECS::PlayerControllerComponent>(m_Player)) {
            ECS::PlayerControllerComponent controller;
            controller.moveSpeed = 9.0f;
            controller.acceleration = 45.0f;
            controller.airControl = 0.35f;
            controller.jumpSpeed = 9.5f;
            controller.faceMoveDirection = true;
            controller.cameraName = ""; // 空串 = 主相机
            coordinator.AddComponent<ECS::PlayerControllerComponent>(m_Player, controller);
        }
    }

    ResetRun(true);

    // 玩法接管场景相机(第三人称环绕/缩放由引擎 ThirdPersonCameraSystem 处理)
    SetSceneCameraControlLocked(true);
    printf("[ParkourGame] scene loaded: player=%u crate=%u gate=%u lift=%u shuttle0=%u shuttle1=%u\n",
           (unsigned)m_Player, (unsigned)m_Crate, (unsigned)m_Gate.entity,
           (unsigned)m_Lift.entity, (unsigned)m_Shuttles[0].entity,
           (unsigned)m_Shuttles[1].entity);
}

void ParkourGame::OnGameStop() {
    SetSceneCameraControlLocked(false);
    printf("[ParkourGame] game stopped, camera control released\n");
}

void ParkourGame::OnKey(SDL_Keycode key) {
    if (key == SDLK_R) {
        ResetRun(true);
    }
}

// ===== 状态重置 =====

void ParkourGame::ResetWorkshop() {
    // OHOS ResetWorkshop: 全部计时清零, 闸门/升降台/shuttle 回初始位
    m_WorkshopTime = 0.0f;
    m_PlateTime = 0.0f;
    m_GateHeight = 0.0f;
    m_GateLatched = false;
    m_PlatePressed = false;
    // platformTime 保持全局时钟(OHOS 语义: shuttle 不随重置归零)

    auto& coordinator = ECS::Coordinator::GetInstance();
    const auto restore = [&](const WorkshopEntity& we) {
        if (EntityValid(we.entity) &&
            coordinator.HasComponent<ECS::TransformComponent>(we.entity)) {
            coordinator.GetComponent<ECS::TransformComponent>(we.entity).position =
                we.initialPosition;
        }
    };
    restore(m_Gate);
    restore(m_Lift);
    restore(m_Shuttles[0]);
    restore(m_Shuttles[1]);

    if (EntityValid(m_Crate) &&
        coordinator.HasComponent<ECS::TransformComponent>(m_Crate)) {
        coordinator.GetComponent<ECS::TransformComponent>(m_Crate).position = m_CrateInitial;
        if (g_PhysicsSystemPtr) {
            g_PhysicsSystemPtr->SetRigidBodyPosition(m_Crate, m_CrateInitial);
            g_PhysicsSystemPtr->SetLinearVelocity(m_Crate, glm::vec3(0.0f));
        }
    }
}

void ParkourGame::RespawnAtCheckpoint() {
    const CheckpointSpec& cp = kCheckpoints[m_Checkpoint];
    // 玩家 origin = 脚底; 胶囊体中心 = 脚底 + (size.y+size.x)/2 = +0.94
    const glm::vec3 origin = cp.spawnFeet;
    constexpr float kBodyCenterOffset = 0.94f;
    const glm::vec3 bodyCenter = origin + glm::vec3(0.0f, kBodyCenterOffset, 0.0f);
    auto& coordinator = ECS::Coordinator::GetInstance();
    if (EntityValid(m_Player) &&
        coordinator.HasComponent<ECS::TransformComponent>(m_Player)) {
        coordinator.GetComponent<ECS::TransformComponent>(m_Player).position = origin;
    }
    if (g_PhysicsSystemPtr && EntityValid(m_Player)) {
        g_PhysicsSystemPtr->SetRigidBodyPosition(m_Player, bodyCenter);
        g_PhysicsSystemPtr->SetLinearVelocity(m_Player, glm::vec3(0.0f));
    }
}

void ParkourGame::ResetRun(bool resetWorkshop) {
    m_Checkpoint = 0;
    m_Falls = 0;
    m_Seconds = 0.0f;
    m_Finished = false;
    m_RewardClaimed = false;
    if (resetWorkshop) ResetWorkshop();
    RespawnAtCheckpoint();
}

// ===== 每帧逻辑 =====

glm::vec3 ParkourGame::PlayerFeet() const {
    auto& coordinator = ECS::Coordinator::GetInstance();
    if (!EntityValid(m_Player) ||
        !coordinator.HasComponent<ECS::TransformComponent>(m_Player)) {
        return glm::vec3(0.0f);
    }
    // 玩家根实体 origin 即脚底(引擎胶囊"Transform 原点=脚底"约定)
    return coordinator.GetComponent<ECS::TransformComponent>(m_Player).position;
}

bool ParkourGame::IsPlayerGrounded() const {
    if (!g_PhysicsSystemPtr) return false;
    const glm::vec3 feet = PlayerFeet();
    const glm::vec3 probeCenter(feet.x, feet.y - 0.06f, feet.z);
    std::vector<ECS::Entity> hits;
    // 忽略玩家自身实体, 检测脚底薄盒是否与场景几何相交
    if (g_PhysicsSystemPtr->QueryOrientedBox(probeCenter, glm::quat(1.0f, 0.0f, 0.0f, 0.0f),
                                             glm::vec3(0.28f, 0.06f, 0.28f), m_Player,
                                             hits)) {
        return !hits.empty();
    }
    return false;
}

void ParkourGame::UpdateParkourRules(float dt) {
    if (!m_Ready) return;
    const glm::vec3 feet = PlayerFeet();

    // 计时: finished 前累计(OHOS ParkourProgress::Update)
    if (!m_Finished) m_Seconds += dt;

    // 跌落判定: 脚底低于 fallY -> 计数并回检查点
    if (feet.y < kFallY) {
        ++m_Falls;
        printf("[ParkourGame] fall #%d at t=%.1fs, respawn checkpoint %d\n",
               m_Falls, m_Seconds, m_Checkpoint);
        RespawnAtCheckpoint();
        return;
    }

    if (m_Finished) return;

    // 检查点推进: 落地且脚底进入下一检查点 AABB(各自按半尺寸独立判定, 同 OHOS)
    if (!IsPlayerGrounded()) return;
    const int next = m_Checkpoint + 1;
    if (next >= kCheckpointCount) return;
    const CheckpointSpec& cp = kCheckpoints[next];
    if (std::fabs(feet.x - cp.spawnFeet.x) <= cp.halfExtents.x &&
        std::fabs(feet.z - cp.spawnFeet.z) <= cp.halfExtents.z &&
        std::fabs(feet.y - cp.spawnFeet.y) <= cp.halfExtents.y) {
        m_Checkpoint = next;
        printf("[ParkourGame] checkpoint %d/%d at t=%.1fs\n",
               m_Checkpoint + 1, kCheckpointCount, m_Seconds);
        if (m_Checkpoint + 1 == kCheckpointCount) {
            m_Finished = true;
            printf("[ParkourGame] course finished, falls=%d time=%.2fs\n",
                   m_Falls, m_Seconds);
        }
    }
}

void ParkourGame::UpdateShuttles(float dt) {
    m_PlatformTime += dt;
    auto& coordinator = ECS::Coordinator::GetInstance();
    for (int i = 0; i < 2; ++i) {
        const WorkshopEntity& we = m_Shuttles[i];
        if (!EntityValid(we.entity) ||
            !coordinator.HasComponent<ECS::TransformComponent>(we.entity)) {
            continue;
        }
        const ShuttleSpec& spec = kShuttles[i];
        const float blend = ShuttleBlend(m_PlatformTime, spec.period);
        coordinator.GetComponent<ECS::TransformComponent>(we.entity).position =
            we.initialPosition + spec.travel * blend;
    }
}

void ParkourGame::UpdateWorkshop(float dt) {
    auto& coordinator = ECS::Coordinator::GetInstance();

    // 压力板检测(OHOS: 板上持续 0.6s 锁存闸门)
    m_PlatePressed = false;
    if (EntityValid(m_Crate) &&
        coordinator.HasComponent<ECS::TransformComponent>(m_Crate)) {
        const glm::vec3 cratePos =
            coordinator.GetComponent<ECS::TransformComponent>(m_Crate).position;
        m_PlatePressed =
            std::fabs(cratePos.x - kWorkshopPlate.x) < 0.55f &&
            std::fabs(cratePos.z - kWorkshopPlate.z) < 0.65f &&
            std::fabs(cratePos.y - 0.6f - kWorkshopPlate.y) < 0.2f;
        // 箱子掉出世界 -> 复位机关(OHOS: p.y < -5)
        if (cratePos.y < -5.0f) {
            printf("[ParkourGame] crate fell below -5, workshop reset\n");
            ResetWorkshop();
            return;
        }
    }

    m_PlateTime = m_PlatePressed ? m_PlateTime + dt : 0.0f;
    if (!m_GateLatched && m_PlateTime >= kPlateLatchTime) {
        m_GateLatched = true;
        printf("[ParkourGame] plate latched, gate opening + lift armed\n");
    }
    if (m_GateLatched) {
        m_GateHeight = std::min(kGateRiseHeight, m_GateHeight + kGateRiseSpeed * dt);
        m_WorkshopTime += dt;
    }

    if (EntityValid(m_Gate.entity) &&
        coordinator.HasComponent<ECS::TransformComponent>(m_Gate.entity)) {
        coordinator.GetComponent<ECS::TransformComponent>(m_Gate.entity).position =
            m_Gate.initialPosition + glm::vec3(0.0f, m_GateHeight, 0.0f);
    }
    if (EntityValid(m_Lift.entity) &&
        coordinator.HasComponent<ECS::TransformComponent>(m_Lift.entity)) {
        const float height = LiftHeight(m_WorkshopTime, kLiftTravel);
        coordinator.GetComponent<ECS::TransformComponent>(m_Lift.entity).position =
            m_Lift.initialPosition + glm::vec3(0.0f, height, 0.0f);
    }
}

void ParkourGame::UpdatePortals() {
    if (!m_Ready) return;
    const glm::vec3 feet = PlayerFeet();
    const auto inside = [&](const glm::vec3& portal) {
        const float dx = feet.x - portal.x;
        const float dz = feet.z - portal.z;
        return dx * dx + dz * dz <= kPortalRadius * kPortalRadius &&
               std::fabs(feet.y - portal.y) < kPortalHeightBand;
    };
    if (inside(kStartPortalPos)) {
        // OHOS: "RETURN TO HUB" -> 重开整局(进度 + 机关)
        printf("[ParkourGame] start portal touched, run reset\n");
        ResetRun(true);
    } else if (inside(kFinishPortalPos) && !m_Finished) {
        m_Finished = true;
        printf("[ParkourGame] finish portal touched, course clear\n");
    }
    if (m_Finished && !m_RewardClaimed) {
        m_RewardClaimed = true; // ClaimCompletionReward: 一次性
    }
}

void ParkourGame::TeleportPlayerFeet(const glm::vec3& feet) {
    constexpr float kBodyCenterOffset = 0.94f;
    auto& coordinator = ECS::Coordinator::GetInstance();
    if (EntityValid(m_Player) &&
        coordinator.HasComponent<ECS::TransformComponent>(m_Player)) {
        coordinator.GetComponent<ECS::TransformComponent>(m_Player).position = feet;
    }
    if (g_PhysicsSystemPtr && EntityValid(m_Player)) {
        g_PhysicsSystemPtr->SetRigidBodyPosition(
            m_Player, feet + glm::vec3(0.0f, kBodyCenterOffset, 0.0f));
        g_PhysicsSystemPtr->SetLinearVelocity(m_Player, glm::vec3(0.0f));
    }
}

void ParkourGame::TeleportCrate(const glm::vec3& center) {
    auto& coordinator = ECS::Coordinator::GetInstance();
    if (EntityValid(m_Crate) &&
        coordinator.HasComponent<ECS::TransformComponent>(m_Crate)) {
        coordinator.GetComponent<ECS::TransformComponent>(m_Crate).position = center;
    }
    if (g_PhysicsSystemPtr && EntityValid(m_Crate)) {
        g_PhysicsSystemPtr->SetRigidBodyPosition(m_Crate, center);
        g_PhysicsSystemPtr->SetLinearVelocity(m_Crate, glm::vec3(0.0f));
    }
}

void ParkourGame::OnGameplayTestStart() {
    m_TestMode = true;
    m_TestTime = 0.0f;
    m_TestStep = 0;
    m_TestFailures = 0;
    printf("[ParkourGame][TEST] deterministic scenario started\n");
}

// 无头确定性场景:检查点推进 -> 通关 -> 压力板锁存 -> 闸门/升降台。
// 每步 4 秒超时;结果通过 [ParkourGame][TEST] 行输出,grep 验证。
void ParkourGame::UpdateTestScenario(float dt) {
    if (!m_TestMode) return;
    m_TestTime += dt;
    const float stepTime = m_TestTime;
    const auto fail = [&](const char* what) {
        ++m_TestFailures;
        printf("[ParkourGame][TEST] FAIL step=%d '%s' t=%.2f\n",
               m_TestStep, what, stepTime);
        m_TestStep = 99; // 跳过剩余步骤
    };

    switch (m_TestStep) {
    case 0: // 起点:等待物理落稳
        if (stepTime >= 0.5f) {
            if (IsPlayerGrounded()) {
                printf("[ParkourGame][TEST] PASS spawn grounded feet=(%.2f,%.2f,%.2f)\n",
                       PlayerFeet().x, PlayerFeet().y, PlayerFeet().z);
                TeleportPlayerFeet(kCheckpoints[1].spawnFeet +
                                   glm::vec3(0.0f, 0.05f, 0.0f));
                m_TestTime = 0.0f;
                m_TestStep = 1;
            } else if (stepTime > 3.0f) {
                fail("spawn grounded");
            }
        }
        break;
    case 1: case 2: case 3: case 4: case 5: {
        // 依次传送到检查点 1..5 上方, 验证 AABB 推进(检查点 6 即通关)
        const int expect = m_TestStep; // checkpoint 应推进到 m_TestStep
        if (m_Checkpoint >= expect) {
            printf("[ParkourGame][TEST] PASS checkpoint %d/%d (t=%.2f)\n",
                   m_Checkpoint + 1, kCheckpointCount, stepTime);
            TeleportPlayerFeet(kCheckpoints[expect + 1].spawnFeet +
                               glm::vec3(0.0f, 0.05f, 0.0f));
            m_TestTime = 0.0f;
            ++m_TestStep;
        } else if (stepTime > 4.0f) {
            fail("checkpoint advance");
        }
        break;
    }
    case 6: // 到达终点检查点后, 把箱子放到压力板上
        if (!m_TestCratePlaced) {
            if (stepTime < 1.0f) break; // 等待 cp6 落地 + finished 判定
            if (!m_Finished) { fail("finished flag"); break; }
            printf("[ParkourGame][TEST] PASS course finished flag set\n");
            TeleportCrate(glm::vec3(kWorkshopPlate.x,
                                    kWorkshopPlate.y + 0.65f,
                                    kWorkshopPlate.z));
            m_TestCratePlaced = true;
            m_TestTime = 0.0f;
            break;
        } else if (stepTime >= 0.8f) {
            if (m_PlatePressed) {
                printf("[ParkourGame][TEST] PASS pressure plate pressed\n");
                m_TestTime = 0.0f;
                m_TestStep = 7;
            } else if (stepTime > 4.0f) {
                fail("pressure plate");
            }
        }
        break;
    case 7: // 0.6 秒后闸门锁存
        if (m_GateLatched) {
            printf("[ParkourGame][TEST] PASS gate latched (plateTime=%.2f)\n",
                   m_PlateTime);
            m_TestTime = 0.0f;
            m_TestStep = 8;
        } else if (stepTime > 4.0f) {
            fail("gate latch");
        }
        break;
    case 8: // 锁存 3 秒后升降台开始上升(travel=4)
        if (stepTime >= 5.0f) {
            auto& coordinator = ECS::Coordinator::GetInstance();
            const float liftY = EntityValid(m_Lift.entity) &&
                coordinator.HasComponent<ECS::TransformComponent>(m_Lift.entity)
                ? coordinator.GetComponent<ECS::TransformComponent>(m_Lift.entity).position.y
                : -1000.0f;
            if (liftY > m_Lift.initialPosition.y + 0.1f) {
                printf("[ParkourGame][TEST] PASS lift rising (y=%.2f -> %.2f)\n",
                       m_Lift.initialPosition.y, liftY);
                // 跌落回检查点:传送到跑道外空中,重力下落穿过 fallY
                TeleportPlayerFeet(glm::vec3(3.0f, 5.0f, -20.0f));
                m_TestTime = 0.0f;
                m_TestStep = 9;
            } else if (stepTime > 8.0f) {
                fail("lift rising");
            }
        }
        break;
    case 9: // 跌落判定: falls 计数 + 回当前检查点(6 号)出生点
        if (stepTime >= 3.0f) {
            const glm::vec3 feet = PlayerFeet();
            if (m_Falls >= 1 &&
                std::fabs(feet.x - kCheckpoints[m_Checkpoint].spawnFeet.x) < 0.5f &&
                std::fabs(feet.z - kCheckpoints[m_Checkpoint].spawnFeet.z) < 0.5f) {
                printf("[ParkourGame][TEST] PASS fall respawn (falls=%d feet=%.2f,%.2f)\n",
                       m_Falls, feet.x, feet.z);
                m_TestTime = 0.0f;
                m_TestStep = 10;
            } else if (stepTime > 6.0f) {
                fail("fall respawn");
            }
        }
        break;
    case 10: // 汇总
        printf("[ParkourGame][TEST] SUMMARY falls=%d checkpoint=%d finished=%d gateLatched=%d failures=%d\n",
               m_Falls, m_Checkpoint, m_Finished ? 1 : 0,
               m_GateLatched ? 1 : 0, m_TestFailures);
        m_TestMode = false;
        m_TestStep = 100;
        break;
    default:
        break;
    }
}

void ParkourGame::OnUpdate(float deltaTime) {
    const float dt = std::max(0.0f, deltaTime);
    UpdateShuttles(dt);
    UpdateWorkshop(dt);
    UpdateParkourRules(dt);
    UpdatePortals();
    UpdateTestScenario(dt);
}

// ===== HUD =====

void ParkourGame::OnRenderUI(Renderer2D& r2d, int viewWidth, int viewHeight) {
    auto& text = TextRenderer::GetInstance();
    const bool textReady = text.IsReady();

    // 左上角状态面板
    const glm::vec2 panelPos(24.0f, 24.0f);
    const glm::vec2 panelSize(300.0f, 132.0f);
    r2d.DrawRect(panelPos, panelSize, glm::vec4(0.04f, 0.05f, 0.08f, 0.78f), 40);

    char line[96];
    if (textReady) {
        const glm::vec4 white(0.92f, 0.94f, 0.97f, 1.0f);
        const glm::vec4 accent(0.35f, 0.75f, 1.0f, 1.0f);
        const glm::vec4 dim(0.62f, 0.68f, 0.76f, 1.0f);
        float y = panelPos.y + 18.0f;
        snprintf(line, sizeof(line), "CHECKPOINT %d / %d", m_Checkpoint + 1, kCheckpointCount);
        text.DrawStringMsdf(line, panelPos.x + 16.0f, y, 26.0f, accent, 41);
        y += 34.0f;
        snprintf(line, sizeof(line), "FALLS %d    TIME %s", m_Falls,
                 FormatTime(m_Seconds).c_str());
        text.DrawStringMsdf(line, panelPos.x + 16.0f, y, 24.0f, white, 41);
        y += 32.0f;
        text.DrawStringMsdf("WASD move  SPACE jump  MOUSE look  WHEEL zoom  R reset",
                            panelPos.x + 16.0f, y, 18.0f, dim, 41);
    }

    // 检查点进度条(pips)
    const float pipAreaX = panelPos.x + 16.0f;
    const float pipY = panelPos.y + panelSize.y - 18.0f;
    for (int i = 0; i < kCheckpointCount; ++i) {
        const glm::vec4 color = i <= m_Checkpoint
            ? glm::vec4(0.30f, 0.80f, 0.95f, 1.0f)
            : glm::vec4(0.16f, 0.19f, 0.24f, 1.0f);
        r2d.DrawRect(glm::vec2(pipAreaX + i * 38.0f, pipY - 8.0f),
                     glm::vec2(30.0f, 10.0f), color, 42);
    }

    // 通关面板
    if (m_Finished && viewWidth > 0 && viewHeight > 0) {
        const float cx = static_cast<float>(viewWidth) * 0.5f;
        const float cy = static_cast<float>(viewHeight) * 0.5f;
        const glm::vec2 panelSize2(460.0f, 220.0f);
        const glm::vec2 panelPos2(cx - panelSize2.x * 0.5f, cy - panelSize2.y * 0.5f);
        r2d.DrawRect(glm::vec2(0.0f),
                     glm::vec2(static_cast<float>(viewWidth), static_cast<float>(viewHeight)),
                     glm::vec4(0.01f, 0.02f, 0.03f, 0.55f), 90);
        r2d.DrawRect(panelPos2, panelSize2, glm::vec4(0.05f, 0.07f, 0.11f, 0.94f), 91);
        if (textReady) {
            const float fw = text.MeasureString("COURSE CLEAR", 44.0f);
            text.DrawStringMsdf("COURSE CLEAR", cx - fw * 0.5f, panelPos2.y + 76.0f,
                                44.0f, glm::vec4(0.35f, 0.95f, 0.6f, 1.0f), 92);
            snprintf(line, sizeof(line), "falls %d   time %s   reward +%d",
                     m_Falls, FormatTime(m_Seconds).c_str(), kCompletionReward);
            const float fw2 = text.MeasureString(line, 24.0f);
            text.DrawStringMsdf(line, cx - fw2 * 0.5f, panelPos2.y + 132.0f, 24.0f,
                                glm::vec4(0.92f, 0.94f, 0.97f, 1.0f), 92);
            const char* hint = "Press R to replay";
            const float fw3 = text.MeasureString(hint, 20.0f);
            text.DrawStringMsdf(hint, cx - fw3 * 0.5f, panelPos2.y + 180.0f, 20.0f,
                                glm::vec4(0.6f, 0.66f, 0.75f, 1.0f), 92);
        }
    }

    // 压力板提示: 箱子在板附近但未锁存时提示
    if (m_Ready && !m_GateLatched && m_PlatePressed && textReady) {
        const float cx = static_cast<float>(viewWidth) * 0.5f;
        const char* hint = "Keep the crate on the pressure plate...";
        const float fw = text.MeasureString(hint, 22.0f);
        text.DrawStringMsdf(hint, cx - fw * 0.5f, static_cast<float>(viewHeight) - 96.0f,
                            22.0f, glm::vec4(0.98f, 0.85f, 0.35f, 1.0f), 60);
    }
}

ParkourGame& GetParkourGameInstance() { return ParkourGame::GetInstance(); }

} // namespace Game

// ===== DLL 导出(GameManager 加载协议) =====
extern "C" __declspec(dllexport) const char* GetGameModuleName() {
    return "parkour";
}

extern "C" __declspec(dllexport) Game::IGameModule* CreateGameModule() {
    return &Game::GetParkourGameInstance();
}
