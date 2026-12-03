#include "Core/ImageIO.h"
#include "Core/AssetIO.h"
#include <cstdlib>
#include "TexturePool.h"
#include "EngineGlobal.h"
#include "Core/EngineConfig.h"
#include "Core/ProjectManager.h"
#include "Core/Log.h"
#include "Rendering/DdsDecoder.h"
#include "Rendering/HeightmapLoader.h"
#include <cctype>
#include <fstream>
#include <sstream>
#include <algorithm>
#include <cstring>
#include <cmath>
#include <glm/glm.hpp>

#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_iostream.h>
#include <SDL3/SDL_surface.h>
#include <SDL3_image/SDL_image.h>
#include <vulkan/vulkan.h>
#include <ktx.h>
#include <ktxvulkan.h>

// ④ VMA：声明 + 实现（实现仅在本 TU 展开）
// VMA_VULKAN_VERSION 必须显式钉在 1.0：vulkan 头是 1.4 时 VMA 自动启用 1.4
// 代码路径，但引擎 VkInstance 按 1.0 创建，1.1+ 函数指针拿不到，会留下空指针
// 调用（实测 0xC0000005 at 0）。1.0 模式下 VMA 仅做子分配（无 dedicated
// allocation 优化）——这正符合本项目把 VkDeviceMemory 数量降到个位数的目标。
// 1.0 钉死后 1.1+ 符号全部从代码中剔除，可安全使用静态绑定（导入库为 1.0 版）。
#define VMA_VULKAN_VERSION 1000000
#define VMA_STATIC_VULKAN_FUNCTIONS 1
#define VMA_DYNAMIC_VULKAN_FUNCTIONS 0
#include "vma/vk_mem_alloc.h"
#define VMA_IMPLEMENTATION
#include "vma/vk_mem_alloc.h"
#ifdef _WIN32
#include <windows.h>
#endif
#include <array>
#include <cstring>
#include <algorithm>
#include <cmath>

static SDL_Surface* LoadAssetImage(const char* path) {
    return Core::ImageIO::Load(path);
}

#ifdef _WIN32
struct KtxRuntime {
    HMODULE module = nullptr;
    decltype(&ktxTexture2_CreateFromNamedFile) CreateFromNamedFile = nullptr;
    decltype(&ktxTexture2_NeedsTranscoding) NeedsTranscoding = nullptr;
    decltype(&ktxTexture2_TranscodeBasis) TranscodeBasis = nullptr;
    decltype(&ktxTexture2_Destroy) Destroy = nullptr;
    decltype(&ktxErrorString) ErrorString = nullptr;
    decltype(&ktxTexture_GetRowPitch) GetRowPitch = nullptr;

    bool Init() {
        if (module) return true;
        module = LoadLibraryA("ktx.dll");
        if (!module) { LOGE("[TexturePool] ktx.dll not found"); return false; }
        CreateFromNamedFile = (decltype(CreateFromNamedFile))GetProcAddress(module, "ktxTexture2_CreateFromNamedFile");
        NeedsTranscoding = (decltype(NeedsTranscoding))GetProcAddress(module, "ktxTexture2_NeedsTranscoding");
        TranscodeBasis = (decltype(TranscodeBasis))GetProcAddress(module, "ktxTexture2_TranscodeBasis");
        Destroy = (decltype(Destroy))GetProcAddress(module, "ktxTexture2_Destroy");
        ErrorString = (decltype(ErrorString))GetProcAddress(module, "ktxErrorString");
        GetRowPitch = (decltype(GetRowPitch))GetProcAddress(module, "ktxTexture_GetRowPitch");
        // ④ ktxVulkanDeviceInfo/ktxTexture2_VkUpload 已弃用：改为自研 VMA 上传
        if (!CreateFromNamedFile || !NeedsTranscoding || !TranscodeBasis || !Destroy || !ErrorString || !GetRowPitch) {
            LOGE("[TexturePool] ktx.dll symbol resolution failed");
            return false;
        }
        return true;
    }
};
static KtxRuntime g_ktx;
#endif

// ④ VMA 接管全部设备内存分配后，FindMemoryType 不再需要（选型交给 VMA）。

// ④ VMA 暂存缓冲 RAII 包装：任何提前 return 都自动 vmaDestroyBuffer，
// 修复旧路径各失败分支的手工释放（部分分支原本会泄漏 staging）。
struct VmaStagingBuffer {
    TexturePool* pool = nullptr;
    VkBuffer buffer = VK_NULL_HANDLE;
    VmaAllocation allocation = nullptr;
    void* mapped = nullptr;

    bool Create(TexturePool* owner, VkDeviceSize size) {
        pool = owner;
        return owner->CreateStagingBufferVMA(size, buffer, allocation, mapped);
    }
    ~VmaStagingBuffer() {
        if (pool != nullptr && allocation != nullptr) {
            vmaDestroyBuffer(pool->GetVmaAllocator(), buffer, allocation);
        }
    }
};

static std::vector<char> ReadFile(const std::string& filename)
{
    std::string fullPath = EngineConfig::ResolvePlatformPath(filename);

    SDL_IOStream* io = Core::AssetIO::OpenFile(fullPath.c_str(), "rb");
    if (io == nullptr) {
        LOGE("Failed to open file: %s (SDL Error: %s)", fullPath.c_str(), SDL_GetError());
        return {};
    }

    Sint64 fileSize = SDL_GetIOSize(io);
    if (fileSize <= 0) {
        SDL_CloseIO(io);
        return {};
    }

    std::vector<char> buffer((size_t)fileSize);
    if (SDL_ReadIO(io, buffer.data(), (size_t)fileSize) != (size_t)fileSize) {
        SDL_CloseIO(io);
        return {};
    }

    SDL_CloseIO(io);
    return buffer;
}

TexturePool::TexturePool(VkDevice device, VkPhysicalDevice physicalDevice, VkCommandPool commandPool, VkQueue queue, VkAllocationCallbacks* allocator)
    : m_Device(device), m_PhysicalDevice(physicalDevice), m_CommandPool(commandPool), m_Queue(queue), m_Allocator(allocator), m_DescriptorPool(VK_NULL_HANDLE)
{
    // ④ 创建 VMA 子分配器：钉死 1.0 代码路径 + 静态绑定（见文件头注释）
    VmaAllocatorCreateInfo vmaInfo = {};
    vmaInfo.physicalDevice = physicalDevice;
    vmaInfo.device = device;
    if (vmaCreateAllocator(&vmaInfo, &m_Vma) != VK_SUCCESS) {
        LOGE("[TexturePool] vmaCreateAllocator failed!");
        m_Vma = nullptr;
    }

    // 创建描述符池
    VkDescriptorPoolSize poolSize = {};
    poolSize.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    poolSize.descriptorCount = 100; // 足够容纳多个纹理

    VkDescriptorPoolCreateInfo poolInfo = {};
    poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    poolInfo.poolSizeCount = 1;
    poolInfo.pPoolSizes = &poolSize;
    poolInfo.maxSets = 100;

    VkResult err = vkCreateDescriptorPool(m_Device, &poolInfo, m_Allocator, &m_DescriptorPool);
    if (err != VK_SUCCESS) {
        LOGE("Failed to create descriptor pool!");
    }

    // 初始化采样器池
    InitializeSamplerPool();
}

TexturePool::~TexturePool()
{
    Cleanup();
}

std::atomic<uint32_t> g_textureLoadGeneration{0};

bool TexturePool::CreateImageVMA(const VkImageCreateInfo& ci, VkImage& outImage, VmaAllocation& outAllocation)
{
    VmaAllocationCreateInfo allocCreateInfo = {};
    allocCreateInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    if (std::getenv("MIKAN_TEXTURE_DEDICATED")) allocCreateInfo.flags |= VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
    if (vmaCreateImage(m_Vma, &ci, &allocCreateInfo, &outImage, &outAllocation, nullptr) != VK_SUCCESS) {
        LOGE("[TexturePool] vmaCreateImage failed (%ux%u fmt=%d layers=%u mips=%u)",
             ci.extent.width, ci.extent.height, (int)ci.format, ci.arrayLayers, ci.mipLevels);
        return false;
    }
    LOGD("[TexturePool] VMA image created %ux%u fmt=%d mips=%u layers=%u",
         ci.extent.width, ci.extent.height, (int)ci.format, ci.mipLevels, ci.arrayLayers);
    return true;
}

bool TexturePool::CreateStagingBufferVMA(VkDeviceSize size, VkBuffer& outBuffer, VmaAllocation& outAllocation, void*& outMapped)
{
    VkBufferCreateInfo bufferInfo = {};
    bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufferInfo.size = size;
    bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

    VmaAllocationCreateInfo allocCreateInfo = {};
    allocCreateInfo.usage = VMA_MEMORY_USAGE_AUTO;
    allocCreateInfo.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT
                          | VMA_ALLOCATION_CREATE_MAPPED_BIT;   // 持久映射，免 map/unmap

    if (std::getenv("MIKAN_TEXTURE_DEDICATED")) allocCreateInfo.flags |= VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
    VmaAllocationInfo outInfo = {};
    if (vmaCreateBuffer(m_Vma, &bufferInfo, &allocCreateInfo, &outBuffer, &outAllocation, &outInfo) != VK_SUCCESS) {
        LOGE("[TexturePool] vmaCreateBuffer staging failed (size=%llu)", (unsigned long long)size);
        return false;
    }
    outMapped = outInfo.pMappedData;
    return true;
}

void TexturePool::DestroyImageVMA(VkImage image, VmaAllocation allocation)
{
    if (allocation != nullptr) {
        vmaDestroyImage(m_Vma, image, allocation);
    }
    // allocation == nullptr：外部纹理（RegisterExternalTexture），image 所有权在别处，
    // 仅调用方负责销毁 imageView；这里绝不 vkDestroyImage。
}

bool TexturePool::CreateTextureImage(uint32_t width, uint32_t height, VkFormat format, uint32_t mipLevels, VkImage& image, VmaAllocation& allocation)
{
    VkImageCreateInfo imageInfo = {};
    imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    imageInfo.imageType = VK_IMAGE_TYPE_2D;
    imageInfo.extent.width = width;
    imageInfo.extent.height = height;
    imageInfo.extent.depth = 1;
    imageInfo.mipLevels = mipLevels;
imageInfo.arrayLayers = 1;
    imageInfo.format = format;
    imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
imageInfo.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;

    return CreateImageVMA(imageInfo, image, allocation);
}

bool TexturePool::CreateImageView(VkImage image, VkFormat format, VkImageAspectFlags aspectFlags, bool isCubemap, uint32_t mipLevels, VkImageView& view)
{
    VkImageViewCreateInfo viewInfo = {};
    viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    viewInfo.image = image;
    viewInfo.viewType = isCubemap ? VK_IMAGE_VIEW_TYPE_CUBE : VK_IMAGE_VIEW_TYPE_2D;
    viewInfo.format = format;
    viewInfo.subresourceRange.aspectMask = aspectFlags;
    viewInfo.subresourceRange.baseMipLevel = 0;
    viewInfo.subresourceRange.levelCount = mipLevels;   // 全部 mip 级（sampler mip 过滤需要）
    viewInfo.subresourceRange.baseArrayLayer = 0;
    viewInfo.subresourceRange.layerCount = isCubemap ? 6 : 1;

    VkResult err = vkCreateImageView(m_Device, &viewInfo, m_Allocator, &view);
    if (err != VK_SUCCESS) {
        LOGE("Failed to create image view");
        return false;
    }
    return true;
}

bool TexturePool::CreateSampler(VkFilter magFilter, VkFilter minFilter, VkSamplerAddressMode addressMode, VkSampler& sampler, bool enableMipmap, float mipLodBias)
{
    VkSamplerCreateInfo samplerInfo = {};
    samplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    samplerInfo.magFilter = magFilter;
    samplerInfo.minFilter = minFilter;
    samplerInfo.addressModeU = addressMode;
    samplerInfo.addressModeV = addressMode;
    samplerInfo.addressModeW = addressMode;
    
    // 
if (magFilter == VK_FILTER_NEAREST && minFilter == VK_FILTER_NEAREST) {
    // 
samplerInfo.anisotropyEnable = VK_FALSE;
        samplerInfo.maxAnisotropy = 1.0f;
    } else {
    // 
VkPhysicalDeviceProperties deviceProperties;
        vkGetPhysicalDeviceProperties(m_PhysicalDevice, &deviceProperties);
        VkPhysicalDeviceFeatures deviceFeatures{};
        vkGetPhysicalDeviceFeatures(m_PhysicalDevice, &deviceFeatures);
        float maxAnisotropy = deviceProperties.limits.maxSamplerAnisotropy;
        
    // 
if (deviceFeatures.samplerAnisotropy && maxAnisotropy > 1.0f) {
            samplerInfo.anisotropyEnable = VK_TRUE;
            samplerInfo.maxAnisotropy = maxAnisotropy;
        } else {
            samplerInfo.anisotropyEnable = VK_FALSE;
            samplerInfo.maxAnisotropy = 1.0f;
        }
    }
    
    samplerInfo.borderColor = VK_BORDER_COLOR_INT_OPAQUE_WHITE;
    samplerInfo.unnormalizedCoordinates = VK_FALSE;
    samplerInfo.compareEnable = VK_FALSE;
    // → textureLod 的 lod 恒被 clamp 到 mip0 → 粗糙反射永远采清晰 mip0（用户：粗糙金属还能看到清晰天空）
    if (enableMipmap) {
        samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        samplerInfo.minLod = 0.0f;
        samplerInfo.maxLod = VK_LOD_CLAMP_NONE;
        samplerInfo.mipLodBias = mipLodBias;
    } else {
        samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        samplerInfo.maxLod = 0.0f;
    }
    samplerInfo.compareOp = VK_COMPARE_OP_ALWAYS;
samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    samplerInfo.mipLodBias = mipLodBias;
samplerInfo.minLod = 0.0f;
samplerInfo.maxLod = enableMipmap ? VK_LOD_CLAMP_NONE : 0.0f;

    VkResult err = vkCreateSampler(m_Device, &samplerInfo, m_Allocator, &sampler);
    if (err != VK_SUCCESS) {
        LOGE("Failed to create sampler");
        return false;
    }
    return true;
}

bool TexturePool::InitializeSamplerPool()
{
    // 创建所有预定义的采样器
    CreateSampler(VK_FILTER_LINEAR, VK_FILTER_LINEAR, VK_SAMPLER_ADDRESS_MODE_REPEAT, m_SamplerPool[SamplerType::Linear], true, g_ModelMipLodBias);   // 模型 mip：负 LOD 偏置拉长过渡距离
    CreateSampler(VK_FILTER_LINEAR, VK_FILTER_LINEAR, VK_SAMPLER_ADDRESS_MODE_REPEAT, m_SamplerPool[SamplerType::LinearNoMip], false);   // 模型 mip 开关：maxLod=0 强制 level0
    CreateSampler(VK_FILTER_NEAREST, VK_FILTER_NEAREST, VK_SAMPLER_ADDRESS_MODE_REPEAT, m_SamplerPool[SamplerType::Nearest]);
    CreateSampler(VK_FILTER_LINEAR, VK_FILTER_LINEAR, VK_SAMPLER_ADDRESS_MODE_REPEAT, m_SamplerPool[SamplerType::LinearRepeat]);
    CreateSampler(VK_FILTER_NEAREST, VK_FILTER_NEAREST, VK_SAMPLER_ADDRESS_MODE_REPEAT, m_SamplerPool[SamplerType::NearestRepeat]);
    CreateSampler(VK_FILTER_LINEAR, VK_FILTER_LINEAR, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, m_SamplerPool[SamplerType::LinearClamp], true, g_ModelMipLodBias);   // 模型纹理默认（CLAMP 消除接缝黑线 + LOD 偏置）
    CreateSampler(VK_FILTER_NEAREST, VK_FILTER_NEAREST, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, m_SamplerPool[SamplerType::NearestClamp]);
    
    // Environment prefilter levels encode physical roughness. Material LOD bias
    // or anisotropy would change the authored convolution at a given roughness.
    {
        VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        info.magFilter=info.minFilter=VK_FILTER_LINEAR;info.mipmapMode=VK_SAMPLER_MIPMAP_MODE_LINEAR;
        info.addressModeU=info.addressModeV=info.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        info.maxLod=VK_LOD_CLAMP_NONE;info.maxAnisotropy=1;info.borderColor=VK_BORDER_COLOR_INT_OPAQUE_WHITE;
        if(vkCreateSampler(m_Device,&info,m_Allocator,&m_SamplerPool[SamplerType::LinearEnvironment])!=VK_SUCCESS){
            LOGE("[TexturePool] Cannot create unbiased environment sampler");return false;
        }
        info.maxLod=0;
        if(vkCreateSampler(m_Device,&info,m_Allocator,&m_SamplerPool[SamplerType::LinearEnvironmentNoMip])!=VK_SUCCESS){
            LOGE("[TexturePool] Cannot create unbiased environment LUT sampler");return false;
        }
    }

    // compareOp=GREATER：采样结果 = (d > ref) ? 1 : 0 ——与 shader 手动比较语义（d + bias > currentDepth ⟺ d > currentDepth - bias）一致
    {
        VkSamplerCreateInfo info = {};
        info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        info.magFilter = VK_FILTER_LINEAR;
        info.minFilter = VK_FILTER_LINEAR;
        info.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        info.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        info.maxLod = 0.0f;   // 阴影图无 mip 链（单 level）
        info.compareEnable = VK_TRUE;
        // 需求：d > currentDepth - bias → 亮（ref = currentDepth - bias，sampled = d）→ ref < sampled → 必须 VK_COMPARE_OP_LESS
        // （误用 GREATER = ref > sampled → 比较反转 → 阴影区全白）
        info.compareOp = VK_COMPARE_OP_LESS;
        info.borderColor = VK_BORDER_COLOR_INT_OPAQUE_WHITE;
        info.unnormalizedCoordinates = VK_FALSE;
        info.anisotropyEnable = VK_FALSE;
        info.maxAnisotropy = 1.0f;
        VkResult err = vkCreateSampler(m_Device, &info, m_Allocator, &m_SamplerPool[SamplerType::ShadowCompare]);
        if (err != VK_SUCCESS) {
            LOGE("Failed to create shadow compare sampler");
            m_SamplerPool[SamplerType::ShadowCompare] = VK_NULL_HANDLE;
        }
    }
    
    return true;
}

