#pragma once
#include "Rendering/RendererBase.h"
#include <array>
#include <memory>
// Project-owned transparent geometry rendered into HDR with opaque depth.
// Authored shaders/textures remain project assets; no game code in the backend.
struct WorldEffectVertex {glm::vec3 position{0};glm::vec2 uv{0};glm::vec4 color{1};glm::vec4 aux{0};};
struct WorldEffectBatch {
 std::vector<WorldEffectVertex> vertices;
 std::string vertexShader,fragmentShader;
 std::array<std::string,2> textures;
 glm::mat4 model{1};std::array<glm::vec4,4> parameters{};
 bool additive=false,premultiplied=false;int order=0;
};
class MIKAN_API WorldEffectRenderer {
public:
 static WorldEffectRenderer& GetInstance();
 // Replace a project's complete snapshot once per simulation tick.
 void Submit(const void* owner,std::vector<WorldEffectBatch> batches);
 void Remove(const void* owner);
 void Render(VkCommandBuffer,uint32_t,uint32_t,VkRenderPass,uint32_t,const glm::mat4&,const glm::mat4&,glm::vec3,glm::vec2);
 void RenderToTexture(VkCommandBuffer,VkImageView,uint32_t,uint32_t,VkImageView depth,const glm::mat4& view,const glm::mat4& projection,glm::vec3 camera);
 void CleanupGpu();
private:
 struct Impl;std::unique_ptr<Impl> impl;
 WorldEffectRenderer();~WorldEffectRenderer();
};
