#pragma once
#include "RendererBase.h"
#include "FrameVertexArena2D.h"
#include "PostProcessQuad.h"
#include <memory>
#include <array>
class PostProcessChain;

// Explicitly owned by projects that need perspective sprites. No global
// initializer, 3D scene or atmosphere dependency. Lighting/shadows are opt-in.
class MIKAN_API WorldSpriteRenderer {
public:
    struct Quad {
        std::array<glm::vec3,4> positions;
        std::array<glm::vec2,4> uvs;
        glm::vec4 color{1};
        VkDescriptorSet texture = VK_NULL_HANDLE;
        glm::vec3 normal{0,0,-1};
        bool lit=false,castShadow=false,receiveShadow=false,applyFog=true;
        float alphaCutoff=.01f;
        // Optional GGX material: metallic, smoothness, specular scale, enabled.
        // Enabled materials supply a linear base-color factor in color.rgb.
        glm::vec4 brdf{0,0,1,0};
    };
    WorldSpriteRenderer();
    ~WorldSpriteRenderer();
    WorldSpriteRenderer(const WorldSpriteRenderer&) = delete;
    WorldSpriteRenderer& operator=(const WorldSpriteRenderer&) = delete;
    // Record outside a render pass. Frame fences are owned/waited by the host.
    bool Record(VkCommandBuffer cmd, uint32_t width, uint32_t height,
                const glm::mat4& viewProjection, const std::vector<Quad>& quads,
                glm::vec4 clearColor = glm::vec4(.4f,.6f,.7f,1));
    VkDescriptorSet GetTexture() const { return m_outputReady?m_output:VK_NULL_HANDLE; }
    size_t GetLastVertexCount() const { return m_lastVertices; }
    void Cleanup();
    void SetPostProcessing(const std::string& resolvedPath);
    void SetCamera(const glm::mat4& view,const glm::mat4& projection,glm::vec3 position);
    void SetFog(glm::vec4 color,int mode,float density,float start=0,float end=300) { m_fogColor=color;m_fog={float(mode),density,start,end}; }
    void SetSun(glm::vec3 direction,glm::vec4 color) { m_sun=glm::vec4(direction,0);m_light=color; }
    void SetAmbient(glm::vec3 color) { m_ambient=glm::vec4(color,0); }
    void SetAmbientSH(const std::array<glm::vec4,9>& coefficients) { m_ambientSH=coefficients;m_ambient.w=1; }
    void SetTime(float seconds) { m_time=seconds; }
    void SetShadows(bool enabled,uint32_t resolution=2048,float extent=24,float strength=1);
    void SetShadowFilterRadius(uint32_t radius) { m_shadowFilterRadius=radius>2?2:radius; }
    size_t GetLastShadowQuadCount() const { return m_lastShadowQuads; }
private:
    struct Vertex { glm::vec3 position; glm::vec2 uv; glm::vec4 color; glm::vec3 normal;glm::vec4 material,brdf; };
    struct SceneLighting {glm::mat4 shadowVP{1};glm::vec4 sun{0,1,0,0},light{1},ambient{.25f},shadow{0};std::array<glm::vec4,9> ambientSH{};};
    struct Page { std::unique_ptr<VulkanBuffer> buffer; uint32_t capacity=0; };
    bool EnsureTarget(uint32_t width,uint32_t height);
    void ReleaseTarget();
    bool EnsureLighting();
    void ReleaseLighting();
    VulkanImage m_color, m_depth, m_processed;
    VulkanDescriptor m_descriptors;
    VulkanPipeline m_pipeline;
    VkRenderPass m_pass=VK_NULL_HANDLE;
    VkFramebuffer m_framebuffer=VK_NULL_HANDLE;
    VkRenderPass m_postPass=VK_NULL_HANDLE;
    VkFramebuffer m_postFramebuffer=VK_NULL_HANDLE;
    VkSampler m_sampler=VK_NULL_HANDLE;
    VkDescriptorSet m_output=VK_NULL_HANDLE;
    uint32_t m_width=0,m_height=0;
    Rendering2D::FrameVertexArena m_arena;
    std::vector<Page> m_pages[3];
    std::vector<Vertex> m_vertices;
    size_t m_lastVertices=0;
    glm::vec4 m_fogColor{.65f,.78f,.78f,1},m_fog{0},m_sun{0,.7f,-.7f,0},m_light{1};
    std::string m_postPath;
    std::unique_ptr<PostProcessChain> m_post;
    PostProcessQuad::CameraUBO m_camera{};
    VulkanDescriptor m_sceneDescriptors;
    VkDescriptorSet m_sceneSets[3]{};
    VulkanBuffer m_sceneBuffers[3];
    VulkanImage m_shadowDepth;
    VulkanPipeline m_shadowPipeline;
    VkRenderPass m_shadowPass=VK_NULL_HANDLE;
    VkFramebuffer m_shadowFramebuffer=VK_NULL_HANDLE;
    VkSampler m_shadowSampler=VK_NULL_HANDLE;
    uint32_t m_shadowResolution=2048,m_allocatedShadowResolution=0,m_shadowFilterRadius=2;
    float m_shadowExtent=24,m_shadowStrength=1;
    bool m_shadows=false,m_outputReady=false;
    glm::vec4 m_ambient{.25f,.25f,.25f,0};
    std::array<glm::vec4,9> m_ambientSH{};
    float m_time=0;
    size_t m_lastShadowQuads=0;
};