void TexturePool::CleanupSamplerPool()
{
    for (auto& pair : m_SamplerPool) {
        if (pair.second != VK_NULL_HANDLE) {
            vkDestroySampler(m_Device, pair.second, m_Allocator);
        }
    }
    m_SamplerPool.clear();
}

bool TexturePool::TransitionImageLayout(VkImage image, VkFormat format, VkImageLayout oldLayout, VkImageLayout newLayout)
{
    VkCommandBuffer commandBuffer;
    VkCommandBufferAllocateInfo allocInfo = {};
    allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocInfo.commandPool = m_CommandPool;
    allocInfo.commandBufferCount = 1;

    VkResult err = vkAllocateCommandBuffers(m_Device, &allocInfo, &commandBuffer);
    if (err != VK_SUCCESS) {
        return false;
    }

    VkCommandBufferBeginInfo beginInfo = {};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(commandBuffer, &beginInfo);

    VkImageMemoryBarrier barrier = {};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = oldLayout;
    barrier.newLayout = newLayout;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.baseMipLevel = 0;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.baseArrayLayer = 0;
    barrier.subresourceRange.layerCount = 1;

    VkPipelineStageFlags sourceStage;
    VkPipelineStageFlags destinationStage;

    if (oldLayout == VK_IMAGE_LAYOUT_UNDEFINED && newLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL) {
        barrier.srcAccessMask = 0;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        sourceStage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
        destinationStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    } else if (oldLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL && newLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        sourceStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        // A heightmap is sampled by terrain vertex shaders; keeping fragment
        // visibility as well preserves the existing material texture path.
        destinationStage = VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
                           VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    } else if (oldLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL && newLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL) {
        // 已采样纹理的重新上传（局部回写/热重载）：先交回传输用途再拷贝。
        barrier.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        sourceStage = VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
                      VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        destinationStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    } else {
        // 这里曾经是静默 return false，导致调用方以为"转换成功/上传成功"其实什么都没做。
        // 保持响亮失败：不支持的布局组合必须能在日志里被看见。
        LOGE("[TexturePool] TransitionImageLayout: unsupported transition %d -> %d",
             static_cast<int>(oldLayout), static_cast<int>(newLayout));
        return false;
    }

    vkCmdPipelineBarrier(commandBuffer, sourceStage, destinationStage, 0, 0, nullptr, 0, nullptr, 1, &barrier);

    vkEndCommandBuffer(commandBuffer);

    VkSubmitInfo submitInfo = {};
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &commandBuffer;

    vkQueueSubmit(m_Queue, 1, &submitInfo, VK_NULL_HANDLE);
    vkQueueWaitIdle(m_Queue);

    vkFreeCommandBuffers(m_Device, m_CommandPool, 1, &commandBuffer);
    return true;
}

static void ProjectSHFromFaces(const std::vector<float>& faces, uint32_t fs, float sh[27]);

bool TexturePool::LoadCubemapFromFaces(const std::string& name, const std::string& basePath, bool srgb)
{
    try {
    if (m_Textures.find(name) != m_Textures.end()) {
        m_Textures[name].refCount++;
        return true;
    }
    const std::array<std::string, 6> faceNames={"right.jpg","left.jpg","top.jpg","bottom.jpg","front.jpg","back.jpg"};
    int width=0,height=0;uint32_t shSize=0;
    std::vector<unsigned char> allPixels;
    std::vector<float> shFaces;
    float decode[256];
    for(int i=0;i<256;++i){const float c=i/255.f;decode[i]=!srgb?c:(c<=.04045f?c/12.92f:std::pow((c+.055f)/1.055f,2.4f));}
    for(uint32_t face=0;face<6;++face){
        const auto path=EngineConfig::ResolvePlatformPath(basePath+"/"+faceNames[face]);
        SDL_Surface* original=LoadAssetImage(path.c_str());
        if(!original){LOGE("[TexturePool] Missing cubemap face: %s",path.c_str());return false;}
        SDL_Surface* surface=SDL_ConvertSurface(original,SDL_PIXELFORMAT_RGBA32);SDL_DestroySurface(original);
        if(!surface){LOGE("[TexturePool] Cannot convert cubemap face: %s",path.c_str());return false;}
        if(!width){width=surface->w;height=surface->h;shSize=std::min(64,width);
            allPixels.resize(size_t(width)*height*6*4);shFaces.resize(size_t(shSize)*shSize*6*3);}
        if(width<=0||height!=width||surface->w!=width||surface->h!=height){
            LOGE("[TexturePool] Cubemap requires six matching square faces: %s",path.c_str());SDL_DestroySurface(surface);return false;}
        const auto* pixels=static_cast<const unsigned char*>(surface->pixels);
        for(int y=0;y<height;++y)std::memcpy(allPixels.data()+(size_t(face)*height+y)*width*4,pixels+size_t(y)*surface->pitch,size_t(width)*4);
        // SH only needs a small angular quadrature; avoid a second full-resolution
        // float copy of mobile six-face skyboxes (2048 faces would cost 288 MiB).
        for(uint32_t y=0;y<shSize;++y)for(uint32_t x=0;x<shSize;++x){
            const uint32_t sx=std::min(uint32_t(width-1),uint32_t((x+.5f)*width/shSize));
            const uint32_t sy=std::min(uint32_t(height-1),uint32_t((y+.5f)*height/shSize));
            const auto* pixel=pixels+size_t(sy)*surface->pitch+sx*4;
            auto* color=shFaces.data()+((size_t(face)*shSize+y)*shSize+x)*3;
            for(int channel=0;channel<3;++channel)color[channel]=decode[pixel[channel]];
        }
        SDL_DestroySurface(surface);
    }

    TextureInfo info;
    info.width = width;
    info.height = height;
    info.format = srgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
    VkFormatProperties formatProperties{};vkGetPhysicalDeviceFormatProperties(m_PhysicalDevice,info.format,&formatProperties);
    const auto mipFeatures=VK_FORMAT_FEATURE_BLIT_SRC_BIT|VK_FORMAT_FEATURE_BLIT_DST_BIT|VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    info.mipLevels=(formatProperties.optimalTilingFeatures&mipFeatures)==mipFeatures?1+uint32_t(std::floor(std::log2(width))):1;
    ProjectSHFromFaces(shFaces,shSize,info.shIrradiance);
    info.isCubemap = true;
    info.samplerType = SamplerType::Linear;
    info.refCount = 1;

    VkImageCreateInfo imageInfo = {};
    imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    imageInfo.flags = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
    imageInfo.imageType = VK_IMAGE_TYPE_2D;
    imageInfo.extent.width = width;
    imageInfo.extent.height = height;
    imageInfo.extent.depth = 1;
    imageInfo.mipLevels = info.mipLevels;
    imageInfo.arrayLayers = 6;
    imageInfo.format = info.format;
    imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    imageInfo.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;

    // ④ VMA：cubemap image + staging 全部走子分配
    if (!CreateImageVMA(imageInfo, info.image, info.imageAllocation)) {
        return false;
    }

    VmaStagingBuffer staging;
    VkDeviceSize imageSize = allPixels.size();
    if (!staging.Create(this, imageSize)) {
        return false;
    }
    memcpy(staging.mapped, allPixels.data(), (size_t)imageSize);

    VkCommandBuffer commandBuffer;
    VkCommandBufferAllocateInfo cmdAllocInfo = {};
    cmdAllocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cmdAllocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cmdAllocInfo.commandPool = m_CommandPool;
    cmdAllocInfo.commandBufferCount = 1;

    vkAllocateCommandBuffers(m_Device, &cmdAllocInfo, &commandBuffer);
    
    VkCommandBufferBeginInfo cmdBeginInfo = {};
    cmdBeginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    cmdBeginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(commandBuffer, &cmdBeginInfo);

    std::array<VkImageSubresourceRange, 6> subresourceRanges;
    for (int i = 0; i < 6; i++) {
        subresourceRanges[i].aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        subresourceRanges[i].baseMipLevel = 0;
        subresourceRanges[i].levelCount = 1;
        subresourceRanges[i].baseArrayLayer = i;
        subresourceRanges[i].layerCount = 1;
    }

    std::array<VkBufferImageCopy, 6> bufferCopyRegions;
    VkDeviceSize offset = 0;
    for (int i = 0; i < 6; i++) {
        bufferCopyRegions[i].bufferOffset = offset;
        bufferCopyRegions[i].bufferRowLength = 0;  // 0 表示紧密排列的数据
        bufferCopyRegions[i].bufferImageHeight = 0; // 0 表示紧密排列的数据
        bufferCopyRegions[i].imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        bufferCopyRegions[i].imageSubresource.mipLevel = 0;
        bufferCopyRegions[i].imageSubresource.baseArrayLayer = i;
        bufferCopyRegions[i].imageSubresource.layerCount = 1;
        bufferCopyRegions[i].imageOffset = {0, 0, 0};
        bufferCopyRegions[i].imageExtent = {(uint32_t)width, (uint32_t)height, 1};
        offset += width * height * 4;
    }

    VkImageMemoryBarrier barrier = {};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = info.image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.baseMipLevel = 0;
    barrier.subresourceRange.levelCount = info.mipLevels;
    barrier.subresourceRange.baseArrayLayer = 0;
    barrier.subresourceRange.layerCount = 6;

    vkCmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
    vkCmdCopyBufferToImage(commandBuffer, staging.buffer, info.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 6, bufferCopyRegions.data());

    // Linear-space box mip chain, shared by visual skybox and roughness IBL.
    // Explicit GGX-prefiltered environment assets can be selected separately.
    for(uint32_t level=1;level<info.mipLevels;++level){
        auto mipBarrier=barrier;mipBarrier.oldLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        mipBarrier.newLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;mipBarrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
        mipBarrier.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;mipBarrier.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,level-1,1,0,6};
        vkCmdPipelineBarrier(commandBuffer,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,0,nullptr,1,&mipBarrier);
        VkImageBlit blit{};blit.srcSubresource={VK_IMAGE_ASPECT_COLOR_BIT,level-1,0,6};blit.dstSubresource={VK_IMAGE_ASPECT_COLOR_BIT,level,0,6};
        blit.srcOffsets[1]={int32_t(std::max(1,width>>int(level-1))),int32_t(std::max(1,height>>int(level-1))),1};
        blit.dstOffsets[1]={int32_t(std::max(1,width>>int(level))),int32_t(std::max(1,height>>int(level))),1};
        vkCmdBlitImage(commandBuffer,info.image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,info.image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&blit,VK_FILTER_LINEAR);
    }
    VkImageMemoryBarrier final[2]={barrier,barrier};uint32_t finalCount=0;
    if(info.mipLevels>1){auto& b=final[finalCount++];b.oldLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;b.srcAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
        b.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,info.mipLevels-1,0,6};}
    auto& last=final[finalCount++];last.oldLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;last.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
    last.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,info.mipLevels-1,1,0,6};
    for(uint32_t i=0;i<finalCount;++i){final[i].newLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;final[i].dstAccessMask=VK_ACCESS_SHADER_READ_BIT;}
    vkCmdPipelineBarrier(commandBuffer,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,0,0,nullptr,0,nullptr,finalCount,final);

    vkEndCommandBuffer(commandBuffer);

    VkSubmitInfo submitInfo = {};
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &commandBuffer;

    vkQueueSubmit(m_Queue, 1, &submitInfo, VK_NULL_HANDLE);
    vkQueueWaitIdle(m_Queue);

    vkFreeCommandBuffers(m_Device, m_CommandPool, 1, &commandBuffer);
    // staging 由 VmaStagingBuffer RAII 自动销毁（④）

    if (!CreateImageView(info.image, info.format, VK_IMAGE_ASPECT_COLOR_BIT, true, info.mipLevels, info.imageView)) {
        LOGE("[TexturePool] Failed to create cubemap image view: %s", basePath.c_str());
        return false;
    }
    
    VkDescriptorSetLayout sharedLayout = GetSharedLayout(VK_SHADER_STAGE_FRAGMENT_BIT);
    if (sharedLayout == VK_NULL_HANDLE) {
        return false;
    }
    if (!CreateDescriptorSet(info, sharedLayout, info.descriptorSet)) {
        return false;
    }

    m_Textures[name] = info;
    ++g_textureLoadGeneration;
    return true;
    } catch (const std::exception& ex) {
        LOGE("[TexturePool] EXCEPTION in LoadCubemapFromFaces: %s", ex.what());
        return false;
    } catch (...) {
        LOGE("[TexturePool] UNKNOWN EXCEPTION in LoadCubemapFromFaces");
        return false;
    }
}

// RGBE (.hdr) 解码 → 线性 float RGB（参考 stb_image 的 hdr 读取逻辑）
static bool LoadRGBEToLinear(const std::string& path, std::vector<float>& outRGB, int& outW, int& outH) {
    std::string mem;
    {
        SDL_IOStream* io = Core::AssetIO::OpenFile(path.c_str(), "rb");
        if (io == nullptr) { LOGE("[TexturePool] LoadHDRCubemap: 无法打开 %s", path.c_str()); return false; }
        Sint64 sz = SDL_GetIOSize(io);
        if (sz <= 0) { LOGE("[TexturePool] LoadHDRCubemap: 空文件 %s", path.c_str()); SDL_CloseIO(io); return false; }
        mem.resize((size_t)sz);
        if (SDL_ReadIO(io, mem.data(), (size_t)sz) != (size_t)sz) { LOGE("[TexturePool] LoadHDRCubemap: 读取失败 %s", path.c_str()); SDL_CloseIO(io); return false; }
        SDL_CloseIO(io);
    }
    std::istringstream f(mem, std::ios::binary);
    std::string line;
    while (std::getline(f, line)) {
        if (line.empty()) break;   // 头部结束（空行）——FORMAT=32-bit_rle_rgbe 在头部内
    }
    std::getline(f, line);   // 分辨率行：-Y H +X W
    int w = 0, h = 0;
    if (sscanf(line.c_str(), "-Y %d +X %d", &h, &w) != 2 || w <= 0 || h <= 0) {
        LOGE("[TexturePool] LoadHDRCubemap: 分辨率行解析失败: %s", line.c_str());
        return false;
    }
    std::vector<unsigned char> rgbe((size_t)w * h * 4);
    std::vector<unsigned char> row((size_t)w * 4);
    for (int y = 0; y < h; y++) {
        unsigned char header[4];
        f.read((char*)header, 4);
        if (header[0] == 2 && header[1] == 2 && header[2] == (unsigned char)(w >> 8) && header[3] == (unsigned char)(w & 0xFF)) {
            for (int c = 0; c < 4; c++) {
                int x = 0;
                while (x < w) {
                    unsigned char count = 0;
                    f.read((char*)&count, 1);
                    if (count > 128) {
                        unsigned char val = 0;
                        f.read((char*)&val, 1);
                        for (int i = 0; i < (int)count - 128 && x < w; i++) row[(size_t)x++ * 4 + c] = val;
                    } else {
                        for (int i = 0; i < (int)count && x < w; i++) f.read((char*)&row[(size_t)x++ * 4 + c], 1);
                    }
                }
            }
            memcpy(&rgbe[(size_t)y * w * 4], row.data(), (size_t)w * 4);
        } else {
            memcpy(&rgbe[(size_t)y * w * 4], header, 4);
            f.read((char*)&rgbe[(size_t)y * w * 4 + 4], (size_t)w * 4 - 4);
        }
    }
    outRGB.resize((size_t)w * h * 3);
    for (size_t i = 0; i < (size_t)w * h; i++) {
        float r = rgbe[i*4+0], g = rgbe[i*4+1], b = rgbe[i*4+2], e = rgbe[i*4+3];
        float scale = ldexpf(1.0f, (int)e - 128);
        outRGB[i*3+0] = r * scale / 256.0f;
        outRGB[i*3+1] = g * scale / 256.0f;
        outRGB[i*3+2] = b * scale / 256.0f;
    }
    outW = w; outH = h;
    return true;
}

