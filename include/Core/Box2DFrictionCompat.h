#pragma once
// Mikan's small, pinned Box2D 3.0 material-mixing backport. The unmodified
// dependency remains in dependencies/box2d; CMake applies the patch in its build tree.
#include "box2d/id.h"
#include <stdbool.h>

// Pure, thread-safe callback. Do not call world-mutating Box2D APIs from it.
// A negative or non-finite result falls back to Box2D's geometric mean.
typedef float MikanBox2DFrictionCallback(float frictionA, float frictionB, void* context);

// Null restores the original geometric-mean rule. Existing contacts are refreshed.
// The caller owns context until the callback is cleared or the world is destroyed.
// Returns false for an invalid world or when called during a physics step.
B2_API bool mikan_b2World_SetFrictionCallback(b2WorldId world,
    MikanBox2DFrictionCallback* callback, void* context);
