// Physics2DManager.cpp - 2D 物理管理器(Box2D 3.x 句柄式)
#include "Core/Log.h"
#include "Core/LogStream.h"
#include "Core/Physics2DManager.h"
#include "Core/Box2DFrictionCompat.h"
#include "box2d/box2d.h"

#include <algorithm>
#include <cmath>
#include <cstring>

Physics2DManager& Physics2DManager::GetInstance() {
    static Physics2DManager instance;
    return instance;
}

namespace {

Physics2DManager::BodyHandle EncodeBodyId(b2BodyId id) {
    Physics2DManager::BodyHandle handle = 0;
    static_assert(sizeof(handle) >= sizeof(id), "BodyHandle must hold b2BodyId");
    std::memcpy(&handle, &id, sizeof(id));
    return handle;
}

b2BodyId DecodeBodyId(Physics2DManager::BodyHandle handle) {
    b2BodyId id{};
    static_assert(sizeof(handle) >= sizeof(id), "BodyHandle must hold b2BodyId");
    std::memcpy(&id, &handle, sizeof(id));
    return id;
}

Physics2DManager::JointHandle EncodeJointId(b2JointId id) {
    Physics2DManager::JointHandle handle = 0;
    static_assert(sizeof(handle) >= sizeof(id), "JointHandle must hold b2JointId");
    std::memcpy(&handle, &id, sizeof(id));
    return handle;
}

b2JointId DecodeJointId(Physics2DManager::JointHandle handle) {
    b2JointId id{};
    static_assert(sizeof(handle) >= sizeof(id), "JointHandle must hold b2JointId");
    std::memcpy(&id, &handle, sizeof(id));
    return id;
}

// 世界锚点 → 体 local 锚点(def 需要局部坐标)
b2Vec2 WorldToLocal(b2BodyId body, glm::vec2 worldPoint) {
    const b2Vec2 local = b2Body_GetLocalPoint(body, { worldPoint.x, worldPoint.y });
    return { local.x, local.y };
}

bool Finite(glm::vec2 value) {
    return std::isfinite(value.x) && std::isfinite(value.y);
}

bool Nonnegative(float value) {
    return std::isfinite(value) && value >= 0.0f;
}

void ApplyInertiaScale(b2BodyId body, float scale) {
    if (b2Body_GetType(body) != b2_dynamicBody) return;
    // Recompute first so repeated type changes never compound the factor.
    b2Body_ApplyMassFromShapes(body);
    auto mass = b2Body_GetMassData(body);
    mass.rotationalInertia *= scale;
    b2Body_SetMassData(body, mass);
}

float MinimumFriction(float a, float b, void*) { return std::min(a, b); }

} // namespace

void Physics2DManager::Initialize() {
    if (m_initialized) return;
    b2WorldDef def = b2DefaultWorldDef();
    def.gravity = { 0.0f, 50.0f }; // 米/s²，保留历史默认值。
    b2WorldId* world = GetWorldIdPtr();
    *world = b2CreateWorld(&def);
    m_initialized = b2World_IsValid(*world);
    LOGSTREAM(Info) << "[Physics2D] Box2D world initialized (gravity " << GetGravity().x
              << ", " << GetGravity().y << ")";
}

void Physics2DManager::Shutdown() {
    ClearHitEvents();
    m_timeScale = 1.0f;
    m_inertiaScales.clear();
    m_substepCount = 4;
    if (!m_initialized) return;
    b2WorldId* world = GetWorldIdPtr();
    b2DestroyWorld(*world);
    std::memset(m_worldStorage, 0, sizeof(m_worldStorage));
    m_initialized = false;
}

bool Physics2DManager::IsInitialized() const {
    return m_initialized;
}

void Physics2DManager::Update(float deltaTime) {
    Update(deltaTime, false);
}

void Physics2DManager::SetTimeScale(float scale) {
    if (std::isfinite(scale)) m_timeScale = std::clamp(scale, 0.0f, 4.0f);
}

