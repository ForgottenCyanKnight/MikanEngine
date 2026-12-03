#include "PrototypeGeneratedScene.h"

#include "ECS/SceneECS.h"
#include "Core/RenderGlobals.h"
#include "Rendering/PostProcessChain.h"
#include <SDL3/SDL_timer.h>
#include <glm/gtc/quaternion.hpp>
#include <cmath>

namespace OhosStudy {
namespace {
glm::vec3 Vec3(const nlohmann::json& a) {
    return {a.at(0).get<float>(), a.at(1).get<float>(), a.at(2).get<float>()};
}
float HelmetAngle() {
    // Exact reference rotation clock from vulkan_sdl.cpp::RecordFrameCommands.
    return float(SDL_GetTicks() % 600000u) * .0008f + .5f;
}
} // namespace

ECS::EntityHandle PrototypeGeneratedScene::CreateModel(const std::string& name,
    const std::string& modelPath, const glm::vec3& origin,
    const glm::vec3& normalizedScale, const nlohmann::json& normalization,
    float yaw) {
    auto& scene = ECS::SceneECS::GetInstance();
    auto& ecs = ECS::Coordinator::GetInstance();
    const auto entity = scene.CreateEmpty(name);
    ECS::MeshComponent mesh;
    mesh.type = ECS::MeshType::Model;
    mesh.modelPath = modelPath;
    ecs.AddComponent(entity, mesh);
    ecs.AddComponent(entity, ECS::RenderComponent{});
    const auto rotation = glm::angleAxis(yaw, glm::vec3(0, 1, 0));
    const auto center = Vec3(normalization.at("center"));
    const float factor = normalization.at("scale").get<float>();
    scene.SetPosition(entity, origin - rotation * (normalizedScale * center * factor));
    scene.SetRotation(entity, rotation);
    scene.SetScale(entity, normalizedScale * factor);
    const auto handle = ecs.GetEntityHandle(entity);
    entities.push_back(handle);
    return handle;
}

void PrototypeGeneratedScene::Generate(const nlohmann::json& sourceScene,
    const nlohmann::json& modelNormalizations) {
    Clear();
    muzzle = {0, 0, 0, -1};
    const auto sourceGame = sourceScene.value("game", std::string{});
    sourceSceneIndex = sourceGame == "portal_hub" ? 0.f : sourceGame == "arena" ? 1.f :
        sourceGame == "sky_parkour" ? 2.f : sourceGame == "physics_parkour" ? 3.f :
        sourceGame == "physics_workshop" ? 4.f : sourceGame == "forest_portal_test" ? 5.f : 6.f;
    auto& scene = ECS::SceneECS::GetInstance();
    auto& ecs = ECS::Coordinator::GetInstance();
    const auto game = sourceScene.value("gameplay", nlohmann::json::object());
    // These are the source Definition defaults, not prototype-specific guesses.
    const bool demo = game.value("demoPropsEnabled", true);
    demoLights = demo;
    helmetLabels = game.value("helmetEnabled", false);
    const bool showHelmets = demo || game.value("helmetEnabled", false);
    bool hasSun = false, hasSkybox = false;
    for (auto entity : scene.GetHierarchyEntities()) {
        hasSkybox |= ecs.HasComponent<ECS::SkyboxComponent>(entity);
        hasSun |= ecs.HasComponent<ECS::LightComponent>(entity) &&
            ecs.GetComponent<ECS::LightComponent>(entity).type == ECS::LightComponent::Type::Directional;
    }
    // A component-only terrain sample omits these serialized objects; both
    // source RHIs still apply their fixed key light and default sky there.
    if (!hasSun) {
        const auto entity = scene.CreateEmpty("Source default key light");
        const glm::vec3 from(0, 0, -1), toward = glm::normalize(glm::vec3(.45f, 1, .55f));
        const auto axis = glm::cross(from, toward);
        scene.SetRotation(entity, glm::normalize(glm::quat(1 + glm::dot(from, toward), axis.x, axis.y, axis.z)));
        ECS::LightComponent light;
        light.color = {1, .97f, .92f};light.intensity = 3;
        ecs.AddComponent(entity, light);entities.push_back(ecs.GetEntityHandle(entity));
    }
    if (!hasSkybox) {
        const auto entity = scene.CreateEmpty("Source default skybox");
        ECS::SkyboxComponent skybox;skybox.textureName = "ohos-prototype-skybox";
        ecs.AddComponent(entity, skybox);entities.push_back(ecs.GetEntityHandle(entity));
    }
    constexpr const char* helmetPath = "assets/models/DamagedHelmet/glTF/DamagedHelmet.gltf";
    constexpr const char* cubePath = "assets/models/BaseModel/cube.glb";
    if (showHelmets) {
        const auto& normalized = modelNormalizations.at(helmetPath);
        // helmet_display.h: x=-8, Z(i)=4-3*i, renderScale=.5,
        // physics::kHelmetCollider.centerY=-.44. Source diagnostic order:
        // albedo, world normal, packed metallic/roughness/AO, full PBR.
        for (int i = 0; i < 4; ++i) {
            const glm::vec3 origin(-8.f, -.44f, 4.f - 3.f * float(i));
            const auto handle = CreateModel("Source helmet display " + std::to_string(i + 1),
                helmetPath, origin, glm::vec3(.5f), normalized, HelmetAngle());
            ECS::MaterialComponent material;
            material.overrideSurface = false; // Retain every imported glTF map.
            material.debugView = (i + 1) % 4;
            ecs.AddComponent(handle.entity, material);
            helmets.push_back({handle, origin, Vec3(normalized.at("center")),
                .5f * normalized.at("scale").get<float>()});
        }
    }
    if (!demo) return;

    // Source physics::kGroundCollider, matching the legacy rendered cube.
    const auto floor = CreateModel("Source legacy demo ground", cubePath,
        {0.f, -1.14f, 0.f}, {20.f, .2f, 20.f}, modelNormalizations.at(cubePath));
    if (game.value("groundEnabled", true)) {
        ECS::RigidBodyComponent body;
        body.type = ECS::RigidBodyComponent::Type::Static;
        body.shapeType = ECS::RigidBodyComponent::ShapeType::Box;
        body.size = glm::vec3(2.f);
        body.mass = 0;
        body.friction = .2f;
        body.linearDamping = .05f;
        body.angularDamping = .05f;
        body.useGravity = false;
        body.syncWithModel = false;
        body.autoFitToModel = false;
        ecs.AddComponent(floor.entity, body);
    }

    // scene_model.frag and rhi_gles.cpp share these three fixed point lights:
    // linear color*8, attenuation 1/(1+d*d), hard distance cutoff 30m.
    struct Light { const char* name; glm::vec3 position, color; };
    const Light lights[] = {
        {"Source red activity light", {12.f, -.64f, -12.f}, {1.f, .12f, .10f}},
        {"Source blue spawn light", {0.f, -.64f, 0.f}, {.10f, .25f, 1.f}},
        {"Source green healing light", {6.f, -.64f, -6.f}, {.10f, 1.f, .18f}}
    };
    for (const auto& source : lights) {
        const auto entity = scene.CreateEmpty(source.name);
        scene.SetPosition(entity, source.position);
        ECS::LightComponent light;
        light.type = ECS::LightComponent::Type::Point;
        light.color = source.color;
        light.intensity = 8.f;
        light.range = 30.f;
        light.castShadow = false;
        ecs.AddComponent(entity, light);
        entities.push_back(ecs.GetEntityHandle(entity));
    }
}

void PrototypeGeneratedScene::Update(float dt) {
    auto& scene = ECS::SceneECS::GetInstance();
    auto& ecs = ECS::Coordinator::GetInstance();
    const auto rotation = glm::angleAxis(HelmetAngle(), glm::vec3(0, 1, 0));
    if (muzzle.w >= 0) muzzle.w += dt;
    for (auto* chain : {&g_SwapChain, &g_GameChain, &g_SceneChain}) {
        chain->SetPassParameter("source_lighting", 0, {demoLights ? 1.f : 0.f, 0, 0, 0});
        chain->SetPassParameter("source_lighting", 1, {0, 0, 0, float(sceneMode)});
        chain->SetPassParameter("source_scene", 0, muzzle);
        chain->SetPassParameter("source_scene", 1,
            {float(SDL_GetTicks() % 3600000u) * .001f, sceneMode == 2 ? 1.f : 0.f, 0, 0});
        // The editor free camera uses the manifest chain; select the active
        // area's constants there too, rather than leaving main-hall FX in a
        // loaded forest or physics course.
        chain->SetPassParameter("source_scene", 2, {sourceSceneIndex, 0, 0, 0});
        const auto& graphics = GetGameGraphicsOverrides();
        // Resolve AgX only once per pixel, then sample that LDR result in the
        // separate FXAA pass. Tonemapping remains active when FXAA is disabled.
        // A disabled bloom chain resolves pass references to source_scene, so
        // explicitly set strength zero rather than adding the scene twice.
        chain->SetPassParameter("tonemap", 0,
            {0, graphics.bloom.value_or(true) ? .1f : 0.f, 0, 0});
        chain->SetPassParameter("fxaa", 0,
            {graphics.fxaa.value_or(true) ? 1.f : 0.f, 0, 0, 0});
    }
    for (const auto& helmet : helmets) {
        if (!ecs.IsAlive(helmet.entity)) continue;
        scene.SetPosition(helmet.entity.entity,
            helmet.origin - rotation * (helmet.rawCenter * helmet.rawScale));
        scene.SetRotation(helmet.entity.entity, rotation);
    }
}

void PrototypeGeneratedScene::PistolShot(const glm::mat4& normalizedWeaponMatrix) {
    // Source vulkan_sdl.cpp accepted-shot muzzle rule, in normalized pistol
    // coordinates. The source shader owns the seven ballistic particles.
    const auto point = normalizedWeaponMatrix[3] + normalizedWeaponMatrix[0] * .95f +
        normalizedWeaponMatrix[1] * .35f;
    muzzle = {glm::vec3(point), 0};
    // Accepted shots occur after the ordinary per-frame generated-scene tick.
    // Publish the event immediately so its first HDR burst is age zero in the
    // current frame rather than appearing a frame late at an aged position.
    for (auto* chain : {&g_SwapChain, &g_GameChain, &g_SceneChain})
        chain->SetPassParameter("source_scene", 0, muzzle);
}

const char* PrototypeGeneratedScene::HelmetLabel(glm::vec3 playerRenderCenter) const {
    if (!helmetLabels || !(playerRenderCenter.x < -4)) return "";
    int nearest = 0;
    for (int i = 1; i < 4; ++i) {
        if (std::fabs(playerRenderCenter.z - (4.f - 3.f * i)) <
            std::fabs(playerRenderCenter.z - (4.f - 3.f * nearest))) nearest = i;
    }
    static const char* labels[] = {"ALBEDO", "WORLD NORMAL",
        "PBR: R=METAL G=ROUGH B=AO", "FULL PBR LIGHTING"};
    return labels[nearest];
}

void PrototypeGeneratedScene::Clear() {
    auto& scene = ECS::SceneECS::GetInstance();
    auto& ecs = ECS::Coordinator::GetInstance();
    for (const auto& entity : entities) {
        if (ecs.IsAlive(entity)) scene.DestroyEntityHierarchy(entity.entity);
    }
    helmets.clear();
    entities.clear();
}

} // namespace OhosStudy
