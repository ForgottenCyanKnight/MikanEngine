#pragma once

#include "Platform/Export.h"
#include <cstdint>
#include <array>
#include <vulkan/vulkan.h>

class ModelRenderer;
struct SubMeshRenderData;
struct ModelInstanceData;
struct ModelUniformData;

extern uint32_t g_BoneDynamicOffset;

void PushSubMeshMaterialParams(VkCommandBuffer cmd, VkPipelineLayout layout,
                               const SubMeshRenderData& sm, bool forceDoubleSided = false);

namespace ModelRendererDetail {
VkBuffer GetModelFrameBuffer();
bool UploadModelFrame(const ModelUniformData& frame);
void ReleaseModelFrameUniforms();
void BindModelDescriptorSets(VkCommandBuffer cmd, VkPipelineLayout layout, uint32_t count, const VkDescriptorSet* sets);
MIKAN_API VkDescriptorSetLayout GetModelInstanceLayout();
void BindModelInstances(VkCommandBuffer cmd, VkPipelineLayout layout, const ModelRenderer* renderer);


// Invalidate when another writer changes a shared material descriptor set.
void InvalidateSamplerBindings(VkDescriptorSet descriptorSet);
void SyncSamplerSettings(ModelRenderer& renderer, const std::array<int, 6>& settings);
void ReleaseSamplerSettings(const ModelRenderer* renderer);
uint64_t MaterialBindingGeneration();

// Instance upload storage is intentionally kept outside ModelRenderData so the
// shared render-data layout remains stable across rendering modules.
void ReleaseInstanceUploads(const ModelRenderer* renderer);

// Shared GPU skinning palette. Each animated renderer owns its pose on the
// CPU, but the pose is uploaded once per frame into this SSBO and addressed by
// an instance attribute. This keeps animation state independent while making
// the draw path batchable.
inline constexpr uint32_t kInvalidSharedBonePaletteBase = UINT32_MAX;
MIKAN_API void EnsureSharedBonePalette();
void BeginSharedBonePaletteFrame();
void ResetSharedBonePaletteMotion();
void ForgetSharedBonePaletteMotion(const ModelRenderer* renderer);
void ReleaseSharedBonePalette();
VkBuffer GetSharedBonePaletteBuffer();
uint32_t GetSharedBonePaletteBase(const ModelRenderer* renderer);
void ApplySharedBonePalette(ModelInstanceData& instance, const ModelRenderer* renderer,
                            bool recordMotion = false);

} // namespace ModelRendererDetail