void Physics2DManager::SetFrictionMixing(FrictionMixing mixing) {
    if (!m_initialized) return;
    switch (mixing) {
        case FrictionMixing::GeometricMean:
            mikan_b2World_SetFrictionCallback(*GetWorldIdPtr(), nullptr, nullptr);
            break;
        case FrictionMixing::Minimum:
            mikan_b2World_SetFrictionCallback(*GetWorldIdPtr(), MinimumFriction, nullptr);
            break;
    }
}

void Physics2DManager::SetSubstepCount(int count) {
    if (count >= 1 && count <= 16) m_substepCount = count;
}

void Physics2DManager::Update(float deltaTime, bool appendHits) {
    if (!appendHits) ClearHitEvents();
    if (!m_initialized) return;
    // Box2D's zero step clears its transient begin/end arrays without simulating.
    if (!std::isfinite(deltaTime) || deltaTime < 0.0f) return;
    b2World_Step(*GetWorldIdPtr(), deltaTime * m_timeScale, m_substepCount);
    const b2ContactEvents events = b2World_GetContactEvents(*GetWorldIdPtr());
    for (int i = 0; i < events.hitCount; ++i) {
        const b2ContactHitEvent& source = events.hitEvents[i];
        if (!b2Shape_IsValid(source.shapeIdA) || !b2Shape_IsValid(source.shapeIdB)) continue;
        const b2BodyId bodyA = b2Shape_GetBody(source.shapeIdA);
        const b2BodyId bodyB = b2Shape_GetBody(source.shapeIdB);
        HitEvent hit;
        hit.bodyA = EncodeBodyId(bodyA);
        hit.bodyB = EncodeBodyId(bodyB);
        hit.userDataA = reinterpret_cast<std::uintptr_t>(b2Body_GetUserData(bodyA));
        hit.userDataB = reinterpret_cast<std::uintptr_t>(b2Body_GetUserData(bodyB));
        hit.pointMeters = {source.point.x, source.point.y};
        hit.normal = {source.normal.x, source.normal.y};
        hit.approachSpeed = source.approachSpeed;
        m_hitEvents.push_back(hit);
    }
}

void Physics2DManager::ClearHitEvents() {
    m_hitEvents.clear();
}

const std::vector<Physics2DManager::HitEvent>& Physics2DManager::GetContactHits() const {
    return m_hitEvents;
}

std::vector<Physics2DManager::ContactSnapshot> Physics2DManager::GetBodyContacts(BodyHandle body) const {
    std::vector<ContactSnapshot> result;
    if (!IsBodyValid(body)) return result;
    const b2BodyId id = DecodeBodyId(body);
    const int capacity = b2Body_GetContactCapacity(id);
    if (capacity <= 0) return result;
    std::vector<b2ContactData> contacts(static_cast<std::size_t>(capacity));
    const int count = b2Body_GetContactData(id, contacts.data(), capacity);
    result.reserve(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) {
        const auto& contact = contacts[static_cast<std::size_t>(i)];
        if (contact.manifold.pointCount == 0 || !b2Shape_IsValid(contact.shapeIdA) ||
            !b2Shape_IsValid(contact.shapeIdB)) continue;
        const b2BodyId a = b2Shape_GetBody(contact.shapeIdA);
        const b2BodyId b = b2Shape_GetBody(contact.shapeIdB);
        ContactSnapshot snapshot;
        snapshot.bodyA = EncodeBodyId(a);
        snapshot.bodyB = EncodeBodyId(b);
        snapshot.userDataA = reinterpret_cast<std::uintptr_t>(b2Body_GetUserData(a));
        snapshot.userDataB = reinterpret_cast<std::uintptr_t>(b2Body_GetUserData(b));
        snapshot.normal = {contact.manifold.normal.x, contact.manifold.normal.y};
        const auto& first = contact.manifold.points[0];
        snapshot.pointMeters = {first.point.x, first.point.y};
        snapshot.separationMeters = first.separation;
        for (int point = 0; point < contact.manifold.pointCount; ++point) {
            const auto& p = contact.manifold.points[point];
            snapshot.approachSpeed = std::max(snapshot.approachSpeed, -p.normalVelocity);
            snapshot.normalImpulse += p.normalImpulse;
            snapshot.separationMeters = std::min(snapshot.separationMeters, p.separation);
        }
        result.push_back(snapshot);
    }
    return result;
}

