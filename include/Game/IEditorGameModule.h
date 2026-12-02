#pragma once
#include "Platform/Export.h"
#include <vulkan/vulkan.h>
#include <cstdint>

namespace Game {
// Opt-in authoring capability; does not change IGameModule's plugin ABI.
// Existing modules retain their legacy OnAlwaysUpdate semantics until migrated.
class MIKAN_API IEditorGameModule {
public:
    virtual ~IEditorGameModule() = default;
    virtual void OnEditorUpdate(float deltaTime, bool playing, bool paused) = 0;
    // Called before toolbar stop; project switches/shutdown still use the
    // normal OnGameStop path. Modules may retain compatible preview resources.
    virtual void OnEditorStop() {}
    // A preview must consume a simulation tick at most once across all views.
    virtual void RecordEditorPreview(VkCommandBuffer, uint32_t, uint32_t) {}
};
// Optional texture output from RecordEditorPreview, composited beneath Canvas
// UI in SceneView. Separate capability keeps existing game-module ABI intact.
class MIKAN_API IEditorPreviewTextureModule {
public:
    virtual ~IEditorPreviewTextureModule()=default;
    virtual VkDescriptorSet GetEditorPreviewTexture() const=0;
};
}
