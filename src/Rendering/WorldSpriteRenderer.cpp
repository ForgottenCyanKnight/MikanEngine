#include "Rendering/WorldSpriteRenderer.h"
#include "Core/VulkanContext.h"
#include "Core/VulkanManager.h"
#include "Core/Log.h"
#include "Rendering/PostProcessChain.h"
#include <glm/gtc/matrix_inverse.hpp>
#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <cstring>
#include <cstddef>
#include <algorithm>

WorldSpriteRenderer::WorldSpriteRenderer() = default;
WorldSpriteRenderer::~WorldSpriteRenderer(){Cleanup();}
void WorldSpriteRenderer::SetCamera(const glm::mat4& view,const glm::mat4& projection,glm::vec3 position){m_camera.view=view;m_camera.proj=projection;m_camera.invView=glm::inverse(view);m_camera.invProj=glm::inverse(projection);m_camera.cameraPos=glm::vec4(position,1);}
void WorldSpriteRenderer::SetPostProcessing(const std::string& path){if(path==m_postPath)return;if(m_framebuffer)vkDeviceWaitIdle(g_Device);ReleaseTarget();m_postPath=path;}
void WorldSpriteRenderer::SetShadows(bool enabled,uint32_t resolution,float extent,float strength){m_shadows=enabled;m_shadowResolution=std::clamp(resolution,256u,4096u);m_shadowExtent=std::max(1.f,extent);m_shadowStrength=std::clamp(strength,0.f,1.f);}
void WorldSpriteRenderer::ReleaseLighting(){
    m_shadowPipeline.Cleanup();
    if(m_shadowFramebuffer)vkDestroyFramebuffer(g_Device,m_shadowFramebuffer,g_Allocator);
    if(m_shadowPass)vkDestroyRenderPass(g_Device,m_shadowPass,g_Allocator);
    if(m_shadowSampler)vkDestroySampler(g_Device,m_shadowSampler,g_Allocator);
    m_shadowFramebuffer=VK_NULL_HANDLE;m_shadowPass=VK_NULL_HANDLE;m_shadowSampler=VK_NULL_HANDLE;m_allocatedShadowResolution=0;
    m_shadowDepth.Cleanup();m_sceneDescriptors.Cleanup();for(auto& b:m_sceneBuffers)b.Cleanup();for(auto& set:m_sceneSets)set=VK_NULL_HANDLE;
}
bool WorldSpriteRenderer::EnsureLighting(){
    if(!m_sceneDescriptors.GetLayout()){
        m_sceneDescriptors.AddBinding(0,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,VK_SHADER_STAGE_FRAGMENT_BIT);
        m_sceneDescriptors.AddBinding(1,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,VK_SHADER_STAGE_FRAGMENT_BIT);
        if(!m_sceneDescriptors.CreateLayout()||!m_sceneDescriptors.CreatePool(3))return false;
        for(int i=0;i<3;++i){if(!m_sceneDescriptors.AllocateSet(m_sceneSets[i])||!m_sceneBuffers[i].Create(sizeof(SceneLighting),VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))return false;m_sceneBuffers[i].Map();}
        VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};sampler.magFilter=sampler.minFilter=VK_FILTER_NEAREST;sampler.mipmapMode=VK_SAMPLER_MIPMAP_MODE_NEAREST;sampler.addressModeU=sampler.addressModeV=sampler.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;sampler.borderColor=VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
        if(vkCreateSampler(g_Device,&sampler,g_Allocator,&m_shadowSampler)!=VK_SUCCESS)return false;
        VkAttachmentDescription depth{};depth.format=VK_FORMAT_D32_SFLOAT;depth.samples=VK_SAMPLE_COUNT_1_BIT;depth.loadOp=VK_ATTACHMENT_LOAD_OP_CLEAR;depth.storeOp=VK_ATTACHMENT_STORE_OP_STORE;depth.stencilLoadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE;depth.stencilStoreOp=VK_ATTACHMENT_STORE_OP_DONT_CARE;depth.initialLayout=VK_IMAGE_LAYOUT_UNDEFINED;depth.finalLayout=VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
        VkAttachmentReference ref{0,VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};VkSubpassDescription sub{};sub.pipelineBindPoint=VK_PIPELINE_BIND_POINT_GRAPHICS;sub.pDepthStencilAttachment=&ref;
        VkSubpassDependency deps[2]{};deps[0].srcSubpass=VK_SUBPASS_EXTERNAL;deps[0].dstSubpass=0;deps[0].srcStageMask=VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;deps[0].dstStageMask=VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT|VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;deps[0].srcAccessMask=VK_ACCESS_SHADER_READ_BIT;deps[0].dstAccessMask=VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        deps[1].srcSubpass=0;deps[1].dstSubpass=VK_SUBPASS_EXTERNAL;deps[1].srcStageMask=VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT|VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;deps[1].dstStageMask=VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;deps[1].srcAccessMask=VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;deps[1].dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
        VkRenderPassCreateInfo pass{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};pass.attachmentCount=1;pass.pAttachments=&depth;pass.subpassCount=1;pass.pSubpasses=&sub;pass.dependencyCount=2;pass.pDependencies=deps;
        if(vkCreateRenderPass(g_Device,&pass,g_Allocator,&m_shadowPass)!=VK_SUCCESS)return false;
    }
    const uint32_t resolution=m_shadows?m_shadowResolution:1;
    if(m_allocatedShadowResolution!=resolution){
        if(m_shadowFramebuffer){vkDeviceWaitIdle(g_Device);vkDestroyFramebuffer(g_Device,m_shadowFramebuffer,g_Allocator);m_shadowFramebuffer=VK_NULL_HANDLE;m_shadowDepth.Cleanup();}
        if(!m_shadowDepth.Create(resolution,resolution,VK_FORMAT_D32_SFLOAT,VK_IMAGE_TILING_OPTIMAL,VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT|VK_IMAGE_USAGE_SAMPLED_BIT,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)||!m_shadowDepth.CreateView(VK_FORMAT_D32_SFLOAT,VK_IMAGE_ASPECT_DEPTH_BIT))return false;
        auto view=m_shadowDepth.GetView();VkFramebufferCreateInfo fb{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};fb.renderPass=m_shadowPass;fb.attachmentCount=1;fb.pAttachments=&view;fb.width=fb.height=resolution;fb.layers=1;
        if(vkCreateFramebuffer(g_Device,&fb,g_Allocator,&m_shadowFramebuffer)!=VK_SUCCESS)return false;
        for(int i=0;i<3;++i){VkDescriptorBufferInfo buffer{m_sceneBuffers[i].GetBuffer(),0,sizeof(SceneLighting)};VkDescriptorImageInfo image{m_shadowSampler,view,VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};VkWriteDescriptorSet writes[2]{};
            writes[0]={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};writes[0].dstSet=m_sceneSets[i];writes[0].dstBinding=0;writes[0].descriptorCount=1;writes[0].descriptorType=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;writes[0].pBufferInfo=&buffer;
            writes[1]={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};writes[1].dstSet=m_sceneSets[i];writes[1].dstBinding=1;writes[1].descriptorCount=1;writes[1].descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;writes[1].pImageInfo=&image;vkUpdateDescriptorSets(g_Device,2,writes,0,nullptr);}
        m_allocatedShadowResolution=resolution;
    }
    if(m_shadows&&!m_shadowPipeline.GetPipeline()){
        PipelineConfig config;config.vertShader="world2d/world_shadow.vert.spv";config.fragShader="world2d/world_shadow.frag.spv";config.cullMode=VK_CULL_MODE_NONE;config.depthTest=config.depthWrite=true;config.depthCompareOp=VK_COMPARE_OP_LESS_OR_EQUAL;config.colorAttachmentCount=0;config.depthBiasEnable=true;config.depthBiasConstantFactor=1;config.depthBiasSlopeFactor=1.5f;
        config.vertexBindings={{0,sizeof(Vertex),VK_VERTEX_INPUT_RATE_VERTEX}};
        config.vertexAttributes={{0,0,VK_FORMAT_R32G32B32_SFLOAT,offsetof(Vertex,position)},{1,0,VK_FORMAT_R32G32_SFLOAT,offsetof(Vertex,uv)},{2,0,VK_FORMAT_R32G32B32A32_SFLOAT,offsetof(Vertex,color)},{4,0,VK_FORMAT_R32G32B32A32_SFLOAT,offsetof(Vertex,material)}};
        config.usePushConstants=true;config.pushConstantRange={VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT,0,112};
        if(!m_shadowPipeline.Create(m_shadowPass,m_descriptors.GetLayout(),config))return false;
    }
    return true;
}
void WorldSpriteRenderer::ReleaseTarget(){
    m_outputReady=false;
    m_post.reset();
    if(m_postFramebuffer)vkDestroyFramebuffer(g_Device,m_postFramebuffer,g_Allocator);
    if(m_postPass)vkDestroyRenderPass(g_Device,m_postPass,g_Allocator);
    m_postFramebuffer=VK_NULL_HANDLE;m_postPass=VK_NULL_HANDLE;m_processed.Cleanup();
    if(m_framebuffer)vkDestroyFramebuffer(g_Device,m_framebuffer,g_Allocator);
    m_framebuffer=VK_NULL_HANDLE;m_color.Cleanup();m_depth.Cleanup();m_width=m_height=0;
}
void WorldSpriteRenderer::Cleanup(){
    if(g_Device==VK_NULL_HANDLE)return;
    if(m_pass)vkDeviceWaitIdle(g_Device);
    ReleaseTarget();m_pipeline.Cleanup();ReleaseLighting();
    if(m_sampler)vkDestroySampler(g_Device,m_sampler,g_Allocator);
    if(m_pass)vkDestroyRenderPass(g_Device,m_pass,g_Allocator);
    m_sampler=VK_NULL_HANDLE;m_pass=VK_NULL_HANDLE;m_output=VK_NULL_HANDLE;
    m_descriptors.Cleanup();for(auto& pages:m_pages)pages.clear();m_arena.Clear();
}
bool WorldSpriteRenderer::EnsureTarget(uint32_t width,uint32_t height){
    // The light descriptor layout is also needed by the main color pipeline.
    // Shadow pipeline creation below waits until the sprite texture layout exists.
    if(!m_sceneDescriptors.GetLayout()){const bool needShadowPipeline=m_shadows;m_shadows=false;const bool lightingReady=EnsureLighting();m_shadows=needShadowPipeline;if(!lightingReady)return false;}
    if(width==m_width&&height==m_height&&m_framebuffer)return true;
    if(!width||!height)return false;
    if(m_framebuffer){vkDeviceWaitIdle(g_Device);ReleaseTarget();}
    if(!m_pass){
        VkAttachmentDescription attachments[2]{};
        attachments[0].format=VK_FORMAT_R16G16B16A16_SFLOAT;attachments[0].samples=VK_SAMPLE_COUNT_1_BIT;
        attachments[0].loadOp=VK_ATTACHMENT_LOAD_OP_CLEAR;attachments[0].storeOp=VK_ATTACHMENT_STORE_OP_STORE;
        attachments[0].stencilLoadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE;attachments[0].stencilStoreOp=VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachments[0].initialLayout=VK_IMAGE_LAYOUT_UNDEFINED;attachments[0].finalLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        attachments[1]=attachments[0];attachments[1].format=VK_FORMAT_D32_SFLOAT;
        attachments[1].storeOp=VK_ATTACHMENT_STORE_OP_STORE;attachments[1].finalLayout=VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
        VkAttachmentReference color{0,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},depth{1,VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
        VkSubpassDescription subpass{};subpass.pipelineBindPoint=VK_PIPELINE_BIND_POINT_GRAPHICS;subpass.colorAttachmentCount=1;subpass.pColorAttachments=&color;subpass.pDepthStencilAttachment=&depth;
        VkSubpassDependency deps[2]{};
        deps[0].srcSubpass=VK_SUBPASS_EXTERNAL;deps[0].dstSubpass=0;
        deps[0].srcStageMask=VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;deps[0].dstStageMask=VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT|VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
        deps[0].srcAccessMask=VK_ACCESS_SHADER_READ_BIT;deps[0].dstAccessMask=VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT|VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        deps[1].srcSubpass=0;deps[1].dstSubpass=VK_SUBPASS_EXTERNAL;deps[1].srcStageMask=VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT|VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;deps[1].dstStageMask=VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        deps[1].srcAccessMask=VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT|VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;deps[1].dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
        VkRenderPassCreateInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};rp.attachmentCount=2;rp.pAttachments=attachments;rp.subpassCount=1;rp.pSubpasses=&subpass;rp.dependencyCount=2;rp.pDependencies=deps;
        if(vkCreateRenderPass(g_Device,&rp,g_Allocator,&m_pass)!=VK_SUCCESS)return false;
        m_descriptors.AddBinding(0,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,VK_SHADER_STAGE_FRAGMENT_BIT);
        if(!m_descriptors.CreateLayout()||!m_descriptors.CreatePool(1)||!m_descriptors.AllocateSet(m_output)){Cleanup();return false;}
        VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};si.magFilter=si.minFilter=VK_FILTER_LINEAR;si.mipmapMode=VK_SAMPLER_MIPMAP_MODE_NEAREST;
        si.addressModeU=si.addressModeV=si.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        if(vkCreateSampler(g_Device,&si,g_Allocator,&m_sampler)!=VK_SUCCESS){Cleanup();return false;}
        PipelineConfig config;config.vertShader="world2d/world_sprite.vert.spv";config.fragShader="world2d/world_sprite.frag.spv";config.cullMode=VK_CULL_MODE_NONE;
        config.depthTest=config.depthWrite=true;config.depthCompareOp=VK_COMPARE_OP_LESS_OR_EQUAL;
        config.blending=true;config.srcColorBlendFactor=VK_BLEND_FACTOR_SRC_ALPHA;config.dstColorBlendFactor=VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        config.srcAlphaBlendFactor=VK_BLEND_FACTOR_ONE;config.dstAlphaBlendFactor=VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        config.vertexBindings={{0,sizeof(Vertex),VK_VERTEX_INPUT_RATE_VERTEX}};
        config.vertexAttributes={{0,0,VK_FORMAT_R32G32B32_SFLOAT,offsetof(Vertex,position)},{1,0,VK_FORMAT_R32G32_SFLOAT,offsetof(Vertex,uv)},{2,0,VK_FORMAT_R32G32B32A32_SFLOAT,offsetof(Vertex,color)},{3,0,VK_FORMAT_R32G32B32_SFLOAT,offsetof(Vertex,normal)},{4,0,VK_FORMAT_R32G32B32A32_SFLOAT,offsetof(Vertex,material)},{5,0,VK_FORMAT_R32G32B32A32_SFLOAT,offsetof(Vertex,brdf)}};
        config.extraDescriptorLayouts={m_sceneDescriptors.GetLayout()};
        config.usePushConstants=true;config.pushConstantRange={VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT,0,112};
        if(!m_pipeline.Create(m_pass,m_descriptors.GetLayout(),config)){Cleanup();return false;}
    }
    if(!m_color.Create(width,height,VK_FORMAT_R16G16B16A16_SFLOAT,VK_IMAGE_TILING_OPTIMAL,VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_SAMPLED_BIT,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)||
       !m_color.CreateView(VK_FORMAT_R16G16B16A16_SFLOAT,VK_IMAGE_ASPECT_COLOR_BIT)||
       !m_depth.Create(width,height,VK_FORMAT_D32_SFLOAT,VK_IMAGE_TILING_OPTIMAL,VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT|VK_IMAGE_USAGE_SAMPLED_BIT,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)||
       !m_depth.CreateView(VK_FORMAT_D32_SFLOAT,VK_IMAGE_ASPECT_DEPTH_BIT)){ReleaseTarget();return false;}
    VkImageView views[]{m_color.GetView(),m_depth.GetView()};VkFramebufferCreateInfo fb{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};fb.renderPass=m_pass;fb.attachmentCount=2;fb.pAttachments=views;fb.width=width;fb.height=height;fb.layers=1;
    if(vkCreateFramebuffer(g_Device,&fb,g_Allocator,&m_framebuffer)!=VK_SUCCESS){ReleaseTarget();return false;}
    if(!m_postPath.empty()){
        VkAttachmentDescription a{};a.format=VK_FORMAT_R8G8B8A8_UNORM;a.samples=VK_SAMPLE_COUNT_1_BIT;a.loadOp=VK_ATTACHMENT_LOAD_OP_CLEAR;a.storeOp=VK_ATTACHMENT_STORE_OP_STORE;a.stencilLoadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE;a.stencilStoreOp=VK_ATTACHMENT_STORE_OP_DONT_CARE;a.initialLayout=VK_IMAGE_LAYOUT_UNDEFINED;a.finalLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        VkAttachmentReference ref{0,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};VkSubpassDescription sub{};sub.pipelineBindPoint=VK_PIPELINE_BIND_POINT_GRAPHICS;sub.colorAttachmentCount=1;sub.pColorAttachments=&ref;
        VkSubpassDependency dep{};dep.srcSubpass=0;dep.dstSubpass=VK_SUBPASS_EXTERNAL;dep.srcStageMask=VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;dep.dstStageMask=VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;dep.srcAccessMask=VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;dep.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
        VkRenderPassCreateInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};rp.attachmentCount=1;rp.pAttachments=&a;rp.subpassCount=1;rp.pSubpasses=&sub;rp.dependencyCount=1;rp.pDependencies=&dep;
        if(vkCreateRenderPass(g_Device,&rp,g_Allocator,&m_postPass)!=VK_SUCCESS)return false;
        if(!m_processed.Create(width,height,VK_FORMAT_R8G8B8A8_UNORM,VK_IMAGE_TILING_OPTIMAL,VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_SAMPLED_BIT,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)||!m_processed.CreateView(VK_FORMAT_R8G8B8A8_UNORM,VK_IMAGE_ASPECT_COLOR_BIT))return false;
        auto view=m_processed.GetView();fb.renderPass=m_postPass;fb.attachmentCount=1;fb.pAttachments=&view;
        if(vkCreateFramebuffer(g_Device,&fb,g_Allocator,&m_postFramebuffer)!=VK_SUCCESS)return false;
        m_post=std::make_unique<PostProcessChain>();if(!m_post->LoadFromJson(m_postPath,false)||!m_post->Build(width,height,m_postPass)){ReleaseTarget();return false;}
    }
    VkDescriptorImageInfo image{m_sampler,m_post?m_processed.GetView():m_color.GetView(),VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};write.dstSet=m_output;write.dstBinding=0;write.descriptorCount=1;write.descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;write.pImageInfo=&image;vkUpdateDescriptorSets(g_Device,1,&write,0,nullptr);
    m_width=width;m_height=height;return true;
}
bool WorldSpriteRenderer::Record(VkCommandBuffer cmd,uint32_t width,uint32_t height,const glm::mat4& vp,const std::vector<Quad>& quads,glm::vec4 clearColor){
    m_outputReady=false;
    if(!EnsureTarget(width,height)||!EnsureLighting())return false;
    m_vertices.clear();m_vertices.reserve(quads.size()*6);
    constexpr unsigned order[]{0,1,2,0,2,3};
    for(const auto& q:quads)for(auto i:order)m_vertices.push_back({q.positions[i],q.uvs[i],q.color,q.normal,{q.lit?1.f:0.f,q.receiveShadow?1.f:0.f,q.applyFog?1.f:0.f,q.alphaCutoff},q.brdf});
    m_lastVertices=m_vertices.size();if(m_vertices.size()>UINT32_MAX)return false;
    const uint32_t frame=GetCurrentFrameIndex()%3;m_arena.BeginFrame(frame,GetCurrentFrameSerial());
    VulkanBuffer* storage=nullptr;uint32_t first=0;
    if(!m_vertices.empty()){
        auto alloc=m_arena.Allocate(false,static_cast<uint32_t>(m_vertices.size()));auto& pages=m_pages[frame];while(pages.size()<=alloc.page)pages.emplace_back();auto& page=pages[alloc.page];
        if(!page.buffer||page.capacity<alloc.capacity){auto b=std::make_unique<VulkanBuffer>();if(!b->Create(VkDeviceSize(alloc.capacity)*sizeof(Vertex),VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))return false;b->Map();if(!b->GetMappedPtr())return false;page.buffer=std::move(b);page.capacity=alloc.capacity;}
        storage=page.buffer.get();first=alloc.first;std::memcpy(static_cast<Vertex*>(storage->GetMappedPtr())+first,m_vertices.data(),m_vertices.size()*sizeof(Vertex));
    }
    SceneLighting lighting;lighting.sun=m_sun;lighting.sun.w=float(m_shadowFilterRadius);lighting.light=m_light;lighting.ambient=m_ambient;lighting.ambientSH=m_ambientSH;
    if(m_shadows){const glm::vec3 sun=glm::normalize(glm::vec3(m_sun));const auto center=glm::vec3(m_camera.cameraPos)+glm::vec3(0,0,8);const auto view=glm::lookAtLH(center+sun*60.f,center,std::abs(sun.y)>.98f?glm::vec3(0,0,1):glm::vec3(0,1,0));auto proj=glm::orthoLH_ZO(-m_shadowExtent,m_shadowExtent,-m_shadowExtent,m_shadowExtent,.1f,120.f);proj[1][1]*=-1;lighting.shadowVP=proj*view;lighting.shadow={m_shadowStrength,1.f/m_shadowResolution,.00007f,.0001f};}
    if(m_shadows){const glm::vec2 origin{lighting.shadowVP[3][0],lighting.shadowVP[3][1]};const auto texel=origin*(float(m_shadowResolution)*.5f);const auto offset=(glm::round(texel)-texel)*(2.f/m_shadowResolution);lighting.shadowVP[3][0]+=offset.x;lighting.shadowVP[3][1]+=offset.y;}
    m_sceneBuffers[frame].Write(&lighting,sizeof(lighting));
    VkClearValue shadowClear{};shadowClear.depthStencil={1,0};VkRenderPassBeginInfo shadowBegin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};shadowBegin.renderPass=m_shadowPass;shadowBegin.framebuffer=m_shadowFramebuffer;shadowBegin.renderArea.extent={m_allocatedShadowResolution,m_allocatedShadowResolution};shadowBegin.clearValueCount=1;shadowBegin.pClearValues=&shadowClear;
    vkCmdBeginRenderPass(cmd,&shadowBegin,VK_SUBPASS_CONTENTS_INLINE);m_lastShadowQuads=0;
    if(m_shadows&&storage){VkViewport viewport{0,0,float(m_shadowResolution),float(m_shadowResolution),0,1};VkRect2D scissor{{0,0},{m_shadowResolution,m_shadowResolution}};vkCmdSetViewport(cmd,0,1,&viewport);vkCmdSetScissor(cmd,0,1,&scissor);vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,m_shadowPipeline.GetPipeline());
        struct Push {glm::mat4 vp;glm::vec4 color,fog,options;} shadowPush{lighting.shadowVP,{},{},{}};vkCmdPushConstants(cmd,m_shadowPipeline.GetLayout(),VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT,0,sizeof(shadowPush),&shadowPush);VkBuffer buffer=storage->GetBuffer();VkDeviceSize offset=0;vkCmdBindVertexBuffers(cmd,0,1,&buffer,&offset);
        for(size_t start=0;start<quads.size();){if(!quads[start].castShadow||!quads[start].texture){++start;continue;}size_t end=start+1;while(end<quads.size()&&quads[end].castShadow&&quads[end].texture==quads[start].texture)++end;vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,m_shadowPipeline.GetLayout(),0,1,&quads[start].texture,0,nullptr);vkCmdDraw(cmd,uint32_t((end-start)*6),1,first+uint32_t(start*6),0);m_lastShadowQuads+=end-start;start=end;}}
    vkCmdEndRenderPass(cmd);
    VkClearValue clears[2]{};std::memcpy(clears[0].color.float32,&clearColor,sizeof(clearColor));clears[1].depthStencil={1,0};
    VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};begin.renderPass=m_pass;begin.framebuffer=m_framebuffer;begin.renderArea.extent={width,height};begin.clearValueCount=2;begin.pClearValues=clears;
    vkCmdBeginRenderPass(cmd,&begin,VK_SUBPASS_CONTENTS_INLINE);VkViewport viewport{0,0,float(width),float(height),0,1};VkRect2D scissor{{0,0},{width,height}};vkCmdSetViewport(cmd,0,1,&viewport);vkCmdSetScissor(cmd,0,1,&scissor);
    struct Push {glm::mat4 vp;glm::vec4 color,fog,options;} push{vp,m_fogColor,m_fog,{m_post?1.f:0.f,m_camera.cameraPos.x,m_camera.cameraPos.y,m_camera.cameraPos.z}};static_assert(sizeof(Push)==112);
    if(storage){vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,m_pipeline.GetPipeline());vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,m_pipeline.GetLayout(),1,1,&m_sceneSets[frame],0,nullptr);vkCmdPushConstants(cmd,m_pipeline.GetLayout(),VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT,0,sizeof(push),&push);VkBuffer buffer=storage->GetBuffer();VkDeviceSize offset=0;vkCmdBindVertexBuffers(cmd,0,1,&buffer,&offset);
        for(size_t start=0;start<quads.size();){size_t end=start+1;while(end<quads.size()&&quads[end].texture==quads[start].texture)++end;if(quads[start].texture){vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,m_pipeline.GetLayout(),0,1,&quads[start].texture,0,nullptr);vkCmdDraw(cmd,uint32_t((end-start)*6),1,first+uint32_t(start*6),0);}start=end;}}
    vkCmdEndRenderPass(cmd);
    if(m_post){PostProcessChain::ExternalInputs ext;ext.compositeImage=m_color.GetImage();ext.compositeView=m_color.GetView();ext.depthView=m_depth.GetView();ext.cameraUBO=m_camera;ext.pushData.cameraPos=m_camera.cameraPos;ext.pushData.sunDir=m_sun;ext.pushData.lightColor=m_light;ext.pushData.frameInfo.y=m_time;m_post->Execute(cmd,width,height,ext,m_postFramebuffer);}
    m_outputReady=true;return true;
}
