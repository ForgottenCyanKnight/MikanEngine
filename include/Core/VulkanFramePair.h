#pragma once
#include <vulkan/vulkan.h>
#include <functional>

struct ImGui_ImplVulkanH_Window;
namespace Core {
// One render-thread continuation, valid only until the matching FramePresent.
// The main submission displays the midpoint. Only the final display transform
// and HUD are needed on the second acquired image, with no simulation tick.
using DisplayPass = std::function<void(VkCommandBuffer,VkFramebuffer)>;
inline DisplayPass pendingRealFrame;
VkResult SubmitRealFrame(ImGui_ImplVulkanH_Window* wd, const DisplayPass& draw);
}
