#include "Core/VulkanPresentation.h"
#include "Core/RuntimeDiagnostics.h"
#include <cstdlib>
// Swapchain recreation coordinator.

#ifndef VK_ENABLE_BETA_EXTENSIONS
#define VK_ENABLE_BETA_EXTENSIONS
#endif

#include "Core/VulkanSwapchainLifecycle.h"

#include "Core/EngineAssets.h"
#include "Core/EngineGlobal.h"
#include "Core/Log.h"
#include "Core/ProjectManager.h"
#include "Core/ViewportResolution.h"
#include "Core/RenderGlobals.h"
#include "Core/VulkanCompositeLifecycle.h"
#include "Core/VulkanCompositeResources.h"
#include "Core/VulkanContext.h"
#include "Core/VulkanFrameLoop.h"
#include "Core/VulkanPostProcessChains.h"
#include "Core/VulkanPostProcessHistory.h"
#include "Core/VulkanRuntimeResources.h"
#include "AtmosphereRenderer.h"
#include "FullscreenQuad.h"
#include "Rendering/CMAA2.h"
#include "Rendering/PostProcessChain.h"
#include "Rendering/RenderTarget.h"
#include "Rendering/Renderer2D.h"
#include "Rendering/InfiniteGridRenderer.h"
#include "Rendering/SceneRenderer.h"
#include "Rendering/SkyboxRenderer.h"
#include "UI/Canvas2D.h"

extern VkImageUsageFlags GetSwapchainImageUsage();
extern FullscreenQuad g_SceneCompositeQuad;
extern FullscreenQuad g_GameCompositeQuad;
extern CMAA2 g_SceneCMAA2;
extern CMAA2 g_GameCMAA2;
extern CMAA2 g_SwapCMAA2;
extern AtmosphereRenderer g_AtmosphereRenderer;
extern InfiniteGridRenderer g_InfiniteGridRenderer;

namespace {
std::array<int, 2> GameRenderSize(int viewportWidth, int viewportHeight,
                                 int outputWidth, int outputHeight)
{
#ifdef __ANDROID__
    if (EngineAssets::IsAndroidVoxelPrototype() && outputWidth > 0 && outputHeight > 0) {
        viewportWidth = outputWidth;
        viewportHeight = outputHeight;
    }
#elif !defined(MIKAN_OPENHARMONY)
    const auto& graphics = GetGameGraphicsOverrides();
    if (!g_EditorActive && (graphics.fsr2 || graphics.nss) && !graphics.rgbEmissionBuffer) {
        // Fit the preset to the window before applying the temporal upscaler's render percentage.
        const auto fitted = ViewportResolution::FitToOutput(viewportWidth, viewportHeight,
                                                            outputWidth, outputHeight);
        viewportWidth = fitted[0];
        viewportHeight = fitted[1];
    }
#endif
    return {ScaleGameRenderDimension(viewportWidth), ScaleGameRenderDimension(viewportHeight)};
}
}

void InitViewportRenderTargets(int viewportWidth, int viewportHeight)
{
    const auto& window = g_MainWindowData;
#if defined(__ANDROID__) || defined(MIKAN_OPENHARMONY)
    // Match the mobile swapchain aspect ratio even when using a capped viewport.
    const auto fitted = ViewportResolution::FitToOutput(viewportWidth, viewportHeight, window.Width, window.Height);
    viewportWidth = fitted[0];
    viewportHeight = fitted[1];
#endif
    const auto [gameWidth, gameHeight] = GameRenderSize(viewportWidth, viewportHeight, window.Width, window.Height);
    g_SceneRenderTarget.Init(viewportWidth, viewportHeight, true);
    g_GameRenderTarget.Init(gameWidth, gameHeight, true);
    LOGI("[Viewport] internal render size: %ux%u (swapchain %dx%d)",
        g_GameRenderTarget.GetWidth(), g_GameRenderTarget.GetHeight(), window.Width, window.Height);
}