void Physics2DManager::SetHitEventThreshold(float metersPerSecond) {
    if (m_initialized && Nonnegative(metersPerSecond))
        b2World_SetHitEventThreshold(*GetWorldIdPtr(), metersPerSecond);
}

void Physics2DManager::SetGravity(glm::vec2 gravity) {
    if (m_initialized && Finite(gravity)) b2World_SetGravity(*GetWorldIdPtr(), { gravity.x, gravity.y });
}

glm::vec2 Physics2DManager::GetGravity() const {
    if (!m_initialized) return glm::vec2(0.0f, 980.0f);
    b2Vec2 g = b2World_GetGravity(*reinterpret_cast<const b2WorldId*>(m_worldStorage));
    return glm::vec2(g.x, g.y);
}

Physics2DManager::BodyHandle Physics2DManager::CreateBoxBody(
    glm::vec2 centerMeters,
    glm::vec2 halfSizeMeters,
    bool dynamic,
    float density,
    float friction,
    std::uintptr_t userData) {
    BodyConfig body;
    body.type = dynamic ? BodyType::Dynamic : BodyType::Static;
    body.positionMeters = centerMeters;
    body.userData = userData;
    ShapeConfig shape;
    shape.halfSizeMeters = halfSizeMeters;
    shape.density = density;
    shape.friction = friction;
    // Match the original b2DefaultShapeDef event flags.
    shape.contactEvents = true;
    shape.sensorEvents = true;
    return CreateBody(body, shape);
}

