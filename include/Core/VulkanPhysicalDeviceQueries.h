#pragma once

#include <vulkan/vulkan.h>

// Android 7's linker stubs do not export Vulkan 1.1 queries. On a 1.0
// instance the KHR entry point is available only when its extension is enabled.
inline PFN_vkGetPhysicalDeviceFeatures2 LoadPhysicalDeviceFeatures2(VkInstance instance)
{
    auto query = reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2>(
        vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceFeatures2"));
    if (!query) {
        query = reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2>(
            vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceFeatures2KHR"));
    }
    return query;
}