void RecreateSwapChain(int width, int height)
{
    if (IsVulkanDeviceLost()) { g_SwapChainRebuild = false; return; }
    Core::ResetPresentationImage();
    ImGui_ImplVulkanH_Window* wd = &g_MainWindowData;

    LOGI("RecreateSwapChain called: %dx%d", width, height);
    LOGI("Surface handle: %p", (void*)wd->Surface);

    // 检查 surface 是否有效
    if (wd->Surface == VK_NULL_HANDLE) {
        LOGE("ERROR: Surface is VK_NULL_HANDLE! Cannot recreate swapchain.");
        return;
    }

    // Count actual recreation attempts, excluding initial swapchain creation
    // and requests rejected before a valid surface is available.
    Core::RecordRuntimeSwapchainRebuild();

    if (g_Standalone2DRuntime) {
        const auto result = Core::WaitForDeviceIdle(g_Device);
        check_vk_result(result);
        if (result != VK_SUCCESS) return;
        ResetFrameLoopSynchronizationState();
        ImGui_ImplVulkanH_CreateOrResizeWindow(g_Instance, g_PhysicalDevice, g_Device, wd,
            g_QueueFamily, g_Allocator, width, height, g_MinImageCount, GetSwapchainImageUsage());
        if (!Renderer2D::GetInstance().Init(VK_NULL_HANDLE, wd->RenderPass,
                                           VK_NULL_HANDLE, wd->RenderPass)) {
            LOGE("[Graphics] Failed to rebuild standalone 2D pipelines");
            return;
        }
        UI::Canvas2D::GetInstance().SetViewport(wd->Width, wd->Height);
        LOGI("[Graphics] Standalone 2D presentation resized to %dx%d", wd->Width, wd->Height);
        return;
    }

    const auto& requested = ProjectManager::GetInstance().GetEngineDisplaySettings();
    int targetWidth = requested.viewportWidth, targetHeight = requested.viewportHeight;
#if defined(__ANDROID__) || defined(MIKAN_OPENHARMONY)
    const auto fitted = ViewportResolution::FitToOutput(targetWidth, targetHeight, width, height);
    targetWidth = fitted[0]; targetHeight = fitted[1];
#endif
    const auto [gameWidth, gameHeight] = GameRenderSize(targetWidth, targetHeight, width, height);
    const bool viewportChanged =
        ViewportResolution::NeedsRebuild(g_SceneRenderTarget.GetWidth(), g_SceneRenderTarget.GetHeight(), targetWidth, targetHeight) ||
        ViewportResolution::NeedsRebuild(g_GameRenderTarget.GetWidth(), g_GameRenderTarget.GetHeight(), gameWidth, gameHeight);
    const VkFormat requestedFourthMrt = GetGameGraphicsOverrides().rgbEmissionBuffer
        ? VK_FORMAT_R16G16B16A16_SFLOAT : VK_FORMAT_R16G16_SFLOAT;
    if (!std::getenv("MIKAN_TEST_FULL_SWAPCHAIN_REBUILD") && !viewportChanged &&
        g_CompositeRenderPass != VK_NULL_HANDLE &&
        g_SceneRenderTarget.GetMotionVectorFormat() == requestedFourthMrt &&
        g_GameRenderTarget.GetMotionVectorFormat() == requestedFourthMrt &&
        g_SceneRenderer.GetDirectionalShadowSize() == GetGameGraphicsOverrides().directionalShadowSize) {
        // Android can replace its native surface without losing the Vulkan
        // device. Keep offscreen images, model/material resources and HDR
        // effects alive when their extent has not changed, just as on desktop.
        const auto result = Core::WaitForDeviceIdle(g_Device);
        check_vk_result(result);
        if (result != VK_SUCCESS) return;
        ResetFrameLoopSynchronizationState();
        for (const auto framebuffer : g_CompositeFramebuffers) {
            if (framebuffer != VK_NULL_HANDLE) vkDestroyFramebuffer(g_Device, framebuffer, g_Allocator);
        }
        g_CompositeFramebuffers.clear();
        const int oldWidth = wd->Width;
        const int oldHeight = wd->Height;
        ImGui_ImplVulkanH_CreateOrResizeWindow(g_Instance, g_PhysicalDevice, g_Device, wd,
            g_QueueFamily, g_Allocator, width, height, g_MinImageCount, GetSwapchainImageUsage());
        VulkanComposite_CreateFramebuffers(wd);
        Renderer2D::GetInstance().Init(g_GameRenderTarget.GetRenderPass(), wd->RenderPass,
            g_GameRenderTarget.GetDisplayUIRenderPass(), g_CompositeUIPass);
        UI::Canvas2D::GetInstance().SetViewport(wd->Width, wd->Height);
        if (g_SwapChain.IsFsr2Active() && (wd->Width != oldWidth || wd->Height != oldHeight)) {
            RequestPostProcessRebuild();
        }
        LOGI("[Viewport] presentation restored to %dx%d; render targets preserved at %dx%d",
             wd->Width, wd->Height, gameWidth, gameHeight);
        return;
    }

    // 等待设备空闲
    VkResult err = Core::WaitForDeviceIdle(g_Device);
    check_vk_result(err);
    if (err != VK_SUCCESS) return;
    // The old fence handle belongs to the swapchain frame array that is about
    // to be destroyed/recreated. The device is idle here, so it is safe to
    // forget the handle before those frame objects are replaced.
    ResetFrameLoopSynchronizationState();
    // 粒子渲染器可能同时持有 SceneView/GameView/swapchain 的多套 UI 管线；
    // 交换链与离屏 render pass 销毁前，在 GPU 空闲点统一释放它们。
    CleanupParticleRenderers();

    // 清理旧的交换链和帧缓冲区
    LOGI("Cleaning up old swapchain and framebuffers...");
    for (uint32_t i = 0; i < wd->ImageCount; i++) {
        vkDestroyImageView(g_Device, wd->Frames[i].BackbufferView, g_Allocator);
        wd->Frames[i].BackbufferView = VK_NULL_HANDLE;
    }
    if (wd->Swapchain != VK_NULL_HANDLE) {
        vkDestroySwapchainKHR(g_Device, wd->Swapchain, g_Allocator);
        wd->Swapchain = VK_NULL_HANDLE;
    }
    if (wd->RenderPass != VK_NULL_HANDLE) {
        vkDestroyRenderPass(g_Device, wd->RenderPass, g_Allocator);
        wd->RenderPass = VK_NULL_HANDLE;
    }

    // 清理场景渲染器资源
    g_SceneRenderer.Cleanup();
    g_SkyboxRenderer.Cleanup();
    g_InfiniteGridRenderer.Cleanup();
    g_SceneRenderTarget.Cleanup();
    g_GameRenderTarget.Cleanup();
    g_FullscreenQuad.Cleanup();
    g_SceneCompositeQuad.Cleanup();
    g_SceneCMAA2.Cleanup();
    g_GameCMAA2.Cleanup();
    g_SwapCMAA2.Cleanup();
    CleanupAOAndSSGIHistoryTextures();
    CleanupTAAHistoryTextures();
    g_GameCompositeQuad.Cleanup();
    g_SceneChain.Cleanup();
    g_GameChain.Cleanup();
    g_SwapChain.Cleanup();
#if !defined(__ANDROID__) && !defined(MIKAN_OPENHARMONY)
    g_AtmosphereRenderer.Cleanup();
#else
    // Android：重建保留大气渲染器（skyRT 固定 128x64，不依赖窗口尺寸）——二次 Init 的 LUT Generate 在 Adreno 上
#endif
    DestroyCompositeResources();

    // 创建或调整窗口大小
    LOGI("Calling ImGui_ImplVulkanH_CreateOrResizeWindow with new surface...");
    ImGui_ImplVulkanH_CreateOrResizeWindow(g_Instance, g_PhysicalDevice, g_Device, wd,
        g_QueueFamily, g_Allocator, width, height, g_MinImageCount,
        GetSwapchainImageUsage());
    LOGI("SwapChain recreated successfully");

    const EngineDisplaySettings& displaySettings =
        ProjectManager::GetInstance().GetEngineDisplaySettings();
    InitViewportRenderTargets(displaySettings.viewportWidth, displaySettings.viewportHeight);

    // 创建ImGui描述符集 (必须在ImGui_ImplVulkan_Init之后)
    // Standalone/headless has no ImGui Vulkan backend; AddTexture dereferences it.
    if (ImGui::GetCurrentContext() && ImGui::GetIO().BackendRendererUserData) {
        g_SceneRenderTarget.CreateImGuiDescriptorSet();
        g_GameRenderTarget.CreateImGuiDescriptorSet();
    }

    // 重新初始化场景渲染器 (使用离屏渲染目标的RenderPass)
    g_SceneRenderer.Init(g_SceneRenderTarget.GetRenderPass());
    g_SceneRenderer.EnsurePointShadows();
    g_SkyboxRenderer.Init(g_SceneRenderTarget.GetRenderPass());

    // Rebuild model GPU resources right away: Cleanup() above cleared m_ModelRenderers
    // and Init() does not reload models. Without this, the lazy load inside the render
    // frame can fail silently and models stay invisible until the next swapchain rebuild.
    g_SceneRenderer.PreloadModels();

    // MRT geometry render pass + separate composite render pass；合成 quad 通过纹理采样读取 G-Buffer。
    InitCompositeResources();
    g_InfiniteGridRenderer.Init(g_SceneRenderTarget.GetCompositeRenderPass());
    // 物理天空随窗口重建（天空 RT 为 1/4 分辨率）
    // 二次 Init 的 LUT Generate 在 Adreno 上 vkQueueSubmit 返回 DEVICE_LOST（首次已成功生成，重建无需重算）
    if (!g_AtmosphereRenderer.IsInitialized()) {
        g_AtmosphereRenderer.Init(g_SceneRenderTarget.GetWidth(), g_SceneRenderTarget.GetHeight());
    }
    // 更新合成描述符：绑定真实天空 RT
    UpdateFullscreenQuadDescriptors();
    // 2D 渲染核心（离屏世界层 + 主窗口 UI 层；重建时自动重建双管线）
    Renderer2D::GetInstance().Init(g_GameRenderTarget.GetRenderPass(), wd->RenderPass,
        g_GameRenderTarget.GetDisplayUIRenderPass(), g_CompositeUIPass);

    // The new render targets/history images are ready. Invalidate temporal
    // reprojection and conditional atmosphere updates for the first new frame.
    InvalidateFrameCachesAfterResize();

    // 编辑器模式需要更新UI管理器中的描述符集
    if (g_RunMode == RunMode::Editor) {
        // Scene/Game view descriptors are forwarded to the editor at attach time (Editor.dll)
    }
}
