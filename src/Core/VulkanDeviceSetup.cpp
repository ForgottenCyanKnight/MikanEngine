#include "Core/DlssFrameGeneration.h"
#include "Core/VulkanPresentation.h"
#ifndef VK_ENABLE_BETA_EXTENSIONS
#define VK_ENABLE_BETA_EXTENSIONS
#endif

#include "Core/Log.h"
#include "Rendering/Denoising/DiffuseDenoiser.h"
#include "Rendering/Denoising/DlssRayReconstruction.h"
#include "Core/LogStream.h"
#include "Core/RenderGlobals.h"
#include "Core/VulkanManager.h"
#include "Core/VulkanContext.h"
#include "Core/VulkanPhysicalDeviceQueries.h"
#include "Core/VulkanRayTracingDevice.h"
#include "DescriptorSetCache.h"

#include <cstdlib>
#include <cstring>
#include <iostream>
#include <vector>
#include <algorithm>
#ifdef _WIN32
#include <windows.h>
#endif
#ifndef _WIN32
#include <strings.h>
#endif

namespace
{
bool IsExtensionAvailable(const ImVector<VkExtensionProperties>& properties,
                          const char* extension)
{
    for (const VkExtensionProperties& property : properties) {
        if (std::strcmp(property.extensionName, extension) == 0) {
            return true;
        }
    }
    return false;
}

int CompareCaseInsensitive(const char* lhs, const char* rhs)
{
#ifdef _WIN32
    return ::_stricmp(lhs, rhs);
#else
    return ::strcasecmp(lhs, rhs);
#endif
}
}

