#pragma once
#include "Platform/Export.h"
// Shared authored-material clock is simulation-owned, so pause and multiple
// viewports do not advance texture animation independently.
MIKAN_API void SetMaterialEffectTime(float seconds);
MIKAN_API void SetProjectedMaterialWorldAnchored(bool enabled);
