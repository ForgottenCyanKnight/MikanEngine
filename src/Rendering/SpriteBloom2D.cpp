#include "Rendering/SpriteBloom2D.h"
#include "Rendering/Renderer2D.h"
#include "Rendering/PostProcessQuad.h"
#include "UI/Canvas2D.h"
#include "Core/VulkanContext.h"
#include "Core/VulkanManager.h"
#include "Core/Log.h"
#include <algorithm>
#include <cmath>

struct SpriteBloom2D::Impl {
    struct Target {
        VulkanImage image;
        VkFramebuffer fb=VK_NULL_HANDLE;
    };
    struct Frame {
        Target source, down[4], up[3];
        PostProcessQuad downsample[4], upsample[3], composite;
    };
    std::vector<std::unique_ptr<Frame>> frames;
    bool enabled=false,active=false,failed=false;
    float intensity=.6f;
    uint32_t width=0,height=0,slot=0;
    VkFormat format=VK_FORMAT_UNDEFINED;
    VkRenderPass sourcePass=VK_NULL_HANDLE,blurPass=VK_NULL_HANDLE,outputPass=VK_NULL_HANDLE;

    void Release() {
        for(auto& entry:frames) {
            auto& f=*entry;
            f.composite.Cleanup();
            for(auto& pass:f.downsample)pass.Cleanup();for(auto& pass:f.upsample)pass.Cleanup();
            auto release=[](Target& t){if(t.fb)vkDestroyFramebuffer(g_Device,t.fb,g_Allocator);t.fb=VK_NULL_HANDLE;t.image.Cleanup();};
            release(f.source);for(auto& t:f.down)release(t);for(auto& t:f.up)release(t);
        }
        Renderer2D::GetInstance().ReleaseLinearTarget();
        if(sourcePass)vkDestroyRenderPass(g_Device,sourcePass,g_Allocator);
        if(blurPass)vkDestroyRenderPass(g_Device,blurPass,g_Allocator);
        frames.clear();sourcePass=blurPass=outputPass=VK_NULL_HANDLE;width=height=0;active=false;
    }
    bool Pass(VkFormat fmt,VkRenderPass& result) {
        VkAttachmentDescription a{};a.format=fmt;a.samples=VK_SAMPLE_COUNT_1_BIT;
        a.loadOp=VK_ATTACHMENT_LOAD_OP_CLEAR;a.storeOp=VK_ATTACHMENT_STORE_OP_STORE;
        a.stencilLoadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE;a.stencilStoreOp=VK_ATTACHMENT_STORE_OP_DONT_CARE;
        a.initialLayout=VK_IMAGE_LAYOUT_UNDEFINED;a.finalLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        VkAttachmentReference color{0,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription sub{};sub.pipelineBindPoint=VK_PIPELINE_BIND_POINT_GRAPHICS;sub.colorAttachmentCount=1;sub.pColorAttachments=&color;
        VkSubpassDependency d[2]{};
        d[0].srcSubpass=VK_SUBPASS_EXTERNAL;d[0].dstSubpass=0;
        d[0].srcStageMask=VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;d[0].dstStageMask=VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        d[0].srcAccessMask=VK_ACCESS_SHADER_READ_BIT;d[0].dstAccessMask=VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        d[1].srcSubpass=0;d[1].dstSubpass=VK_SUBPASS_EXTERNAL;
        d[1].srcStageMask=VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;d[1].dstStageMask=VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        d[1].srcAccessMask=VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;d[1].dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
        VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};info.attachmentCount=1;info.pAttachments=&a;
        info.subpassCount=1;info.pSubpasses=&sub;info.dependencyCount=2;info.pDependencies=d;
        return vkCreateRenderPass(g_Device,&info,g_Allocator,&result)==VK_SUCCESS;
    }
    bool TargetImage(Target& t,uint32_t w,uint32_t h,VkFormat fmt,VkRenderPass pass) {
        if(!t.image.Create(w,h,fmt,VK_IMAGE_TILING_OPTIMAL,VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_SAMPLED_BIT,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)
           ||!t.image.CreateView(fmt,VK_IMAGE_ASPECT_COLOR_BIT))return false;
        const auto view=t.image.GetView();VkFramebufferCreateInfo fb{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fb.renderPass=pass;fb.attachmentCount=1;fb.pAttachments=&view;fb.width=w;fb.height=h;fb.layers=1;
        return vkCreateFramebuffer(g_Device,&fb,g_Allocator,&t.fb)==VK_SUCCESS;
    }
    bool Ensure(uint32_t w,uint32_t h) {
        if(failed)return false;
        const auto fmt=g_MainWindowData.SurfaceFormat.format;const auto pass=g_MainWindowData.RenderPass;
        if(width==w&&height==h&&format==fmt&&outputPass==pass&&sourcePass&&frames.size()==size_t(g_MainWindowData.Frames.Size))return true;
        // Only resize/first opt-in can allocate. Existing frame-slot resources
        // are retained while disabled and never destroyed while in flight.
        vkDeviceWaitIdle(g_Device);Release();format=fmt;outputPass=pass;
        constexpr auto hdr=VK_FORMAT_R16G16B16A16_SFLOAT;
        VkFormatProperties properties{};vkGetPhysicalDeviceFormatProperties(g_PhysicalDevice,hdr,&properties);
        constexpr VkFormatFeatureFlags required=VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT|VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT|VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT|VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
        if((properties.optimalTilingFeatures&required)!=required)return Fail();
        if(!Pass(hdr,sourcePass)||!Pass(hdr,blurPass))return Fail();
        if(!Renderer2D::GetInstance().PrepareLinearTarget(sourcePass,(1u<<0)|(1u<<2)|(1u<<7)))return Fail();
        for(int i=0;i<g_MainWindowData.Frames.Size;++i)frames.push_back(std::make_unique<Frame>());
        for(auto& entry:frames) {
            auto& f=*entry;
            if(!TargetImage(f.source,w,h,hdr,sourcePass))return Fail();
            for(int level=0;level<4;++level){
                if(!TargetImage(f.down[level],std::max(1u,w>>(level+1)),std::max(1u,h>>(level+1)),hdr,blurPass))return Fail();
                f.downsample[level].Init(blurPass,0,"postprocess/bloom_down2x.frag.spv",1);
                if(!f.downsample[level].GetPipeline())return Fail();
            }
            for(int level=0;level<3;++level){
                if(!TargetImage(f.up[level],std::max(1u,w>>(level+1)),std::max(1u,h>>(level+1)),hdr,blurPass))return Fail();
                f.upsample[level].Init(blurPass,0,"postprocess/bloom_up2x.frag.spv",2);
                if(!f.upsample[level].GetPipeline())return Fail();
            }
            f.composite.Init(outputPass,0,"ui/sprite_bloom.frag.spv",2);
            if(!f.composite.GetPipeline())return Fail();
            const auto sampler=f.downsample[0].GetOrCreateSampler(VK_FILTER_LINEAR,VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
            auto sample=[&](const Target& t,uint32_t binding=0){return PostProcessQuad::InputBinding{binding,t.image.GetView(),sampler};};
            for(int level=0;level<4;++level)f.downsample[level].SetInputs({sample(level?f.down[level-1]:f.source)});
            for(int level=2;level>=0;--level)f.upsample[level].SetInputs({sample(f.down[level]),sample(level==2?f.down[3]:f.up[level+1],1)});
            f.composite.SetInputs({sample(f.source),sample(f.up[0],1)});
        }
        width=w;height=h;LOGI("[SpriteBloom2D] allocated linear FP16 bloom, threshold-free 4-level pyramid %ux%u, %zu fenced slots",w,h,frames.size());return true;
    }
    bool Fail(){Release();failed=true;enabled=false;LOGE("[SpriteBloom2D] unavailable; keeping direct sprite rendering");return false;}
    void Begin(VkCommandBuffer cmd,VkRenderPass pass,Target& target,uint32_t w,uint32_t h,const VkClearValue& clear) {
        VkRenderPassBeginInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};info.renderPass=pass;info.framebuffer=target.fb;
        info.renderArea.extent={w,h};info.clearValueCount=1;info.pClearValues=&clear;
        vkCmdBeginRenderPass(cmd,&info,VK_SUBPASS_CONTENTS_INLINE);
        VkViewport viewport{0,0,float(w),float(h),0,1};VkRect2D rect{{0,0},{w,h}};
        vkCmdSetViewport(cmd,0,1,&viewport);vkCmdSetScissor(cmd,0,1,&rect);
    }
};
SpriteBloom2D::SpriteBloom2D():m_Impl(std::make_unique<Impl>()){}
SpriteBloom2D::~SpriteBloom2D()=default;
SpriteBloom2D& SpriteBloom2D::GetInstance(){static SpriteBloom2D instance;return instance;}
void SpriteBloom2D::SetEnabled(bool enabled){m_Impl->enabled=enabled&&!m_Impl->failed;if(!enabled)m_Impl->active=false;}
bool SpriteBloom2D::IsEnabled()const{return m_Impl->enabled;}
bool SpriteBloom2D::IsActive()const{return m_Impl->active;}
void SpriteBloom2D::SetIntensity(float value){if(std::isfinite(value))m_Impl->intensity=std::clamp(value,0.f,2.f);}
float SpriteBloom2D::GetIntensity()const{return m_Impl->intensity;}
bool SpriteBloom2D::RecordWorld(VkCommandBuffer cmd,uint32_t w,uint32_t h,Renderer2D& renderer,const RenderWorld& world){
    auto& s=*m_Impl;s.active=false;if(!s.enabled||!s.Ensure(w,h))return false;
    s.slot=GetCurrentFrameIndex();if(s.slot>=s.frames.size())return false;auto& f=*s.frames[s.slot];
    VkClearValue linearClear=g_MainWindowData.ClearValue;
    for(int i=0;i<3;++i){const float v=std::max(0.f,linearClear.color.float32[i]);linearClear.color.float32[i]=v<=.04045f?v/12.92f:std::pow((v+.055f)/1.055f,2.4f);}
    s.Begin(cmd,s.sourcePass,f.source,w,h,linearClear);
    renderer.SetLinearTargetActive(true);
    UI::Canvas2D::GetInstance().RenderWorld(renderer,cmd,world);
    renderer.SetLinearTargetActive(false);vkCmdEndRenderPass(cmd);
    VkClearValue clear{};
    for(int level=0;level<4;++level){
        const auto bw=std::max(1u,w>>(level+1)),bh=std::max(1u,h>>(level+1));
        s.Begin(cmd,s.blurPass,f.down[level],bw,bh,clear);f.downsample[level].Render(cmd,bw,bh);vkCmdEndRenderPass(cmd);
    }
    for(int level=2;level>=0;--level){
        const auto bw=std::max(1u,w>>(level+1)),bh=std::max(1u,h>>(level+1));
        s.Begin(cmd,s.blurPass,f.up[level],bw,bh,clear);f.upsample[level].Render(cmd,bw,bh);vkCmdEndRenderPass(cmd);
    }
    s.active=true;return true;
}
void SpriteBloom2D::Composite(VkCommandBuffer cmd,uint32_t w,uint32_t h){
    if(!m_Impl->active)return;PostProcessQuad::PushData push{};const auto format=m_Impl->format;
    const bool srgb=format==VK_FORMAT_R8G8B8A8_SRGB||format==VK_FORMAT_B8G8R8A8_SRGB;
    push.parameters[0]={m_Impl->intensity,srgb?1.f:0.f,0,0};
    m_Impl->frames[m_Impl->slot]->composite.Render(cmd,w,h,&push);
}
void SpriteBloom2D::Cleanup(){if(g_Device&&m_Impl){vkDeviceWaitIdle(g_Device);m_Impl->Release();m_Impl->enabled=false;m_Impl->failed=false;}}
