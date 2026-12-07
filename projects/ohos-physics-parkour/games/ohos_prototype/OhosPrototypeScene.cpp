#include "OhosPrototypeScene.h"

#include "json.hpp"
#include <glm/common.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>

namespace ohos_prototype {
namespace {

using Json = nlohmann::json;

glm::vec3 Vector(const Json& data) {
    return {data.at(0).get<float>(), data.at(1).get<float>(), data.at(2).get<float>()};
}

Portal ParsePortal(const Json& data) {
    return {
        SceneData::SourceName(data.at("target").get<std::string>()),
        data.value("label", std::string{}),
        Vector(data.at("position")),
        data.value("radius", 0.85f),
    };
}

} // namespace

bool SceneData::IsKnown(const std::string& name) {
    return std::find(std::begin(kSceneNames), std::end(kSceneNames), name) != std::end(kSceneNames);
}

std::string SceneData::EnginePath(const std::string& name) {
    return "scenes/ohos/" + name + ".json";
}

std::string SceneData::SourceName(const std::string& path) {
    const std::filesystem::path file(path);
    const std::string stem = file.stem().string();
    return IsKnown(stem) ? stem : std::string{};
}

const char* SceneData::Title(const std::string& name) {
    if (name == "main") return "中央广场";
    if (name == "forest_test") return "森林";
    if (name == "physics_parkour") return "物理跑酷";
    if (name == "parkour") return "跑酷";
    if (name == "workshop") return "物理工坊";
    if (name == "arena") return "竞技场";
    if (name == "terrain_demo") return "地形演示";
    return "未知场景";
}

SceneData SceneData::Read(const std::filesystem::path& root, const std::string& name) {
    if (!IsKnown(name))
        throw std::runtime_error("Unknown OHOS scene " + name);
    std::ifstream file(root / "data" / "ohos" / (name + ".json"));
    const auto document = Json::parse(file);
    const auto data = document.value("gameplay", Json::object());

    SceneData result;
    result.name = name;
    if (data.contains("playerSpawn")) result.spawn = Vector(data.at("playerSpawn"));
    if (data.contains("portal")) result.portals.push_back(ParsePortal(data.at("portal")));
    for (const auto& portal : data.value("portals", Json::array()))
        result.portals.push_back(ParsePortal(portal));
    for (const auto& point : data.value("savePoints", Json::array()))
        result.savePoints.push_back(Vector(point));

    if (data.contains("parkour")) {
        const auto& parkour = data.at("parkour");
        result.parkour.fallY = parkour.value("fallY", 0.0f);
        result.parkour.revision = parkour.value("revision", 1);
        result.parkour.completionReward = parkour.value("completionReward", 0);
        for (const auto& point : parkour.at("checkpoints"))
            result.parkour.checkpoints.push_back({Vector(point.at("spawn")), Vector(point.at("halfExtents"))});
        result.parkour.enabled = !result.parkour.checkpoints.empty();
    }

    if (data.contains("arena")) {
        for (const auto& gate : data.at("arena").at("spawnGates"))
            result.arenaGates.push_back(Vector(gate));
    }

    if (data.contains("workshop")) {
        const auto& workshop = data.at("workshop");
        result.crate = workshop.value("crateId", 0u);
        result.gate = workshop.value("gateId", 0u);
        result.lift = workshop.value("liftId", 0u);
        result.liftTravel = workshop.value("liftTravel", 4.0f);
        result.plate = Vector(workshop.at("plate"));
        for (const auto& platform : workshop.value("movingPlatforms", Json::array())) {
            result.platforms.push_back({
                platform.at("entityId").get<unsigned>(), Vector(platform.at("travel")),
                std::max(2.1f, platform.value("period", 8.0f)),
            });
        }
    }

    for (const auto& entity : document.at("entities")) {
        const unsigned id = entity.at("id").get<unsigned>();
        result.entities.emplace_back(id, entity.at("name").at("name").get<std::string>());
        const auto& transform = entity.at("transform");
        if (result.crate && id == result.crate)
            result.crateHalfHeight = Vector(transform.at("scale")).y;
        if (entity.value("mesh", Json::object()).value("modelPath", std::string{}) == "models/Chest/chest.glb")
            result.chest = Vector(transform.at("position"));
        if (entity.contains("rigidBody") && entity.at("rigidBody").value("type", -1) == 0 &&
            entity.at("rigidBody").value("shapeType", -1) == 0) {
            const glm::vec3 scale = glm::abs(Vector(transform.at("scale")));
            const auto& body = entity.at("rigidBody");
            const glm::vec3 half = scale * (body.contains("size") ? Vector(body.at("size")) : glm::vec3(2.0f)) * 0.5f;
            if (half.x <= 18.0f && half.z <= 18.0f)
                result.footprints.push_back({Vector(transform.at("position")), half});
        }
    }
    return result;
}

std::string SceneData::EntityName(unsigned sourceId) const {
    if (!sourceId) return {};
    for (const auto& [id, name] : entities)
        if (id == sourceId) return name;
    return {};
}

bool InCylinder(const glm::vec3& point, const glm::vec3& center, float radius, float halfHeight) {
    const glm::vec3 offset = point - center;
    return offset.x * offset.x + offset.z * offset.z <= radius * radius &&
           std::abs(offset.y) <= halfHeight;
}

} // namespace ohos_prototype
