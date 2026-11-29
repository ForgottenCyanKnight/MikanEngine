#include "Gameplay2D/Projectile2D.h"
#include "Gameplay2D/Combat2D.h"
#include <cassert>
#include <cmath>
#include <iostream>
int main() {
    using namespace Gameplay2D;
    const Aabb2D wall{{0, 0}, {.1f, 3}};

    // A fast projectile crosses the entire thin wall in one step.
    const float fast = SweepObbAabb({-10, 0}, {10, 0}, {.4f, .3f}, 0, wall);
    assert(std::abs(fast - .475f) < 1e-5f);

    // Rotating a narrow projectile changes whether it clears this box.
    const Aabb2D box{{0, 0}, {.5f, .5f}};
    assert(!std::isfinite(SweepObbAabb({-4, 1.5f}, {4, 1.5f}, {1, .05f}, 0, box)));
    assert(std::isfinite(SweepObbAabb(
        {-4, 1.5f}, {4, 1.5f}, {1, .05f}, 1.5707963268f, box)));

    // A body can slide parallel to an existing wall contact.
    const auto slide = MoveCircleAabbs({-.5f, 0}, .4f, {0, 2}, &wall, 1);
    assert(std::abs(slide.y - 2) < 1e-5f);

    HealthArmor2DComponent health;
    health.hp = health.maxHp = 6;
    health.armor = health.maxArmor = 5;
    health.invulnerabilityDuration = .5f;
    health.armorDelay = 3;
    health.armorInterval = 1;
    assert(ReceiveDamage(health, 8) && health.hp == 3 && health.armor == 0);
    assert(!ReceiveDamage(health, 1));
    AdvanceHealth(health, .5f);
    assert(ReceiveDamage(health, 1) && health.hp == 2);
    AdvanceHealth(health, 3);
    assert(health.armor == 0);
    AdvanceHealth(health, .99f);
    assert(health.armor == 0);
    AdvanceHealth(health, .01f);
    assert(health.armor == 1);
    std::cout << "Swept oriented hits, wall sliding, damage overflow, "
                 "invulnerability and armor cadence passed\n";
}
