#pragma once
#include "Platform/Export.h"
#ifndef MODEL_RENDERER_H
#define MODEL_RENDERER_H

#include "RendererBase.h"
#include "ModelLoader.h"
#include "Animation/MMD/Model/MMDMaterial.h"
#include "Animation/PoseCrossFade.h"
#include "TexturePool.h"
#include "AABB.h"
#include "ModelBVH.h"
#include "ECS/Types.h"
#include "ECS/Components.h"
#include "EngineGlobal.h"
#include "DescriptorSetCache.h"
#include <vector>
#include <span>
#include <unordered_map>
#include <glm/glm.hpp>
#include <vulkan/vulkan.h>

struct MIKAN_API VkTexture {
    VkImage image;
    VkImageView imageView;
    VkSampler sampler;
    VkDeviceMemory memory;
};

// 注意：此结构体必须与着色器中的 push constant 布局完全匹配
struct MIKAN_API ModelUniformData {
    glm::mat4 projView;           // 64 bytes（无 jitter——jitter 由 shader 内 clipPos.xy += taaJitter·w 实现，motion 保持纯运动量）
    glm::mat4 prevProjView;       // 64 bytes
    glm::vec3 cameraPosition;     // 12 bytes
    float padding;                // 4 bytes padding for vec3 alignment
    glm::vec2 taaJitter;
    float padding2[2];            // 4 bytes ×2（对齐）
};

struct MIKAN_API ModelPushConstant {
    glm::vec4 albedoColor;
    float metallic;
    float roughness;
    float ao;
    int useAlbedoTexture;
    int useNormalTexture;
    int padding[2];
};

// 注意：此结构体必须与着色器中的顶点输入布局完全匹配
// 使用 vec4 对齐以确保在移动 GPU 上的兼容性
// 总大小: 192 bytes (64 + 64 + 16 + 16 + 16 + 16)
struct MIKAN_API ModelInstanceData {
    glm::mat4 model;           // location 5-8 (4 vec4) - offset 0, size 64
    glm::mat4 prevModel;       // location 9-12 (4 vec4) - offset 64, size 64 - 上一帧模型矩阵
    glm::vec4 albedoColor;     // location 13 - offset 128, size 16
    glm::vec4 materialData;    // location 14 - offset 144, size 16 (metallic, roughness, ao, useAlbedoTexture)
    glm::vec4 textureFlags;    // location 15 - offset 160, size 16 (useNormalTexture, 0, 0, 0)
    glm::uvec4 skinData = glm::uvec4(0); // offset176: palette base/enabled, dissolve bits, packed marker/debug.
};

// 单个 submesh 的实例绘制批次（submesh 剔除模式下每个可见 submesh 一批，各自带实例列表）
struct MIKAN_API SubMeshInstanceData {
    size_t subMeshIndex = 0;
    std::vector<ModelInstanceData> instances;
};

// CPU 加载期按材质键合并同材质 subMesh 的顶点/索引到组 buffer；渲染期组内可见段合并成普通 draw。
// 移动端安全（无 indirect）；材质键含全部影响渲染状态的字段（纹理/环绕/alphaMode/双面/材质参数）。
struct MIKAN_API BatchedSubMeshItem {
    size_t subMeshIndex = 0;
    uint32_t firstIndex = 0;     // 合并索引 buffer 内起始
    uint32_t indexCount = 0;
    uint32_t vertexOffset = 0;   // 索引 baseVertex（顶点拼接偏移）
};
struct MIKAN_API SubMeshBatchGroup {
    VkBuffer vertexBuffer = VK_NULL_HANDLE;
    VkDeviceMemory vertexBufferMemory = VK_NULL_HANDLE;
    VkBuffer indexBuffer = VK_NULL_HANDLE;
    VkDeviceMemory indexBufferMemory = VK_NULL_HANDLE;
    VkDescriptorSet descriptorSet = VK_NULL_HANDLE;   // 组内共享材质 set（同键内容一致，取首 subMesh）
    std::vector<BatchedSubMeshItem> items;            // 按原 subMesh 顺序（buffer 内连续）
};

