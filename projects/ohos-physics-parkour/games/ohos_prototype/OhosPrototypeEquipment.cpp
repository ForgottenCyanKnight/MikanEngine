#include "OhosPrototypeEquipment.h"

#include "Core/RenderGlobals.h"
#include "ECS/Components.h"
#include "ECS/Coordinator.h"
#include "OhosPrototypeRules.h"
#include "Rendering/ModelLoader.h"
#include "Rendering/ModelRenderer.h"
#include "Rendering/SceneCollector.h"
#include "Rendering/SceneRenderer.h"

#include <algorithm>
#include <iterator>

namespace ohos_prototype {
namespace {

constexpr char kHand[] = "DEF-hand.R";

struct Grip {
    const char* entityName;
    int equipmentId;
    float scale;
    glm::mat4 transform;
};

const Grip kGrips[] = {
    {"OHOS Held Pistol", OhosPrototype::kPistol, .18f, glm::mat4(
        .029999288f, .982385913f, -.184439476f, 0.0f,
        -.041918582f, .185596763f, .981731483f, 0.0f,
        .998670554f, -.021720015f, .046747986f, 0.0f,
        .000813600f, .096766587f, .027578364f, 1.0f)},
    {"OHOS Held Sword", OhosPrototype::kSword, .33f, glm::mat4(
        0.0f, 0.0f, -1.0f, 0.0f,
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, -1.0f, 0.0f, 0.0f,
        .2235636f, .096766587f, .027578364f, 1.0f)},
};

bool ReadHandPose(ECS::Coordinator& world, ECS::Entity actor, glm::mat4& transform) {
    if (!world.HasComponent<ECS::MeshComponent>(actor) ||
        !world.HasComponent<ECS::AnimatorComponent>(actor)) {
        return false;
    }
    const auto& mesh = world.GetComponent<ECS::MeshComponent>(actor);
    const auto& animator = world.GetComponent<ECS::AnimatorComponent>(actor);
    const auto animation = ModelLoader::LoadAnimationAsset(mesh.modelPath);
    if (!animation) return false;

    const auto bone = std::find_if(animation->bindBones.begin(), animation->bindBones.end(),
        [](const Bone& candidate) { return candidate.name == kHand; });
    if (bone == animation->bindBones.end()) return false;

    const auto index = static_cast<std::size_t>(std::distance(animation->bindBones.begin(), bone));
    const auto key = SceneCollector::GetModelRendererKey(actor);
    const auto* model = g_SceneRenderer.GetModelRendererForKey(key);
    glm::mat4 skinMatrix(1.0f);
    if (model && model->GetCurrentClip() == animator.clipIndex && index < model->GetBoneMatrices().size()) {
        skinMatrix = model->GetBoneMatrices()[index];
    } else {
        const auto pose = ModelLoader::SampleAnimationPose(animation, animator.clipIndex, animator.time);
        if (!pose || index >= pose->boneMatrices.size()) return false;
        skinMatrix = pose->boneMatrices[index];
    }

    // The skin matrix includes inverse bind, while the grip uses the joint frame.
    transform = skinMatrix * glm::inverse(bone->offsetMatrix);
    for (int axis = 0; axis < 3; ++axis) {
        const float axisLength = glm::length(glm::vec3(transform[axis]));
        if (axisLength < 1.0e-6f) return false;
        transform[axis] /= axisLength;
    }
    return true;
}

} // namespace

void UpdateEquipment(ECS::Entity player, int activeWeapon, bool /*helmetEquipped*/) {
    auto& world = ECS::Coordinator::GetInstance();
    if (player == ECS::INVALID_ENTITY || !world.HasComponent<ECS::HierarchyComponent>(player)) return;

    const auto& hierarchy = world.GetComponent<ECS::HierarchyComponent>(player);
    for (ECS::Entity child : hierarchy.children) {
        if (!world.HasComponent<ECS::NameComponent>(child) ||
            !world.HasComponent<ECS::RenderComponent>(child) ||
            !world.HasComponent<ECS::TransformComponent>(child)) {
            continue;
        }
        const auto& name = world.GetComponent<ECS::NameComponent>(child).name;
        const auto grip = std::find_if(std::begin(kGrips), std::end(kGrips),
            [&](const Grip& candidate) { return candidate.entityName == name; });
        if (grip == std::end(kGrips)) continue;

        auto& render = world.GetComponent<ECS::RenderComponent>(child);
        glm::mat4 hand(1.0f);
        render.visible = activeWeapon == grip->equipmentId && ReadHandPose(world, player, hand);
        if (!render.visible) continue;

        const glm::mat4 mount = hand * grip->transform;
        auto& transform = world.GetComponent<ECS::TransformComponent>(child);
        transform.position = glm::vec3(mount[3]);
        transform.rotation = glm::normalize(glm::quat_cast(glm::mat3(mount)));
        transform.scale = glm::vec3(grip->scale);
        transform.MarkDirty();
    }
}

} // namespace ohos_prototype