Physics2DManager::BodyHandle Physics2DManager::CreateBody(
    const BodyConfig& config, const ShapeConfig& shape) {
    if (!m_initialized || !b2World_IsValid(*GetWorldIdPtr())) return 0;
    if (!Finite(config.positionMeters) || !Finite(config.linearVelocity) ||
        !std::isfinite(config.angleRadians) || !std::isfinite(config.angularVelocity) ||
        !std::isfinite(config.gravityScale) || !Nonnegative(config.linearDamping) ||
        !Nonnegative(config.angularDamping) || !Finite(shape.localCenterMeters) ||
        !std::isfinite(config.rotationalInertiaScale) || config.rotationalInertiaScale <= 0.0f ||
        config.rotationalInertiaScale > 1000.0f ||
        !std::isfinite(shape.localAngleRadians) || !Nonnegative(shape.density) ||
        !Nonnegative(shape.friction) || !Nonnegative(shape.restitution)) return 0;

    b2BodyDef bodyDef = b2DefaultBodyDef();
    switch (config.type) {
        case BodyType::Static: bodyDef.type = b2_staticBody; break;
        case BodyType::Dynamic: bodyDef.type = b2_dynamicBody; break;
        case BodyType::Kinematic: bodyDef.type = b2_kinematicBody; break;
        default: return 0;
    }

    // Validate geometry before allocating, including Box2D's minimum hull spacing.
    b2Polygon polygon{};
    b2Circle circle{};
    switch (shape.type) {
        case ShapeType::Box:
            if (!Finite(shape.halfSizeMeters) || shape.halfSizeMeters.x <= 0.0f ||
                shape.halfSizeMeters.y <= 0.0f) return 0;
            polygon = b2MakeOffsetBox(shape.halfSizeMeters.x, shape.halfSizeMeters.y,
                {shape.localCenterMeters.x, shape.localCenterMeters.y}, shape.localAngleRadians);
            break;
        case ShapeType::Circle:
            if (!std::isfinite(shape.radiusMeters) || shape.radiusMeters <= 0.0f) return 0;
            circle.center = {shape.localCenterMeters.x, shape.localCenterMeters.y};
            circle.radius = shape.radiusMeters;
            break;
        case ShapeType::Polygon: {
            if (shape.verticesMeters.size() < 3 || shape.verticesMeters.size() > b2_maxPolygonVertices) return 0;
            b2Vec2 points[b2_maxPolygonVertices];
            for (std::size_t i = 0; i < shape.verticesMeters.size(); ++i) {
                const auto point = shape.verticesMeters[i];
                if (!Finite(point)) return 0;
                points[i] = {point.x, point.y};
            }
            const b2Hull hull = b2ComputeHull(points, static_cast<int>(shape.verticesMeters.size()));
            // Reject interior, duplicate or nearly collinear points rather than
            // silently changing the requested convex boundary.
            if (hull.count != static_cast<int>(shape.verticesMeters.size()) || !b2ValidateHull(&hull)) return 0;
            const b2Transform local{{shape.localCenterMeters.x, shape.localCenterMeters.y},
                                    b2MakeRot(shape.localAngleRadians)};
            polygon = b2MakeOffsetPolygon(&hull, 0.0f, local);
            break;
        }
        default: return 0;
    }

    bodyDef.position = {config.positionMeters.x, config.positionMeters.y};
    bodyDef.rotation = b2MakeRot(config.angleRadians);
    bodyDef.linearVelocity = {config.linearVelocity.x, config.linearVelocity.y};
    bodyDef.angularVelocity = config.angularVelocity;
    bodyDef.linearDamping = config.linearDamping;
    bodyDef.angularDamping = config.angularDamping;
    bodyDef.gravityScale = config.gravityScale;
    bodyDef.enableSleep = config.enableSleep;
    bodyDef.isAwake = config.awake;
    bodyDef.fixedRotation = config.fixedRotation;
    bodyDef.isBullet = config.bullet;
    bodyDef.userData = reinterpret_cast<void*>(config.userData);
    const b2BodyId body = b2CreateBody(*GetWorldIdPtr(), &bodyDef);
    if (!b2Body_IsValid(body)) return 0;
    b2ShapeDef shapeDef = b2DefaultShapeDef();
    shapeDef.density = shape.density;
    shapeDef.friction = shape.friction;
    shapeDef.restitution = shape.restitution;
    shapeDef.isSensor = shape.sensor;
    shapeDef.enableContactEvents = shape.contactEvents;
    shapeDef.enableSensorEvents = shape.sensorEvents;
    shapeDef.enableHitEvents = shape.hitEvents;
    const b2ShapeId createdShape = shape.type == ShapeType::Circle
        ? b2CreateCircleShape(body, &shapeDef, &circle)
        : b2CreatePolygonShape(body, &shapeDef, &polygon);
    if (!b2Shape_IsValid(createdShape)) {
        b2DestroyBody(body);
        return 0;
    }
    const auto handle = EncodeBodyId(body);
    if (config.rotationalInertiaScale != 1.0f) {
        m_inertiaScales.emplace(handle, config.rotationalInertiaScale);
        ApplyInertiaScale(body, config.rotationalInertiaScale);
    }
    return handle;
}

void Physics2DManager::DestroyBody(BodyHandle body) {
    m_inertiaScales.erase(body);
    if (IsBodyValid(body)) b2DestroyBody(DecodeBodyId(body));
}

bool Physics2DManager::SetBodyType(BodyHandle body, BodyType type) {
    if (!IsBodyValid(body)) return false;
    b2BodyType nativeType;
    switch (type) {
        case BodyType::Static: nativeType = b2_staticBody; break;
        case BodyType::Dynamic: nativeType = b2_dynamicBody; break;
        case BodyType::Kinematic: nativeType = b2_kinematicBody; break;
        default: return false;
    }
    b2Body_SetType(DecodeBodyId(body), nativeType);
    if (const auto scale = m_inertiaScales.find(body); scale != m_inertiaScales.end())
        ApplyInertiaScale(DecodeBodyId(body), scale->second);
    return true;
}