struct MIKAN_API SubMeshRenderData {
    VkBuffer vertexBuffer = VK_NULL_HANDLE;          // 蒙皮布局顶点缓冲（统一 32B）
    VkDeviceMemory vertexBufferMemory = VK_NULL_HANDLE;
    VkBuffer indexBuffer = VK_NULL_HANDLE;
    VkDeviceMemory indexBufferMemory = VK_NULL_HANDLE;
    uint32_t vertexCount = 0;
    uint32_t indexCount = 0;
    std::string name;
    std::string materialName;
    int wrapMode = 10497;   // 纹理环绕（VkSamplerAddressMode：REPEAT/CLAMP_TO_EDGE；来自 gltf sampler）
    std::string diffuseTexturePath;
    std::string normalTexturePath;
    std::string roughnessTexturePath;
    std::string metallicTexturePath;
    std::string emissiveTexturePath;
    glm::vec4 baseColorFactor{1.0f}; // Imported material factor, multiplied once in model.frag.
    glm::vec4 emissiveFactor{0.0f}; // Imported linear Le, independent from albedo.
    glm::mat4 authoredSurface{0.0f}; // optional MIKAN_materials_rim_projection parameters

    float metallic = -1.0f;
    float roughness = -1.0f;
    float ao = 1.0f;
    float mrValid = 1.0f;
    int alphaMode = -1;
    float alphaCutoff = 0.5f;
    bool doubleSided = false;
    float diffuseTransmissionFactor = 0.0f;
    VulkanDescriptor descriptor;
    VkDescriptorSet descriptorSet = VK_NULL_HANDLE;           // 蒙皮材质 set（binding 0-4）
    AABB aabb;
    std::string aoTexturePath;
    float aoStrength = 1.0f;
    bool aoTextureValid = false;
};

struct MIKAN_API ModelRenderData {
    std::vector<SubMeshRenderData> subMeshes;
    VulkanPipeline pipeline;
    VulkanPipeline indirectPipeline, indirectDoubleSidedPipeline;
    VulkanPipeline doubleSidedPipeline;  // 双面渲染管线
    VulkanPipeline wireframePipeline;    // 线框渲染管线
    VulkanPipeline depthPipeline;        // z-prepass depth-only（蒙皮 32B）
    VulkanPipeline shadowDepthPipeline;
    VulkanPipeline csmDepthPipeline;
    VulkanDescriptor descriptor;
    VkDescriptorSet descriptorSet = VK_NULL_HANDLE;
    VkBuffer uniformBuffer = VK_NULL_HANDLE;
    VkDeviceMemory uniformBufferMemory = VK_NULL_HANDLE;
    VkBuffer instanceBuffer = VK_NULL_HANDLE;
    VkDeviceMemory instanceBufferMemory = VK_NULL_HANDLE;
    size_t instanceBufferSize = 0;
    std::string modelPath;
    glm::vec3 modelCenter = glm::vec3(0.0f);
    glm::vec3 modelMinBounds = glm::vec3(0.0f);
    glm::vec3 modelMaxBounds = glm::vec3(0.0f);
    
    static constexpr size_t MAX_FRAMES_IN_FLIGHT = 3;
    // 保持模型数据结构为纯渲染资源布局。一个 swapchain frame 内可能录制
    // CSM、SceneView、GameView 等多次 draw；这些 draw 的实例上传槽由
    // ModelRenderer.cpp 的外置运行时池管理，避免把可变容器嵌进这个跨模块
    // 共享的数据结构，破坏旧二进制/模块的布局假设。
    VkBuffer instanceBuffers[MAX_FRAMES_IN_FLIGHT] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
    VkDeviceMemory instanceBufferMemories[MAX_FRAMES_IN_FLIGHT] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
    void* instanceBufferMapped[MAX_FRAMES_IN_FLIGHT] = {nullptr, nullptr};
    size_t currentInstanceBufferSize = 0;
    
    // 排序缓存优化：缓存按描述符集排序的子网格索引
    std::vector<size_t> cachedSortedIndices;
    bool sortedIndicesDirty = true;