// cube 面方向（Vulkan 约定——与 atmo_sky_cube.comp FaceDir 一致）
static glm::vec3 CubeFaceDir(int face, float u, float v) {
    switch (face) {
        case 0: return glm::normalize(glm::vec3( 1.0f, -v, -u));
        case 1: return glm::normalize(glm::vec3(-1.0f, -v,  u));
        case 2: return glm::normalize(glm::vec3( u,  1.0f,  v));
        case 3: return glm::normalize(glm::vec3( u, -1.0f, -v));
        case 4: return glm::normalize(glm::vec3( u, -v,  1.0f));
        default: return glm::normalize(glm::vec3(-u, -v, -1.0f));
    }
}

static uint16_t FloatToHalf(float f) {
    uint32_t x; memcpy(&x, &f, 4);
    uint16_t sign = (uint16_t)((x >> 16) & 0x8000);
    int32_t exp = ((x >> 23) & 0xFF) - 127 + 15;
    uint32_t mant = x & 0x7FFFFF;
    if (exp <= 0) return sign;               // 0 / 亚规格化丢弃
    if (exp >= 31) return (uint16_t)(sign | 0x7C00);   // 饱和
    return (uint16_t)(sign | ((uint32_t)exp << 10) | (mant >> 13));
}

static void ProjectSHFromFaces(const std::vector<float>& faces, uint32_t fs, float sh[27]);

bool TexturePool::LoadHDRCubemap(const std::string& name, const std::string& hdrPath, uint32_t faceSize) {
    try {
    if (m_Textures.find(name) != m_Textures.end()) { m_Textures[name].refCount++; return true; }

    std::vector<float> equirect;
    int ew = 0, eh = 0;
    if (!LoadRGBEToLinear(EngineConfig::ResolvePlatformPath(hdrPath), equirect, ew, eh)) return false;

    // equirect → 6 面（CPU 双线性——IDKEngine SampleSphericalMap 约定：atan(z,x)/asin(y)）
    std::vector<float> faces((size_t)faceSize * faceSize * 6 * 3);
    const glm::vec2 invAtan(0.1591f, 0.3183f);
    for (uint32_t face = 0; face < 6; face++) {
        for (uint32_t y = 0; y < faceSize; y++) {
            for (uint32_t x = 0; x < faceSize; x++) {
                float u = ((float)x + 0.5f) / (float)faceSize * 2.0f - 1.0f;
                float v = ((float)y + 0.5f) / (float)faceSize * 2.0f - 1.0f;
                glm::vec3 dir = CubeFaceDir((int)face, u, v);
                glm::vec2 uv = glm::vec2(std::atan2(dir.z, dir.x), std::asin(-glm::clamp(dir.y, -1.0f, 1.0f))) * invAtan + 0.5f;
                float fx = uv.x * ew - 0.5f, fy = uv.y * eh - 0.5f;
                int x0 = (int)floorf(fx), y0 = (int)floorf(fy);
                float tx = fx - x0, ty = fy - y0;
                int x0w = (x0 % ew + ew) % ew, x1w = ((x0 + 1) % ew + ew) % ew;
                int y0c = glm::clamp(y0, 0, eh - 1), y1c = glm::clamp(y0 + 1, 0, eh - 1);
                auto P = [&](int px, int py) { const float* p = &equirect[((size_t)py * ew + px) * 3]; return glm::vec3(p[0], p[1], p[2]); };
                glm::vec3 c00 = P(x0w, y0c), c10 = P(x1w, y0c), c01 = P(x0w, y1c), c11 = P(x1w, y1c);
                glm::vec3 col = glm::mix(glm::mix(c00, c10, tx), glm::mix(c01, c11, tx), ty);
                float* dst = &faces[(((size_t)face * faceSize + y) * faceSize + x) * 3];
                dst[0] = col.r; dst[1] = col.g; dst[2] = col.b;
            }
        }
    }

    const uint32_t mips = 7;   // 512² → 1
    TextureInfo info;
    info.width = faceSize; info.height = faceSize;
    info.mipLevels = mips;
    info.format = VK_FORMAT_R16G16B16A16_SFLOAT;
    info.isCubemap = true;
    info.samplerType = SamplerType::Linear;
    info.refCount = 1;

    VkImageCreateInfo imageInfo = {};
    imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    imageInfo.imageType = VK_IMAGE_TYPE_2D;
    imageInfo.format = info.format;
    imageInfo.extent = { faceSize, faceSize, 1 };
    imageInfo.mipLevels = mips;
    imageInfo.arrayLayers = 6;
    imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    imageInfo.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    imageInfo.flags = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
    // ④ VMA：image + staging 走子分配
    if (!CreateImageVMA(imageInfo, info.image, info.imageAllocation)) {
        LOGE("[TexturePool] LoadHDRCubemap: create image failed");
        return false;
    }

    VkDeviceSize imageSize = (VkDeviceSize)faceSize * faceSize * 6 * 8;
    VmaStagingBuffer staging;
    if (!staging.Create(this, imageSize)) return false;
    uint16_t* dst16 = (uint16_t*)staging.mapped;
    for (size_t i = 0; i < faces.size() / 3; i++) {
        dst16[i*4+0] = FloatToHalf(faces[i*3+0]);
        dst16[i*4+1] = FloatToHalf(faces[i*3+1]);
        dst16[i*4+2] = FloatToHalf(faces[i*3+2]);
        dst16[i*4+3] = 0x3C00;   // 1.0
    }

    // 上传 mip0 + GPU blit mip 链（box 平均——线性空间）
    VkCommandBufferAllocateInfo cmdAlloc = {}; cmdAlloc.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cmdAlloc.commandPool = m_CommandPool; cmdAlloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; cmdAlloc.commandBufferCount = 1;
    VkCommandBuffer commandBuffer; vkAllocateCommandBuffers(m_Device, &cmdAlloc, &commandBuffer);
    VkCommandBufferBeginInfo cmdBegin = {}; cmdBegin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    cmdBegin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(commandBuffer, &cmdBegin);

    VkImageMemoryBarrier barrier = {};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = info.image;
    barrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, mips, 0, 6 };
    vkCmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);

    std::array<VkBufferImageCopy, 6> copyRegions;
    for (int i = 0; i < 6; i++) {
        copyRegions[i].bufferOffset = (VkDeviceSize)i * faceSize * faceSize * 8;
        copyRegions[i].bufferRowLength = 0; copyRegions[i].bufferImageHeight = 0;
        copyRegions[i].imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, (uint32_t)i, 1 };
        copyRegions[i].imageOffset = {0, 0, 0};
        copyRegions[i].imageExtent = { faceSize, faceSize, 1 };
    }
    vkCmdCopyBufferToImage(commandBuffer, staging.buffer, info.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 6, copyRegions.data());

    // blit mip 链（1..6——box 平均；每级：mip m-1 DST→SRC 读，mip m 保持 DST 写）
    for (uint32_t m = 1; m < mips; m++) {
        VkImageMemoryBarrier b = barrier;
        b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        b.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        b.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, m - 1, 1, 0, 6 };
        vkCmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
        VkImageBlit blit = {};
        blit.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, m - 1, 0, 6 };
        blit.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, m, 0, 6 };
        uint32_t sw = faceSize >> (m - 1), dw = faceSize >> m;
        blit.srcOffsets[1] = { (int32_t)sw, (int32_t)sw, 1 };
        blit.dstOffsets[1] = { (int32_t)dw, (int32_t)dw, 1 };
        vkCmdBlitImage(commandBuffer, info.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, info.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
    }

    VkImageMemoryBarrier finals[2]={barrier,barrier};uint32_t finalCount=0;
    if(mips>1){auto& b=finals[finalCount++];b.oldLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        b.srcAccessMask=VK_ACCESS_TRANSFER_READ_BIT;b.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,mips-1,0,6};}
    auto& last=finals[finalCount++];last.oldLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    last.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;last.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,mips-1,1,0,6};
    for(uint32_t i=0;i<finalCount;++i){finals[i].newLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;finals[i].dstAccessMask=VK_ACCESS_SHADER_READ_BIT;}
    vkCmdPipelineBarrier(commandBuffer,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,0,0,nullptr,0,nullptr,finalCount,finals);

    vkEndCommandBuffer(commandBuffer);
    VkSubmitInfo submitInfo = {}; submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submitInfo.commandBufferCount = 1; submitInfo.pCommandBuffers = &commandBuffer;
    vkQueueSubmit(m_Queue, 1, &submitInfo, VK_NULL_HANDLE);
    vkQueueWaitIdle(m_Queue);
    vkFreeCommandBuffers(m_Device, m_CommandPool, 1, &commandBuffer);
    // staging 由 VmaStagingBuffer RAII 自动销毁（④）

    if (!CreateImageView(info.image, info.format, VK_IMAGE_ASPECT_COLOR_BIT, true, mips, info.imageView)) return false;
    VkDescriptorSetLayout sharedLayout = GetSharedLayout(VK_SHADER_STAGE_FRAGMENT_BIT);
    if (sharedLayout == VK_NULL_HANDLE) return false;
    if (!CreateDescriptorSet(info, sharedLayout, info.descriptorSet)) return false;
    ProjectSHFromFaces(faces, faceSize, info.shIrradiance);
    m_Textures[name] = info;
    ++g_textureLoadGeneration;
    LOGI("[TexturePool] LoadHDRCubemap: %s (%ux%u, %u mip, SFLOAT)", name.c_str(), faceSize, faceSize, mips);
    GenerateIrradianceMap(name+"_irr", info.imageView, GetSamplerByType(SamplerType::LinearNoMip));
    return true;
    } catch (const std::exception& ex) {
        LOGE("[TexturePool] EXCEPTION in LoadHDRCubemap: %s", ex.what());
        return false;
    } catch (...) {
        LOGE("[TexturePool] UNKNOWN EXCEPTION in LoadHDRCubemap");
        return false;
    }
}

