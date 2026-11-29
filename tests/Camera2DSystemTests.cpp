#include "Core/Camera2DSystem.h"
#include "ECS/Components.h"
#include "ECS/SceneECS.h"
#include "UI/Canvas2D.h"

#include <glm/gtc/matrix_inverse.hpp>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
void Require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

bool Near(glm::vec2 a, glm::vec2 b, float tolerance = 0.001f) {
    return glm::length(a - b) <= tolerance;
}

// Unproject the actual matrix consumed by Canvas2D::RenderWorld. Reading the
// component alone would miss the no-fixed-step frame that caused this bug.
glm::vec2 RenderedCenter() {
    const auto world = glm::inverse(UI::Canvas2D::GetInstance().GetWorldViewProj()) *
                       glm::vec4(0, 0, 0, 1);
    return glm::vec2(world) / world.w;
}

void ManualFixedStep(ECS::Entity cameraEntity, const std::vector<float>& intervals) {
    auto& system = Camera2DSystem::GetInstance();
    auto& canvas = UI::Canvas2D::GetInstance();
    auto& camera = ECS::Coordinator::GetInstance().GetComponent<ECS::Camera2DComponent>(cameraEntity);
    camera = {};
    camera.center = {120, -80};
    camera.zoom = 2;
    system.Reset();
    float accumulator = 0;
    glm::vec2 expected = camera.center;
    int noStepFrames = 0;
    for (int frame = 0; frame < 240; ++frame) {
        const float dt = intervals[frame % intervals.size()];
        // This is the real engine order: generic camera + canvas synchronization
        // precede gameplay, whose original camera runs at a different fixed rate.
        system.Update(dt);
        canvas.SyncCameraFromScene();
        accumulator += dt;
        bool stepped = false;
        while (accumulator >= 0.02f) {
            expected += glm::vec2(1.5f, -0.75f);
            camera.center = expected;
            camera.rotationRadians = 0.03f;
            canvas.SetWorldCamera(camera.center, camera.zoom, camera.rotationRadians);
            accumulator -= 0.02f;
            stepped = true;
        }
        if (!stepped) ++noStepFrames;
        if (!Near(RenderedCenter(), expected)) {
            std::cerr << "frame=" << frame << " dt=" << dt << " fixedStep=" << stepped
                      << " expected=" << expected.x << ',' << expected.y
                      << " rendered=" << RenderedCenter().x << ',' << RenderedCenter().y << '\n';
            throw std::runtime_error("manual fixed-step camera flashed back on a rendered frame");
        }
    }
    Require(noStepFrames > 0, "regression must exercise rendered frames without a gameplay step");
}

void ManualProjectionEdits(ECS::Entity cameraEntity) {
    auto& camera = ECS::Coordinator::GetInstance().GetComponent<ECS::Camera2DComponent>(cameraEntity);
    auto& system = Camera2DSystem::GetInstance();
    auto& canvas = UI::Canvas2D::GetInstance();
    camera = {};
    system.Reset();
    for (int frame = 0; frame < 30; ++frame) {
        // No module-side Canvas::SetWorldCamera: the scene/component route must
        // preserve all edits, including when only projection settings change.
        camera.center = {30 + frame * 3.0f, -45};
        camera.zoom = 1.0f + frame * 0.1f;
        camera.rotationRadians = frame * 0.02f;
        system.Update(1.0f / 60);
        canvas.SyncCameraFromScene();
        Require(Near(RenderedCenter(), camera.center), "manual center edit must survive generic system update");
        const glm::vec2 right(std::cos(camera.rotationRadians), std::sin(camera.rotationRadians));
        const glm::vec2 edge = camera.center + right * (480 / camera.zoom);
        const auto projected = canvas.GetWorldViewProj() * glm::vec4(edge, 0, 1);
        Require(Near(glm::vec2(projected), {1, 0}), "manual zoom/roll edits must reach the rendered projection");
    }
}