    std::vector<SubMeshBatchGroup> batchGroups;
    std::vector<int> subMeshBatchGroup;   // subMesh → 组索引（-1 = 未合批）

    // ===== 骨骼动画（MVP：模型自带动画加载后自动播放，可代码控制）=====
    bool hasAnimation = false;        // 模型含动画 clip
    int currentClip = 0;              // 当前播放 clip 索引（MeshData::animations）
    float animTime = 0.0f;            // 当前播放时间（秒）
    float animSpeed = 1.0f;           // 播放速度倍率
    bool animLoop = true;             // 循环播放
    bool animPlaying = true;          // 播放开关
    std::vector<glm::mat4> boneMatrices; // 蒙皮矩阵（global * offset），每帧采样后更新
    void* boneBufferMapped = nullptr;     // uniformBuffer 映射指针（骨骼矩阵 buffer）
    VkBufferView boneBufferView = VK_NULL_HANDLE; // 骨骼矩阵 texel buffer 视图（uniform texel buffer）

    // ===== CPU 蒙皮（顶点在 CPU 端加权变换后上传，绕开 GPU 蒙皮 device lost）=====
    bool hasSkinning = false;                       // 模型有骨骼（需 CPU 蒙皮）
    std::vector<std::vector<Vertex>> skinnedSubMeshes; // CPU 蒙皮结果（逐 subMesh）
    VkBuffer skinnedVertexBuffer = VK_NULL_HANDLE;  // host-visible 蒙皮顶点缓冲
    VkDeviceMemory skinnedVertexBufferMemory = VK_NULL_HANDLE;
    void* skinnedBufferMapped = nullptr;
    bool mmdDeformed = false;
    bool mmdUploadPending = false;
    VkDeviceSize mmdFrameSize = 0;
    VkDeviceSize mmdFrameOffset = 0;
    std::vector<VkDeviceSize> skinnedBufferOffsets; // 每 subMesh 在缓冲内的字节偏移
};

class MIKAN_API ModelRenderer : public BaseRenderer {
public:
    ModelRenderer();
    virtual ~ModelRenderer();

    virtual void Init(VkRenderPass renderPass) override;
    virtual void Render(VkCommandBuffer commandBuffer, const glm::mat4& view, const glm::mat4& proj) override;
    virtual void Cleanup() override;

    void LoadModel(const std::string& path);
    // Load only the per-entity animation payload. Geometry, descriptors and
    // pipelines stay in the canonical asset renderer owned by SceneRenderer.
    bool LoadAnimationOnly(const std::string& path);
    void RebuildBatchGroups();
    void DestroyBatchGroups();
    void UpdateSubMeshSampler(size_t subMeshIndex, int textureType, int samplerType);
    void ApplyTextureToAllSubMeshes(int textureType, const std::string& path, int samplerType);
    void ApplyTextureToSubMesh(int subMeshIndex, int textureType, const std::string& path, int samplerType);
    // 资产热重载：纹理文件变更后重写引用该纹理的 submesh 材质描述符（句柄不变，绑定重写）。
    // 参数为解析后的绝对路径；与各 submesh 纹理路径 ResolveAssetPath 后比较。
    void RefreshTextureDescriptors(const std::string& resolvedTexturePath);
    std::string GetSubMeshName(size_t index) const {
        if (index >= m_ModelData.subMeshes.size()) return {};
        return m_ModelData.subMeshes[index].name.empty()
            ? m_ModelData.subMeshes[index].materialName : m_ModelData.subMeshes[index].name;
    }