bool TexturePool::GenerateIrradianceMap(const std::string& name, VkImageView srcCubeView, VkSampler srcSampler, uint32_t size) {
    try {
    if (m_Textures.find(name) != m_Textures.end()) { m_Textures[name].refCount++; return true; }
    TextureInfo info;
    info.width = size; info.height = size;
    info.mipLevels = 1;
    info.format = VK_FORMAT_R16G16B16A16_SFLOAT;
    info.isCubemap = true;
    info.samplerType = SamplerType::Linear;
    info.refCount = 1;
    VkImageCreateInfo imageInfo = {};
    imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    imageInfo.imageType = VK_IMAGE_TYPE_2D;
    imageInfo.format = info.format;
    imageInfo.extent = { size, size, 1 };
    imageInfo.mipLevels = 1;
    imageInfo.arrayLayers = 6;
    imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    imageInfo.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    imageInfo.flags = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
    // ④ VMA：irradiance image 走子分配
    if (!CreateImageVMA(imageInfo, info.image, info.imageAllocation)) return false;
    if (!CreateImageView(info.image, info.format, VK_IMAGE_ASPECT_COLOR_BIT, true, 1, info.imageView)) return false;

    // compute pipeline（ibl_irradiance.comp.spv）
    std::string spvPath = EngineConfig::GetShaderPath("ibl_irradiance.comp.spv");
    std::vector<uint32_t> code;
    {
        SDL_IOStream* io = Core::AssetIO::OpenFile(spvPath.c_str(), "rb");
        if (io == nullptr) { LOGE("[TexturePool] GenerateIrradianceMap: shader not found %s", spvPath.c_str()); return false; }
        Sint64 sz = SDL_GetIOSize(io);
        if (sz <= 0) { LOGE("[TexturePool] GenerateIrradianceMap: 空 shader %s", spvPath.c_str()); SDL_CloseIO(io); return false; }
        code.resize((size_t)sz / 4);
        if (SDL_ReadIO(io, code.data(), (size_t)sz) != (size_t)sz) { SDL_CloseIO(io); return false; }
        SDL_CloseIO(io);
    }
    const size_t sz = code.size() * 4;
    VkShaderModule module;
    VkShaderModuleCreateInfo smci = {}; smci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    smci.codeSize = sz; smci.pCode = code.data();
    if (vkCreateShaderModule(m_Device, &smci, m_Allocator, &module) != VK_SUCCESS) return false;
    VkDescriptorSetLayoutBinding bindings[2] = {
        { 0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
        { 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
    };
    VkDescriptorSetLayoutCreateInfo dsci = {}; dsci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    dsci.bindingCount = 2; dsci.pBindings = bindings;
    VkDescriptorSetLayout setLayout;
    if (vkCreateDescriptorSetLayout(m_Device, &dsci, m_Allocator, &setLayout) != VK_SUCCESS) return false;
    VkPushConstantRange pcr = { VK_SHADER_STAGE_COMPUTE_BIT, 0, 12 };
    VkPipelineLayoutCreateInfo plci = {}; plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    plci.setLayoutCount = 1; plci.pSetLayouts = &setLayout;
    plci.pushConstantRangeCount = 1; plci.pPushConstantRanges = &pcr;
    VkPipelineLayout pipeLayout;
    if (vkCreatePipelineLayout(m_Device, &plci, m_Allocator, &pipeLayout) != VK_SUCCESS) return false;
    VkComputePipelineCreateInfo cpci = {}; cpci.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    cpci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    cpci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT; cpci.stage.module = module; cpci.stage.pName = "main";
    cpci.layout = pipeLayout;
    VkPipeline pipeline;
    if (vkCreateComputePipelines(m_Device, VK_NULL_HANDLE, 1, &cpci, m_Allocator, &pipeline) != VK_SUCCESS) return false;
    VkDescriptorPoolSize poolSizes[2] = {
        { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1 },
        { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1 },
    };
    VkDescriptorPoolCreateInfo dpci = {}; dpci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    dpci.maxSets = 1; dpci.poolSizeCount = 2; dpci.pPoolSizes = poolSizes;
    VkDescriptorPool pool;
    if (vkCreateDescriptorPool(m_Device, &dpci, m_Allocator, &pool) != VK_SUCCESS) return false;
    VkDescriptorSetAllocateInfo dsai = {}; dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    dsai.descriptorPool = pool; dsai.descriptorSetCount = 1; dsai.pSetLayouts = &setLayout;
    VkDescriptorSet set;
    if (vkAllocateDescriptorSets(m_Device, &dsai, &set) != VK_SUCCESS) return false;
    VkDescriptorImageInfo outInfo = { VK_NULL_HANDLE, info.imageView, VK_IMAGE_LAYOUT_GENERAL };
    VkDescriptorImageInfo srcInfo = { srcSampler, srcCubeView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkWriteDescriptorSet writes[2] = {};
    writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; writes[0].dstSet = set; writes[0].dstBinding = 0;
    writes[0].descriptorCount = 1; writes[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE; writes[0].pImageInfo = &outInfo;
    writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; writes[1].dstSet = set; writes[1].dstBinding = 1;
    writes[1].descriptorCount = 1; writes[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; writes[1].pImageInfo = &srcInfo;
    vkUpdateDescriptorSets(m_Device, 2, writes, 0, nullptr);

    VkCommandBufferAllocateInfo cmdAlloc = {}; cmdAlloc.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cmdAlloc.commandPool = m_CommandPool; cmdAlloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; cmdAlloc.commandBufferCount = 1;
    VkCommandBuffer cmd; vkAllocateCommandBuffers(m_Device, &cmdAlloc, &cmd);
    VkCommandBufferBeginInfo begin = {}; begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &begin);
    VkImageMemoryBarrier barrier = {};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = info.image;
    barrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 6 };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeLayout, 0, 1, &set, 0, nullptr);
    struct PC { int32_t size[2]; uint32_t sampleCount; } pc = { { (int32_t)size, (int32_t)size }, 256 };
    vkCmdPushConstants(cmd, pipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), &pc);
    vkCmdDispatch(cmd, (size + 7) / 8, (size + 7) / 8, 6);
    barrier.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
    vkEndCommandBuffer(cmd);
    VkSubmitInfo si = {}; si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.commandBufferCount = 1; si.pCommandBuffers = &cmd;
    vkQueueSubmit(m_Queue, 1, &si, VK_NULL_HANDLE);
    vkQueueWaitIdle(m_Queue);
    vkFreeCommandBuffers(m_Device, m_CommandPool, 1, &cmd);
    vkDestroyPipeline(m_Device, pipeline, m_Allocator);
    vkDestroyPipelineLayout(m_Device, pipeLayout, m_Allocator);
    vkDestroyDescriptorSetLayout(m_Device, setLayout, m_Allocator);
    vkDestroyDescriptorPool(m_Device, pool, m_Allocator);
    vkDestroyShaderModule(m_Device, module, m_Allocator);
    VkDescriptorSetLayout sharedLayout = GetSharedLayout(VK_SHADER_STAGE_FRAGMENT_BIT);
    if (sharedLayout == VK_NULL_HANDLE) return false;
    if (!CreateDescriptorSet(info, sharedLayout, info.descriptorSet)) return false;
    m_Textures[name] = info;
    ++g_textureLoadGeneration;
    LOGI("[TexturePool] GenerateIrradianceMap: %s (%ux%u)", name.c_str(), size, size);
    return true;
    } catch (const std::exception& ex) {
        LOGE("[TexturePool] EXCEPTION in GenerateIrradianceMap: %s", ex.what());
        return false;
    } catch (...) {
        LOGE("[TexturePool] UNKNOWN EXCEPTION in GenerateIrradianceMap");
        return false;
    }
}

// Upload authored faces and mip levels exactly. No image decoder, mip generation,
// row flip, radiometric conversion or KTX runtime is involved in this path.
bool TexturePool::UploadCubemapMipChain(const std::string& name, VkFormat format,
                                      std::span<const uint8_t> bytes,
                                      std::span<const CubemapMipLevel> levels,
                                      const float* authoredSH) {
    if(name.empty()||bytes.empty()||levels.empty())return false;
    uint32_t pixelBytes=0;
    switch(format){
        case VK_FORMAT_R8G8B8A8_UNORM:case VK_FORMAT_R8G8B8A8_SRGB:pixelBytes=4;break;
        case VK_FORMAT_R16G16B16A16_SFLOAT:pixelBytes=8;break;
        case VK_FORMAT_R32G32B32A32_SFLOAT:pixelBytes=16;break;
        default:LOGE("[TexturePool] Unsupported raw cubemap format %d",int(format));return false;
    }
    VkPhysicalDeviceProperties properties{};vkGetPhysicalDeviceProperties(m_PhysicalDevice,&properties);
    const auto size=levels.front().width;
    if(size==0||size>properties.limits.maxImageDimensionCube||levels.front().height!=size)return false;
    uint32_t maxLevels=1;for(uint32_t dim=size;dim>1;dim>>=1)++maxLevels;
    if(levels.size()>maxLevels)return false;
    std::vector<VkBufferImageCopy> copies;copies.reserve(levels.size()*6);
    for(uint32_t level=0;level<levels.size();++level){const auto& mip=levels[level];
        if(mip.width!=std::max(1u,size>>level)||mip.height!=mip.width)return false;
        const VkDeviceSize faceBytes=VkDeviceSize(mip.width)*mip.height*pixelBytes;
        for(uint32_t face=0;face<6;++face){const auto offset=mip.faceOffsets[face];
            if(offset%pixelBytes||offset>bytes.size()||faceBytes>bytes.size()-offset)return false;
            VkBufferImageCopy copy{};copy.bufferOffset=offset;
            copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,level,face,1};
            copy.imageExtent={mip.width,mip.height,1};copies.push_back(copy);
        }
    }
    if(authoredSH)for(int i=0;i<27;++i)if(!std::isfinite(authoredSH[i]))return false;
    if(const auto existing=m_Textures.find(name);existing!=m_Textures.end()){
        if(!existing->second.isCubemap||existing->second.format!=format||existing->second.width!=size||existing->second.mipLevels!=levels.size())return false;
        ++existing->second.refCount;return true;
    }
    VkFormatProperties support{};vkGetPhysicalDeviceFormatProperties(m_PhysicalDevice,format,&support);
    const auto required=VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT|VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    if((support.optimalTilingFeatures&required)!=required){LOGE("[TexturePool] Raw cubemap format %d lacks linear sampling",int(format));return false;}
    TextureInfo info;info.width=info.height=size;info.mipLevels=uint32_t(levels.size());
    info.format=format;info.isCubemap=true;info.samplerType=SamplerType::LinearEnvironment;info.refCount=1;
    VkCommandBuffer command=VK_NULL_HANDLE;
    const auto cleanup=[&]{if(command){vkFreeCommandBuffers(m_Device,m_CommandPool,1,&command);command=VK_NULL_HANDLE;}
        if(info.imageView){vkDestroyImageView(m_Device,info.imageView,m_Allocator);info.imageView=VK_NULL_HANDLE;}
        if(info.imageAllocation){DestroyImageVMA(info.image,info.imageAllocation);info.image=VK_NULL_HANDLE;info.imageAllocation=nullptr;}};
    try{
        // SH remains available to existing raster/voxel consumers. Imported
        // irradiance coefficients are already convolved and must not be blurred
        // a second time. The fallback projects mip0 radiance like other loaders.
        if(authoredSH){std::memcpy(info.shIrradiance,authoredSH,sizeof(info.shIrradiance));info.shIrradianceAuthored=true;}
        else{
            const uint32_t shSize=std::min(size,64u);std::vector<float> faces(size_t(shSize)*shSize*6*3);
            const auto half=[](uint16_t v){const float sign=(v&0x8000)?-1.f:1.f;const int exponent=(v>>10)&31;const uint32_t mantissa=v&1023;
                if(exponent==0)return sign*std::ldexp(float(mantissa),-24);
                if(exponent==31)return 0.f;return sign*std::ldexp(float(mantissa+1024),exponent-25);};
            for(uint32_t face=0;face<6;++face)for(uint32_t y=0;y<shSize;++y)for(uint32_t x=0;x<shSize;++x){
                const uint32_t sx=std::min(size-1,uint32_t((x+.5f)*size/shSize)),sy=std::min(size-1,uint32_t((y+.5f)*size/shSize));
                const auto* pixel=bytes.data()+levels[0].faceOffsets[face]+(size_t(sy)*size+sx)*pixelBytes;
                auto* dst=faces.data()+((size_t(face)*shSize+y)*shSize+x)*3;
                for(int channel=0;channel<3;++channel){float value=0;
                    if(pixelBytes==4){value=pixel[channel]/255.f;if(format==VK_FORMAT_R8G8B8A8_SRGB)value=value<=.04045f?value/12.92f:std::pow((value+.055f)/1.055f,2.4f);}
                    else if(pixelBytes==8){uint16_t bits;std::memcpy(&bits,pixel+channel*2,2);value=half(bits);}
                    else std::memcpy(&value,pixel+channel*4,4);
                    dst[channel]=std::isfinite(value)?value:0;
                }
            }
            ProjectSHFromFaces(faces,shSize,info.shIrradiance);
        }
        VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};image.flags=VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
        image.imageType=VK_IMAGE_TYPE_2D;image.format=format;image.extent={size,size,1};image.mipLevels=info.mipLevels;
        image.arrayLayers=6;image.samples=VK_SAMPLE_COUNT_1_BIT;image.tiling=VK_IMAGE_TILING_OPTIMAL;
        image.usage=VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_SAMPLED_BIT;
        image.sharingMode=VK_SHARING_MODE_EXCLUSIVE;image.initialLayout=VK_IMAGE_LAYOUT_UNDEFINED;
        if(!CreateImageVMA(image,info.image,info.imageAllocation))return false;
        VmaStagingBuffer staging;if(!staging.Create(this,bytes.size())){cleanup();return false;}
        std::memcpy(staging.mapped,bytes.data(),bytes.size());
        if(vmaFlushAllocation(m_Vma,staging.allocation,0,bytes.size())!=VK_SUCCESS){cleanup();return false;}
        VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};alloc.commandPool=m_CommandPool;alloc.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY;alloc.commandBufferCount=1;
        if(vkAllocateCommandBuffers(m_Device,&alloc,&command)!=VK_SUCCESS){cleanup();return false;}
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};begin.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if(vkBeginCommandBuffer(command,&begin)!=VK_SUCCESS){cleanup();return false;}
        VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};barrier.oldLayout=VK_IMAGE_LAYOUT_UNDEFINED;
        barrier.newLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;barrier.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;barrier.image=info.image;
        barrier.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,info.mipLevels,0,6};
        vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,0,nullptr,1,&barrier);
        vkCmdCopyBufferToImage(command,staging.buffer,info.image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,uint32_t(copies.size()),copies.data());
        barrier.oldLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;barrier.newLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        barrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;barrier.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,0,0,nullptr,0,nullptr,1,&barrier);
        if(vkEndCommandBuffer(command)!=VK_SUCCESS){cleanup();return false;}
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};submit.commandBufferCount=1;submit.pCommandBuffers=&command;
        if(vkQueueSubmit(m_Queue,1,&submit,VK_NULL_HANDLE)!=VK_SUCCESS){cleanup();return false;}
        if(vkQueueWaitIdle(m_Queue)!=VK_SUCCESS){cleanup();return false;}
        vkFreeCommandBuffers(m_Device,m_CommandPool,1,&command);command=VK_NULL_HANDLE;
        if(!CreateImageView(info.image,format,VK_IMAGE_ASPECT_COLOR_BIT,true,info.mipLevels,info.imageView)){cleanup();return false;}
        const auto layout=GetSharedLayout(VK_SHADER_STAGE_FRAGMENT_BIT);
        if(!layout||!CreateDescriptorSet(info,layout,info.descriptorSet)){cleanup();return false;}
        m_Textures.emplace(name,info);++g_textureLoadGeneration;
        // Pool now owns the handles; a later logging exception cannot roll back
        // an image already published through GetTexture().
        info.image=VK_NULL_HANDLE;info.imageAllocation=nullptr;info.imageView=VK_NULL_HANDLE;
        LOGI("[TexturePool] Uploaded authored cubemap %s (%ux%u, %u mips, format %d)",name.c_str(),size,size,info.mipLevels,int(format));return true;
    }catch(const std::exception& error){cleanup();LOGE("[TexturePool] Raw cubemap upload failed: %s",error.what());return false;}
    catch(...){cleanup();LOGE("[TexturePool] Raw cubemap upload failed");return false;}
}

static void ProjectSHFromFaces(const std::vector<float>& faces, uint32_t fs, float sh[27]) {
    const float PI = 3.14159265359f;
    const float solidAngle = 4.0f * PI / (6.0f * fs * fs);
    memset(sh, 0, 27 * sizeof(float));
    for (uint32_t face = 0; face < 6; face++) {
        for (uint32_t y = 0; y < fs; y++) {
            for (uint32_t x = 0; x < fs; x++) {
                float u = ((float)x + 0.5f) / fs * 2.0f - 1.0f;
                float v = ((float)y + 0.5f) / fs * 2.0f - 1.0f;
                glm::vec3 d = CubeFaceDir((int)face, u, v);
                const float* c = &faces[(((size_t)face * fs + y) * fs + x) * 3];
                float Y[9];
                Y[0] = 0.282095f;
                Y[1] = -0.488603f * d.y;
                Y[2] =  0.488603f * d.z;
                Y[3] = -0.488603f * d.x;
                Y[4] =  1.092548f * d.x * d.y;
                Y[5] =  1.092548f * d.y * d.z;
                Y[6] =  0.315392f * (3.0f * d.z * d.z - 1.0f);
                Y[7] =  1.092548f * d.x * d.z;
                Y[8] =  0.546274f * (d.x * d.x - d.y * d.y);
                for (int i = 0; i < 9; i++) {
                    sh[i*3+0] += c[0] * Y[i] * solidAngle;
                    sh[i*3+1] += c[1] * Y[i] * solidAngle;
                    sh[i*3+2] += c[2] * Y[i] * solidAngle;
                }
            }
        }
    }
    // irradiance 卷积核（A_l×π）：A_0=π, A_1=2π/3, A_2=π/4——与辐照度图卷积（含 π）量级一致
    float A[3] = { PI, 2.0f * PI / 3.0f, PI / 4.0f };
    for (int i = 0; i < 9; i++) {
        int l = (i == 0) ? 0 : (i <= 3 ? 1 : 2);
        for (int ch = 0; ch < 3; ch++) sh[i*3+ch] *= A[l];
    }
}

bool TexturePool::ProjectSHIrradiance(const std::string& srcName, float shOut[27]) {
    auto it = m_Textures.find(srcName);
    if (it == m_Textures.end()) return false;
    memcpy(shOut, it->second.shIrradiance, 27 * sizeof(float));
    return true;
}

const TextureInfo* TexturePool::GetEnvironmentMap() const {
    return GetTexture(m_EnvironmentMap.empty()?"sky_hdr":m_EnvironmentMap);
}
const TextureInfo* TexturePool::GetEnvironmentIrradiance() const {
    const auto* irradiance=GetTexture(m_EnvironmentIrradiance.empty()?"sky_hdr_irr":m_EnvironmentIrradiance);
    return irradiance?irradiance:GetEnvironmentMap();
}
const TextureInfo* TexturePool::GetEnvironmentReflectionMap() const {
    const auto* reflection=m_EnvironmentReflection.empty()?nullptr:GetTexture(m_EnvironmentReflection);
    return reflection?reflection:GetEnvironmentMap();
}
VkSampler TexturePool::GetEnvironmentSampler() const {
    return GetSamplerByType(HasEnvironmentMapOverride()?SamplerType::LinearEnvironment:SamplerType::Linear);
}
const TextureInfo* TexturePool::GetEnvironmentBrdfTexture() const {
    return m_EnvironmentBrdf.empty()?nullptr:GetTexture(m_EnvironmentBrdf);
}
bool TexturePool::SetEnvironmentBrdfTexture(const std::string& name) {
    if(name==m_EnvironmentBrdf)return true;
    const auto* texture=name.empty()?nullptr:GetTexture(name);
    if(!name.empty()&&(!texture||texture->isCubemap||!texture->imageView))return false;
    if(vkQueueWaitIdle(m_Queue)!=VK_SUCCESS)return false;
    if(!name.empty())AddRef(name);
    auto old=std::move(m_EnvironmentBrdf);m_EnvironmentBrdf=name;
    if(!old.empty())Release(old);return true;
}
bool TexturePool::ProjectEnvironmentSH(float shOut[27]) const {
    if(!shOut)return false;
    const auto* irradiance=GetEnvironmentIrradiance();
    if(HasEnvironmentMapOverride()&&irradiance&&irradiance->shIrradianceAuthored){
        for(int i=0;i<27;++i)shOut[i]=irradiance->shIrradiance[i]*m_EnvironmentIrradianceScale;return true;
    }
    const auto* environment=GetEnvironmentReflectionMap();if(!environment)return false;
    std::memcpy(shOut,environment->shIrradiance,27*sizeof(float));return true;
}
bool TexturePool::SetEnvironmentMap(const std::string& name,const std::string& irradianceName) {
    return SetEnvironmentMap(name,irradianceName,{},1.0f);
}
bool TexturePool::SetEnvironmentMap(const std::string& name,const std::string& irradianceName,
                                    const std::string& reflectionName,float irradianceScale) {
    if(name.empty()){RestoreDefaultEnvironment();return true;}
    if(!std::isfinite(irradianceScale)||irradianceScale<=0)return false;
    const auto* cube=GetTexture(name);if(!cube||!cube->isCubemap||!cube->imageView)return false;
    if(!reflectionName.empty()){const auto* raw=GetTexture(reflectionName);if(!raw||!raw->isCubemap||!raw->imageView)return false;}
    const auto irradiance=irradianceName.empty()?name+"_irr":irradianceName;
    if(m_EnvironmentMap==name&&m_EnvironmentIrradiance==irradiance&&m_EnvironmentReflection==reflectionName&&m_EnvironmentIrradianceScale==irradianceScale)return true;
    if(!GetTexture(irradiance)){
        if(!irradianceName.empty()||!GenerateIrradianceMap(irradiance,cube->imageView,GetSamplerByType(SamplerType::LinearEnvironmentNoMip)))return false;
    }
    const auto* diffuse=GetTexture(irradiance);if(!diffuse||!diffuse->isCubemap||!diffuse->imageView)return false;
    if(vkQueueWaitIdle(m_Queue)!=VK_SUCCESS)return false;
    AddRef(name);AddRef(irradiance);if(!reflectionName.empty())AddRef(reflectionName);
    auto oldCube=std::move(m_EnvironmentMap),oldIrradiance=std::move(m_EnvironmentIrradiance),oldReflection=std::move(m_EnvironmentReflection);
    m_EnvironmentMap=name;m_EnvironmentIrradiance=irradiance;m_EnvironmentReflection=reflectionName;m_EnvironmentIrradianceScale=irradianceScale;
    if(!oldCube.empty())Release(oldCube);if(!oldIrradiance.empty())Release(oldIrradiance);if(!oldReflection.empty())Release(oldReflection);
    return true;
}
void TexturePool::RestoreDefaultEnvironment() {
    if(m_EnvironmentMap.empty()&&m_EnvironmentBrdf.empty())return;
    vkQueueWaitIdle(m_Queue);
    auto cube=std::move(m_EnvironmentMap),irradiance=std::move(m_EnvironmentIrradiance),reflection=std::move(m_EnvironmentReflection),brdf=std::move(m_EnvironmentBrdf);
    m_EnvironmentMap.clear();m_EnvironmentIrradiance.clear();m_EnvironmentReflection.clear();m_EnvironmentBrdf.clear();m_EnvironmentIrradianceScale=1;
    if(!cube.empty())Release(cube);if(!irradiance.empty())Release(irradiance);if(!reflection.empty())Release(reflection);if(!brdf.empty())Release(brdf);
}

bool TexturePool::RegisterExternalTexture(const std::string& name, VkImage image, VkImageView imageView, uint32_t width, uint32_t height, VkFormat format, SamplerType samplerType) {
    if (m_Textures.find(name) != m_Textures.end()) {
        m_Textures[name].refCount++;
        return true;
    }

    TextureInfo info;
    info.image = image;
    info.imageAllocation = nullptr;   // 外部纹理：内存所有权在调用方（④ VMA 外部句柄）
    // 
info.imageView = imageView;
    info.width = width;
    info.height = height;
    info.format = format;
    info.isCubemap = false;
    info.samplerType = samplerType;
    info.refCount = 1;

    VkDescriptorSetLayout sharedLayout = GetSharedLayout(VK_SHADER_STAGE_FRAGMENT_BIT);
    if (sharedLayout == VK_NULL_HANDLE) {
        return false;
    }

    if (!CreateDescriptorSet(info, sharedLayout, info.descriptorSet)) {
        return false;
    }

    m_Textures[name] = info;
    ++g_textureLoadGeneration;
    LOGD("[TexturePool] Registered external texture: %s (%ux%u)", name.c_str(), width, height);
    return true;
}

