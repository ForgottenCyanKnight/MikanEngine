#include "Core/Box2DFrictionCompat.h"
#include "box2d/box2d.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <stdexcept>

namespace {
void Check(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}
struct Slider { b2WorldId world; b2BodyId body; };
Slider MakeSlider() {
    auto worldDefinition = b2DefaultWorldDef();
    worldDefinition.gravity = {0, -10};
    worldDefinition.enableSleep = false;
    const auto world = b2CreateWorld(&worldDefinition);
    auto groundDefinition = b2DefaultBodyDef();
    groundDefinition.position = {0, -0.5f};
    auto groundShape = b2DefaultShapeDef();
    groundShape.friction = 0.8f;
    const auto ground = b2CreateBody(world, &groundDefinition);
    const auto floor = b2MakeBox(100, 0.5f);
    b2CreatePolygonShape(ground, &groundShape, &floor);
    auto bodyDefinition = b2DefaultBodyDef();
    bodyDefinition.type = b2_dynamicBody;
    bodyDefinition.position = {0, 0.5f};
    bodyDefinition.linearVelocity = {10, 0};
    bodyDefinition.fixedRotation = true;
    bodyDefinition.enableSleep = false;
    const auto body = b2CreateBody(world, &bodyDefinition);
    auto shape = b2DefaultShapeDef();
    shape.friction = 0.2f;
    const auto box = b2MakeBox(0.5f, 0.5f);
    b2CreatePolygonShape(body, &shape, &box);
    return {world, body};
}
void Step(Slider value, int frames) {
    for (int i = 0; i < frames; ++i) b2World_Step(value.world, 1.0f / 60.0f, 4);
}
struct Probe {
    b2WorldId world{};
    int calls = 0;
    bool sawExpectedPair = false;
    bool testLockedWorld = false;
    bool rejectedLockedMutation = false;
};
float Minimum(float a, float b, void* context) {
    auto& probe = *static_cast<Probe*>(context);
    ++probe.calls;
    probe.sawExpectedPair |= std::abs(std::min(a, b) - 0.2f) < 1e-6f &&
        std::abs(std::max(a, b) - 0.8f) < 1e-6f;
    if (probe.testLockedWorld) {
        probe.testLockedWorld = false;
        probe.rejectedLockedMutation = !mikan_b2World_SetFrictionCallback(probe.world, nullptr, nullptr);
    }
    return std::min(a, b);
}
float Invalid(float, float, void*) { return std::numeric_limits<float>::quiet_NaN(); }
}

int main() {
    try {
        Check(!mikan_b2World_SetFrictionCallback({}, nullptr, nullptr), "invalid world must be rejected");
        auto original = MakeSlider();
        auto minimum = MakeSlider();
        auto invalid = MakeSlider();
        Probe probe{minimum.world};
        probe.testLockedWorld = true;
        Check(mikan_b2World_SetFrictionCallback(minimum.world, Minimum, &probe), "install callback");
        Check(mikan_b2World_SetFrictionCallback(invalid.world, Invalid, nullptr), "install invalid-result callback");
        Step(original, 60); Step(minimum, 60); Step(invalid, 60);
        const auto defaultVelocity = b2Body_GetLinearVelocity(original.body).x;
        const auto minimumVelocity = b2Body_GetLinearVelocity(minimum.body).x;
        const auto fallbackVelocity = b2Body_GetLinearVelocity(invalid.body).x;
        std::printf("one-second sliding velocities: default=%.6f minimum=%.6f invalid-fallback=%.6f\n",
            defaultVelocity, minimumVelocity, fallbackVelocity);
        Check(std::abs(defaultVelocity - 6) < 0.05f, "default must retain sqrt(.8*.2)=.4 friction");
        Check(std::abs(minimumVelocity - 8) < 0.05f, "minimum law must use min(.8,.2)=.2 friction");
        Check(std::abs(fallbackVelocity - defaultVelocity) < 1e-6f, "invalid callback output must preserve original rule");
        Check(probe.calls > 0 && probe.sawExpectedPair, "callback must receive actual shape coefficients");
        Check(probe.rejectedLockedMutation, "world mutation from a callback must be rejected");

        auto changed = MakeSlider();
        Step(changed, 30);
        Probe changedProbe{changed.world};
        Check(mikan_b2World_SetFrictionCallback(changed.world, Minimum, &changedProbe), "change existing contact");
        Check(changedProbe.calls > 0, "changing callback must refresh existing contacts immediately");
        Step(changed, 30);
        Check(std::abs(b2Body_GetLinearVelocity(changed.body).x - 7) < 0.05f, "existing contact must use changed friction");
        Check(mikan_b2World_SetFrictionCallback(changed.world, nullptr, nullptr), "restore default callback");
        Step(changed, 30);
        Check(std::abs(b2Body_GetLinearVelocity(changed.body).x - 5) < 0.05f, "clearing callback must restore original friction");
        for (auto value : {original, minimum, invalid, changed}) b2DestroyWorld(value.world);
        Check(!mikan_b2World_SetFrictionCallback(minimum.world, nullptr, nullptr), "destroyed world must be rejected");
        std::puts("PASS per-world friction mixing and default compatibility");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL: %s\n", error.what());
        return 1;
    }
}
