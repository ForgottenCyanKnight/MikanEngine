#pragma once
#include "Platform/Export.h"
#include <glm/glm.hpp>
#include <memory>

namespace Physics {
class PhysicsManager;

// Opt-in swept capsule in an existing PhysicsManager world. Position always
// denotes feet, not the capsule center or a model's pivot. Call on the physics
// thread after body simulation, never concurrently with PhysicsManager::Update.
class MIKAN_API CharacterMotor3D final {
public:
    struct Settings {
        float radius=.35f,halfHeight=.59f,padding=.02f;
        float maxSlopeDegrees=50,stepUp=.3f,stepDown=.5f;
        float jumpSpeed=5,gravityY=-9.81f;
        float groundAcceleration=18,groundDeceleration=26,airAcceleration=2.5f;
        float crouchedHalfHeight=.30f;
        bool smoothHorizontal=true;
    };
    CharacterMotor3D();
    ~CharacterMotor3D();
    CharacterMotor3D(const CharacterMotor3D&)=delete;
    CharacterMotor3D& operator=(const CharacterMotor3D&)=delete;
    bool Initialize(PhysicsManager& world,glm::vec3 feet,const Settings& settings);
    bool Initialize(PhysicsManager& world,glm::vec3 feet){return Initialize(world,feet,Settings{});}
    void Shutdown();
    bool IsReady()const;
    // desiredXZ is velocity (world X/Z), not a unit input direction. A jump is
    // an edge request; caller owns action buffering/repeat. dt is capped at .05s.
    void Move(glm::vec2 desiredXZ,float dt,bool jump=false);
    glm::vec3 GetPosition()const;
    glm::vec3 GetVelocity()const;
    glm::vec3 GetGroundVelocity()const;
    bool IsGrounded()const;
    void Teleport(glm::vec3 feet,bool clearVelocity=true);
    void SetVelocity(glm::vec3 velocity);
    // Standing up is refused when the full capsule intersects a ceiling.
    bool SetCrouched(bool crouched);
    bool IsCrouched()const;
    float GetHeight()const;
    // Optional source-style swimming control; terrain collision still sweeps.
    void SetSwimming(bool swimming,float surfaceY=0);
private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
}