    // ===== 骨骼动画接口 =====
    void UpdateAnimation(float deltaTime);      // 推进播放时间 + 采样 + 更新骨骼矩阵 UBO（主循环调用）
    // Animation update phases used by SceneRenderer: advance mutable state on
    // the main thread, sample immutable pose data off-thread, then apply GPU
    // resources on the main thread.
    bool AdvanceAnimationState(float deltaTime);
    std::shared_ptr<const AnimationPose> SampleCurrentAnimationPose() const;
    bool ApplyAnimationPose(const std::shared_ptr<const AnimationPose>& pose);
    void RefreshCurrentAnimationPose();
    std::shared_ptr<const AnimationAsset> GetAnimationAsset() const { return m_AnimationAsset; }
    // 应用外部骨骼局部姿态（例如 VMD）。姿态接口保持通用，渲染器不依赖具体动画格式。
    // localTransforms 的顺序必须与 MeshData::bones 一致；调用后立即刷新 GPU/CPU 蒙皮数据。
    bool ApplyBoneLocalPose(const std::vector<glm::mat4>& localTransforms);
    bool ApplyMmdVertices(const std::vector<glm::vec3>& positions, const std::vector<glm::vec3>& normals, const std::vector<glm::vec2>& uvs);
    void ApplyMmdMaterials(std::span<const mmd::MMDMaterial> materials) {
        m_MmdMaterials.assign(materials.begin(),materials.end());
    }
    const std::vector<mmd::MMDMaterial>& GetMmdMaterials() const { return m_MmdMaterials; }
    bool HasMmdDeformedPose() const { return m_ModelData.mmdDeformed; }
    // Read the final morph/IK/physics pose without flushing or mapping raster buffers.
    const std::vector<std::vector<Vertex>>& GetMmdDeformedVertices() const { return m_ModelData.skinnedSubMeshes; }
    uint64_t GetMmdDeformationRevision() const { return m_MmdDeformationRevision; }
private:
    uint64_t m_MmdDeformationRevision = 0;
    std::vector<mmd::MMDMaterial> m_MmdMaterials;
    std::vector<glm::vec3> m_MmdTangents, m_MmdBitangents;
public:
    void PlayAnimation(int clipIndex, bool loop); // 切换到指定 clip 并从 0 播放
    // Blend from the pose last displayed by this entity; interruptions remain
    // continuous. A zero duration retains the original immediate switch.
    void CrossFadeAnimation(int clipIndex, bool loop, float seconds);
    // Revision lets gameplay restart a repeated action without changing clips.
    void RequestAnimation(int clipIndex, bool loop, float transitionSeconds, int requestRevision);
    // Sample an optional layer at explicit gameplay time, restricted to one
    // bone and its descendants. Empty root selects all bones; -1 disables it.
    // Returns false for an invalid clip or a root absent from the bind skeleton.
    bool SetAnimationOverlay(int clipIndex, float time, float weight, const std::string& rootBone = {});
    bool SetAnimationOverlayBlend(int clipIndex, float time, float weight, const std::string& rootBone,
        int secondaryClipIndex, float secondaryTime, float secondaryWeight,
        float transitionSeconds = 0.0f, int requestRevision = 0);
    int FindAnimationClip(const std::string& name) const;
    float GetAnimationDuration(int clipIndex) const;
    bool HasAnimation() const { return m_ModelData.hasAnimation; }
    bool HasSkinning() const { return m_ModelData.hasSkinning; }
    const std::vector<glm::mat4>& GetBoneMatrices() const { return m_ModelData.boneMatrices; }
    // Identity of the current immutable sampled pose.  Shared GPU palette
    // upload uses this token; a null token means a custom/entity-local pose.
    const AnimationPose* GetAnimationPoseIdentity() const { return m_AnimationPose.get(); }
    int GetAnimationCount() const;             // clip 数量
    // Animator 组件同步接口
    void SetAnimationSpeed(float speed) { m_ModelData.animSpeed = speed; }
    void SetAnimationLoop(bool loop)   { m_ModelData.animLoop = loop; }
    void SetAnimationPlaying(bool playing) { m_ModelData.animPlaying = playing; m_AnimationBlendPaused = !playing; }
    int  GetCurrentClip() const { return m_ModelData.currentClip; }
    float GetAnimationTime() const { return m_ModelData.animTime; }
    bool IsAnimationPlaying() const { return m_ModelData.animPlaying; }
    const char* GetAnimationName() const;      // 当前 clip 名（无动画返回空）