void ManualShakeDoesNotAccumulate(ECS::Entity cameraEntity) {
    auto& camera = ECS::Coordinator::GetInstance().GetComponent<ECS::Camera2DComponent>(cameraEntity);
    auto& system = Camera2DSystem::GetInstance();
    auto& canvas = UI::Canvas2D::GetInstance();
    for (bool bounded : {false, true}) {
        camera = {};
        camera.center = bounded ? glm::vec2(2000, 2000) : glm::vec2(100, -30);
        camera.zoom = 2;
        camera.useBounds = bounded;
        camera.boundMin = {-500, -400};
        camera.boundMax = {500, 400};
        system.Reset();
        system.Update(1.0f / 60);
        canvas.SyncCameraFromScene();
        const auto base = RenderedCenter();
        system.ShakeCamera(cameraEntity, 8, 0.1f);
        bool moved = false;
        for (int frame = 0; frame < 20; ++frame) {
            system.Update(0.01f);
            canvas.SyncCameraFromScene();
            const float displacement = glm::length(RenderedCenter() - base);
            moved |= displacement > 0.1f;
            Require(displacement <= 8 * std::sqrt(2.0f) + 0.001f,
                    "manual camera shake must not accumulate its previous rendered displacement");
            if (frame >= 10) {
                Require(Near(RenderedCenter(), base), "manual camera must return exactly to its base after shake");
            }
        }
        Require(moved, "manual camera shake must reach the rendered projection");
    }
}

void FollowBoundsShakeAndSelection(ECS::Entity cameraEntity) {
    auto& coordinator = ECS::Coordinator::GetInstance();
    auto& scene = ECS::SceneECS::GetInstance();
    auto& system = Camera2DSystem::GetInstance();
    auto& canvas = UI::Canvas2D::GetInstance();
    auto& camera = coordinator.GetComponent<ECS::Camera2DComponent>(cameraEntity);
    camera = {};
    camera.zoom = 2;
    camera.followTargetName = "FollowTarget";
    const auto target = scene.CreateEmpty("FollowTarget");
    auto& position = coordinator.GetComponent<ECS::TransformComponent>(target).position;
    position = {150, 100, 0};
    system.Reset();
    system.Update(1.0f / 60);
    canvas.SyncCameraFromScene();
    Require(Near(RenderedCenter(), {150, 100}), "first follow frame must acquire target");
    float previous = RenderedCenter().x;
    position.x = 350;
    for (int frame = 0; frame < 60; ++frame) {
        system.Update(frame % 2 ? 0.01f : 0.025f);
        canvas.SyncCameraFromScene();
        const auto actual = RenderedCenter();
        Require(actual.x >= previous && actual.x <= 350.001f,
                "system follow must approach a target monotonically without overshoot");
        previous = actual.x;
    }
    Require(previous > 349, "system follow must keep responding");

    camera.useBounds = true;
    camera.boundMin = {-500, -400};
    camera.boundMax = {500, 400};
    position = {2000, 2000, 0};
    for (int frame = 0; frame < 120; ++frame) system.Update(1.0f / 60);
    canvas.SyncCameraFromScene();
    Require(Near(RenderedCenter(), {260, 265}), "confiner must respect viewport size and zoom");
    const auto boundedCenter = RenderedCenter();
    system.ShakeCamera(cameraEntity, 8, 0.1f);
    system.Update(0.02f);
    canvas.SyncCameraFromScene();
    Require(glm::length(RenderedCenter() - boundedCenter) > 0.1f, "camera shake must reach rendered matrix");
    for (int frame = 0; frame < 60; ++frame) system.Update(0.02f);
    canvas.SyncCameraFromScene();
    Require(Near(RenderedCenter(), boundedCenter), "bounded follow must settle after shake");

    camera.followTargetName.clear();
    camera.useBounds = false;
    camera.center = {-170, 90};
    system.Update(1.0f / 60);
    canvas.SyncCameraFromScene();
    Require(camera.followTarget == ECS::INVALID_ENTITY && Near(RenderedCenter(), {-170, 90}),
            "unbinding follow must release the cached pose to manual camera input");
    for (int frame = 0; frame < 10; ++frame) {
        system.Update(1.0f / 60);
        canvas.SyncCameraFromScene();
        Require(Near(RenderedCenter(), {-170, 90}), "unbound camera must hold position on idle render frames");
    }

    const auto alternate = scene.CreateEmpty("AlternateCamera");
    ECS::Camera2DComponent alternateCamera;
    alternateCamera.center = {-60, 40};
    coordinator.AddComponent<ECS::Camera2DComponent>(alternate, alternateCamera);
    camera.enabled = false;
    system.Update(1.0f / 60);
    canvas.SyncCameraFromScene();
    Require(system.GetActiveCamera() == alternate && Near(RenderedCenter(), {-60, 40}),
            "disabling active camera must select and preserve alternate manual camera");
    coordinator.GetComponent<ECS::Camera2DComponent>(alternate).enabled = false;
    system.Update(1.0f / 60);
    canvas.SyncCameraFromScene();
    Require(Near(RenderedCenter(), {0, 0}), "scene without enabled cameras must use the default projection");
}