bool TexturePool::CreateHeightmap16FromMemory(const std::string& name, uint32_t width,
                                              uint32_t height, const uint16_t* samples,
                                              SamplerType samplerType) {
    if (samples == nullptr || width == 0 || height == 0) {
        LOGE("[TexturePool] CreateHeightmap16FromMemory: invalid input for '%s' (%ux%u)",
             name.c_str(), width, height);
        return false;
    }
    // 高度图被地形顶点着色器逐帧采样；材质纹理仍是 fragment-only。
    // 共享 layout 按 stageFlags 分别缓存，所以这里显式要 VERTEX|FRAGMENT。
    return CreateImage2DFromMemory(name, width, height, VK_FORMAT_R16_UNORM,
                                   static_cast<uint32_t>(sizeof(uint16_t)), samples,
                                   samplerType,
                                   VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                                   "16-bit heightmap (R16_UNORM)");
}

bool TexturePool::CreateControlMap8FromMemory(const std::string& name, uint32_t width,
                                              uint32_t height, const uint8_t* rgbaPixels,
                                              SamplerType samplerType) {
    if (rgbaPixels == nullptr || width == 0 || height == 0) {
        LOGE("[TexturePool] CreateControlMap8FromMemory: invalid input for '%s' (%ux%u)",
             name.c_str(), width, height);
        return false;
    }
    // 控制图只在片元着色器里被采样（地形材质混合），保持默认的 FRAGMENT 可见性。
    return CreateImage2DFromMemory(name, width, height, VK_FORMAT_R8G8B8A8_UNORM, 4,
                                   rgbaPixels, samplerType,
                                   VK_SHADER_STAGE_FRAGMENT_BIT,
                                   "terrain control map (RGBA8)");
}

bool TexturePool::CreateImage2DFromMemory(const std::string& name, uint32_t width,
                                          uint32_t height, VkFormat format,
                                          uint32_t bytesPerPixel, const void* pixels,
                                          SamplerType samplerType,
                                          VkShaderStageFlags descriptorStages,
                                          const char* label) {
    if (m_Textures.find(name) != m_Textures.end()) {
        m_Textures[name].refCount++;
        return true;
    }

    if (pixels == nullptr || width == 0 || height == 0 || bytesPerPixel == 0) {
        LOGE("[TexturePool] CreateImage2DFromMemory: invalid input for '%s' (%ux%u)",
             name.c_str(), width, height);
        return false;
    }

    VkFormatProperties formatProperties{};
    vkGetPhysicalDeviceFormatProperties(m_PhysicalDevice, format, &formatProperties);
    if ((formatProperties.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) == 0) {
        LOGE("[TexturePool] %s is not sampleable on this device: %s", label, name.c_str());
        return false;
    }

    TextureInfo info;
    info.width = width;
    info.height = height;
    info.mipLevels = 1;
    info.format = format;
    info.isCubemap = false;
    info.samplerType = samplerType;
    info.refCount = 1;

    if (!CreateTextureImage(info.width, info.height, info.format, 1,
                            info.image, info.imageAllocation)) {
        LOGE("[TexturePool] Failed to create %s image: %s", label, name.c_str());
        return false;
    }

    auto cleanupImage = [&]() {
        if (info.imageView != VK_NULL_HANDLE) {
            vkDestroyImageView(m_Device, info.imageView, m_Allocator);
            info.imageView = VK_NULL_HANDLE;
        }
        if (info.imageAllocation != nullptr) {
            DestroyImageVMA(info.image, info.imageAllocation);
            info.image = VK_NULL_HANDLE;
            info.imageAllocation = nullptr;
        }
    };

    if (!TransitionImageLayout(info.image, info.format,
                               VK_IMAGE_LAYOUT_UNDEFINED,
                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL)) {
        cleanupImage();
        return false;
    }

    const VkDeviceSize rowBytes =
        static_cast<VkDeviceSize>(info.width) * static_cast<VkDeviceSize>(bytesPerPixel);
    const VkDeviceSize imageSize = rowBytes * static_cast<VkDeviceSize>(info.height);

    // ④ VMA staging：RAII，任何失败分支自动回收
    VmaStagingBuffer staging;
    if (!staging.Create(this, imageSize)) {
        cleanupImage();
        return false;
    }

    // Keep the engine's existing texture convention: upload rows bottom-up.
    // The decoder itself deliberately keeps the source PNG top-left oriented.
    auto* uploadPixels = static_cast<uint8_t*>(staging.mapped);
    for (uint32_t y = 0; y < info.height; ++y) {
        const uint32_t sourceY = info.height - 1u - y;
        std::memcpy(uploadPixels + static_cast<size_t>(y) * static_cast<size_t>(rowBytes),
                    static_cast<const uint8_t*>(pixels) +
                        static_cast<size_t>(sourceY) * info.width * bytesPerPixel,
                    static_cast<size_t>(rowBytes));
    }

    VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
    VkCommandBufferAllocateInfo commandAllocateInfo{};
    commandAllocateInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    commandAllocateInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    commandAllocateInfo.commandPool = m_CommandPool;
    commandAllocateInfo.commandBufferCount = 1;
    if (vkAllocateCommandBuffers(m_Device, &commandAllocateInfo, &commandBuffer) != VK_SUCCESS) {
        cleanupImage();
        return false;
    }

    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(commandBuffer, &beginInfo) != VK_SUCCESS) {
        vkFreeCommandBuffers(m_Device, m_CommandPool, 1, &commandBuffer);
        cleanupImage();
        return false;
    }

    VkBufferImageCopy copyRegion{};
    copyRegion.bufferOffset = 0;
    copyRegion.bufferRowLength = 0;
    copyRegion.bufferImageHeight = 0;
    copyRegion.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    copyRegion.imageSubresource.mipLevel = 0;
    copyRegion.imageSubresource.baseArrayLayer = 0;
    copyRegion.imageSubresource.layerCount = 1;
    copyRegion.imageExtent = {info.width, info.height, 1};
    vkCmdCopyBufferToImage(commandBuffer, staging.buffer, info.image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copyRegion);

    if (vkEndCommandBuffer(commandBuffer) != VK_SUCCESS) {
        vkFreeCommandBuffers(m_Device, m_CommandPool, 1, &commandBuffer);
        cleanupImage();
        return false;
    }

    VkSubmitInfo submitInfo{};
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &commandBuffer;
    const VkResult submitResult = vkQueueSubmit(m_Queue, 1, &submitInfo, VK_NULL_HANDLE);
    const VkResult waitResult = submitResult == VK_SUCCESS ? vkQueueWaitIdle(m_Queue) : submitResult;
    vkFreeCommandBuffers(m_Device, m_CommandPool, 1, &commandBuffer);
    if (waitResult != VK_SUCCESS) {
        cleanupImage();
        return false;
    }

    if (!TransitionImageLayout(info.image, info.format,
                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                               VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)) {
        cleanupImage();
        return false;
    }

    if (!CreateImageView(info.image, info.format, VK_IMAGE_ASPECT_COLOR_BIT,
                         false, 1, info.imageView)) {
        cleanupImage();
        return false;
    }

    // 可见着色阶段由调用方指定（高度图 VERTEX|FRAGMENT，控制图 FRAGMENT）。
    info.descriptorStages = descriptorStages;
    VkDescriptorSetLayout sharedLayout = GetSharedLayout(info.descriptorStages);
    if (sharedLayout == VK_NULL_HANDLE) {
        cleanupImage();
        return false;
    }
    if (!CreateDescriptorSet(info, sharedLayout, info.descriptorSet)) {
        cleanupImage();
        return false;
    }

    m_Textures[name] = info;
    ++g_textureLoadGeneration;
    LOGD("[TexturePool] Created %s: %s (%ux%u)", label, name.c_str(), info.width, info.height);
    return true;
}

bool TexturePool::LoadHeightmap16(const std::string& name,
                                  const std::string& filePath,
                                  SamplerType samplerType) {
    if (m_Textures.find(name) != m_Textures.end()) {
        m_Textures[name].refCount++;
        return true;
    }

    HeightmapPixels16 pixels;
    std::string errorMessage;
    if (!HeightmapLoader::LoadPng16(filePath, pixels, &errorMessage)) {
        LOGE("[TexturePool] Failed to load 16-bit heightmap '%s': %s",
             filePath.c_str(), errorMessage.c_str());
        return false;
    }

    if (!CreateHeightmap16FromMemory(name, pixels.width, pixels.height,
                                     pixels.samples.data(), samplerType)) {
        LOGE("[TexturePool] Failed to upload 16-bit heightmap: %s", filePath.c_str());
        return false;
    }
    return true;
}

bool TexturePool::LoadControlMapPixels8(const std::string& filePath,
                                        uint32_t& outWidth, uint32_t& outHeight,
                                        std::vector<uint8_t>& outRgba) {
    outWidth = 0;
    outHeight = 0;
    outRgba.clear();

    SDL_Surface* surface = LoadAssetImage(filePath.c_str());
    if (surface == nullptr) {
        LOGE("[TexturePool] LoadControlMapPixels8: failed to open '%s': %s",
             filePath.c_str(), SDL_GetError());
        return false;
    }

    // SDL_PIXELFORMAT_ABGR8888 在小端机器上的内存字节序就是 R,G,B,A，
    // 正是 VK_FORMAT_R8G8B8A8_UNORM 需要的通道顺序，不需要再做通道搬运。
    SDL_Surface* converted = SDL_ConvertSurface(surface, SDL_PIXELFORMAT_ABGR8888);
    SDL_DestroySurface(surface);
    if (converted == nullptr) {
        LOGE("[TexturePool] LoadControlMapPixels8: failed to convert '%s': %s",
             filePath.c_str(), SDL_GetError());
        return false;
    }

    outWidth = static_cast<uint32_t>(converted->w);
    outHeight = static_cast<uint32_t>(converted->h);
    outRgba.resize(static_cast<size_t>(outWidth) * static_cast<size_t>(outHeight) * 4);
    const auto* pixels = static_cast<const uint8_t*>(converted->pixels);
    for (uint32_t y = 0; y < outHeight; ++y) {
        // 保持顶左原点（与 HeightmapLoader 的约定一致），行序翻转由上传侧统一做。
        std::memcpy(outRgba.data() + static_cast<size_t>(y) * outWidth * 4,
                    pixels + static_cast<size_t>(y) * static_cast<size_t>(converted->pitch),
                    static_cast<size_t>(outWidth) * 4);
    }
    SDL_DestroySurface(converted);

    LOGD("[TexturePool] Decoded control map pixels: %s (%ux%u)",
         filePath.c_str(), outWidth, outHeight);
    return true;
}

bool TexturePool::UpdateHeightmapRegion16(const std::string& name,
                                          uint32_t x, uint32_t topRow,
                                          uint32_t width, uint32_t height,
                                          const uint16_t* fullSamples,
                                          uint32_t fullWidth) {
    return UpdateImage2DRegion(name, VK_FORMAT_R16_UNORM,
                               static_cast<uint32_t>(sizeof(uint16_t)),
                               x, topRow, width, height, fullSamples, fullWidth,
                               "UpdateHeightmapRegion16");
}

bool TexturePool::UpdateControlMapRegion8(const std::string& name,
                                          uint32_t x, uint32_t topRow,
                                          uint32_t width, uint32_t height,
                                          const uint8_t* fullSamples,
                                          uint32_t fullWidth) {
    return UpdateImage2DRegion(name, VK_FORMAT_R8G8B8A8_UNORM, 4,
                               x, topRow, width, height, fullSamples, fullWidth,
                               "UpdateControlMapRegion8");
}

bool TexturePool::CreateGrassMask8FromMemory(const std::string& name, uint32_t width,
                                             uint32_t height, const uint8_t* samples,
                                             SamplerType samplerType) {
    if (samples == nullptr || width == 0 || height == 0) {
        LOGE("[TexturePool] CreateGrassMask8FromMemory: invalid input for '%s' (%ux%u)",
             name.c_str(), width, height);
        return false;
    }
    // R8 单通道草密度图；可见阶段给 VERTEX|FRAGMENT（散布结果由 CPU 读取镜像，
    // 但保留顶点阶段便于以后把散布下放到 GPU 侧）。
    return CreateImage2DFromMemory(name, width, height, VK_FORMAT_R8_UNORM, 1,
                                   samples, samplerType,
                                   VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                                   "terrain grass mask (R8)");
}

bool TexturePool::UpdateGrassMaskRegion8(const std::string& name,
                                         uint32_t x, uint32_t topRow,
                                         uint32_t width, uint32_t height,
                                         const uint8_t* fullSamples,
                                         uint32_t fullWidth) {
    return UpdateImage2DRegion(name, VK_FORMAT_R8_UNORM, 1,
                               x, topRow, width, height, fullSamples, fullWidth,
                               "UpdateGrassMaskRegion8");
}

bool TexturePool::UpdateImage2DRegion(const std::string& name, VkFormat requiredFormat,
                                      uint32_t bytesPerPixel,
                                      uint32_t x, uint32_t topRow,
                                      uint32_t width, uint32_t height,
                                      const void* fullSamples,
                                      uint32_t fullWidth, const char* label) {
    auto it = m_Textures.find(name);
    if (it == m_Textures.end()) {
        LOGE("[TexturePool] %s: texture '%s' not found", label, name.c_str());
        return false;
    }
    TextureInfo& info = it->second;
    if (info.format != requiredFormat || fullSamples == nullptr || fullWidth == 0) {
        LOGE("[TexturePool] %s: '%s' has unexpected format (expected %d, got %d) or bad mirror "
             "(fullWidth=%u)",
             label, name.c_str(), static_cast<int>(requiredFormat),
             static_cast<int>(info.format), fullWidth);
        return false;
    }
    if (x >= info.width || topRow >= info.height) {
        LOGE("[TexturePool] %s: region origin (%u,%u) is outside the %ux%u image",
             label, x, topRow, info.width, info.height);
        return false;
    }

    const uint32_t regionWidth = std::min(width, info.width - x);
    const uint32_t regionHeight = std::min(height, info.height - topRow);
    if (regionWidth == 0 || regionHeight == 0) {
        return false;
    }

    const VkDeviceSize rowBytes =
        static_cast<VkDeviceSize>(regionWidth) * static_cast<VkDeviceSize>(bytesPerPixel);
    const VkDeviceSize regionBytes = rowBytes * static_cast<VkDeviceSize>(regionHeight);

    VmaStagingBuffer staging;
    if (!staging.Create(this, regionBytes)) {
        LOGE("[TexturePool] %s: staging buffer allocation failed (%llu bytes)",
             label, static_cast<unsigned long long>(regionBytes));
        return false;
    }

    // 与 CreateImage2DFromMemory 同一约定：CPU 顶左原点 → 引擎自底向上上传行序。
    auto* uploadPixels = static_cast<uint8_t*>(staging.mapped);
    const auto* sourcePixels = static_cast<const uint8_t*>(fullSamples);
    for (uint32_t row = 0; row < regionHeight; ++row) {
        const uint32_t sourceTopRow = topRow + (regionHeight - 1u - row);
        std::memcpy(uploadPixels + static_cast<size_t>(row) * static_cast<size_t>(rowBytes),
                    sourcePixels + (static_cast<size_t>(sourceTopRow) * fullWidth + x) *
                                       bytesPerPixel,
                    static_cast<size_t>(rowBytes));
    }

    // "交回传输 → 拷贝 → 交回采样"两段 barrier 与拷贝放进同一个命令缓冲，
    // 只提交/等待一次。不要退回成三次 TransitionImageLayout 调用：
    // 那个函数只认 UNDEFINED→TRANSFER_DST 与 TRANSFER_DST→SHADER_READ_ONLY
    // 两种组合，SHADER_READ_ONLY→TRANSFER_DST 会直接返回 false，
    // 于是整条局部写回通道会静默失效（地形笔刷改了数据但网格纹丝不动）。
    VkCommandBufferAllocateInfo commandAllocateInfo{};
    commandAllocateInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    commandAllocateInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    commandAllocateInfo.commandPool = m_CommandPool;
    commandAllocateInfo.commandBufferCount = 1;

    VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
    if (vkAllocateCommandBuffers(m_Device, &commandAllocateInfo, &commandBuffer) != VK_SUCCESS) {
        LOGE("[TexturePool] %s: command buffer allocation failed", label);
        return false;
    }

    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;

    bool submitted = false;
    if (vkBeginCommandBuffer(commandBuffer, &beginInfo) == VK_SUCCESS) {
        // 高度图常驻 SHADER_READ_ONLY_OPTIMAL（顶点着色器逐帧采样）。oldLayout 必须写真实
        // 布局：写 UNDEFINED 会丢弃整张图的内容，而我们只回写一个子区域。
        VkImageMemoryBarrier barrier{};
        barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = info.image;
        barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        barrier.subresourceRange.baseMipLevel = 0;
        barrier.subresourceRange.levelCount = 1;
        barrier.subresourceRange.baseArrayLayer = 0;
        barrier.subresourceRange.layerCount = 1;
        barrier.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        vkCmdPipelineBarrier(commandBuffer,
                             VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
                                 VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                             VK_PIPELINE_STAGE_TRANSFER_BIT,
                             0, 0, nullptr, 0, nullptr, 1, &barrier);

        VkBufferImageCopy copyRegion{};
        copyRegion.bufferOffset = 0;
        copyRegion.bufferRowLength = 0;
        copyRegion.bufferImageHeight = 0;
        copyRegion.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        copyRegion.imageSubresource.mipLevel = 0;
        copyRegion.imageSubresource.baseArrayLayer = 0;
        copyRegion.imageSubresource.layerCount = 1;
        // imageOffset 用底左原点：顶左行 topRow..topRow+regionHeight-1 翻转后
        // 落在 [height-topRow-regionHeight, height-topRow)。
        copyRegion.imageOffset = {
            static_cast<int32_t>(x),
            static_cast<int32_t>(info.height - topRow - regionHeight), 0};
        copyRegion.imageExtent = {regionWidth, regionHeight, 1};
        vkCmdCopyBufferToImage(commandBuffer, staging.buffer, info.image,
                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copyRegion);

        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(commandBuffer,
                             VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
                                 VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                             0, 0, nullptr, 0, nullptr, 1, &barrier);

        if (vkEndCommandBuffer(commandBuffer) == VK_SUCCESS) {
            VkSubmitInfo submitInfo{};
            submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
            submitInfo.commandBufferCount = 1;
            submitInfo.pCommandBuffers = &commandBuffer;
            if (vkQueueSubmit(m_Queue, 1, &submitInfo, VK_NULL_HANDLE) == VK_SUCCESS) {
                // 笔刷写回是低频编辑操作，直接等空闲换取"下一帧就能看到新高度"的简单语义。
                vkQueueWaitIdle(m_Queue);
                submitted = true;
            } else {
                LOGE("[TexturePool] %s: queue submit failed for '%s'", label, name.c_str());
            }
        }
    }
    vkFreeCommandBuffers(m_Device, m_CommandPool, 1, &commandBuffer);

    if (!submitted) {
        LOGE("[TexturePool] %s: '%s' region (%u,%u %ux%u) was not uploaded",
             label, name.c_str(), x, topRow, regionWidth, regionHeight);
    }
    return submitted;
}