bool Physics2DManager::IsBodyValid(BodyHandle body) const {
    return m_initialized && body != 0 && b2Body_IsValid(DecodeBodyId(body));
}

glm::vec2 Physics2DManager::GetBodyPosition(BodyHandle body) const {
    if (!IsBodyValid(body)) return {};
    const b2Vec2 position = b2Body_GetPosition(DecodeBodyId(body));
    return { position.x, position.y };
}

float Physics2DManager::GetBodyAngle(BodyHandle body) const {
    return IsBodyValid(body) ? b2Rot_GetAngle(b2Body_GetRotation(DecodeBodyId(body))) : 0.0f;
}

std::uintptr_t Physics2DManager::GetBodyUserData(BodyHandle body) const {
    return IsBodyValid(body) ? reinterpret_cast<std::uintptr_t>(b2Body_GetUserData(DecodeBodyId(body))) : 0;
}

void Physics2DManager::SetBodyTransform(BodyHandle body, glm::vec2 positionMeters) {
    SetBodyTransform(body, positionMeters, 0.0f);
}

void Physics2DManager::SetBodyTransform(BodyHandle body, glm::vec2 positionMeters, float angleRadians) {
    if (!IsBodyValid(body) || !Finite(positionMeters) || !std::isfinite(angleRadians)) return;
    b2Body_SetTransform(DecodeBodyId(body), {positionMeters.x, positionMeters.y}, b2MakeRot(angleRadians));
}

void Physics2DManager::SetBodyLinearVelocity(BodyHandle body, glm::vec2 velocityMetersPerSecond) {
    if (!IsBodyValid(body) || !Finite(velocityMetersPerSecond)) return;
    b2Body_SetLinearVelocity(DecodeBodyId(body), { velocityMetersPerSecond.x, velocityMetersPerSecond.y });
}

void Physics2DManager::SetBodyAngularVelocity(BodyHandle body, float angularVelocity) {
    if (!IsBodyValid(body) || !std::isfinite(angularVelocity)) return;
    b2Body_SetAngularVelocity(DecodeBodyId(body), angularVelocity);
}

void Physics2DManager::ApplyForceToCenter(BodyHandle body, glm::vec2 force, bool wake) {
    if (!IsBodyValid(body) || !Finite(force)) return;
    b2Body_ApplyForceToCenter(DecodeBodyId(body), { force.x, force.y }, wake);
}

void Physics2DManager::ApplyLinearImpulseToCenter(BodyHandle body, glm::vec2 impulse, bool wake) {
    if (!IsBodyValid(body) || !Finite(impulse)) return;
    b2Body_ApplyLinearImpulseToCenter(DecodeBodyId(body), { impulse.x, impulse.y }, wake);
}

float Physics2DManager::GetBodyRotationalInertia(BodyHandle body) const {
    return IsBodyValid(body) ? b2Body_GetMassData(DecodeBodyId(body)).rotationalInertia : 0.0f;
}

float Physics2DManager::GetBodyMass(BodyHandle body) const {
    if (!IsBodyValid(body)) return 0.0f;
    return b2Body_GetMass(DecodeBodyId(body));
}

int Physics2DManager::GetBodyContactCapacity(BodyHandle body) const {
    if (!IsBodyValid(body)) return 0;
    return b2Body_GetContactCapacity(DecodeBodyId(body));
}

glm::vec2 Physics2DManager::GetBodyLinearVelocity(BodyHandle body) const {
    if (!IsBodyValid(body)) return {};
    const b2Vec2 v = b2Body_GetLinearVelocity(DecodeBodyId(body));
    return { v.x, v.y };
}

bool Physics2DManager::IsBodyAwake(BodyHandle body) const {
    if (!IsBodyValid(body)) return false;
    return b2Body_IsAwake(DecodeBodyId(body));
}