    virtual void CreatePipeline(VkRenderPass renderPass);
    std::vector<VkVertexInputBindingDescription> m_VertexBindings;
    std::vector<VkVertexInputAttributeDescription> m_VertexAttributes;
    void CreateInstanceBuffer(size_t maxInstances);
    void UpdateInstanceBuffer(const std::vector<ModelInstanceData>& instanceData);
    void RenderInstanced(VkCommandBuffer commandBuffer, int width, int height, 
                         const glm::mat4& view, const glm::mat4& proj,
                         const std::vector<ModelInstanceData>& instanceData,
                         const ECS::MaterialComponent* material);
    void RenderInstanced(VkCommandBuffer commandBuffer, int width, int height,
                         const glm::mat4& projView, const glm::mat4& prevProjView,
                         const glm::vec3& cameraPosition,
                         const std::vector<ModelInstanceData>& instanceData,
                         const ECS::MaterialComponent* material,
                         const std::vector<size_t>& visibleSubMeshIndices);
    // 批量渲染多个 submesh（每个 submesh 各自实例列表）：一次管线/viewport/push constant 绑定，
    // 内部按材质(描述符集)分组，消除 submesh 剔除模式下"每 submesh 一次调用"的重复状态切换。
    void RenderInstancedBatches(VkCommandBuffer commandBuffer, int width, int height,
                                const glm::mat4& projView, const glm::mat4& prevProjView,
                                const glm::vec3& cameraPosition,
                                const std::vector<SubMeshInstanceData>& batches,
                                const ECS::MaterialComponent* material,
                                bool doubleSided, bool wireframe);
    void RenderInstancedDoubleSided(VkCommandBuffer commandBuffer, int width, int height,
                         const glm::mat4& projView, const glm::mat4& prevProjView,
                         const glm::vec3& cameraPosition,
                         const std::vector<ModelInstanceData>& instanceData,
                         const ECS::MaterialComponent* material,
                         const std::vector<size_t>& visibleSubMeshIndices);
    void RenderInstancedWireframe(VkCommandBuffer commandBuffer, int width, int height,
                         const glm::mat4& projView, const glm::mat4& prevProjView,
                         const glm::vec3& cameraPosition,
                         const std::vector<ModelInstanceData>& instanceData,
                         const ECS::MaterialComponent* material,
                         const std::vector<size_t>& visibleSubMeshIndices);

    // z-prepass（subpass 0，depth-only）：只写深度，无材质采样——MRT 阶段被遮挡片元在 fragment shader 前被剔除
    void RenderDepthOnly(VkCommandBuffer commandBuffer, int width, int height,
                         const glm::mat4& projView,
                         const std::vector<ModelInstanceData>& instanceData,
                         const std::vector<size_t>& visibleSubMeshIndices = {});
    // 阴影管线（shadowDepth/shadowStaticDepthPipeline）由 EnsureShadowPipelines 惰性创建（render pass = 阴影 depth-only pass）
    void EnsureShadowPipelines(VkRenderPass shadowRenderPass);
    void RenderShadowDepth(VkCommandBuffer commandBuffer, int width, int height,
                           const glm::mat4& projView, const glm::vec3& lightPos, float range,
                           const std::vector<ModelInstanceData>& instanceData,
                           const std::vector<size_t>& visibleSubMeshIndices = {});
    // 管线带 depth bias（防 acne）；push = projView + lightPosRange（80B，与 shadow 管线兼容布局，frag 忽略 lightPosRange）
    void EnsureCsmPipelines(VkRenderPass csmRenderPass);
    void RenderCsmDepth(VkCommandBuffer commandBuffer, int width, int height,
                        const glm::mat4& projView,
                        const std::vector<ModelInstanceData>& instanceData,
                        const std::vector<size_t>& visibleSubMeshIndices = {});

    const std::string& GetModelPath() const { return m_ModelData.modelPath; }
    bool IsAnimationOnly() const { return m_AnimationOnly; }
    bool HasAlbedoTexture() const;
    bool HasNormalTexture() const;
    bool HasEmissiveTexture() const;
    bool HasRoughnessTexture() const;
    bool HasDoubleSided() const;
    bool HasMetallicTexture() const;
    const std::string& GetAlbedoTexturePath() const;
    
