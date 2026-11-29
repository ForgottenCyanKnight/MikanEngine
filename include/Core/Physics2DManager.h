#pragma once
// Physics2DManager.h - 2D 物理管理器(Box2D 3.x 句柄式 API 封装)
// 封装 b2World 生命周期与 Step;本接口使用米、秒、弧度，y 向下。
// Physics2DSystem 负责与 Canvas2D/TransformComponent 的米↔像素换算。
// 刚体/碰撞体由 ECS 组件(RigidBody2DComponent/Collider2DComponent)经 Physics2DSystem 驱动。
#include "Platform/Export.h"
#include <cstdint>
#include <vector>
#include <unordered_map>
#include <glm/glm.hpp>

struct b2WorldId;

class MIKAN_API Physics2DManager {
public:
    static Physics2DManager& GetInstance();

    using BodyHandle = std::uint64_t;

    enum class BodyType { Static, Dynamic, Kinematic };
    enum class ShapeType { Box, Circle, Polygon };
    enum class FrictionMixing { GeometricMean, Minimum };

    // Plugin-facing definitions use meters, kilograms, seconds and radians.
    // A body owns one shape; polygon points are body-local convex hull vertices.
    struct BodyConfig {
        BodyType type = BodyType::Dynamic;
        glm::vec2 positionMeters{0.0f};
        float angleRadians = 0.0f;
        glm::vec2 linearVelocity{0.0f};
        float angularVelocity = 0.0f;
        float linearDamping = 0.0f;
        float angularDamping = 0.0f;
        float rotationalInertiaScale = 1.0f;
        float gravityScale = 1.0f;
        bool enableSleep = true;
        bool awake = true;
        bool fixedRotation = false;
        bool bullet = false;
        std::uintptr_t userData = 0;
    };

    struct ShapeConfig {
        ShapeType type = ShapeType::Box;
        glm::vec2 halfSizeMeters{0.5f};
        float radiusMeters = 0.5f;
        std::vector<glm::vec2> verticesMeters; // 3..8 convex points, any winding
        glm::vec2 localCenterMeters{0.0f};
        float localAngleRadians = 0.0f;
        float density = 1.0f;
        float friction = 0.6f;
        float restitution = 0.0f;
        bool sensor = false;
        bool contactEvents = false;
        bool sensorEvents = false;
        bool hitEvents = false;
    };

    struct HitEvent {
        BodyHandle bodyA = 0, bodyB = 0;
        std::uintptr_t userDataA = 0, userDataB = 0;
        glm::vec2 pointMeters{0.0f};
        glm::vec2 normal{0.0f}; // From A to B.
        float approachSpeed = 0.0f; // Positive meters per second; not an impulse.
    };

    struct ContactSnapshot {
        BodyHandle bodyA = 0, bodyB = 0;
        std::uintptr_t userDataA = 0, userDataB = 0;
        glm::vec2 pointMeters{0.0f};
        glm::vec2 normal{0.0f};
        float approachSpeed = 0.0f;
        float normalImpulse = 0.0f;
        float separationMeters = 0.0f;
    };

    // 创建 b2World(保留旧默认重力 (0, 50) 米/s²)
    void Initialize();
    void Shutdown();
    bool IsInitialized() const;

    // 推进物理
    void Update(float deltaTime);
    // appendHits supports several fixed substeps in one gameplay frame.
    void Update(float deltaTime, bool appendHits);
    // Presentation effects may slow simulation without changing frame time.
    // Reset this to 1 when leaving the game or starting another scene.
    void SetTimeScale(float scale);
    float GetTimeScale() const { return m_timeScale; }
    void SetFrictionMixing(FrictionMixing mixing);
    // Solver subdivisions inside one simulation tick; existing projects use 4.
    void SetSubstepCount(int count);
    int GetSubstepCount() const { return m_substepCount; }
    void ClearHitEvents();
    // Copied immediately after Step: body destruction cannot invalidate event data.
    // Box2D hit events are a subset of contacts. Speculative or continuous
    // contacts can stop a body without producing a hit event.
    // Handles may subsequently become stale. Reference lives until this manager
    // is destroyed; its elements are invalidated by clear/update/shutdown.
    const std::vector<HitEvent>& GetContactHits() const;
    // Copies current touching manifolds, including contacts without hit events.
    std::vector<ContactSnapshot> GetBodyContacts(BodyHandle body) const;
    void SetHitEventThreshold(float metersPerSecond);

    void SetGravity(glm::vec2 gravity);
    glm::vec2 GetGravity() const;