float Physics2DManager::GetBodyAngularVelocity(BodyHandle body) const {
    return IsBodyValid(body) ? b2Body_GetAngularVelocity(DecodeBodyId(body)) : 0.0f;
}

void Physics2DManager::SetBodyAwake(BodyHandle body, bool awake) {
    if (IsBodyValid(body)) b2Body_SetAwake(DecodeBodyId(body), awake);
}

void Physics2DManager::WakeBody(BodyHandle body) {
    SetBodyAwake(body, true);
}

// ===== 关节 =====

Physics2DManager::JointHandle Physics2DManager::CreateDistanceJoint(
    BodyHandle a, BodyHandle b,
    glm::vec2 worldAnchorA, glm::vec2 worldAnchorB,
    float length, float hertz, float dampingRatio, bool collideConnected) {
    if (!IsBodyValid(a) || !IsBodyValid(b)) return 0;
    const b2BodyId bodyA = DecodeBodyId(a);
    const b2BodyId bodyB = DecodeBodyId(b);
    b2DistanceJointDef def = b2DefaultDistanceJointDef();
    def.bodyIdA = bodyA;
    def.bodyIdB = bodyB;
    def.localAnchorA = WorldToLocal(bodyA, worldAnchorA);
    def.localAnchorB = WorldToLocal(bodyB, worldAnchorB);
    def.length = length;
    if (hertz > 0.0f) {
        def.enableSpring = true;
        def.hertz = hertz;
        def.dampingRatio = dampingRatio;
    }
    def.collideConnected = collideConnected;
    return EncodeJointId(b2CreateDistanceJoint(*GetWorldIdPtr(), &def));
}

Physics2DManager::JointHandle Physics2DManager::CreateRevoluteJoint(
    BodyHandle a, BodyHandle b, glm::vec2 worldAnchor,
    bool enableLimit, float lowerAngle, float upperAngle,
    bool enableMotor, float maxMotorTorque, float motorSpeed,
    bool collideConnected) {
    if (!IsBodyValid(a) || !IsBodyValid(b)) return 0;
    const b2BodyId bodyA = DecodeBodyId(a);
    const b2BodyId bodyB = DecodeBodyId(b);
    b2RevoluteJointDef def = b2DefaultRevoluteJointDef();
    def.bodyIdA = bodyA;
    def.bodyIdB = bodyB;
    def.localAnchorA = WorldToLocal(bodyA, worldAnchor);
    def.localAnchorB = WorldToLocal(bodyB, worldAnchor);
    def.enableLimit = enableLimit;
    def.lowerAngle = lowerAngle;
    def.upperAngle = upperAngle;
    def.enableMotor = enableMotor;
    def.maxMotorTorque = maxMotorTorque;
    def.motorSpeed = motorSpeed;
    def.collideConnected = collideConnected;
    return EncodeJointId(b2CreateRevoluteJoint(*GetWorldIdPtr(), &def));
}

Physics2DManager::JointHandle Physics2DManager::CreateWeldJoint(
    BodyHandle a, BodyHandle b, glm::vec2 worldAnchor, bool collideConnected) {
    if (!IsBodyValid(a) || !IsBodyValid(b)) return 0;
    const b2BodyId bodyA = DecodeBodyId(a);
    const b2BodyId bodyB = DecodeBodyId(b);
    b2WeldJointDef def = b2DefaultWeldJointDef();
    def.bodyIdA = bodyA;
    def.bodyIdB = bodyB;
    def.localAnchorA = WorldToLocal(bodyA, worldAnchor);
    def.localAnchorB = WorldToLocal(bodyB, worldAnchor);
    def.collideConnected = collideConnected;
    return EncodeJointId(b2CreateWeldJoint(*GetWorldIdPtr(), &def));
}