bool TexturePool::LoadTexture2D(const std::string& name, const std::string& filePath, SamplerType samplerType) {
    return LoadTexture2D(name,filePath,samplerType,true);
}

bool TexturePool::LoadTexture2D(const std::string& name, const std::string& filePath, SamplerType samplerType,bool flipVertically) {
    try {
    if (m_Textures.find(name) != m_Textures.end()) {
        m_Textures[name].refCount++;
        return true;
    }

    std::string fullPath;
    
#ifdef __ANDROID__
fullPath = filePath;
    LOGD("[TexturePool] Android loading texture: %s", filePath.c_str());
#else
    fullPath = ProjectManager::GetInstance().ResolveAssetPath(filePath);
    if (fullPath.empty()) {
        LOGE("[TexturePool] Cannot resolve project texture: %s", filePath.c_str());
        return false;
    }
#endif

    const std::string fullPathExt = fullPath.size() >= 5 ? fullPath.substr(fullPath.size() - 5) : "";
    if (fullPathExt == ".ktx2") {
        if(!flipVertically){LOGE("[TexturePool] Unflipped image loading requires decoder pixels, not a KTX2 asset");return false;}
        return LoadTextureKtx2(name, fullPath, samplerType);
    }
    std::string ktx2Candidate = fullPath;
    const size_t dotPos = ktx2Candidate.find_last_of('.');
    if (dotPos != std::string::npos) {
        ktx2Candidate = ktx2Candidate.substr(0, dotPos) + ".ktx2";
    } else {
        ktx2Candidate += ".ktx2";
    }
    FILE* probe = flipVertically ? fopen(ktx2Candidate.c_str(), "rb") : nullptr;
    if (probe) {
        fclose(probe);
        return LoadTextureKtx2(name, ktx2Candidate, samplerType);
    }

    SDL_Surface* surface = nullptr;
    // DDS 解码像素缓冲：解码输出即 [R,G,B,A] 最终布局，直接构造 imageData（函数级，供下方公共路径使用）
    std::vector<uint8_t> ddsRGBA;
    int ddsW = 0, ddsH = 0;

    // DDS 解码路径：SDL_image 裁剪版无 DDS loader（实测 DXT1 也报 Unsupported image format）
    // DXT1/3/5 + ATI2(BC5)；BC7/BC6H 不支持（提示转 KTX2——引擎 KTX2 路径覆盖）
#ifndef __ANDROID__
    const size_t dotPosExt = fullPath.find_last_of('.');
    if (dotPosExt != std::string::npos) {
        std::string ext = fullPath.substr(dotPosExt);
        for (auto& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (ext == ".dds") {
            std::vector<uint8_t> ddsBytes;
            {
                FILE* f = fopen(fullPath.c_str(), "rb");
                if (!f) {
                    LOGE("[TexturePool] Failed to open DDS: %s", filePath.c_str());
                    return false;
                }
                fseek(f, 0, SEEK_END);
                const long len = ftell(f);
                fseek(f, 0, SEEK_SET);
                if (len <= 0) { fclose(f); LOGE("[TexturePool] Empty DDS: %s", filePath.c_str()); return false; }
                ddsBytes.resize(static_cast<size_t>(len));
                const size_t rd = fread(ddsBytes.data(), 1, ddsBytes.size(), f);
                fclose(f);
                if (rd != ddsBytes.size()) { LOGE("[TexturePool] Failed to read DDS: %s", filePath.c_str()); return false; }
            }
            if (!DdsDecoder::Decode(ddsBytes.data(), ddsBytes.size(), ddsW, ddsH, ddsRGBA)) {
                LOGE("[TexturePool] Unsupported DDS format (BC7/BC6H/BC4?): %s - please convert to KTX2 (engine BasisU path supports BC7/ASTC)", filePath.c_str());
                return false;
            }
            LOGD("[TexturePool] DDS decoded: %s (%dx%d)", filePath.c_str(), ddsW, ddsH);
            // DDS 解码器输出 = 小端 RGBA8888 字节序 [R,G,B,A]（top-down）——直接构造最终布局，
            // 不走 ConvertSurface/通道修复链（那套假设 [A,B,G,R]，会重排成彩色斑点）
        }
    }
#endif
    
#ifdef __ANDROID__
    // Android: 使用SDL_IOStream加载assets中的文件
    surface = Core::ImageIO::Load(fullPath.c_str());
    if (surface == nullptr) {
        LOGE("[TexturePool] Failed to load texture from IO: %s", filePath.c_str());
        LOGE("[TexturePool] SDL Error: %s", SDL_GetError());
        return false;
    }
#else
    if (ddsRGBA.empty()) {
        surface = LoadAssetImage(fullPath.c_str());
        if (surface == nullptr) {
            LOGE("[TexturePool] Failed to load texture: %s", filePath.c_str());
            LOGE("[TexturePool] Full path: %s", fullPath.c_str());
            LOGE("[TexturePool] SDL Error: %s", SDL_GetError());
            return false;
        }
    }
#endif
    
    const bool ddsDecoded = !ddsRGBA.empty();
    LOGD("[TexturePool] Successfully loaded texture: %s (%dx%d)", filePath.c_str(),
         ddsDecoded ? ddsW : surface->w, ddsDecoded ? ddsH : surface->h);

    TextureInfo info;
    info.width = ddsDecoded ? ddsW : surface->w;
    info.height = ddsDecoded ? ddsH : surface->h;
    info.format = VK_FORMAT_R8G8B8A8_UNORM;
    info.isCubemap = false;
    info.imageRowsFlipped = flipVertically;
    info.samplerType = samplerType;
    info.refCount = 1;
info.mipLevels = 1;
    if ((info.width > 1 || info.height > 1) && samplerType != SamplerType::Nearest && samplerType != SamplerType::LinearEnvironmentNoMip) {
        info.mipLevels = 1 + static_cast<uint32_t>(std::floor(std::log2(static_cast<double>(std::max(info.width, info.height)))));
    }

    bool hasAlpha = false;
    std::vector<unsigned char> imageData;
    if (ddsDecoded) {
imageData.resize((size_t)ddsW * ddsH * 4);
        for (int y = 0; y < ddsH; y++) {
            const unsigned char* src = ddsRGBA.data() + (size_t)y * ddsW * 4;
            unsigned char* dst = imageData.data() + (size_t)(flipVertically ? ddsH - 1 - y : y) * ddsW * 4;
            memcpy(dst, src, (size_t)ddsW * 4);
        }
    } else {
        SDL_Surface* converted = SDL_ConvertSurface(surface, SDL_PIXELFORMAT_RGBA8888);
        SDL_DestroySurface(surface);

        if (converted == nullptr) {
            LOGE("[TexturePool] Failed to convert surface: %s", SDL_GetError());
            return false;
        }

        // 修复颜色通道顺序：SDL_PIXELFORMAT_RGBA8888在小端系统上是ABGR布局
        // 需要转换为RGBA布局以匹配VK_FORMAT_R8G8B8A8_UNORM
        unsigned char* pixels = (unsigned char*)converted->pixels;
        int width = converted->w;
        int height = converted->h;
        int pitch = converted->pitch;

        imageData.resize((size_t)width * height * 4);

        for (int y = 0; y < height; y++) {
            for (int x = 0; x < width; x++) {
                unsigned char a = pixels[y * pitch + x * 4 + 0];
                unsigned char b = pixels[y * pitch + x * 4 + 1];
                unsigned char g = pixels[y * pitch + x * 4 + 2];
                unsigned char r = pixels[y * pitch + x * 4 + 3];

                // 翻转y轴：Vulkan纹理原点是左下角，SDL图像原点是左上角
                int flippedY = flipVertically ? height - 1 - y : y;

                // 转换为RGBA布局: R G B A
                imageData[(flippedY * width + x) * 4 + 0] = r;
                imageData[(flippedY * width + x) * 4 + 1] = g;
                imageData[(flippedY * width + x) * 4 + 2] = b;
                imageData[(flippedY * width + x) * 4 + 3] = a;
            }
        }

        SDL_DestroySurface(converted);
    }

    if (!CreateTextureImage(info.width, info.height, info.format, info.mipLevels, info.image, info.imageAllocation)) {
        return false;
    }

    // Full decoded alpha scan and conservative block cache (RT cutoff 0.5=128).
    // FBX 等非 glTF 资产的 MASK 标志在导入时丢失（alphaMode 恒 0），树叶/藤蔓
    // 依赖这里的数据驱动标记恢复镂空语义。误报面可控：纯不透明贴图 alpha 恒 255。
    auto alphaClassification=std::make_shared<TextureAlphaClassification>();
    alphaClassification->Build(imageData.data(),imageData.size(),info.width,info.height);
    info.alphaCutout=alphaClassification->width && alphaClassification->minimum<128;
    info.alphaClassification=std::move(alphaClassification);

    if (!TransitionImageLayout(info.image, info.format, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL)) {
        return false;
    }

    // ④ VMA staging：RAII
    VmaStagingBuffer staging;
    VkDeviceSize imageSize = imageData.size();
    if (!staging.Create(this, imageSize)) {
        return false;
    }
    memcpy(staging.mapped, imageData.data(), (size_t)imageSize);

    VkCommandBuffer commandBuffer;
    VkCommandBufferAllocateInfo cmdAllocInfo = {};
    cmdAllocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cmdAllocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cmdAllocInfo.commandPool = m_CommandPool;
    cmdAllocInfo.commandBufferCount = 1;

    vkAllocateCommandBuffers(m_Device, &cmdAllocInfo, &commandBuffer);

    VkCommandBufferBeginInfo cmdBeginInfo2 = {};
    cmdBeginInfo2.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    cmdBeginInfo2.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(commandBuffer, &cmdBeginInfo2);

    VkBufferImageCopy region = {};
    region.bufferOffset = 0;
    region.bufferRowLength = 0;  // 0 表示紧密排列的数据
    region.bufferImageHeight = 0; // 0 表示紧密排列的数据
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.mipLevel = 0;
    region.imageSubresource.layerCount = 1;
    region.imageOffset = {0, 0, 0};
    region.imageExtent = {info.width, info.height, 1};

    vkCmdCopyBufferToImage(commandBuffer, staging.buffer, info.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

    // ===== 生成 mip 链（GPU blit 逐级 2x 缩小；纹理带宽优化核心）=====
    // Every blit source must transition from the previous write, including mips > 0.
    for(uint32_t mip=1;mip<info.mipLevels;++mip){
        VkImageMemoryBarrier src{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        src.oldLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;src.newLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        src.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;src.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
        src.srcQueueFamilyIndex=src.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;src.image=info.image;
        src.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,mip-1,1,0,1};
        VkImageMemoryBarrier dst{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        dst.oldLayout=VK_IMAGE_LAYOUT_UNDEFINED;dst.newLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        dst.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
        dst.srcQueueFamilyIndex=dst.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;dst.image=info.image;
        dst.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,mip,1,0,1};
        VkImageMemoryBarrier barriers[]={src,dst};
        vkCmdPipelineBarrier(commandBuffer,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,0,nullptr,2,barriers);
        VkImageBlit blit{};blit.srcSubresource={VK_IMAGE_ASPECT_COLOR_BIT,mip-1,0,1};blit.dstSubresource={VK_IMAGE_ASPECT_COLOR_BIT,mip,0,1};
        blit.srcOffsets[1]={std::max(1,int32_t(info.width)>>(mip-1)),std::max(1,int32_t(info.height)>>(mip-1)),1};
        blit.dstOffsets[1]={std::max(1,int32_t(info.width)>>mip),std::max(1,int32_t(info.height)>>mip),1};
        vkCmdBlitImage(commandBuffer,info.image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,info.image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&blit,VK_FILTER_LINEAR);
    }
    VkImageMemoryBarrier final[2]{};uint32_t finalCount=0;
    if(info.mipLevels>1){auto& b=final[finalCount++];b.sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        b.oldLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;b.srcAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
        b.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,info.mipLevels-1,0,1};}
    auto& last=final[finalCount++];last.sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    last.oldLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;last.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
    last.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,info.mipLevels-1,1,0,1};
    for(uint32_t i=0;i<finalCount;++i){auto& b=final[i];b.newLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        b.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;b.image=info.image;b.srcQueueFamilyIndex=b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;}
    vkCmdPipelineBarrier(commandBuffer,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,0,0,nullptr,0,nullptr,finalCount,final);

    vkEndCommandBuffer(commandBuffer);

    VkSubmitInfo submitInfo = {};
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &commandBuffer;

    vkQueueSubmit(m_Queue, 1, &submitInfo, VK_NULL_HANDLE);
    vkQueueWaitIdle(m_Queue);

    vkFreeCommandBuffers(m_Device, m_CommandPool, 1, &commandBuffer);
    // staging 由 VmaStagingBuffer RAII 自动销毁（④）

    // 确保图像布局完全转换后再创建图像视图
    // 
VkCommandBuffer syncCommandBuffer;
    VkCommandBufferAllocateInfo syncCmdAllocInfo = {};
    syncCmdAllocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    syncCmdAllocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    syncCmdAllocInfo.commandPool = m_CommandPool;
    syncCmdAllocInfo.commandBufferCount = 1;
    vkAllocateCommandBuffers(m_Device, &syncCmdAllocInfo, &syncCommandBuffer);

    VkCommandBufferBeginInfo syncCmdBeginInfo = {};
    syncCmdBeginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    syncCmdBeginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(syncCommandBuffer, &syncCmdBeginInfo);

    // 添加内存屏障确保布局转换完成
    VkImageMemoryBarrier syncBarrier = {};
    syncBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    syncBarrier.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    syncBarrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    syncBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    syncBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    syncBarrier.image = info.image;
    syncBarrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    syncBarrier.subresourceRange.baseMipLevel = 0;
    syncBarrier.subresourceRange.levelCount = 1;
    syncBarrier.subresourceRange.baseArrayLayer = 0;
    syncBarrier.subresourceRange.layerCount = 1;

    vkCmdPipelineBarrier(syncCommandBuffer, 
                        VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 
                        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 
                        0, 0, nullptr, 0, nullptr, 1, &syncBarrier);

    vkEndCommandBuffer(syncCommandBuffer);

    VkSubmitInfo syncSubmitInfo = {};
    syncSubmitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    syncSubmitInfo.commandBufferCount = 1;
    syncSubmitInfo.pCommandBuffers = &syncCommandBuffer;

    vkQueueSubmit(m_Queue, 1, &syncSubmitInfo, VK_NULL_HANDLE);
    vkQueueWaitIdle(m_Queue);

    vkFreeCommandBuffers(m_Device, m_CommandPool, 1, &syncCommandBuffer);

    // 创建 image view（必须在此：descriptor 写入时视图必须有效，否则 GPU 读空视图不渲染）
    if (!CreateImageView(info.image, info.format, VK_IMAGE_ASPECT_COLOR_BIT, false, info.mipLevels, info.imageView)) {
        LOGE("[TexturePool] Failed to create image view: %s", filePath.c_str());
        return false;
    }

    // 创建描述符集（布局为全池共享，按 stageFlags 缓存）
    VkDescriptorSetLayout sharedLayout = GetSharedLayout(VK_SHADER_STAGE_FRAGMENT_BIT);
    if (sharedLayout == VK_NULL_HANDLE) {
        return false;
    }
    if (!CreateDescriptorSet(info, sharedLayout, info.descriptorSet)) {
        return false;
    }

    m_Textures[name] = info;
    ++g_textureLoadGeneration;
    return true;
    } catch (const std::exception& ex) {
        LOGE("[TexturePool] EXCEPTION in LoadTexture2D(%s): %s", filePath.c_str(), ex.what());
        return false;
    } catch (...) {
        LOGE("[TexturePool] UNKNOWN EXCEPTION in LoadTexture2D(%s)", filePath.c_str());
        return false;
    }
}

