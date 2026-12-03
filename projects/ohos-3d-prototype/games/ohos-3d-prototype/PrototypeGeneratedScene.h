#pragma once

#include "ECS/Types.h"
#include "json.hpp"
#include <glm/glm.hpp>
#include <string>
#include <vector>

namespace OhosStudy {

// Runtime-only reference objects authored in vulkan_sdl.cpp rather than JSON.
// Native scene components own rendering/physics; this helper owns no renderer
// or physics world and does not create characters.
class PrototypeGeneratedScene {
public:
    void Generate(const nlohmann::json& sourceScene,
                  const nlohmann::json& modelNormalizations);
    void Update(float dt);
    // Called for an accepted source pistol shot, using the normalized mounted
    // weapon matrix (before its raw-model normalization is appended).
    void PistolShot(const glm::mat4& normalizedWeaponMatrix);
    // Source screen rendering contract: 0=clear, 1=sky only, 2=gameplay world.
    void SetSceneMode(int mode) { sceneMode = mode < 0 ? 0 : mode > 2 ? 2 : mode; }
    const char* HelmetLabel(glm::vec3 playerRenderCenter) const;
    void Clear();

private:
    struct Helmet {
        ECS::EntityHandle entity{};
        glm::vec3 origin{0};
        glm::vec3 rawCenter{0};
        float rawScale = 1;
    };
    ECS::EntityHandle CreateModel(const std::string& name,
        const std::string& modelPath, const glm::vec3& origin,
        const glm::vec3& normalizedScale, const nlohmann::json& normalization,
        float yaw = 0);
    std::vector<ECS::EntityHandle> entities;
    std::vector<Helmet> helmets;
    glm::vec4 muzzle{0, 0, 0, -1};
    float sourceSceneIndex = 0;
    bool demoLights = false;
    bool helmetLabels = false;
    int sceneMode = 2;
};

} // namespace OhosStudy