Physics2DManager::JointHandle Physics2DManager::CreatePrismaticJoint(
    BodyHandle a, BodyHandle b, glm::vec2 worldAnchor, glm::vec2 worldAxis,
    bool enableLimit, float lowerTranslation, float upperTranslation,
    bool enableMotor, float maxMotorForce, float motorSpeed,
    bool collideConnected) {
    if (!IsBodyValid(a) || !IsBodyValid(b)) return 0;
    const float axisLen = glm::length(worldAxis);
    if (axisLen < 1e-5f) return 0;
    const b2BodyId bodyA = DecodeBodyId(a);
    const b2BodyId bodyB = DecodeBodyId(b);
    b2PrismaticJointDef def = b2DefaultPrismaticJointDef();
    def.bodyIdA = bodyA;
    def.bodyIdB = bodyB;
    def.localAnchorA = WorldToLocal(bodyA, worldAnchor);
    def.localAnchorB = WorldToLocal(bodyB, worldAnchor);
    // def 需要体 A 局部系下的轴: 把世界方向的两端映射到 local 再归一化
    const b2Vec2 localP0 = b2Body_GetLocalPoint(bodyA, { 0.0f, 0.0f });
    const b2Vec2 localP1 = b2Body_GetLocalPoint(bodyA, { worldAxis.x / axisLen, worldAxis.y / axisLen });
    b2Vec2 axis{ localP1.x - localP0.x, localP1.y - localP0.y };
    const float axisLocalLen = std::sqrt(axis.x * axis.x + axis.y * axis.y);
    if (axisLocalLen < 1e-5f) return 0;
    axis = { axis.x / axisLocalLen, axis.y / axisLocalLen };
    def.localAxisA = axis;
    def.enableLimit = enableLimit;
    def.lowerTranslation = lowerTranslation;
    def.upperTranslation = upperTranslation;
    def.enableMotor = enableMotor;
    def.maxMotorForce = maxMotorForce;
    def.motorSpeed = motorSpeed;
    def.collideConnected = collideConnected;
    return EncodeJointId(b2CreatePrismaticJoint(*GetWorldIdPtr(), &def));
}

Physics2DManager::JointHandle Physics2DManager::CreateMouseJoint(
    BodyHandle ground, BodyHandle moved, glm::vec2 target,
    float maxForce, float hertz, float dampingRatio) {
    if (!IsBodyValid(ground) || !IsBodyValid(moved)) return 0;
    const b2BodyId movedId = DecodeBodyId(moved);
    // 零接触/零重力下创建即睡的体不会被关节力唤醒,显式置醒
    b2Body_SetAwake(movedId, true);
    b2MouseJointDef def = b2DefaultMouseJointDef();
    def.bodyIdA = DecodeBodyId(ground);
    def.bodyIdB = movedId;
    def.target = { target.x, target.y };
    def.maxForce = maxForce;
    def.hertz = hertz;
    def.dampingRatio = dampingRatio;
    return EncodeJointId(b2CreateMouseJoint(*GetWorldIdPtr(), &def));
}

void Physics2DManager::SetMouseJointTarget(JointHandle joint, glm::vec2 target) {
    if (!IsJointValid(joint)) return;
    const b2JointId id = DecodeJointId(joint);
    b2MouseJoint_SetTarget(id, { target.x, target.y });
    // Box2D 3.x 按岛总能量睡眠: 被拖拽体静止足够久会随岛入睡, 关节不再施力。
    // 真实拖拽(持续更新目标)必须显式唤醒体 B。
    b2Body_SetAwake(b2Joint_GetBodyB(id), true);
}

void Physics2DManager::DestroyJoint(JointHandle joint) {
    if (!IsJointValid(joint)) return;
    b2DestroyJoint(DecodeJointId(joint));
}

bool Physics2DManager::IsJointValid(JointHandle joint) const {
    return m_initialized && joint != 0 && b2Joint_IsValid(DecodeJointId(joint));
}

b2WorldId* Physics2DManager::GetWorldIdPtr() {
    return reinterpret_cast<b2WorldId*>(m_worldStorage);
}