const TextureInfo* TexturePool::GetTexture(const std::string& name) const
{
    auto it = m_Textures.find(name);
    if (it != m_Textures.end()) {
        return &it->second;
    }
    return nullptr;
}

VkDescriptorSet TexturePool::GetDescriptorSet(const std::string& name) const
{
    auto it = m_Textures.find(name);
    if (it != m_Textures.end()) {
        return it->second.descriptorSet;
    }
    return VK_NULL_HANDLE;
}

VkImageView TexturePool::GetImageView(const std::string& name) const
{
    auto it = m_Textures.find(name);
    if (it != m_Textures.end()) {
        return it->second.imageView;
    }
    return VK_NULL_HANDLE;
}

VkSampler TexturePool::GetSampler(const std::string& name) const
{
    auto it = m_Textures.find(name);
    if (it != m_Textures.end()) {
        auto samplerIt = m_SamplerPool.find(it->second.samplerType);
        if (samplerIt != m_SamplerPool.end()) {
            return samplerIt->second;
        }
    }
    return VK_NULL_HANDLE;
}

VkSampler TexturePool::GetSamplerByType(SamplerType type) const
{
    auto it = m_SamplerPool.find(type);
    if (it != m_SamplerPool.end()) {
        return it->second;
    }
    return VK_NULL_HANDLE;
}

void TexturePool::AddRef(const std::string& name)
{
    auto it = m_Textures.find(name);
    if (it != m_Textures.end()) {
        it->second.refCount++;
    }
}

void TexturePool::Release(const std::string& name)
{
    auto it = m_Textures.find(name);
    if (it != m_Textures.end()) {
        it->second.refCount--;
        if (it->second.refCount <= 0) {
            // ③ 延迟销毁：不再立即销毁 GPU 资源。正在执行/排队中的命令缓冲
            // 可能仍采样这张纹理，立即销毁是 use-after-free；
            // 改为挂入待销毁队列，由帧循环安全点 DrainPendingDestroy 推进。
            QueueTextureDestroy(it->second.image, it->second.imageView, it->second.imageAllocation);
            m_Textures.erase(it);
        }
    }
}

void TexturePool::QueueTextureDestroy(VkImage image, VkImageView imageView, VmaAllocation allocation)
{
    if (image == VK_NULL_HANDLE && imageView == VK_NULL_HANDLE && allocation == nullptr) {
        return;
    }
    m_PendingDestroy.push_back(PendingTextureDestroy{image, imageView, allocation, 0});
}

void TexturePool::DrainPendingDestroy()
{
    if (m_PendingDestroy.empty()) {
        return;
    }

    // framesWaited 计数推进而非帧序号比对：加载页/项目管理器早退帧同样调用
    // 本函数（调用点在 fence 等待之后的公共路径），暂停时队列保持不动不误删。
    size_t write = 0;
    size_t destroyed = 0;
    for (size_t i = 0; i < m_PendingDestroy.size(); ++i) {
        PendingTextureDestroy& entry = m_PendingDestroy[i];
        if (++entry.framesWaited >= kDeferredDestroyFrames) {
            if (entry.imageView != VK_NULL_HANDLE) {
                vkDestroyImageView(m_Device, entry.imageView, m_Allocator);
            }
            DestroyImageVMA(entry.image, entry.allocation);
            ++destroyed;
        } else {
            m_PendingDestroy[write++] = entry;
        }
    }
    m_PendingDestroy.resize(write);

    if (destroyed > 0) {
        LOGI("[TexturePool] drained %zu deferred texture destroy(s), %zu still pending",
             destroyed, m_PendingDestroy.size());
    }
}

void TexturePool::Cleanup()
{
    // ④ 诊断：销毁前的 VMA 统计（简版）。AllocationCount << 纹理数 = 子分配生效。
    if (m_Vma != nullptr) {
        char* vmaStats = nullptr;
        vmaBuildStatsString(m_Vma, &vmaStats, VK_FALSE);
        LOGI("[TexturePool] VMA stats at cleanup: %s", vmaStats ? vmaStats : "(null)");
        if (vmaStats) {
            vmaFreeStatsString(m_Vma, vmaStats);
        }
    }

    // 延迟销毁队列（③）：关停路径不再有新帧引用，未到期的条目直接全部销毁。
    for (auto& entry : m_PendingDestroy) {
        if (entry.imageView != VK_NULL_HANDLE) {
            vkDestroyImageView(m_Device, entry.imageView, m_Allocator);
        }
        DestroyImageVMA(entry.image, entry.allocation);
    }
    m_PendingDestroy.clear();

    for (auto& pair : m_Textures) {
        TextureInfo& info = pair.second;
        if (info.imageView != VK_NULL_HANDLE) {
            vkDestroyImageView(m_Device, info.imageView, m_Allocator);
        }
        DestroyImageVMA(info.image, info.imageAllocation);
    }
    m_Textures.clear();
    m_EnvironmentMap.clear();
    m_EnvironmentIrradiance.clear();
    m_EnvironmentReflection.clear();m_EnvironmentBrdf.clear();m_EnvironmentIrradianceScale=1;

    // 销毁共享描述符集布局
    for (auto& [stages, layout] : m_SharedLayouts) {
        if (layout != VK_NULL_HANDLE) {
            vkDestroyDescriptorSetLayout(m_Device, layout, m_Allocator);
        }
    }
    m_SharedLayouts.clear();

    CleanupSamplerPool();

    if (m_DescriptorPool != VK_NULL_HANDLE) {
        vkDestroyDescriptorPool(m_Device, m_DescriptorPool, m_Allocator);
        m_DescriptorPool = VK_NULL_HANDLE;
    }

    // ④ 所有 VMA 分配（纹理/暂存）已在此前全部销毁，最后拆分配器。
    if (m_Vma != nullptr) {
        vmaDestroyAllocator(m_Vma);
        m_Vma = nullptr;
    }
}

void TexturePool::ResetDescriptorPool()
{
    if (m_DescriptorPool == VK_NULL_HANDLE) {
        return;
    }
    
    // 
VkResult result = vkResetDescriptorPool(m_Device, m_DescriptorPool, 0);
    if (result != VK_SUCCESS) {
        // 如果重置失败，尝试销毁并重新创建
        vkDestroyDescriptorPool(m_Device, m_DescriptorPool, m_Allocator);
        m_DescriptorPool = VK_NULL_HANDLE;
        
        // 重新创建描述符池
        VkDescriptorPoolSize poolSizes[] = {
            { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1000 }
        };
        
        VkDescriptorPoolCreateInfo poolInfo = {};
        poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        poolInfo.poolSizeCount = 1;
        poolInfo.pPoolSizes = poolSizes;
        poolInfo.maxSets = 1000;
        
        result = vkCreateDescriptorPool(m_Device, &poolInfo, m_Allocator, &m_DescriptorPool);
        if (result != VK_SUCCESS) {
            // 记录错误
        }
    }
    
    // 重置后旧 set 全部失效：先清引用，再为存活纹理重建描述符集，
    // 否则 GetDescriptorSet 返回 NULL / 调用方持有悬空句柄 → 静默丢渲染。
    for (auto& pair : m_Textures) {
        TextureInfo& info = pair.second;
        info.descriptorSet = VK_NULL_HANDLE;
        if (info.imageView == VK_NULL_HANDLE) {
            continue;
        }
        VkDescriptorSetLayout layout = GetSharedLayout(info.descriptorStages);
        if (layout == VK_NULL_HANDLE || !CreateDescriptorSet(info, layout, info.descriptorSet)) {
            LOGE("[TexturePool] Failed to rebuild descriptor set after pool reset: %s", pair.first.c_str());
        }
    }
    LOGI("[TexturePool] Descriptor pool reset, rebuilt %zu texture descriptor sets", m_Textures.size());
}

VkDescriptorSetLayout TexturePool::GetSharedLayout(VkShaderStageFlags stageFlags) {
    const uint32_t key = static_cast<uint32_t>(stageFlags);
    auto it = m_SharedLayouts.find(key);
    if (it != m_SharedLayouts.end()) {
        return it->second;
    }

    VkDescriptorSetLayoutBinding binding = {};
    binding.binding = 0;
    binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    binding.descriptorCount = 1;
    binding.stageFlags = stageFlags;
    binding.pImmutableSamplers = nullptr;

    VkDescriptorSetLayoutCreateInfo createInfo = {};
    createInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    createInfo.bindingCount = 1;
    createInfo.pBindings = &binding;

    VkDescriptorSetLayout layout = VK_NULL_HANDLE;
    VkResult err = vkCreateDescriptorSetLayout(m_Device, &createInfo, m_Allocator, &layout);
    if (err != VK_SUCCESS) {
        LOGE("[TexturePool] Failed to create shared descriptor set layout (stageFlags=%u)", key);
        return VK_NULL_HANDLE;
    }
    m_SharedLayouts.emplace(key, layout);
    LOGD("[TexturePool] Created shared descriptor set layout (stageFlags=%u)", key);
    return layout;
}

bool TexturePool::CreateDescriptorSet(const TextureInfo& info, VkDescriptorSetLayout layout, VkDescriptorSet& descriptorSet) {
    if (m_DescriptorPool == VK_NULL_HANDLE) {
        return false;
    }

    // 分配描述符集
    VkDescriptorSetAllocateInfo allocInfo = {};
    allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    allocInfo.descriptorPool = m_DescriptorPool;
    allocInfo.descriptorSetCount = 1;
    allocInfo.pSetLayouts = &layout;

    VkResult err = vkAllocateDescriptorSets(m_Device, &allocInfo, &descriptorSet);
    if (err != VK_SUCCESS) {
        // 池满（VK_ERROR_OUT_OF_POOL_MEMORY）：销毁重建 2 倍容量池并重试一次
        const int newSets = m_DescriptorPoolMaxSets * 2;
        LOGD("[TexturePool] Descriptor pool full (%d sets), rebuilding to %d", m_DescriptorPoolMaxSets, newSets);
        vkDestroyDescriptorPool(m_Device, m_DescriptorPool, m_Allocator);
        VkDescriptorPoolSize growSize = {};
        growSize.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        growSize.descriptorCount = newSets;
        VkDescriptorPoolCreateInfo growInfo = {};
        growInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        growInfo.poolSizeCount = 1;
        growInfo.pPoolSizes = &growSize;
        growInfo.maxSets = newSets;
        if (vkCreateDescriptorPool(m_Device, &growInfo, m_Allocator, &m_DescriptorPool) != VK_SUCCESS) {
            m_DescriptorPool = VK_NULL_HANDLE;
            return false;
        }
        m_DescriptorPoolMaxSets = newSets;
        allocInfo.descriptorPool = m_DescriptorPool;
        err = vkAllocateDescriptorSets(m_Device, &allocInfo, &descriptorSet);
        if (err != VK_SUCCESS) {
            return false;
        }
    }

    // 更新描述符集
    VkDescriptorImageInfo imageInfo = {};
    imageInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    imageInfo.imageView = info.imageView;
    imageInfo.sampler = m_SamplerPool.at(info.samplerType);

    VkWriteDescriptorSet descriptorWrite = {};
    descriptorWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    descriptorWrite.dstSet = descriptorSet;
    descriptorWrite.dstBinding = 0;
    descriptorWrite.dstArrayElement = 0;
    descriptorWrite.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    descriptorWrite.descriptorCount = 1;
    descriptorWrite.pImageInfo = &imageInfo;

    vkUpdateDescriptorSets(m_Device, 1, &descriptorWrite, 0, nullptr);

    return true;
}

bool TexturePool::ReloadTexture2D(const std::string& name, const std::string& filePath) {
    auto it = m_Textures.find(name);
    if (it == m_Textures.end()) {
        return LoadTexture2D(name, filePath);
    }

    const SamplerType samplerType = it->second.samplerType;
    const int refCount = it->second.refCount > 0 ? it->second.refCount : 1;
    TextureInfo oldInfo = it->second;   // 拷贝旧句柄（未销毁，失败可回滚）

    // LoadTexture2D 对同名条目早退，先摘除旧条目（GPU 资源句柄已在 oldInfo 中保留）。
    m_Textures.erase(it);

    // 以临时 key 加载新副本：新 VkImage/View/DescriptorSet 全部独立生成，
    // 加载失败（DCC 保存到一半/格式损坏）时旧资源原样放回——回滚语义与 ShaderHotReload 一致。
    const std::string tmpKey = name + "__hotreload_tmp";
    if (!LoadTexture2D(tmpKey, filePath, samplerType, oldInfo.imageRowsFlipped)) {
        oldInfo.refCount = refCount;
        m_Textures[name] = oldInfo;
        LOGE("[TexturePool] hot reload failed, kept old texture: %s", filePath.c_str());
        return false;
    }

    TextureInfo newInfo = m_Textures[tmpKey];
    newInfo.refCount = refCount;
    newInfo.avgLuma = -1.0f;            // 下游（如自动曝光统计）按需重算
    m_Textures.erase(tmpKey);
    m_Textures[name] = newInfo;

    // 旧 GPU 资源走延迟销毁队列（③）：不再 vkQueueWaitIdle 硬等待。
    // Poll 安全点之后还要等 kDeferredDestroyFrames 个 drain 才真正销毁，
    // 比队列等待更强：覆盖所有排队中帧的引用，且不阻塞当帧 CPU。
    QueueTextureDestroy(oldInfo.image, oldInfo.imageView, oldInfo.imageAllocation);

    LOGI("[TexturePool] hot reloaded texture: %s (%ux%u)", name.c_str(), newInfo.width, newInfo.height);

    for (const auto& listener : m_ReloadListeners) {
        try {
            listener(name);
        } catch (...) {
            LOGE("[TexturePool] reload listener exception for %s", name.c_str());
        }
    }
    return true;
}

bool TexturePool::ReloadTextureByPath(const std::string& resolvedPath) {
    if (resolvedPath.empty()) return false;
    for (const auto& pair : m_Textures) {
        if (pair.second.isCubemap) continue;   // 天空盒 HDR 等不走 name==path 约定
        const std::string resolved = ProjectManager::GetInstance().ResolveAssetPath(pair.first);
        if (!resolved.empty() && resolved == resolvedPath) {
            return ReloadTexture2D(pair.first, pair.first);
        }
    }
    return false;   // 未加载过：首次加载自然取到新文件
}

bool TexturePool::UpdateTextureSampler(const std::string& name, SamplerType newSamplerType)
{
    auto it = m_Textures.find(name);
    if (it == m_Textures.end()) {
        return false;
    }

    TextureInfo& info = it->second;
    
    // 如果采样器类型没有变化，直接返回
    if (info.samplerType == newSamplerType) {
        return true;
    }

    // 
info.samplerType = newSamplerType;

    // 更新描述符集
    if (info.descriptorSet != VK_NULL_HANDLE) {
        VkDescriptorImageInfo imageInfo = {};
        imageInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        imageInfo.imageView = info.imageView;
        imageInfo.sampler = m_SamplerPool.at(newSamplerType);

        VkWriteDescriptorSet descriptorWrite = {};
        descriptorWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        descriptorWrite.dstSet = info.descriptorSet;
        descriptorWrite.dstBinding = 0;
        descriptorWrite.dstArrayElement = 0;
        descriptorWrite.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        descriptorWrite.descriptorCount = 1;
        descriptorWrite.pImageInfo = &imageInfo;

        vkUpdateDescriptorSets(m_Device, 1, &descriptorWrite, 0, nullptr);
    }

    return true;
}

// 选择 BasisU 转码目标格式（按设备硬件解码能力）：桌面 BC7 / 移动 ASTC / 兜底 BC3
ktx_transcode_fmt_e TexturePool::SelectTranscodeFormat() {
    VkFormatProperties props;
    vkGetPhysicalDeviceFormatProperties(m_PhysicalDevice, VK_FORMAT_BC7_UNORM_BLOCK, &props);
    if (props.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) {
        return KTX_TTF_BC7_RGBA;   // 桌面 NVIDIA/AMD/Intel
    }
    vkGetPhysicalDeviceFormatProperties(m_PhysicalDevice, VK_FORMAT_ASTC_4x4_UNORM_BLOCK, &props);
    if (props.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) {
        return KTX_TTF_ASTC_4x4_RGBA;   // 移动 Mali/Adreno（BC7 不支持时）
}
    return KTX_TTF_BC3_RGBA;   // 兜底（BC1/BC3 广泛支持）
}



