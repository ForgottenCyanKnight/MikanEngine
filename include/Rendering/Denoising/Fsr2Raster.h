#pragma once

#include "Platform/Export.h"
#include <glm/glm.hpp>
#include <memory>
#include <vulkan/vulkan.h>

namespace Rendering {

MIKAN_API bool IsRasterFsr2Supported();
MIKAN_API const char* GetRasterFsr2UnavailableReason();

class Fsr2Raster {
public:
    struct Image {
        VkImage image = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        VkFormat format = VK_FORMAT_UNDEFINED;
    };

    struct Frame {
        Image color;
        VkImageView depth = VK_NULL_HANDLE;
        Image motion;
        glm::mat4 view{1.0f};
        glm::mat4 projection{1.0f};
        glm::vec2 clipJitter{0.0f};
        bool reset = false;
        bool enableSharpening = true;
    };

    Fsr2Raster();
    ~Fsr2Raster();
    bool Init(VkExtent2D render, VkExtent2D output);
    glm::vec2 Jitter(uint32_t index) const;
    void ResetHistory();
    Image Record(VkCommandBuffer cmd, const Frame& frame);

private:
    struct State;
    std::unique_ptr<State> m_State;
};

}
