#include "Rendering/WorldEffectRenderer.h"
#include "Rendering/TexturePool.h"
#include "Core/RenderGlobals.h"
#include "Core/VulkanContext.h"
#include "Core/VulkanManager.h"
#include "Core/VulkanPresentation.h"
#include "Core/Log.h"
#include <map>
#include <algorithm>
#include <cstddef>
struct WorldEffectRenderer::Impl {
 struct Uniform {glm::mat4 viewProjection,model;glm::vec4 camera,jitter;glm::vec4 parameters[4];};
 struct Draw {VulkanBuffer vertex,uniform;VulkanDescriptor descriptor;VkDescriptorSet set{};size_t capacity=0;};
 struct Program {VkRenderPass pass{};uint32_t subpass{};std::string vertex,fragment;bool additive=false,premultiplied=false,manual=false;VulkanPipeline pipeline;};
 std::map<const void*,std::vector<WorldEffectBatch>> owners;
 std::vector<std::unique_ptr<Draw>> draws[3];std::vector<std::unique_ptr<Program>> programs;
 uint64_t serial=UINT64_MAX;size_t cursor=0;bool manual=false;VkImageView depth{};VkSampler depthSampler{};VkRenderPass overlayPass{};
 std::vector<VkFramebuffer> framebuffers[3];uint64_t framebufferSerial=UINT64_MAX;
};
WorldEffectRenderer::WorldEffectRenderer():impl(std::make_unique<Impl>()){}
WorldEffectRenderer::~WorldEffectRenderer(){CleanupGpu();}
WorldEffectRenderer& WorldEffectRenderer::GetInstance(){static WorldEffectRenderer instance;return instance;}
void WorldEffectRenderer::Submit(const void* owner,std::vector<WorldEffectBatch> batches){impl->owners[owner]=std::move(batches);}
void WorldEffectRenderer::Remove(const void* owner){impl->owners.erase(owner);}
void WorldEffectRenderer::CleanupGpu(){if(g_Device){for(auto& list:impl->framebuffers){for(auto fb:list)vkDestroyFramebuffer(g_Device,fb,g_Allocator);list.clear();}if(impl->overlayPass)vkDestroyRenderPass(g_Device,impl->overlayPass,g_Allocator);if(impl->depthSampler)vkDestroySampler(g_Device,impl->depthSampler,g_Allocator);impl->overlayPass={};impl->depthSampler={};impl->programs.clear();for(auto& f:impl->draws)f.clear();}impl->serial=impl->framebufferSerial=UINT64_MAX;impl->cursor=0;impl->manual=false;impl->depth={};}
void WorldEffectRenderer::Render(VkCommandBuffer cmd,uint32_t width,uint32_t height,VkRenderPass pass,uint32_t subpass,const glm::mat4& view,const glm::mat4& projection,glm::vec3 camera,glm::vec2 jitter){
 if(!g_Device||!cmd||!width||!height||!g_TexturePool)return;
 std::vector<const WorldEffectBatch*> batches;for(const auto& [owner,list]:impl->owners)for(const auto& batch:list)if(!batch.vertices.empty())batches.push_back(&batch);
 std::stable_sort(batches.begin(),batches.end(),[](auto a,auto b){return a->order<b->order;});
 auto serial=GetCurrentFrameSerial();auto slot=GetCurrentFrameIndex()%3;if(impl->serial!=serial){impl->serial=serial;impl->cursor=0;}
 for(const auto* batch:batches){
  // Each draw/view uses separate frame-fenced storage; never overwrite data
  // already referenced by another camera in this command buffer.
  size_t index=impl->cursor++;if(index>=128){LOGE("[WorldEffects] frame draw limit exceeded");return;}
  auto& list=impl->draws[slot];while(list.size()<=index)list.push_back(std::make_unique<Impl::Draw>());auto& draw=*list[index];
  if(!draw.set){draw.descriptor.AddBinding(0,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT);for(int b=1;b<=3;++b)draw.descriptor.AddBinding(b,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,VK_SHADER_STAGE_FRAGMENT_BIT);
   if(!draw.descriptor.CreateLayout()||!draw.descriptor.CreatePool(1)||!draw.descriptor.AllocateSet(draw.set)||!draw.uniform.Create(sizeof(Impl::Uniform),VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))return;draw.uniform.Map();}
  const size_t bytes=batch->vertices.size()*sizeof(WorldEffectVertex);if(draw.capacity<bytes){draw.vertex.Cleanup();draw.capacity=std::max(bytes,size_t(65536));if(!draw.vertex.Create(draw.capacity,VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))return;draw.vertex.Map();}
  draw.vertex.Write(batch->vertices.data(),bytes);Impl::Uniform uniform{projection*view,batch->model,glm::vec4(camera,impl->manual?1:0),glm::vec4(jitter,float(width),float(height)),{}};std::copy(batch->parameters.begin(),batch->parameters.end(),uniform.parameters);draw.uniform.Write(&uniform,sizeof(uniform));
  VkDescriptorBufferInfo buffer{draw.uniform.GetBuffer(),0,sizeof(uniform)};VkDescriptorImageInfo images[3]{};VkWriteDescriptorSet writes[4]{};
  writes[0]={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};writes[0].dstSet=draw.set;writes[0].descriptorCount=1;writes[0].descriptorType=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;writes[0].pBufferInfo=&buffer;
  bool ready=true;for(int i=0;i<2;++i){const auto* tex=g_TexturePool->GetTexture(batch->textures[i]);if(!tex){ready=false;break;}images[i]={g_TexturePool->GetSampler(batch->textures[i]),tex->imageView,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};writes[i+1]={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};writes[i+1].dstSet=draw.set;writes[i+1].dstBinding=i+1;writes[i+1].descriptorCount=1;writes[i+1].descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;writes[i+1].pImageInfo=&images[i];}if(!ready)continue;images[2]=images[0];if(impl->manual)images[2]={impl->depthSampler,impl->depth,VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};writes[3]={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};writes[3].dstSet=draw.set;writes[3].dstBinding=3;writes[3].descriptorCount=1;writes[3].descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;writes[3].pImageInfo=&images[2];vkUpdateDescriptorSets(g_Device,4,writes,0,nullptr);
  Impl::Program* program=nullptr;for(auto& p:impl->programs)if(p->pass==pass&&p->subpass==subpass&&p->vertex==batch->vertexShader&&p->fragment==batch->fragmentShader&&p->additive==batch->additive&&p->premultiplied==batch->premultiplied&&p->manual==impl->manual){program=p.get();break;}
  if(!program){auto p=std::make_unique<Impl::Program>();p->pass=pass;p->subpass=subpass;p->vertex=batch->vertexShader;p->fragment=batch->fragmentShader;p->additive=batch->additive;p->premultiplied=batch->premultiplied;p->manual=impl->manual;
   PipelineConfig cfg;cfg.vertShader=p->vertex;cfg.fragShader=p->fragment;cfg.subpass=subpass;cfg.cullMode=VK_CULL_MODE_NONE;cfg.depthWrite=false;cfg.depthTest=!impl->manual;cfg.depthCompareOp=VK_COMPARE_OP_LESS_OR_EQUAL;cfg.blending=true;cfg.srcColorBlendFactor=p->premultiplied?VK_BLEND_FACTOR_ONE:VK_BLEND_FACTOR_SRC_ALPHA;cfg.dstColorBlendFactor=p->additive?VK_BLEND_FACTOR_ONE:VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;cfg.srcAlphaBlendFactor=VK_BLEND_FACTOR_ONE;cfg.dstAlphaBlendFactor=VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;cfg.colorAttachmentCount=impl->manual?1:3;cfg.colorWriteMasks=impl->manual?std::vector<VkColorComponentFlags>{15}:std::vector<VkColorComponentFlags>{15,0,0};cfg.vertexBindings={{0,sizeof(WorldEffectVertex),VK_VERTEX_INPUT_RATE_VERTEX}};cfg.vertexAttributes={{0,0,VK_FORMAT_R32G32B32_SFLOAT,offsetof(WorldEffectVertex,position)},{1,0,VK_FORMAT_R32G32_SFLOAT,offsetof(WorldEffectVertex,uv)},{2,0,VK_FORMAT_R32G32B32A32_SFLOAT,offsetof(WorldEffectVertex,color)},{3,0,VK_FORMAT_R32G32B32A32_SFLOAT,offsetof(WorldEffectVertex,aux)}};
   if(!p->pipeline.Create(pass,draw.descriptor.GetLayout(),cfg))continue;program=p.get();impl->programs.push_back(std::move(p));}
  VkViewport viewport{0,0,float(width),float(height),0,1};VkRect2D scissor{{0,0},{width,height}};vkCmdSetViewport(cmd,0,1,&viewport);vkCmdSetScissor(cmd,0,1,&scissor);vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,program->pipeline.GetPipeline());vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,program->pipeline.GetLayout(),0,1,&draw.set,0,nullptr);VkDeviceSize offset=0;auto vertex=draw.vertex.GetBuffer();vkCmdBindVertexBuffers(cmd,0,1,&vertex,&offset);vkCmdDraw(cmd,uint32_t(batch->vertices.size()),1,0,0);
 }
}

