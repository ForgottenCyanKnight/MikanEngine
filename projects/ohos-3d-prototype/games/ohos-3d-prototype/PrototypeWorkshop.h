#pragma once
#include "ECS/Types.h"
#include "json.hpp"
#include <glm/glm.hpp>
#include <cstdint>
#include <string>
#include <vector>

namespace OhosStudy {
// Bridges the original workshop rules to scene-authored engine bodies. Load
// after SceneSerializer: source IDs are metadata, never assumed runtime IDs.
class PrototypeWorkshop {
public:
    bool Load(const nlohmann::json& sourceSceneOrGameplay,const nlohmann::json& sceneIndexArea);
    // Schedules existing kinematic bodies; the engine advances the shared world.
    void Update(float dt);
    void Reset();
    void RestoreGateProgress(bool open);
    bool IsEnabled()const{return enabled;}
    bool GateOpen()const{return gateLatched;}
    bool PlatePressed()const{return platePressed;}
    float LiftHeight()const;
private:
    struct Body {
        std::uint32_t sourceId=0;
        ECS::EntityHandle entity{};
        glm::vec3 initial{0};
        float halfHeight=0;
        bool kinematic=false;
    };
    struct Platform {std::uint32_t sourceId=0;glm::vec3 travel{0};float period=12;};
    struct Decoration {ECS::EntityHandle entity{};std::uint32_t parentId=0;glm::vec3 initial{0};};
    std::vector<Body> bodies;
    std::vector<Platform> platforms;
    std::vector<Decoration> decorations;
    glm::vec3 plate{0};
    std::uint32_t crateId=0,gateId=0,liftId=0;
    bool enabled=false,gateLatched=false,platePressed=false;
    float liftTravel=4,workshopTime=0,platformTime=0,plateTime=0,gateHeight=0;
    const Body* Find(std::uint32_t sourceId)const;
    void SynchronizeDecorations();
};
}