// 初始化 Vulkan 实例、物理设备、逻辑设备以及全局基础命令资源。
// 该模块只负责设备级启动；窗口 surface/swapchain 生命周期由窗口模块负责。
void SetupVulkan(ImVector<const char*> instance_extensions)
{
    VkResult err;

    // 创建Vulkan实例
    VkInstanceCreateInfo create_info = {};
    create_info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    uint32_t loaderVersion=VK_API_VERSION_1_0;
    const auto enumerateVersion=reinterpret_cast<PFN_vkEnumerateInstanceVersion>(vkGetInstanceProcAddr(VK_NULL_HANDLE,"vkEnumerateInstanceVersion"));
    if (enumerateVersion && enumerateVersion(&loaderVersion) != VK_SUCCESS)
        loaderVersion = VK_API_VERSION_1_0;
    VkApplicationInfo application{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    application.pApplicationName = "MikanEngine";
    // The standalone 2D path needs no 1.1 core features. Request 1.0 even on
    // modern loaders so its normal startup exercises the compatibility path.
    uint32_t requestedVersion = g_Standalone2DRuntime ? VK_API_VERSION_1_0 : VK_API_VERSION_1_2;
#if defined(__ANDROID__) || defined(MIKAN_OPENHARMONY)
    // Baseline mobile raster projects must not inherit the desktop 1.2 request.
    requestedVersion = VK_API_VERSION_1_0;
    LOGI("[VulkanCompatibility] mobile baseline request: Vulkan 1.0");
#endif
    if (const char* version = std::getenv("MIKAN_VULKAN_API_VERSION")) {
        if (std::strcmp(version, "1.0") == 0) requestedVersion = VK_API_VERSION_1_0;
    }
    application.apiVersion = std::min(loaderVersion, requestedVersion);
    create_info.pApplicationInfo=&application;

    // 枚举实例扩展
    uint32_t properties_count;
    ImVector<VkExtensionProperties> properties;
    vkEnumerateInstanceExtensionProperties(nullptr, &properties_count, nullptr);
    properties.resize(properties_count);
    err = vkEnumerateInstanceExtensionProperties(nullptr, &properties_count, properties.Data);
    check_vk_result(err);

    // 添加必要的扩展
    if (!g_Standalone2DRuntime &&
        IsExtensionAvailable(properties, VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME))
        instance_extensions.push_back(VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME);

    // 添加 RenderDoc 支持扩展
    if (IsExtensionAvailable(properties, VK_EXT_DEBUG_UTILS_EXTENSION_NAME))
        instance_extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);

    if (IsExtensionAvailable(properties, VK_EXT_DEBUG_REPORT_EXTENSION_NAME))
        instance_extensions.push_back(VK_EXT_DEBUG_REPORT_EXTENSION_NAME);

    // 检查是否有 RenderDoc 层注入
    // RenderDoc 会通过环境变量或其他方式注入其层
    // 我们需要让 create_info.enabledLayerCount 为 0，让系统使用环境变量指定的层
    create_info.enabledLayerCount = 0;
    create_info.ppEnabledLayerNames = nullptr;

    // MIKAN_VK_VALIDATION=1：启用 Khronos 验证层（诊断布局/用法错误，如管线
    // 预览采样 G-buffer 附件显示黑色这类问题）。仅在 SDK 安装了该层时生效。
    const char* wantValidation = std::getenv("MIKAN_VK_VALIDATION");
    if (wantValidation && wantValidation[0] == '1') {
        uint32_t layerCount = 0;
        if (vkEnumerateInstanceLayerProperties(&layerCount, nullptr) == VK_SUCCESS && layerCount > 0) {
            std::vector<VkLayerProperties> layers(layerCount);
            if (vkEnumerateInstanceLayerProperties(&layerCount, layers.data()) == VK_SUCCESS) {
                for (const auto& l : layers) {
                    if (strcmp(l.layerName, "VK_LAYER_KHRONOS_validation") == 0) {
                        static const char* kValidationLayer = "VK_LAYER_KHRONOS_validation";
                        create_info.enabledLayerCount = 1;
                        create_info.ppEnabledLayerNames = &kValidationLayer;
                        LOGI("[VulkanManager] Validation layer enabled (MIKAN_VK_VALIDATION=1)");
                        break;
                    }
                }
            }
        }
        if (create_info.enabledLayerCount == 0) {
            LOGW("[VulkanManager] MIKAN_VK_VALIDATION=1 but VK_LAYER_KHRONOS_validation not installed");
        }
    }

    // 尝试获取环境变量，检查是否有 RenderDoc 层
    const char* renderDocLayer = std::getenv("VK_INSTANCE_LAYERS");
    if (renderDocLayer) {
        LOGI("[VulkanManager] VK_INSTANCE_LAYERS: %s", renderDocLayer);
    }

    create_info.enabledExtensionCount = (uint32_t)instance_extensions.Size;
    create_info.ppEnabledExtensionNames = instance_extensions.Data;

    // 尝试创建实例，如果失败，尝试不使用任何层
    err = vkCreateInstance(&create_info, g_Allocator, &g_Instance);
    if (err != VK_SUCCESS) {
        LOGE("[VulkanManager] Failed to create instance: %d", err);

        // 尝试不使用任何层
        create_info.enabledLayerCount = 0;
        create_info.ppEnabledLayerNames = nullptr;
        err = vkCreateInstance(&create_info, g_Allocator, &g_Instance);
        if (err != VK_SUCCESS) {
            LOGE("[VulkanManager] Failed to create instance without layers: %d", err);
            check_vk_result(err);
        } else {
            LOGI("[VulkanManager] Created instance without layers");
        }
    } else {
        LOGI("[VulkanManager] Created instance successfully");
    }

    // 选择物理设备
    g_PhysicalDevice = ImGui_ImplVulkanH_SelectPhysicalDevice(g_Instance);
    if (g_PhysicalDevice == VK_NULL_HANDLE) {
        LOGE("Failed to select physical device!");
        std::exit(-1);
    }
    // Profiling/A-B override: force a device by class (IGPU/DGPU) or name
    // substring, e.g. MIKAN_GPU_PREFERENCE=IGPU or MIKAN_GPU_PREFERENCE=780M.
    if (const char* pref = std::getenv("MIKAN_GPU_PREFERENCE")) {
        uint32_t count = 0;
        if (vkEnumeratePhysicalDevices(g_Instance, &count, nullptr) == VK_SUCCESS && count > 0) {
            std::vector<VkPhysicalDevice> gpus(count);
            if (vkEnumeratePhysicalDevices(g_Instance, &count, gpus.data()) == VK_SUCCESS) {
                VkPhysicalDevice found = VK_NULL_HANDLE;
                VkPhysicalDeviceProperties props {};
                for (VkPhysicalDevice device : gpus) {
                    vkGetPhysicalDeviceProperties(device, &props);
                    if ((CompareCaseInsensitive(pref, "IGPU") == 0 || CompareCaseInsensitive(pref, "INTEGRATED") == 0) &&
                        props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) { found = device; break; }
                    if ((CompareCaseInsensitive(pref, "DGPU") == 0 || CompareCaseInsensitive(pref, "DISCRETE") == 0) &&
                        props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) { found = device; break; }
                    if (std::strstr(props.deviceName, pref)) { found = device; break; }
                }
                if (found) {
                    g_PhysicalDevice = found;
                    vkGetPhysicalDeviceProperties(found, &props);
                    LOGI("GPU preference override '%s': using %s", pref, props.deviceName);
                } else {
                    LOGW("GPU preference '%s' matched nothing; using default selection", pref);
                }
            }
        }
    }

    // 打印物理设备信息
    VkPhysicalDeviceProperties deviceProps;
    vkGetPhysicalDeviceProperties(g_PhysicalDevice, &deviceProps);
    g_VulkanApiVersion = std::min(application.apiVersion, deviceProps.apiVersion);
    LOGI("Selected physical device: %s", deviceProps.deviceName);
    LOGI("Vulkan API version: %d.%d.%d",
                 VK_API_VERSION_MAJOR(deviceProps.apiVersion),
                 VK_API_VERSION_MINOR(deviceProps.apiVersion),
                 VK_API_VERSION_PATCH(deviceProps.apiVersion));
    LOGI("[VulkanCompatibility] effective=%d.%d standalone2D=%d",
         VK_API_VERSION_MAJOR(g_VulkanApiVersion), VK_API_VERSION_MINOR(g_VulkanApiVersion),
         int(g_Standalone2DRuntime));

    // 选择队列族
    g_QueueFamily = ImGui_ImplVulkanH_SelectQueueFamilyIndex(g_PhysicalDevice);
    if (g_QueueFamily == (uint32_t)-1) {
        LOGE("Failed to select queue family!");
        std::exit(-1);
    }

    // 创建逻辑设备
    {
        ImVector<const char*> device_extensions;
        device_extensions.push_back("VK_KHR_swapchain");

        // 枚举设备扩展
        uint32_t props_count;
        ImVector<VkExtensionProperties> props;
        vkEnumerateDeviceExtensionProperties(g_PhysicalDevice, nullptr, &props_count, nullptr);
        props.resize(props_count);
        vkEnumerateDeviceExtensionProperties(g_PhysicalDevice, nullptr, &props_count, props.Data);
        if (!IsExtensionAvailable(props, VK_KHR_SWAPCHAIN_EXTENSION_NAME)) {
            LOGE("[VulkanCompatibility] Selected device has no VK_KHR_swapchain support");
            std::exit(EXIT_FAILURE);
        }

        // 添加 RenderDoc 支持的设备扩展
        if (IsExtensionAvailable(props, VK_EXT_DEBUG_MARKER_EXTENSION_NAME))
            device_extensions.push_back(VK_EXT_DEBUG_MARKER_EXTENSION_NAME);

        // 添加描述符索引扩展（减少 descriptor set 切换）
        const bool hasDescriptorIndexing = !g_Standalone2DRuntime && g_VulkanApiVersion >= VK_API_VERSION_1_1 &&
            IsExtensionAvailable(props, VK_EXT_DESCRIPTOR_INDEXING_EXTENSION_NAME);
        if (hasDescriptorIndexing) {
            device_extensions.push_back(VK_EXT_DESCRIPTOR_INDEXING_EXTENSION_NAME);
        } else if (!g_Standalone2DRuntime) {
            LOGSTREAM(Warn) << "[VulkanManager] Extension NOT available: " << VK_EXT_DESCRIPTOR_INDEXING_EXTENSION_NAME;
        }

        std::vector<std::string> dlssRRExtensions;
        RayTracingDeviceRequest rayTracingRequest;
        if (!g_Standalone2DRuntime && g_VulkanApiVersion >= VK_API_VERSION_1_2) {
            dlssRRExtensions = mikan::denoising::ProbeDlssRayReconstruction(g_Instance, g_PhysicalDevice,
                {instance_extensions.Data, size_t(instance_extensions.Size)}, {props.Data, size_t(props.Size)});
            for (const auto& extension : dlssRRExtensions) {
                const bool present = std::any_of(device_extensions.begin(), device_extensions.end(),
                    [&](const char* current) { return std::strcmp(current, extension.c_str()) == 0; });
                if (!present) device_extensions.push_back(extension.c_str());
            }
#if !defined(DISABLE_RAY_TRACING) || !DISABLE_RAY_TRACING
            rayTracingRequest.Probe(g_PhysicalDevice, {props.Data, size_t(props.Size)}, application.apiVersion);
            for (const char* extension : rayTracingRequest.extensions) device_extensions.push_back(extension);
#endif
        }

        // 基本的 subgroup 功能是 Vulkan 1.1 的核心特性，不需要额外扩展
        // 以下扩展是可选的，提供额外功能但不是必需的
        // VK_KHR_shader_subgroup_extended_types - 提供更多类型的 subgroup 操作
        // VK_EXT_subgroup_size_control - 允许控制 subgroup 大小
        // 这些扩展在某些设备上可能不可用，但不影响基本的 subgroup 功能

        const float queue_priority[] = { 1.0f,1.0f };
        VkDeviceQueueCreateInfo queue_info[2] = {};
        queue_info[0].sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        queue_info[0].queueFamilyIndex = g_QueueFamily;
        queue_info[0].queueCount = 1;
        queue_info[0].pQueuePriorities = queue_priority;

        // 查询独立 transfer 队列族（TRANSFER && !GRAPHICS；Vulkan 1.1 起 transfer-only 族必须显式 TRANSFER 标志）
        uint32_t transferFamily = (uint32_t)-1;
        uint32_t qfCount = 0;
        const char* asyncPresent = std::getenv("MIKAN_VK_ASYNC_PRESENT");
        const bool asyncRequested = asyncPresent && asyncPresent[0] == '1';
        if (!g_Standalone2DRuntime || asyncRequested) {
            vkGetPhysicalDeviceQueueFamilyProperties(g_PhysicalDevice, &qfCount, nullptr);
        }
        if (qfCount > 0) {
            std::vector<VkQueueFamilyProperties> qf(qfCount);
            vkGetPhysicalDeviceQueueFamilyProperties(g_PhysicalDevice, &qfCount, qf.data());
            bool captureAttached=false;
#ifdef _WIN32
            captureAttached=GetModuleHandleW(L"renderdoc.dll")!=nullptr;
#endif
            if(asyncRequested&&!captureAttached&&!Core::DlssFG::IsInitialized()&&g_QueueFamily<qf.size()&&qf[g_QueueFamily].queueCount>=2){
                queue_info[0].queueCount=2;LOGI("[Presentation] requesting second graphics-family queue for async presentation");
            }
            else if(asyncRequested)LOGI("[Presentation] synchronous fallback: capture=%u Streamline=%u or second graphics queue unavailable",uint32_t(captureAttached),uint32_t(Core::DlssFG::IsInitialized()));
            if (!g_Standalone2DRuntime) {
                for (uint32_t i = 0; i < qfCount; ++i) {
                    if ((qf[i].queueFlags & VK_QUEUE_TRANSFER_BIT) &&
                        !(qf[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) &&
                        i != g_QueueFamily) {
                        transferFamily = i;
                        break;
                    }
                }
            }
        }
        uint32_t queueInfoCount = 1;
        if(const char* mode=std::getenv("MIKAN_VULKAN_TRANSFER_QUEUE");mode&&mode[0]=='0')transferFamily=(uint32_t)-1;
        if (transferFamily != (uint32_t)-1) {
            queue_info[1].sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
            queue_info[1].queueFamilyIndex = transferFamily;
            queue_info[1].queueCount = 1;
            queue_info[1].pQueuePriorities = queue_priority;
            queueInfoCount = 2;
            LOGSTREAM(Info) << "[VulkanManager] Requesting dedicated transfer queue family " << transferFamily;
        } else if (!g_Standalone2DRuntime) {
            LOGSTREAM(Warn) << "[VulkanManager] No dedicated transfer queue family, uploads stay on graphics queue";
        }

        // 构建特性链 - 只添加设备支持的特性
        void* pNextChain = nullptr;

        // 描述符索引特性
        VkPhysicalDeviceDescriptorIndexingFeatures descriptorIndexingFeatures = {};
        if (hasDescriptorIndexing) {
            descriptorIndexingFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_FEATURES;
            descriptorIndexingFeatures.shaderInputAttachmentArrayDynamicIndexing = VK_TRUE;
            descriptorIndexingFeatures.shaderUniformTexelBufferArrayDynamicIndexing = VK_TRUE;
            descriptorIndexingFeatures.shaderStorageTexelBufferArrayDynamicIndexing = VK_TRUE;
            descriptorIndexingFeatures.shaderUniformBufferArrayNonUniformIndexing = VK_TRUE;
            descriptorIndexingFeatures.shaderSampledImageArrayNonUniformIndexing = VK_TRUE;
            descriptorIndexingFeatures.shaderStorageBufferArrayNonUniformIndexing = VK_TRUE;
            descriptorIndexingFeatures.shaderStorageImageArrayNonUniformIndexing = VK_TRUE;
            descriptorIndexingFeatures.descriptorBindingUniformBufferUpdateAfterBind = VK_TRUE;
            descriptorIndexingFeatures.descriptorBindingSampledImageUpdateAfterBind = VK_TRUE;
            descriptorIndexingFeatures.descriptorBindingStorageImageUpdateAfterBind = VK_TRUE;
            descriptorIndexingFeatures.descriptorBindingStorageBufferUpdateAfterBind = VK_TRUE;
            descriptorIndexingFeatures.descriptorBindingUniformTexelBufferUpdateAfterBind = VK_TRUE;
            descriptorIndexingFeatures.descriptorBindingStorageTexelBufferUpdateAfterBind = VK_TRUE;
            descriptorIndexingFeatures.descriptorBindingUpdateUnusedWhilePending = VK_TRUE;
            descriptorIndexingFeatures.descriptorBindingPartiallyBound = VK_TRUE;
            descriptorIndexingFeatures.descriptorBindingVariableDescriptorCount = VK_TRUE;
            descriptorIndexingFeatures.runtimeDescriptorArray = VK_TRUE;
            if (pNextChain) {
                descriptorIndexingFeatures.pNext = pNextChain;
            }
            pNextChain = &descriptorIndexingFeatures;
        }

        // Subgroup 扩展类型特性 - 只有在扩展可用时才添加
        // 注意：这个特性是可选的，不影响基本的 subgroup 功能
        /*
        VkPhysicalDeviceShaderSubgroupExtendedTypesFeatures subgroupExtendedTypesFeatures = {};
        if (hasSubgroupExtendedTypes) {
            subgroupExtendedTypesFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_SUBGROUP_EXTENDED_TYPES_FEATURES;
            subgroupExtendedTypesFeatures.shaderSubgroupExtendedTypes = VK_TRUE;
            if (pNextChain) {
                subgroupExtendedTypesFeatures.pNext = pNextChain;
            }
            pNextChain = &subgroupExtendedTypesFeatures;
            std::cout << "[VulkanManager] Subgroup extended types feature enabled" << std::endl;
        } else {
            std::cout << "[VulkanManager] Subgroup extended types feature NOT available - using fallback" << std::endl;
        }
        */

        if (!g_Standalone2DRuntime) {
            rayTracingRequest.PrependFeatures(pNextChain);
        }
        VkPhysicalDeviceShaderFloat16Int8Features dlssRRFloat16{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT16_INT8_FEATURES};
        if (!g_Standalone2DRuntime && mikan::denoising::IsDlssRayReconstructionSupported(g_PhysicalDevice)) {
            if (const auto getFeatures = LoadPhysicalDeviceFeatures2(g_Instance)) {
                VkPhysicalDeviceFeatures2 supported{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
                supported.pNext = &dlssRRFloat16;
                getFeatures(g_PhysicalDevice, &supported);
                dlssRRFloat16.shaderInt8 = VK_FALSE;
                dlssRRFloat16.pNext = pNextChain;
                pNextChain = &dlssRRFloat16;
            }
        }

        // 核心特性：fillModeNonSolid（VK_POLYGON_MODE_LINE 线框渲染，地形线框模式需要）
        // 最后入链成为链头；先查询物理设备支持情况，避免在低端/移动端设备上
        // 因请求不支持的 core 特性导致 vkCreateDevice 返回 VK_ERROR_FEATURE_NOT_PRESENT。
        // 其余 core 特性保持默认关闭，与既有行为一致。
        VkPhysicalDeviceFeatures physicalDeviceFeatures{};
        vkGetPhysicalDeviceFeatures(g_PhysicalDevice, &physicalDeviceFeatures);
        VkPhysicalDeviceFeatures2 physicalDeviceFeatures2 = {};
        if (g_Standalone2DRuntime) {
            // TexturePool uses anisotropic filtering for linear samplers.
            physicalDeviceFeatures2.features.samplerAnisotropy = physicalDeviceFeatures.samplerAnisotropy;
            g_TriangleDebugSupported = false;
        } else {
            // Fragment gl_PrimitiveID requires Geometry capability, even without a geometry stage.
            g_TriangleDebugSupported = physicalDeviceFeatures.geometryShader == VK_TRUE;
            physicalDeviceFeatures2.features.geometryShader = physicalDeviceFeatures.geometryShader;
            if (physicalDeviceFeatures.fillModeNonSolid) {
                physicalDeviceFeatures2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
                physicalDeviceFeatures2.features.fillModeNonSolid = VK_TRUE;
                if (pNextChain) {
                    physicalDeviceFeatures2.pNext = pNextChain;
                }
                pNextChain = &physicalDeviceFeatures2;
            } else {
                LOGSTREAM(Warn) << "[VulkanManager] fillModeNonSolid NOT supported - terrain wireframe mode unavailable";
            }

            // PMX blends authored opacity in albedo while replacing normal/material data.
            if (physicalDeviceFeatures.independentBlend) {
                physicalDeviceFeatures2.features.independentBlend = VK_TRUE;
                if (physicalDeviceFeatures2.sType != VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2) {
                    physicalDeviceFeatures2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
                    physicalDeviceFeatures2.pNext = pNextChain;
                    pNextChain = &physicalDeviceFeatures2;
                }
            }

            // Point-light shadows use samplerCubeArray; the capability requires this core feature.
            physicalDeviceFeatures2.features.imageCubeArray=physicalDeviceFeatures.imageCubeArray;
            physicalDeviceFeatures2.features.samplerAnisotropy=physicalDeviceFeatures.samplerAnisotropy;
            physicalDeviceFeatures2.features.shaderStorageImageReadWithoutFormat=physicalDeviceFeatures.shaderStorageImageReadWithoutFormat;
            mikan::denoising::EnableDenoiserDeviceFeatures(physicalDeviceFeatures,physicalDeviceFeatures2.features);
            if(mikan::denoising::IsDlssRayReconstructionSupported(g_PhysicalDevice))
                physicalDeviceFeatures2.features.shaderStorageImageExtendedFormats=physicalDeviceFeatures.shaderStorageImageExtendedFormats;
            if(physicalDeviceFeatures2.features.shaderStorageImageExtendedFormats || physicalDeviceFeatures2.features.shaderStorageImageWriteWithoutFormat){
                if(physicalDeviceFeatures2.sType!=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2){
                    physicalDeviceFeatures2.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
                    physicalDeviceFeatures2.pNext=pNextChain;pNextChain=&physicalDeviceFeatures2;
                }
            }

            // drawIndirectFirstInstance：vkCmdDrawIndirect 的 firstInstance 字段在
            // 此特性关闭时被驱动忽略（按 0 处理）——direct vkCmdDraw 不受影响。
            // 草地 GPU 逐桶剔除的间接绘制依赖 firstInstance 定位桶实例段，必须开启。
            if (physicalDeviceFeatures.drawIndirectFirstInstance) {
                physicalDeviceFeatures2.features.drawIndirectFirstInstance = VK_TRUE;
                if (physicalDeviceFeatures2.sType != VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2) {
                    // fillModeNonSolid 分支未入链（不支持线框）时，由这里把 Features2 入链。
                    physicalDeviceFeatures2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
                    physicalDeviceFeatures2.pNext = pNextChain;
                    pNextChain = &physicalDeviceFeatures2;
                }
            } else {
                LOGSTREAM(Warn) << "[VulkanManager] drawIndirectFirstInstance NOT supported - grass indirect draws will ignore firstInstance";
            }

            // multiDrawIndirect：terrain 的 4x4 tile MDI 路径一次提交每个 LOD
            // 的全部 tile 命令；不支持时 TerrainRenderer 保留原有 CPU chunk 绘制。
            if (physicalDeviceFeatures.multiDrawIndirect) {
                physicalDeviceFeatures2.features.multiDrawIndirect = VK_TRUE;
                if (physicalDeviceFeatures2.sType != VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2) {
                    physicalDeviceFeatures2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
                    physicalDeviceFeatures2.pNext = pNextChain;
                    pNextChain = &physicalDeviceFeatures2;
                }
            } else {
                LOGSTREAM(Warn) << "[VulkanManager] multiDrawIndirect NOT supported - terrain MDI disabled";
            }
        }

        // 创建设备
        VkDeviceCreateInfo device_create_info = {};
        device_create_info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
        device_create_info.queueCreateInfoCount = queueInfoCount;
        device_create_info.pQueueCreateInfos = queue_info;
        device_create_info.enabledExtensionCount = (uint32_t)device_extensions.Size;
        device_create_info.ppEnabledExtensionNames = device_extensions.Data;
        const bool coreFeaturesInChain = !g_Standalone2DRuntime && g_VulkanApiVersion >= VK_API_VERSION_1_1;
        device_create_info.pNext = coreFeaturesInChain ? pNextChain : nullptr;
        if (!coreFeaturesInChain) {
            device_create_info.pEnabledFeatures = &physicalDeviceFeatures2.features;
        }
        err = vkCreateDevice(g_PhysicalDevice, &device_create_info, g_Allocator, &g_Device);
        check_vk_result(err);

        // 检查设备是否创建成功
        if (g_Device == VK_NULL_HANDLE) {
            LOGE("Error: Device creation returned null handle");
            std::exit(-1);
        }
        if (!g_Standalone2DRuntime) {
            InitializeRayTracingDevice(g_Device, g_PhysicalDevice, rayTracingRequest);
        }
        LOGI("Device created successfully");

        // 检查队列族索引是否有效
        if (g_QueueFamily == (uint32_t)-1) {
            LOGE("Error: Invalid queue family index");
            std::exit(-1);
        }
        LOGI("Queue family index: %d", g_QueueFamily);

        // 检查队列族是否存在
        uint32_t queueFamilyCount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(g_PhysicalDevice, &queueFamilyCount, nullptr);
        if (g_QueueFamily >= queueFamilyCount) {
            LOGE("Error: Queue family index %d out of range (max: %d)",
                         g_QueueFamily, queueFamilyCount - 1);
            std::exit(-1);
        }

        // 获取队列
        vkGetDeviceQueue(g_Device, g_QueueFamily, 0, &g_Queue);
        if (g_Queue == VK_NULL_HANDLE) {
            LOGE("Error: Failed to get device queue");
            std::exit(-1);
        }
        LOGI("Queue obtained successfully");
        VkQueue presentQueue=VK_NULL_HANDLE;
        if(queue_info[0].queueCount>=2)vkGetDeviceQueue(g_Device,g_QueueFamily,1,&presentQueue);
        Core::ConfigurePresentationQueue(presentQueue);
    }

    // The standalone 2D renderer uses its own texture descriptor pool.
    if (!g_Standalone2DRuntime) {
        VkDescriptorPoolSize pool_sizes[] =
        {
            { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
              IMGUI_IMPL_VULKAN_MINIMUM_IMAGE_SAMPLER_POOL_SIZE * 16 },
        };
        VkDescriptorPoolCreateInfo pool_info = {};
        pool_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        pool_info.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
        pool_info.maxSets = 0;
        for (VkDescriptorPoolSize& pool_size : pool_sizes)
            pool_info.maxSets += pool_size.descriptorCount;
        pool_info.poolSizeCount = (uint32_t)IM_ARRAYSIZE(pool_sizes);
        pool_info.pPoolSizes = pool_sizes;
        err = vkCreateDescriptorPool(g_Device, &pool_info, g_Allocator, &g_DescriptorPool);
        check_vk_result(err);
    }

    // 创建命令池
    {
        VkCommandPoolCreateInfo poolInfo = {};
        poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        poolInfo.queueFamilyIndex = g_QueueFamily;
        poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        err = vkCreateCommandPool(g_Device, &poolInfo, g_Allocator, &g_CommandPool);
        check_vk_result(err);
    }

    if (!g_Standalone2DRuntime) {
        DescriptorSetCache::GetInstance().Init();
        DescriptorSetCache::GetInstance().CreateDescriptorSetLayout();
        DescriptorSetCache::GetInstance().CreateDescriptorPool(1000);
        Core::DlssFG::DeviceReady(g_PhysicalDevice);
    }
}