void WorldEffectRenderer::RenderToTexture(VkCommandBuffer cmd,VkImageView target,uint32_t width,uint32_t height,VkImageView depth,const glm::mat4& view,const glm::mat4& projection,glm::vec3 camera){
 if(!g_Device||!target||!depth||impl->owners.empty())return;
 if(!impl->overlayPass){VkAttachmentDescription attachment{};attachment.format=VK_FORMAT_R16G16B16A16_SFLOAT;attachment.samples=VK_SAMPLE_COUNT_1_BIT;attachment.loadOp=VK_ATTACHMENT_LOAD_OP_LOAD;attachment.storeOp=VK_ATTACHMENT_STORE_OP_STORE;attachment.initialLayout=attachment.finalLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
 VkAttachmentReference color{0,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};VkSubpassDescription sub{};sub.pipelineBindPoint=VK_PIPELINE_BIND_POINT_GRAPHICS;sub.colorAttachmentCount=1;sub.pColorAttachments=&color;VkSubpassDependency deps[2]{};deps[0].srcSubpass=VK_SUBPASS_EXTERNAL;deps[0].dstSubpass=0;deps[0].srcStageMask=VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT|VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;deps[0].dstStageMask=VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;deps[0].srcAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;deps[0].dstAccessMask=VK_ACCESS_COLOR_ATTACHMENT_READ_BIT|VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;deps[1].srcSubpass=0;deps[1].dstSubpass=VK_SUBPASS_EXTERNAL;deps[1].srcStageMask=VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;deps[1].dstStageMask=VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;deps[1].srcAccessMask=VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;deps[1].dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
 VkRenderPassCreateInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};rp.attachmentCount=1;rp.pAttachments=&attachment;rp.subpassCount=1;rp.pSubpasses=&sub;rp.dependencyCount=2;rp.pDependencies=deps;if(vkCreateRenderPass(g_Device,&rp,g_Allocator,&impl->overlayPass)!=VK_SUCCESS)return;
 VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};sampler.magFilter=sampler.minFilter=VK_FILTER_NEAREST;sampler.addressModeU=sampler.addressModeV=sampler.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;vkCreateSampler(g_Device,&sampler,g_Allocator,&impl->depthSampler);}
 const auto serial=GetCurrentFrameSerial();auto& frame=impl->framebuffers[GetCurrentFrameIndex()%3];if(serial!=impl->framebufferSerial){for(auto fb:frame)vkDestroyFramebuffer(g_Device,fb,g_Allocator);frame.clear();impl->framebufferSerial=serial;}
 VkFramebufferCreateInfo fb{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};fb.renderPass=impl->overlayPass;fb.attachmentCount=1;fb.pAttachments=&target;fb.width=width;fb.height=height;fb.layers=1;VkFramebuffer framebuffer{};if(vkCreateFramebuffer(g_Device,&fb,g_Allocator,&framebuffer)!=VK_SUCCESS)return;frame.push_back(framebuffer);
 VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};begin.renderPass=impl->overlayPass;begin.framebuffer=framebuffer;begin.renderArea.extent={width,height};vkCmdBeginRenderPass(cmd,&begin,VK_SUBPASS_CONTENTS_INLINE);impl->manual=true;impl->depth=depth;Render(cmd,width,height,impl->overlayPass,0,view,projection,camera,{0,0});impl->manual=false;vkCmdEndRenderPass(cmd);
}