    bool HasModelLoaded() const { return !m_MeshData.subMeshes.empty(); }
    AABB GetAABB() const;
    std::vector<AABB> GetSubMeshAABBs() const;
    
    size_t GetVertexCount() const;
    size_t GetSubMeshCount() const;
    
    std::vector<SubMeshRenderData>& GetSubMeshes() { return m_ModelData.subMeshes; }

    const MeshData& GetMeshData() const { return m_MeshData; }
    
    virtual VkPipeline GetPipeline() const override { return m_ModelData.pipeline.GetPipeline(); }
    virtual VkPipelineLayout GetPipelineLayout() const override { return m_ModelData.pipeline.GetLayout(); }
    VkPipeline GetDoubleSidedPipeline() const { return m_ModelData.doubleSidedPipeline.GetPipeline(); }
    VkPipeline GetIndirectPipeline(bool ds) const { return ds ? m_ModelData.indirectDoubleSidedPipeline.GetPipeline() : m_ModelData.indirectPipeline.GetPipeline(); }
    VkPipelineLayout GetIndirectLayout(bool ds) const { return ds ? m_ModelData.indirectDoubleSidedPipeline.GetLayout() : m_ModelData.indirectPipeline.GetLayout(); }
    VkPipeline GetWireframePipeline() const { return m_ModelData.wireframePipeline.GetPipeline(); }
    
    const ModelBVHData& GetBVHData() const { return m_BVHData; }
    ModelBVHData& GetBVHData() { return m_BVHData; }
    bool HasBVH() const { return m_BVHData.IsValid(); }
    bool HasTopLevelBVH() const { return m_BVHData.HasTopLevelBVH(); }
    std::vector<AABB> GetBVHNodeBounds() const;
    std::vector<AABB> GetBVHNodeBounds(size_t subMeshIndex) const;
    std::vector<AABB> GetTopLevelBVHNodeBounds() const;

protected:
    friend class PmxRenderer;
    void FlushMmdVertices();
    VkBuffer VertexBufferForDraw(size_t subMeshIndex, VkDeviceSize& offset);
    void CreateModelBuffers(const MeshData& meshData);
    void CalculateAABB();
    void CreateUniformBuffer();
    void SetupDescriptorSets();
    // 材质描述符写入主体（SetupDescriptorSets 与 RefreshTextureDescriptors 共用）
    void WriteSubMeshMaterialDescriptors(SubMeshRenderData& subMesh, VkDescriptorSet descriptorSet);
    void CopyBuffer(VkBuffer srcBuffer, VkBuffer dstBuffer, VkDeviceSize size);
    void BuildSortedIndices();
    void RefreshBoneMatricesAndSkinning(
        const std::vector<glm::mat4>* precomputedMatrices = nullptr);
    const std::vector<AnimationClip>& GetAnimationClips() const;

    ModelRenderData m_ModelData;
    MeshData m_MeshData;
    ModelBVHData m_BVHData;
    std::unordered_map<std::string, VkTexture> m_TextureCache;
    TexturePool* m_TexturePool;
    std::shared_ptr<const AnimationAsset> m_AnimationAsset;
    std::shared_ptr<const AnimationPose> m_AnimationPose;
    Animation::PoseCrossFade m_AnimationCrossFade;
    int m_AnimationRequestRevision = 0;
    bool m_AnimationBlendPaused = false;
    int m_AnimationOverlayClip = -1;
    float m_AnimationOverlayTime = 0.0f, m_AnimationOverlayWeight = 1.0f;
    int m_AnimationOverlaySecondaryClip = -1;
    float m_AnimationOverlaySecondaryTime = 0.0f, m_AnimationOverlaySecondaryWeight = 0.0f;
    Animation::PoseCrossFade m_OverlayCrossFade;
    int m_AnimationOverlayRevision = 0;
    std::string m_AnimationOverlayRoot;
    std::vector<uint8_t> m_AnimationOverlayMask;
    bool m_AnimationOverlayReady = false, m_AnimationOverlayDirty = false;
    bool m_AnimationOnly = false;
};

#endif