// Keep the established engine upload orientation, but distinguish texel rows
// from compressed-block rows. RGBA16F KTX2 data must never use BC's 16B/4x4
// stride: doing so changes unrelated texels and leaves most rows untouched.
#ifdef _WIN32
static void FlipKtx2Vertically(ktxTexture2* tex) {
    if(tex->numDimensions!=2||!tex->pData)return;
    uint32_t blockWidth=4,blockHeight=4,blockBytes=16;
    if(tex->isCompressed){
        switch(VkFormat(tex->vkFormat)){
        case VK_FORMAT_BC1_RGB_UNORM_BLOCK:case VK_FORMAT_BC1_RGB_SRGB_BLOCK:
        case VK_FORMAT_BC1_RGBA_UNORM_BLOCK:case VK_FORMAT_BC1_RGBA_SRGB_BLOCK:
        case VK_FORMAT_BC4_UNORM_BLOCK:case VK_FORMAT_BC4_SNORM_BLOCK:blockBytes=8;break;
        case VK_FORMAT_BC2_UNORM_BLOCK:case VK_FORMAT_BC2_SRGB_BLOCK:
        case VK_FORMAT_BC3_UNORM_BLOCK:case VK_FORMAT_BC3_SRGB_BLOCK:
        case VK_FORMAT_BC5_UNORM_BLOCK:case VK_FORMAT_BC5_SNORM_BLOCK:
        case VK_FORMAT_BC6H_UFLOAT_BLOCK:case VK_FORMAT_BC6H_SFLOAT_BLOCK:
        case VK_FORMAT_BC7_UNORM_BLOCK:case VK_FORMAT_BC7_SRGB_BLOCK:
        case VK_FORMAT_ASTC_4x4_UNORM_BLOCK:case VK_FORMAT_ASTC_4x4_SRGB_BLOCK:break;
        default:LOGW("[TexturePool] KTX2 vertical flip unsupported block format: %d",int(tex->vkFormat));return;
        }
    }
    for(ktx_uint32_t level=0;level<tex->numLevels;++level){
        const uint32_t width=std::max(1u,tex->baseWidth>>level),height=std::max(1u,tex->baseHeight>>level);
        const ktx_size_t rowBytes=tex->isCompressed?ktx_size_t((width+blockWidth-1)/blockWidth)*blockBytes:
            g_ktx.GetRowPitch(reinterpret_cast<ktxTexture*>(tex),level);
        const uint32_t rows=tex->isCompressed?(height+blockHeight-1)/blockHeight:height;
        for(uint32_t layer=0;layer<std::max(1u,tex->numLayers);++layer)for(uint32_t face=0;face<std::max(1u,tex->numFaces);++face){
            ktx_size_t offset=0;
            if(ktxTexture_GetImageOffset(reinterpret_cast<ktxTexture*>(tex),level,layer,face,&offset)!=KTX_SUCCESS||
               offset>tex->dataSize||(rows>0&&(rowBytes>(tex->dataSize-offset)/rows))){
                LOGE("[TexturePool] KTX2 row layout exceeds image data at mip %u",level);return;
            }
            auto* data=tex->pData+offset;
            for(uint32_t row=0;row<rows/2;++row){
                auto* top=data+ktx_size_t(row)*rowBytes;auto* bottom=data+ktx_size_t(rows-1-row)*rowBytes;
                for(ktx_size_t byte=0;byte<rowBytes;++byte)std::swap(top[byte],bottom[byte]);
            }
        }
    }
}
#endif

bool TexturePool::LoadTextureKtx2(const std::string& name, const std::string& filePath, SamplerType samplerType) {
#ifdef _WIN32
    if (m_Textures.find(name) != m_Textures.end()) {
        m_Textures[name].refCount++;
        return true;
    }

    std::string fullPath;
#ifdef __ANDROID__
    fullPath = filePath;
#else
    fullPath = ProjectManager::GetInstance().ResolveAssetPath(filePath);
    if (fullPath.empty()) {
        LOGE("[TexturePool] Cannot resolve project KTX2 texture: %s", filePath.c_str());
        return false;
    }
#endif

    if (!g_ktx.Init()) {
        return false;
    }

    // 1. 读 KTX2（含全部 mip 数据）
    ktxTexture2* ktxTex = nullptr;
    KTX_error_code err = g_ktx.CreateFromNamedFile(fullPath.c_str(), KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT, &ktxTex);
    if (err != KTX_SUCCESS) {
        LOGE("[TexturePool] Failed to load KTX2: %s (%s)", fullPath.c_str(), g_ktx.ErrorString(err));
        return false;
    }

    // 全黑 MR 纹理（如 IDKEngine Sponza 资产）→ avgLuma≈0 → ModelRenderer 回退默认参数（防 roughness=0 全镜面）
    float avgLuma = -1.0f;
    if (g_ktx.NeedsTranscoding(ktxTex)) {
        KTX_error_code statErr = g_ktx.TranscodeBasis(ktxTex, KTX_TTF_RGBA32, 0);
        if (statErr == KTX_SUCCESS) {
            unsigned char* data = ktxTex->pData;   // ktxTexture2 继承 ktxTexture 的 pData（动态加载 ktx.dll，无 GetData 导出链接）
            ktx_size_t sz = ktxTex->dataSize;
            uint32_t w = ktxTex->baseWidth, h = ktxTex->baseHeight;
            double sum = 0.0; uint64_t cnt = 0;
            if (data && w > 0 && h > 0) {
                for (uint32_t y = 0; y < h; y += 16) {
                    for (uint32_t x = 0; x < w; x += 16) {
                        size_t off = ((size_t)y * w + x) * 4;
                        if (off + 3 < sz) {
                            sum += (data[off] + data[off + 1] + data[off + 2]) / 3.0 / 255.0;
                            cnt++;
                        }
                    }
                }
                if (cnt) avgLuma = (float)(sum / cnt);
            }
            // ⚠️ ktx 不允许转码后再转码（Operation not allowed）——销毁后重新加载原始数据，下方 2 正常转 BC7
            g_ktx.Destroy(ktxTex);
            err = g_ktx.CreateFromNamedFile(fullPath.c_str(), KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT, &ktxTex);
            if (err != KTX_SUCCESS) {
                LOGE("[TexturePool] KTX2 reload (after stat) failed: %s", g_ktx.ErrorString(err));
                return false;
            }
        }
    }

    if (g_ktx.NeedsTranscoding(ktxTex)) {
        err = g_ktx.TranscodeBasis(ktxTex, SelectTranscodeFormat(), 0);
        if (err != KTX_SUCCESS) {
            LOGE("[TexturePool] KTX2 transcode failed: %s", g_ktx.ErrorString(err));
            g_ktx.Destroy(ktxTex);
            return false;
        }
    }

    // 3. 上传前翻转 Y（KTX2 bottom-left -> top-left，定义见文件级 FlipKtx2Vertically）
    FlipKtx2Vertically(ktxTex);

    // 3. ④ 自研 VMA 上传（替代 ktxTexture2_VkUpload）：ktx 内部对每张纹理
    // 独立 vkAllocateMemory，会快速消耗 maxMemoryAllocationCount（移动端
    // 256~4096 硬约束）。转码后的数据 blob 经 VMA staging 逐 mip/face 拷入
    // VMA 子分配的 image，与池内其余纹理路径一致。
    const uint32_t ktxLayerCount = (ktxTex->isCubemap == KTX_TRUE) ? 6u : 1u;
    const uint32_t ktxLevelCount = ktxTex->numLevels;
    const ktx_size_t ktxDataSize = ktxTex->dataSize;
    const ktx_uint8_t* ktxData = ktxTex->pData;

    VkImageCreateInfo ktxImageInfo = {};
    ktxImageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ktxImageInfo.imageType = VK_IMAGE_TYPE_2D;
    ktxImageInfo.format = (VkFormat)ktxTex->vkFormat;
    ktxImageInfo.extent = { ktxTex->baseWidth, ktxTex->baseHeight, 1 };
    ktxImageInfo.mipLevels = ktxLevelCount;
    ktxImageInfo.arrayLayers = ktxLayerCount;
    ktxImageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    ktxImageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    ktxImageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    ktxImageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    // TRANSFER_SRC：给下方"运行时 mipmap 生成"的 copy+blit 路径用
    ktxImageInfo.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (ktxLayerCount == 6) ktxImageInfo.flags = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;

    TextureInfo info;
    if (!CreateImageVMA(ktxImageInfo, info.image, info.imageAllocation)) {
        g_ktx.Destroy(ktxTex);
        return false;
    }

    VmaStagingBuffer staging;
    if (!staging.Create(this, (VkDeviceSize)ktxDataSize)) {
        DestroyImageVMA(info.image, info.imageAllocation);
        g_ktx.Destroy(ktxTex);
        return false;
    }
    memcpy(staging.mapped, ktxData, (size_t)ktxDataSize);

    // 逐 (mip, face/layer) 计算 blob 内偏移并记录拷贝区域
    std::vector<VkBufferImageCopy> ktxRegions;
    ktxRegions.reserve((size_t)ktxLevelCount * ktxLayerCount);
    for (uint32_t level = 0; level < ktxLevelCount; level++) {
        const uint32_t w = std::max(1u, ktxTex->baseWidth >> level);
        const uint32_t h = std::max(1u, ktxTex->baseHeight >> level);
        for (uint32_t slice = 0; slice < ktxLayerCount; slice++) {
            ktx_size_t offset = 0;
            if (ktxTexture_GetImageOffset((ktxTexture*)ktxTex, level, 0, slice, &offset) != KTX_SUCCESS) {
                LOGE("[TexturePool] KTX2 GetImageOffset failed (level=%u slice=%u)", level, slice);
                g_ktx.Destroy(ktxTex);
                return false;
            }
            VkBufferImageCopy r = {};
            r.bufferOffset = (VkDeviceSize)offset;
            r.bufferRowLength = 0;    // 紧密排列
            r.bufferImageHeight = 0;
            r.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            r.imageSubresource.mipLevel = level;
            r.imageSubresource.baseArrayLayer = slice;
            r.imageSubresource.layerCount = 1;
            r.imageOffset = {0, 0, 0};
            r.imageExtent = {w, h, 1};
            ktxRegions.push_back(r);
        }
    }

    // 单次提交：UNDEFINED -> TRANSFER_DST -> 拷贝 -> SHADER_READ_ONLY
    VkCommandBuffer commandBuffer;
    VkCommandBufferAllocateInfo cmdAllocInfo = {};
    cmdAllocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cmdAllocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cmdAllocInfo.commandPool = m_CommandPool;
    cmdAllocInfo.commandBufferCount = 1;
    vkAllocateCommandBuffers(m_Device, &cmdAllocInfo, &commandBuffer);
    VkCommandBufferBeginInfo cmdBeginInfo = {};
    cmdBeginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    cmdBeginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(commandBuffer, &cmdBeginInfo);

    VkImageMemoryBarrier barrier = {};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = info.image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.levelCount = ktxLevelCount;
    barrier.subresourceRange.layerCount = ktxLayerCount;

    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);

    vkCmdCopyBufferToImage(commandBuffer, staging.buffer, info.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                           (uint32_t)ktxRegions.size(), ktxRegions.data());

    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);

    vkEndCommandBuffer(commandBuffer);
    VkSubmitInfo submitInfo = {};
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &commandBuffer;
    vkQueueSubmit(m_Queue, 1, &submitInfo, VK_NULL_HANDLE);
    vkQueueWaitIdle(m_Queue);
    vkFreeCommandBuffers(m_Device, m_CommandPool, 1, &commandBuffer);
    // staging 由 VmaStagingBuffer RAII 自动销毁（④）

    info.width = ktxTex->baseWidth;
    info.height = ktxTex->baseHeight;
    info.mipLevels = ktxLevelCount;
    info.format = (VkFormat)ktxTex->vkFormat;
    info.isCubemap = (ktxTex->isCubemap == KTX_TRUE);
    info.samplerType = samplerType;
    info.refCount = 1;
    info.avgLuma = avgLuma;

    if (!CreateImageView(info.image, info.format, VK_IMAGE_ASPECT_COLOR_BIT, info.isCubemap, info.mipLevels, info.imageView)) {
        g_ktx.Destroy(ktxTex);
        return false;
    }

    g_ktx.Destroy(ktxTex);

    // 5b. 运行时 mipmap 生成：KTX2 离线无 mip 时自动生成（blit 逐级缩小）
    if (info.mipLevels <= 1 && info.width > 1 && info.height > 1
        && info.format != VK_FORMAT_BC7_SRGB_BLOCK && info.format != VK_FORMAT_BC7_UNORM_BLOCK
        && info.format != VK_FORMAT_BC7_SRGB_BLOCK && info.format != VK_FORMAT_ASTC_4x4_SRGB_BLOCK
        && info.format != VK_FORMAT_ASTC_4x4_UNORM_BLOCK) {
        uint32_t mipCount = 1 + static_cast<uint32_t>(std::floor(std::log2(static_cast<double>(std::max(info.width, info.height)))));
        // 重建 image（mipCount 级）+ 复制 level0 + blit 逐级（④ VMA）
        VkImage newImage; VmaAllocation newAllocation;
        if (!CreateTextureImage(info.width, info.height, info.format, mipCount, newImage, newAllocation)) {
            LOGE("[TexturePool] KTX2 runtime mipmap: create image failed");
            return false;
        }
        TransitionImageLayout(newImage, info.format, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        // copy level0
        VkImageCopy copyRegion = {};
        copyRegion.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        copyRegion.srcSubresource.mipLevel = 0;
        copyRegion.srcSubresource.baseArrayLayer = 0;
        copyRegion.srcSubresource.layerCount = 1;
        copyRegion.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        copyRegion.dstSubresource.mipLevel = 0;
        copyRegion.dstSubresource.baseArrayLayer = 0;
        copyRegion.dstSubresource.layerCount = 1;
        copyRegion.extent = {info.width, info.height, 1};
        VkCommandBuffer cmd;
        VkCommandBufferAllocateInfo allocInfo = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, m_CommandPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
        vkAllocateCommandBuffers(m_Device, &allocInfo, &cmd);
        VkCommandBufferBeginInfo beginInfo = {};
        beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        vkBeginCommandBuffer(cmd, &beginInfo);
        vkCmdCopyImage(cmd, info.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, newImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copyRegion);
        // blit mips
        for (uint32_t mip = 1; mip < mipCount; mip++) {
            VkImageMemoryBarrier barrier = {};
            barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            barrier.image = newImage;
            barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            barrier.subresourceRange.baseMipLevel = mip - 1;
            barrier.subresourceRange.levelCount = 1;
            barrier.subresourceRange.baseArrayLayer = 0;
            barrier.subresourceRange.layerCount = 1;
            barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
            uint32_t mw = std::max(1u, info.width >> mip), mh = std::max(1u, info.height >> mip);
            uint32_t pw = std::max(1u, info.width >> (mip - 1)), ph = std::max(1u, info.height >> (mip - 1));
            VkImageBlit blit = {};
            blit.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            blit.srcSubresource.mipLevel = mip - 1;
            blit.srcSubresource.baseArrayLayer = 0;
            blit.srcSubresource.layerCount = 1;
            blit.srcOffsets[0] = {0, 0, 0};
            blit.srcOffsets[1] = {(int32_t)pw, (int32_t)ph, 1};
            blit.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            blit.dstSubresource.mipLevel = mip;
            blit.dstSubresource.baseArrayLayer = 0;
            blit.dstSubresource.layerCount = 1;
            blit.dstOffsets[0] = {0, 0, 0};
            blit.dstOffsets[1] = {(int32_t)mw, (int32_t)mh, 1};
            vkCmdBlitImage(cmd, newImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, newImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
            // barrier for next mip as src
            barrier.subresourceRange.baseMipLevel = mip;
            barrier.subresourceRange.levelCount = 1;
            barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
        }
        vkEndCommandBuffer(cmd);
        VkSubmitInfo submitInfo = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submitInfo.commandBufferCount = 1;
        submitInfo.pCommandBuffers = &cmd;
        vkQueueSubmit(m_Queue, 1, &submitInfo, VK_NULL_HANDLE);
        vkQueueWaitIdle(m_Queue);
        vkFreeCommandBuffers(m_Device, m_CommandPool, 1, &cmd);
        // 替换旧 image（④ VMA；已有 vkQueueWaitIdle 前置，本 image 从未提交给帧循环）
        if (info.imageView != VK_NULL_HANDLE) {
            vkDestroyImageView(m_Device, info.imageView, m_Allocator);
            info.imageView = VK_NULL_HANDLE;
        }
        DestroyImageVMA(info.image, info.imageAllocation);
        info.image = newImage;
        info.imageAllocation = newAllocation;
        info.mipLevels = mipCount;
        CreateImageView(info.image, info.format, VK_IMAGE_ASPECT_COLOR_BIT, false, info.mipLevels, info.imageView);
        TransitionImageLayout(info.image, info.format, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        LOGD("[TexturePool] Runtime mipmap generated: %s (%ux%u, %u mips)", name.c_str(), info.width, info.height, info.mipLevels);
    }

    VkDescriptorSetLayout sharedLayout = GetSharedLayout(VK_SHADER_STAGE_FRAGMENT_BIT);
    if (sharedLayout == VK_NULL_HANDLE) {
        return false;
    }
    if (!CreateDescriptorSet(info, sharedLayout, info.descriptorSet)) {
        return false;
    }

    m_Textures[name] = info;
    ++g_textureLoadGeneration;
    LOGD("[TexturePool] Loaded KTX2 texture: %s (%ux%u, %u mips, fmt=%d)", name.c_str(), info.width, info.height, info.mipLevels, (int)info.format);
    return true;
#else
    LOGE("[TexturePool] KTX2 texture loading not supported on this platform: %s", name.c_str());
    return false;
#endif
}