    // 插件侧 2D 物理接口。Box2D 调用统一在 Game.dll 内完成，避免插件重复链接
    // Box2D 静态库后跨 DLL 操作同一个 world 导致运行时冲突。
    BodyHandle CreateBoxBody(glm::vec2 centerMeters,
                             glm::vec2 halfSizeMeters,
                             bool dynamic,
                             float density,
                             float friction,
                             std::uintptr_t userData);
    // Returns 0 for invalid/degenerate definitions without creating a body.
    BodyHandle CreateBody(const BodyConfig& body, const ShapeConfig& shape);
    void DestroyBody(BodyHandle body); // Safe for 0, stale and already destroyed handles.
    bool SetBodyType(BodyHandle body, BodyType type);
    bool IsBodyValid(BodyHandle body) const;
    glm::vec2 GetBodyPosition(BodyHandle body) const;
    float GetBodyAngle(BodyHandle body) const;
    std::uintptr_t GetBodyUserData(BodyHandle body) const;
    // Legacy overload resets rotation to zero, preserving existing behavior.
    void SetBodyTransform(BodyHandle body, glm::vec2 positionMeters);
    void SetBodyTransform(BodyHandle body, glm::vec2 positionMeters, float angleRadians);
    void SetBodyLinearVelocity(BodyHandle body, glm::vec2 velocityMetersPerSecond);
    void SetBodyAngularVelocity(BodyHandle body, float angularVelocity);
    void ApplyForceToCenter(BodyHandle body, glm::vec2 force, bool wake);
    void ApplyLinearImpulseToCenter(BodyHandle body, glm::vec2 impulse, bool wake);
    float GetBodyMass(BodyHandle body) const;
    float GetBodyRotationalInertia(BodyHandle body) const;
    int GetBodyContactCapacity(BodyHandle body) const;
    glm::vec2 GetBodyLinearVelocity(BodyHandle body) const;
    float GetBodyAngularVelocity(BodyHandle body) const;
    bool IsBodyAwake(BodyHandle body) const;
    void SetBodyAwake(BodyHandle body, bool awake);
    void WakeBody(BodyHandle body);

    // ===== 关节(句柄式; 锚点/轴用世界坐标传入,内部换算为 local; 单位与刚体一致) =====
    using JointHandle = std::uint64_t;

    // 距离关节: 两体锚点间保持 length(hertz<=0 刚性约束, >0 弹簧)
    JointHandle CreateDistanceJoint(BodyHandle a, BodyHandle b,
                                    glm::vec2 worldAnchorA, glm::vec2 worldAnchorB,
                                    float length, float hertz, float dampingRatio,
                                    bool collideConnected);
    // 旋转铰链: worldAnchor 处转轴; 可选角度限位(rad)与马达
    JointHandle CreateRevoluteJoint(BodyHandle a, BodyHandle b, glm::vec2 worldAnchor,
                                    bool enableLimit, float lowerAngle, float upperAngle,
                                    bool enableMotor, float maxMotorTorque, float motorSpeed,
                                    bool collideConnected);
    // 焊接(默认最大刚度, 两体刚性绑定)
    JointHandle CreateWeldJoint(BodyHandle a, BodyHandle b, glm::vec2 worldAnchor,
                                bool collideConnected);
    // 棱柱(滑轨): worldAxis 为世界空间滑动轴(自动归一化), 可选平移限位与马达
    JointHandle CreatePrismaticJoint(BodyHandle a, BodyHandle b, glm::vec2 worldAnchor,
                                     glm::vec2 worldAxis,
                                     bool enableLimit, float lowerTranslation, float upperTranslation,
                                     bool enableMotor, float maxMotorForce, float motorSpeed,
                                     bool collideConnected);
    // 鼠标关节: ground 通常为静态体, moved 被拉向 target(软约束)
    JointHandle CreateMouseJoint(BodyHandle ground, BodyHandle moved, glm::vec2 target,
                                 float maxForce, float hertz, float dampingRatio);
    // 更新鼠标关节目标点并唤醒体B(Box2D 3.x 按岛能量睡眠, 更新目标必须唤醒才生效)
    void SetMouseJointTarget(JointHandle joint, glm::vec2 target);
    void DestroyJoint(JointHandle joint);
    bool IsJointValid(JointHandle joint) const;

    // 暴露 b2WorldId(供 Physics2DSystem 创建/销毁刚体)
    b2WorldId* GetWorldIdPtr();

private:
    Physics2DManager() = default;
    ~Physics2DManager() = default;
    Physics2DManager(const Physics2DManager&) = delete;
    Physics2DManager& operator=(const Physics2DManager&) = delete;

    void* m_worldStorage[8] = {}; // 容纳 b2WorldId(值类型, 避免头文件依赖 box2d)
    bool m_initialized = false;
    float m_timeScale = 1.0f;
    std::vector<HitEvent> m_hitEvents;
    std::unordered_map<BodyHandle, float> m_inertiaScales;
    int m_substepCount = 4;
};