void ReusedCameraEntityGeneration(ECS::Entity cameraEntity) {
    auto& coordinator = ECS::Coordinator::GetInstance();
    auto& scene = ECS::SceneECS::GetInstance();
    auto& system = Camera2DSystem::GetInstance();
    auto& canvas = UI::Canvas2D::GetInstance();
    auto& oldCamera = coordinator.GetComponent<ECS::Camera2DComponent>(cameraEntity);
    oldCamera = {};
    const glm::vec2 expected(417, -83);
    oldCamera.center = expected;
    system.Reset();system.Update(1.0f / 60);canvas.SyncCameraFromScene();
    Require(Near(RenderedCenter(), expected), "old camera must publish the lifecycle fixture pose");
    const auto oldHandle = coordinator.GetEntityHandle(cameraEntity);
    scene.DestroyEntity(cameraEntity);

    // Exercise the production FIFO allocator, including its real generation
    // increment. Do not reset the system or inject an entity ID between the
    // old scene disappearing and its replacement appearing in one frame.
    std::vector<ECS::Entity> filler;
    ECS::Entity replacement = ECS::INVALID_ENTITY;
    for (ECS::Entity count = 0; count < ECS::MAX_ENTITIES; ++count) {
        const auto created = scene.CreateEmpty("CameraLifetimeFiller");
        if (created == cameraEntity) { replacement = created;break; }
        filler.push_back(created);
    }
    Require(replacement == cameraEntity, "lifecycle regression must actually recycle the old raw camera ID");
    const auto newHandle = coordinator.GetEntityHandle(replacement);
    Require(!coordinator.IsAlive(oldHandle) && oldHandle.generation != newHandle.generation,
            "recycled camera must have a new generation");
    ECS::Camera2DComponent newCamera;
    newCamera.center = expected; // Deliberately identical to the last output.
    newCamera.zoom = 1.7f;
    newCamera.rotationRadians = .09f;
    coordinator.AddComponent(replacement, newCamera);
    // No gameplay fixed tick updates the new component's internal cache.
    system.Update(1.0f / 60);canvas.SyncCameraFromScene();
    std::cout << "camera_lifecycle raw=" << replacement << " generations="
              << oldHandle.generation << "->" << newHandle.generation
              << " expected=" << expected.x << ',' << expected.y
              << " rendered=" << RenderedCenter().x << ',' << RenderedCenter().y << '\n';
    Require(Near(RenderedCenter(), expected),
            "new camera generation sharing the old raw ID must initialize its own manual pose");
    for(int frame=0;frame<30;++frame){
        system.Update(frame%2?.009f:.016666667f);canvas.SyncCameraFromScene();
        Require(Near(RenderedCenter(),expected),"recreated camera must hold its pose through render-only frames");
    }
    for(const auto entity:filler)scene.DestroyEntity(entity);
}
}

int main() {
    auto& scene = ECS::SceneECS::GetInstance();
    try {
        scene.Init();
        const auto camera = scene.CreateEmpty("ManualCamera");
        ECS::Coordinator::GetInstance().AddComponent<ECS::Camera2DComponent>(camera, {});
        auto& canvas = UI::Canvas2D::GetInstance();
        canvas.SetViewport(960, 540);
        Camera2DSystem::GetInstance().SetViewport(960, 540);
        ManualFixedStep(camera, {1.0f / 60});
        ManualFixedStep(camera, {0.009f, 0.024f});
        ManualProjectionEdits(camera);
        ManualShakeDoesNotAccumulate(camera);
        FollowBoundsShakeAndSelection(camera);
        ReusedCameraEntityGeneration(camera);
        scene.Shutdown();
        std::cout << "PASS: real Camera2DSystem/Canvas render matrices across 60 Hz and variable fixed-step gaps; follow, bounds, shake, selection and recycled camera generations\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        scene.Shutdown();
        return 1;
    }
}
