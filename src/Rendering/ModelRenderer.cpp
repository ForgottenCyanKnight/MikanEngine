#include "ModelRenderer.h"
#include "ModelRendererInternals.h"
#include "Core/RenderGlobals.h"
#include "Rendering/MaterialEffects.h"
namespace {float s_materialEffectTime=0;bool s_projectedMaterialWorldAnchored=false;}
void SetMaterialEffectTime(float value){s_materialEffectTime=value;}
void SetProjectedMaterialWorldAnchored(bool value){s_projectedMaterialWorldAnchored=value;}
#include <cstdlib>

// -1 = 未设（无 glTF factor）→ model.frag 用实例 materialData（材质组件）或引擎默认
// forceDoubleSided 是当前绘制管线的 ECS 双面开关；不能只依赖 sm.doubleSided，
// 因为编辑器创建的普通平面也可以通过 RenderComponent 单独开启双面渲染。
void PushSubMeshMaterialParams(VkCommandBuffer cmd, VkPipelineLayout layout,
                               const SubMeshRenderData& sm, bool forceDoubleSided) {
    if(sm.authoredSurface[1].w<-.5f){
        auto parameters=sm.authoredSurface;parameters[0].w=s_materialEffectTime;
        if(parameters[1].w> -2.5f)parameters[1].w=s_projectedMaterialWorldAnchored?-2.f:-1.f;else if(parameters[1].w< -4.5f)parameters[1].w=s_projectedMaterialWorldAnchored?-6.f:-5.f;
        vkCmdPushConstants(cmd,layout,VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT,0,64,&parameters);
        return;
    }
    glm::vec4 mat(sm.metallic >= 0.0f ? sm.metallic : -1.0f,
                  sm.roughness >= 0.0f ? sm.roughness : -1.0f,
                  sm.aoTextureValid ? -2.f-std::clamp(sm.aoStrength,0.f,1.f) : sm.ao, sm.mrValid);
    vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 16, &mat);
    static const bool hybrid=[](){const char* v=std::getenv("MIKAN_HWRT_HYBRID");const char* p=std::getenv("MIKAN_GPU_PROFILE");return v&&v[0]=='1'&&p&&p[0]=='1';}();
    glm::vec4 base=sm.baseColorFactor;
    if(hybrid){
        auto manuallyDecode=[](const std::string& path){
            const auto* texture=g_TexturePool?g_TexturePool->GetTexture(path):nullptr;
            if(!texture)return false;
            switch(texture->format){
                case VK_FORMAT_R8G8B8A8_SRGB:case VK_FORMAT_B8G8R8A8_SRGB:
                case VK_FORMAT_BC1_RGB_SRGB_BLOCK:case VK_FORMAT_BC1_RGBA_SRGB_BLOCK:
                case VK_FORMAT_BC2_SRGB_BLOCK:case VK_FORMAT_BC3_SRGB_BLOCK:
                case VK_FORMAT_BC7_SRGB_BLOCK:case VK_FORMAT_ASTC_4x4_SRGB_BLOCK:return false;
                default:return true;
            }
        };
        base.a=-1.0f-float((manuallyDecode(sm.diffuseTexturePath)?1u:0u)|(manuallyDecode(sm.emissiveTexturePath)?2u:0u));
    }
    vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 32, 16, &base);
    vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 48, 16, &sm.emissiveFactor);
    glm::vec4 alpha(sm.alphaCutoff, (float)sm.alphaMode,
                    (forceDoubleSided || sm.doubleSided) ? 1.0f : 0.0f,
                    sm.diffuseTransmissionFactor);   // z=doubleSided，w=显式漫反射透射系数
    vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 16, 16, &alpha);
}

void ModelRenderer::Render(VkCommandBuffer commandBuffer, const glm::mat4& view, const glm::mat4& proj)
{
    (void)commandBuffer;
    (void)view;
    (void)proj;
}

// Frame constants are indexed dynamically, so every view/batch retains its own
// immutable snapshot until the swapchain fence permits that frame slot reuse.
#include "VulkanManager.h"
#include "Core/Log.h"
#include <cstring>
namespace {
VulkanBuffer s_modelFrames;
VkDeviceSize s_modelFrameStride = 0;
uint64_t s_modelFrameSerial = UINT64_MAX;
uint32_t s_modelFrameCursor = 0, s_modelFrameOffset = 0;
constexpr uint32_t kModelFramesPerSlot = 4096;
}
namespace ModelRendererDetail {
VkBuffer GetModelFrameBuffer() {
    if (s_modelFrames.GetBuffer()) return s_modelFrames.GetBuffer();
    VkPhysicalDeviceProperties props{};vkGetPhysicalDeviceProperties(g_PhysicalDevice,&props);
    const VkDeviceSize alignment=std::max<VkDeviceSize>(16,props.limits.minUniformBufferOffsetAlignment);
    s_modelFrameStride=(sizeof(ModelUniformData)+alignment-1)/alignment*alignment;
    if (!s_modelFrames.Create(s_modelFrameStride*kModelFramesPerSlot*ModelRenderData::MAX_FRAMES_IN_FLIGHT,
        VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))return VK_NULL_HANDLE;
    s_modelFrames.Map();
    return s_modelFrames.GetMappedPtr()?s_modelFrames.GetBuffer():VK_NULL_HANDLE;
}
bool UploadModelFrame(const ModelUniformData& frame) {
    static_assert(sizeof(ModelUniformData)==160);
    if (!GetModelFrameBuffer())return false;
    if(s_modelFrameSerial!=GetCurrentFrameSerial()){s_modelFrameSerial=GetCurrentFrameSerial();s_modelFrameCursor=0;}
    if(s_modelFrameCursor==kModelFramesPerSlot){LOGE("[ModelRenderer] frame uniform arena exhausted; refusing to overwrite submitted draws");return false;}
    const uint32_t slot=GetCurrentFrameIndex()%ModelRenderData::MAX_FRAMES_IN_FLIGHT;
    s_modelFrameOffset=uint32_t((slot*kModelFramesPerSlot+s_modelFrameCursor++)*s_modelFrameStride);
    std::memcpy(static_cast<char*>(s_modelFrames.GetMappedPtr())+s_modelFrameOffset,&frame,sizeof(frame));
    return true;
}
void BindModelDescriptorSets(VkCommandBuffer cmd,VkPipelineLayout layout,uint32_t count,const VkDescriptorSet* sets) {
    const uint32_t offsets[]={g_BoneDynamicOffset,s_modelFrameOffset};
    vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,layout,0,count,sets,2,offsets);
}
void ReleaseModelFrameUniforms(){s_modelFrames.Cleanup();s_modelFrameStride=0;s_modelFrameSerial=UINT64_MAX;s_modelFrameCursor=s_modelFrameOffset=0;}
}
