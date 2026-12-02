#include "Rendering/SpriteCapture2D.h"
#include "Rendering/Renderer2D.h"
#include "Core/VulkanContext.h"
#include "Core/VulkanManager.h"
#include "Core/VulkanPresentation.h"
#include "Core/Log.h"
#include <vector>
struct SpriteCapture2D::Impl {
    struct Frame {VulkanImage image;VkFramebuffer framebuffer{};};
    std::vector<std::unique_ptr<Frame>> frames;
    struct Pass {VkRenderPass handle{};~Pass(){if(g_Device&&handle)vkDestroyRenderPass(g_Device,handle,g_Allocator);}};
    std::shared_ptr<Pass> sharedPass;
    VkRenderPass pass{};uint32_t width=0,height=0,slot=0;bool recording=false;
    void Release(){
        for(auto& f:frames){if(f->framebuffer)vkDestroyFramebuffer(g_Device,f->framebuffer,g_Allocator);f->image.Cleanup();}
        frames.clear();sharedPass.reset();
        pass={};width=height=0;recording=false;
    }
    bool Ensure(uint32_t w,uint32_t h){
        auto slots=uint32_t(g_MainWindowData.ImageCount);
        if(!w||!h||!slots)return false;
        if(pass&&width==w&&height==h&&frames.size()==slots)return true;
        if(Core::WaitForDeviceIdle(g_Device)!=VK_SUCCESS)return false;
        Release();
        static std::weak_ptr<Pass> cachedPass;
        sharedPass=cachedPass.lock();
        if(!sharedPass){sharedPass=std::make_shared<Pass>();cachedPass=sharedPass;}
        VkAttachmentDescription a{};a.format=VK_FORMAT_R8G8B8A8_UNORM;a.samples=VK_SAMPLE_COUNT_1_BIT;
        a.loadOp=VK_ATTACHMENT_LOAD_OP_CLEAR;a.storeOp=VK_ATTACHMENT_STORE_OP_STORE;
        a.stencilLoadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE;a.stencilStoreOp=VK_ATTACHMENT_STORE_OP_DONT_CARE;
        a.initialLayout=VK_IMAGE_LAYOUT_UNDEFINED;a.finalLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        VkAttachmentReference color{0,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription sub{};sub.pipelineBindPoint=VK_PIPELINE_BIND_POINT_GRAPHICS;sub.colorAttachmentCount=1;sub.pColorAttachments=&color;
        VkSubpassDependency deps[2]{};
        deps[0]={VK_SUBPASS_EXTERNAL,0,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,VK_ACCESS_SHADER_READ_BIT,VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,0};
        deps[1]={0,VK_SUBPASS_EXTERNAL,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT,0};
        VkRenderPassCreateInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};rp.attachmentCount=1;rp.pAttachments=&a;rp.subpassCount=1;rp.pSubpasses=&sub;rp.dependencyCount=2;rp.pDependencies=deps;
        if(!sharedPass->handle&&vkCreateRenderPass(g_Device,&rp,g_Allocator,&sharedPass->handle)!=VK_SUCCESS)return false;
        pass=sharedPass->handle;
        for(uint32_t i=0;i<slots;++i){
            auto f=std::make_unique<Frame>();frames.push_back(std::move(f));auto& t=*frames.back();
            if(!t.image.Create(w,h,a.format,VK_IMAGE_TILING_OPTIMAL,VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_SAMPLED_BIT,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)||!t.image.CreateView(a.format,VK_IMAGE_ASPECT_COLOR_BIT)){Release();return false;}
            const auto view=t.image.GetView();VkFramebufferCreateInfo fb{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};fb.renderPass=pass;fb.attachmentCount=1;fb.pAttachments=&view;fb.width=w;fb.height=h;fb.layers=1;
            if(vkCreateFramebuffer(g_Device,&fb,g_Allocator,&t.framebuffer)!=VK_SUCCESS){Release();return false;}
        }
        width=w;height=h;return true;
    }
};
SpriteCapture2D::SpriteCapture2D():impl(std::make_unique<Impl>()){}
SpriteCapture2D::~SpriteCapture2D(){Cleanup();}
bool SpriteCapture2D::Begin(VkCommandBuffer cmd,Renderer2D& r,uint32_t w,uint32_t h,const glm::mat4& vp,glm::vec4 clear){
    return BeginWithMaterials(cmd,r,w,h,vp,1u,clear);
}
bool SpriteCapture2D::BeginWithMaterials(VkCommandBuffer cmd,Renderer2D& r,uint32_t w,uint32_t h,const glm::mat4& vp,uint32_t shaderModes,glm::vec4 clear){
    if(!shaderModes||(shaderModes&~5u)||!g_Device||!cmd||impl->recording||!impl->Ensure(w,h)||!r.PrepareColorTarget(impl->pass,shaderModes,false))return false;
    impl->slot=GetCurrentFrameIndex();if(impl->slot>=impl->frames.size())return false;
    VkClearValue value{};for(int i=0;i<4;++i)value.color.float32[i]=clear[i];
    VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};begin.renderPass=impl->pass;begin.framebuffer=impl->frames[impl->slot]->framebuffer;begin.renderArea.extent={w,h};begin.clearValueCount=1;begin.pClearValues=&value;
    vkCmdBeginRenderPass(cmd,&begin,VK_SUBPASS_CONTENTS_INLINE);
    VkViewport viewport{0,0,float(w),float(h),0,1};VkRect2D scissor{{0,0},{w,h}};
    vkCmdSetViewport(cmd,0,1,&viewport);vkCmdSetScissor(cmd,0,1,&scissor);
    r.SetColorTargetActive(true);r.BeginFrame(cmd,vp,w,h,true);impl->recording=true;return true;
}
void SpriteCapture2D::End(VkCommandBuffer cmd,Renderer2D& r){if(!impl->recording)return;r.Flush();r.SetColorTargetActive(false);vkCmdEndRenderPass(cmd);impl->recording=false;}
VkImageView SpriteCapture2D::GetView()const{return impl->slot<impl->frames.size()?impl->frames[impl->slot]->image.GetView():VK_NULL_HANDLE;}
VkRenderPass SpriteCapture2D::GetRenderPass()const{return impl->pass;}
void SpriteCapture2D::Cleanup(){if(g_Device){Core::WaitForDeviceIdle(g_Device);impl->Release();}}
