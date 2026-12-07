#pragma once

#include "OhosPrototypeRules.h"

#include <filesystem>
#include <optional>

namespace ohos_prototype {

struct Portal {
    std::string target;
    std::string label;
    glm::vec3 position{0.0f};
    float radius = 0.85f;
};

struct MovingPlatform {
    unsigned id = 0;
    glm::vec3 travel{0.0f};
    float period = 8.0f;
};

struct Footprint {
    glm::vec3 position;
    glm::vec3 size;
};

struct SceneData {
    std::string name;
    glm::vec3 spawn{0.0f, 0.96f, 0.0f};
    std::vector<Portal> portals;
    std::vector<glm::vec3> savePoints;
    std::vector<Footprint> footprints;
    std::optional<glm::vec3> chest;
    OhosPrototype::ParkourCourse parkour;
    std::vector<glm::vec3> arenaGates;
    unsigned crate = 0;
    unsigned gate = 0;
    unsigned lift = 0;
    float liftTravel = 4.0f;
    float crateHalfHeight = 0.45f;
    glm::vec3 plate{0.0f};
    std::vector<MovingPlatform> platforms;
    std::vector<std::pair<unsigned, std::string>> entities;

    std::string EntityName(unsigned sourceId) const;
    static bool IsKnown(const std::string& name);
    static std::string EnginePath(const std::string& name);
    static std::string SourceName(const std::string& path);
    static const char* Title(const std::string& name);
    static SceneData Read(const std::filesystem::path& root, const std::string& name);
};

inline constexpr const char* kSceneNames[] = {
    "main", "forest_test", "physics_parkour", "parkour", "workshop", "arena", "terrain_demo"
};
inline constexpr float kVisualOrigin = 0.96f;
inline constexpr float kBodyOrigin = 0.94f;

bool InCylinder(const glm::vec3& point, const glm::vec3& center, float radius, float halfHeight);

} // namespace ohos_prototype
