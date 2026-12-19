#include "Core/VulkanFramePair.h"
#include "Core/CpuStageTrace.h"
#include "Core/DlssFrameGeneration.h"
#ifndef VK_ENABLE_BETA_EXTENSIONS
#define VK_ENABLE_BETA_EXTENSIONS
#endif

#include "Core/VulkanFrameLoop.h"
#include "Core/VulkanPresentation.h"

#include "Core/EngineGlobal.h"
#include "Core/InputGlobals.h"
#include "Core/Log.h"
#include "Core/ProjectManager.h"
#include "Core/ScreenshotCapture.h"
#include "Core/VulkanFramePipeline.h"
#include "Core/VulkanGpuProfiler.h"
#include "Core/VulkanLightingCulling.h"
#include "Core/VulkanManager.h"
#include "Core/VulkanPostProcessChains.h"
#include "Core/VulkanPostProcessHistory.h"
#include "Core/VulkanRenderHelpers.h"
#include "Core/VulkanRayTracingPipeline.h"
#include "Core/VulkanStartupPasses.h"
#include "AtmosphereRenderer.h"
#include "Game/GameManager.h"
#include "Rendering/HiZHistory.h"
#include "Rendering/RenderTarget.h"
#include "Rendering/SceneRenderer.h"
#include "Rendering/SkyboxRenderer.h"
#include "Rendering/ShaderHotReload.h"
#include "Rendering/GpuSphSimulation.h"
#include "Core/AssetHotReload.h"
#include "World/WorldGlobals.h"
#include "World/WorldRenderer.h"

#include <chrono>
#include <cstdlib>
#include <cstring>

extern AtmosphereRenderer g_AtmosphereRenderer;
extern bool g_AtmosphereEnabled;

// 全局帧计数器，用于蓝噪声时序抖动
static uint32_t g_frameCounter = 0;
// 每次 FrameRender 的命令录制 epoch。swapchain image index 可能连续重复，
// 所以不能拿 FrameIndex 判断“是否开始了新一帧”的动态上传。
static uint64_t g_renderFrameSerial = 0;

// Offscreen rendering shares its targets across swapchain images. Direct 2D
// also shares its mapped vertex slots when the swapchain has extra images.
static VkFence g_LastSharedRenderFence = VK_NULL_HANDLE;

// 临时 CPU/同步诊断：仅在 MIKAN_CPU_PROFILE 非空且不为 0 时启用。
// frame_wall_ms 包含 Acquire/Fence 等待；command_record_ms 只覆盖等待结束后的
// 命令录制阶段，用于区分“CPU 录制慢”和“CPU 在等 GPU”。
static bool IsVulkanCpuProfileEnabled()
{
    static const bool enabled = [] {
        const char* value = std::getenv("MIKAN_CPU_PROFILE");
        return value != nullptr && value[0] != '\0' && value[0] != '0';
    }();
    return enabled;
}

static uint64_t g_cpuProfileFrameCount = 0;
static double g_cpuProfileFrameWallMs = 0.0;
static double g_cpuProfileAcquireWaitMs = 0.0;
static double g_cpuProfileFenceWaitMs = 0.0;
static double g_cpuProfileMaxFenceWaitMs = 0.0;
static double g_cpuProfileCommandRecordMs = 0.0;
static double g_cpuProfileScenePublishMs = 0.0;
static double g_cpuProfilePostProcessSetupMs = 0.0;
static double g_cpuProfilePointShadowMs = 0.0;
static double g_cpuProfileGameOutputMs = 0.0;
static double g_cpuProfileEditorImGuiMs = 0.0;


bool IsGpuSphProjectActive()
{
    auto* game = Game::GameManager::GetInstance().GetCurrent();
    return game != nullptr && game->GetName() != nullptr &&
           std::strcmp(game->GetName(), "sphfluidgpu") == 0;
}


void ResetFrameLoopSynchronizationState()
{
    Core::pendingRealFrame={};
    g_LastSharedRenderFence = VK_NULL_HANDLE;
}

void InvalidateFrameCachesAfterResize()
{
    // The resize path has already waited for the device and rebuilt all
    // swapchain-dependent images. Invalidate temporal inputs before the first
    // frame that consumes those new images; otherwise a static camera can
    // keep sampling cleared history/old reprojection matrices until it moves.
    g_SceneTAAHistoryNeedsClear = true;
    g_GameTAAHistoryNeedsClear = true;
    g_SceneAOHistoryNeedsClear = true;
    g_GameAOHistoryNeedsClear = true;
    g_SceneSSGIHistoryNeedsClear = true;
    g_GameSSGIHistoryNeedsClear = true;
    g_SceneCloudHistoryNeedsClear = true;
    g_GameCloudHistoryNeedsClear = true;
    ResetFramePipelineTemporalState();
    g_SceneRenderer.ForceCameraRefreshAfterResize();
    g_AtmosphereRenderer.InvalidateCachedResults();
    LOGI("[Graphics] invalidated temporal/cached effects and queued a render-only camera nudge after resize");
}

static void RebuildPostProcessChainsIfRequested()
{
    if (!g_PostProcessRebuildRequested || g_Device == VK_NULL_HANDLE) return;
    if (g_MainWindowData.Width == 0 || g_MainWindowData.Height == 0) return;

    g_PostProcessRebuildRequested = false;
    LOGI("[Graphics] rebuilding post-process chains for camera/settings");
    check_vk_result(Core::WaitForDeviceIdle(g_Device));

#if defined(__ANDROID__) || defined(MIKAN_OPENHARMONY)
    RebuildSelectedPostProcessChain(
        g_SwapChain, s_ActiveSwapPostProcessChainPath,
        s_RequestedSwapPostProcessChainPath, DefaultPostProcessChainPath(),
        g_MainWindowData.Width, g_MainWindowData.Height, g_CompositeRenderPass, "swapchain");
#else
    const std::string fallbackChain = DefaultPostProcessChainPath();
    RebuildSelectedPostProcessChain(
        g_SceneChain, s_ActiveScenePostProcessChainPath,
        s_RequestedScenePostProcessChainPath, fallbackChain,
        g_SceneRenderTarget.GetWidth(), g_SceneRenderTarget.GetHeight(),
        g_SceneRenderTarget.GetFinalRenderPass(), "scene");
    RebuildSelectedPostProcessChain(
        g_GameChain, s_ActiveGamePostProcessChainPath,
        s_RequestedGamePostProcessChainPath, fallbackChain,
        g_GameRenderTarget.GetWidth(), g_GameRenderTarget.GetHeight(),
        g_GameRenderTarget.GetFinalRenderPass(), "game");
    RebuildSelectedPostProcessChain(
        g_SwapChain, s_ActiveSwapPostProcessChainPath,
        s_RequestedSwapPostProcessChainPath, fallbackChain,
        g_GameRenderTarget.GetWidth(), g_GameRenderTarget.GetHeight(),
        g_CompositeRenderPass, "swapchain");
#endif

    // AA/时序 pass 切换后丢弃旧历史，避免关闭后重新开启时把不同链路的结果混合。
    if (!g_GameChain.IsPassEnabled("taa") && !g_SwapChain.IsPassEnabled("taa")) ReleaseGameTAAHistory();
    g_SceneTAAHistoryNeedsClear = true;
    g_GameTAAHistoryNeedsClear = true;
    g_PreviousTAAJitterGame = glm::vec2(0.0f);
    g_SceneAOHistoryNeedsClear = true;
    g_GameAOHistoryNeedsClear = true;
    g_SceneSSGIHistoryNeedsClear = true;
    g_GameSSGIHistoryNeedsClear = true;
    g_SceneCloudHistoryNeedsClear = true;
    g_GameCloudHistoryNeedsClear = true;
    ResetFramePipelineTemporalState();
}


// 渲染场景到离屏目标（编辑器 SceneView）
// 注意：不在场景视图生成 Hi-ZB，因为 Voxel 剔除使用的是游戏相机视角
    // Hi-ZB 只在游戏视图渲染后生成（见 RenderGameToTarget）
    
    // 场景视图也使用完整的计算着色器处理
void FrameRender(ImGui_ImplVulkanH_Window* wd, ImDrawData* draw_data,
                 const glm::mat4& view, const glm::mat4& proj,
                 float deltaSeconds)
{
    if (IsVulkanDeviceLost()) return;
#ifdef __ANDROID__
    if (g_SwapChainRebuild) return;
#endif
    Core::pendingRealFrame={};
    static bool previousTriangleDebug = false;
    if (previousTriangleDebug != g_ShowTriangleDebug) {
        previousTriangleDebug = g_ShowTriangleDebug;
        ResetFramePipelineTemporalState();
        g_SceneTAAHistoryNeedsClear = g_GameTAAHistoryNeedsClear = true;
        g_SceneAOHistoryNeedsClear = g_GameAOHistoryNeedsClear = true;
        g_SceneSSGIHistoryNeedsClear = g_GameSSGIHistoryNeedsClear = true;
        g_SceneCloudHistoryNeedsClear = g_GameCloudHistoryNeedsClear = true;
    }

    if(Core::DlssFG::IsInitialized()){
        const auto pending=Core::DrainPresentationQueue();
        if(pending==VK_ERROR_OUT_OF_DATE_KHR){g_SwapChainRebuild=true;return;}
        if(pending!=VK_SUCCESS&&pending!=VK_SUBOPTIMAL_KHR){check_vk_result(pending);return;}
    }
    Core::CpuStageTrace frameTrace("frame.render");
    Core::DlssFG::Marker(1);
    Core::DlssFG::Marker(2);
    // ===== FrameRender 分阶段计时 =====
    const bool cpuProfileEnabled = IsVulkanCpuProfileEnabled();
    const auto t0 = std::chrono::high_resolution_clock::now();

    // Acquire next image
    VkSemaphore image_acquired_semaphore = wd->FrameSemaphores[wd->SemaphoreIndex].ImageAcquiredSemaphore;

    const auto beforeAcquire = std::chrono::high_resolution_clock::now();
    VkResult err;
    {Core::CpuStageTrace trace("swapchain.acquire");err = Core::AcquirePresentationImage(wd->Swapchain,image_acquired_semaphore,&wd->FrameIndex);}
#ifdef __ANDROID__
    if (err == VK_ERROR_SURFACE_LOST_KHR) { g_SwapChainRebuild = true; return; }
#endif
    if (err == VK_ERROR_OUT_OF_DATE_KHR) { g_SwapChainRebuild = true; return; }
    if (err == VK_SUBOPTIMAL_KHR)   { g_SwapChainRebuild = true; /* 继续使用：SUBOPTIMAL 的 image/semaphore 有效，完整走完 acquire→submit→present，避免生命周期断裂导致 semaphore/fence 状态错乱 */ }
    check_vk_result(err);
    const auto afterAcquire = std::chrono::high_resolution_clock::now();
    VkSemaphore render_complete_semaphore = wd->FrameSemaphores[wd->FrameIndex].RenderCompleteSemaphore;

    ImGui_ImplVulkanH_Frame* fd = &wd->Frames[wd->FrameIndex];
    {Core::CpuStageTrace trace("swapchain.frame_fence");check_vk_result(vkWaitForFences(g_Device, 1, &fd->Fence, VK_TRUE, UINT64_MAX));}
    // Project-manager/loading frames and an editor frame with no visible
    // SceneView/GameView do not touch the single-image offscreen targets. Do
    // not make those frames wait for a previous offscreen submission; the
    // next frame that actually needs the targets still performs the wait.
    const bool offscreenResourcesNeeded = !g_Standalone2DRuntime &&
        (g_RunMode == RunMode::Game ||
         (g_RunMode == RunMode::Editor && (g_ShowSceneView || g_ShowGameView)));
    if ((offscreenResourcesNeeded || g_Standalone2DRuntime) &&
        g_LastSharedRenderFence != VK_NULL_HANDLE &&
        g_LastSharedRenderFence != fd->Fence) {
        Core::CpuStageTrace trace(g_Standalone2DRuntime ? "swapchain.2d_vertex_fence"
                                                       : "swapchain.offscreen_fence");
        check_vk_result(vkWaitForFences(g_Device, 1, &g_LastSharedRenderFence,
                                        VK_TRUE, UINT64_MAX));
    }
    if (offscreenResourcesNeeded && g_WorldRenderer) {
        g_WorldRenderer->ReleaseDetachedMeshes();
    }
    check_vk_result(vkResetFences(g_Device, 1, &fd->Fence));
    ++g_renderFrameSerial;
    Core::CpuStageTrace::Mark("frame.serial", g_renderFrameSerial);

    // 纹理池延迟销毁安全点（TexturePool::DrainPendingDestroy）：
    // 本帧与上一离屏帧的 fence 都已等待、新命令尚未录制。推进待销毁队列；
    // 位于加载页/项目管理器早退分支之前，每帧恰好推进一次。
    if (g_TexturePool) {
        g_TexturePool->DrainPendingDestroy();
    }

    const auto afterFenceWait = std::chrono::high_resolution_clock::now();
    double scenePublishMs = 0.0;
    double postProcessSetupMs = 0.0;
    double pointShadowMs = 0.0;
    double gameOutputMs = 0.0;
    double editorImGuiMs = 0.0;

    if (Core::VulkanGpuProfiler::IsRequested()) {
        Core::g_VulkanGpuProfiler.EnsureInitialized(
            g_Device, g_PhysicalDevice, g_Allocator, wd->Frames.Size);
    }

    // Loading and standalone 2D share the window's clear pass without
    // touching the 3D renderer or its offscreen resources.
    const bool loading = IsLoadingScreenActive();
    if (loading || g_Standalone2DRuntime) {
        check_vk_result(vkResetCommandPool(g_Device, fd->CommandPool, 0));

        VkCommandBufferBeginInfo beginInfo{};
        beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        check_vk_result(vkBeginCommandBuffer(fd->CommandBuffer, &beginInfo));
        Core::g_VulkanGpuProfiler.BeginFrame(
            fd->CommandBuffer, wd->FrameIndex, g_renderFrameSerial);
        const auto drawScope = Core::g_VulkanGpuProfiler.BeginScope(
            fd->CommandBuffer, loading ? "loading_screen" : "standalone_2d");
        if (loading) {
            RenderLoadingScreenPass(fd->CommandBuffer, wd, fd);
        } else {
            g_SceneRenderer.BeginRenderFrame();
            RenderUIOverlay(fd->CommandBuffer, wd->Width, wd->Height,
                            wd->RenderPass, fd->Framebuffer, true,
                            nullptr, nullptr, nullptr, nullptr, &wd->ClearValue);
            g_SceneRenderer.EndRenderFrame();
        }
        Core::ScreenshotCapture::GetInstance().RecordSwapchainImage(
            fd->CommandBuffer, fd->Backbuffer, wd->SurfaceFormat.format,
            static_cast<uint32_t>(wd->Width), static_cast<uint32_t>(wd->Height),
            g_renderFrameSerial);
        Core::g_VulkanGpuProfiler.EndScope(fd->CommandBuffer, drawScope);
        Core::g_VulkanGpuProfiler.EndFrame(fd->CommandBuffer);

        VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        VkSubmitInfo submit{};
        submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submit.waitSemaphoreCount = 1;
        submit.pWaitSemaphores = &image_acquired_semaphore;
        submit.pWaitDstStageMask = &waitStage;
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &fd->CommandBuffer;
        submit.signalSemaphoreCount = 1;
        submit.pSignalSemaphores = &render_complete_semaphore;

        check_vk_result(vkEndCommandBuffer(fd->CommandBuffer));
        check_vk_result(vkQueueSubmit(g_Queue, 1, &submit, fd->Fence));
        g_LastSharedRenderFence = fd->Fence;
        return;
    }

    if (g_ProjectSelectionPending) {
        check_vk_result(vkResetCommandPool(g_Device, fd->CommandPool, 0));

        VkCommandBufferBeginInfo managerBeginInfo{};
        managerBeginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        managerBeginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        check_vk_result(vkBeginCommandBuffer(fd->CommandBuffer, &managerBeginInfo));
        Core::g_VulkanGpuProfiler.BeginFrame(
            fd->CommandBuffer, wd->FrameIndex, g_renderFrameSerial);
        const Core::VulkanGpuProfiler::ScopeId projectManagerScope =
            Core::g_VulkanGpuProfiler.BeginScope(fd->CommandBuffer, "project_manager");
        RenderProjectManagerPass(fd->CommandBuffer, wd, fd, draw_data);
        Core::ScreenshotCapture::GetInstance().RecordSwapchainImage(
            fd->CommandBuffer, fd->Backbuffer, wd->SurfaceFormat.format,
            static_cast<uint32_t>(wd->Width), static_cast<uint32_t>(wd->Height),
            g_renderFrameSerial);
        Core::g_VulkanGpuProfiler.EndScope(fd->CommandBuffer, projectManagerScope);
        Core::g_VulkanGpuProfiler.EndFrame(fd->CommandBuffer);

        VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        VkSubmitInfo managerSubmit{};
        managerSubmit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        managerSubmit.waitSemaphoreCount = 1;
        managerSubmit.pWaitSemaphores = &image_acquired_semaphore;
        managerSubmit.pWaitDstStageMask = &waitStage;
        managerSubmit.commandBufferCount = 1;
        managerSubmit.pCommandBuffers = &fd->CommandBuffer;
        managerSubmit.signalSemaphoreCount = 1;
        managerSubmit.pSignalSemaphores = &render_complete_semaphore;

        check_vk_result(vkEndCommandBuffer(fd->CommandBuffer));
        check_vk_result(vkQueueSubmit(g_Queue, 1, &managerSubmit, fd->Fence));
        g_LastSharedRenderFence = fd->Fence;
        return;
    }

    // Establish one immutable ECS snapshot after the fence and before any
    // shadow/view pass. SceneView, GameView, UI and particles share it.
    const auto scenePublishStart = cpuProfileEnabled
        ? std::chrono::high_resolution_clock::now()
        : std::chrono::high_resolution_clock::time_point{};
    g_SceneRenderer.BeginRenderFrame();
    if (cpuProfileEnabled) {
        scenePublishMs = std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - scenePublishStart).count();
    }

    // 主相机的后处理链可能在属性面板中被修改；先刷新选择，再在 fence 已等待且
    // 尚未开始录制新命令的安全点重建链中间附件和管线。
    const auto postProcessSetupStart = cpuProfileEnabled
        ? std::chrono::high_resolution_clock::now()
        : std::chrono::high_resolution_clock::time_point{};
    RefreshPostProcessChainSelection();
    RebuildPostProcessChainsIfRequested();

    const auto usesSceneProbe = [](const PostProcessChain& chain) {
        return chain.IsBuilt() && !chain.UsesHardwareRayTracing() && chain.UsesInput("scene_probe");
    };
    const bool sceneProbeNeeded = !ProjectManager::GetInstance().GetManifest().standalone2D && !g_ShowTriangleDebug && (g_RunMode == RunMode::Editor
        ? ((g_ShowSceneView && usesSceneProbe(g_SceneChain)) || (g_ShowGameView && usesSceneProbe(g_GameChain)))
        : usesSceneProbe(g_SwapChain));
    // Prime a valid cubemap before the first consumer executes. Capture at frame end.
    if (sceneProbeNeeded && !g_SceneRenderer.IsReflectionProbeReady()) {
        g_SceneRenderer.GetReflectionProbe().Init(SceneReflectionProbe::kDefaultFaceSize);
    }

    // 编辑器附着时允许热更新，包括编辑器内的游戏模式。
    // 扫描在后台运行。fence 已等待，命令缓冲尚未开始录制，可以安全应用更新。
    if (g_EditorActive) {
        {
            Core::CpuStageTrace trace("render.shader_hot_reload");
            ShaderHotReload::GetInstance().Poll();
        }
        {
            Core::CpuStageTrace trace("render.asset_hot_reload");
            AssetHotReload::GetInstance().Poll();
        }
    }
    if (cpuProfileEnabled) {
        postProcessSetupMs = std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - postProcessSetupStart).count();
    }

    check_vk_result(vkResetCommandPool(g_Device, fd->CommandPool, 0));

    VkCommandBufferBeginInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    info.flags |= VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    err = vkBeginCommandBuffer(fd->CommandBuffer, &info);
    check_vk_result(err);
    Core::g_VulkanGpuProfiler.BeginFrame(
        fd->CommandBuffer, wd->FrameIndex, g_renderFrameSerial);

    // Compute-driven samples record simulation before any render pass begins.
    // The output render buffer is then consumed by the particle vertex stage
    // through an explicit compute->vertex barrier in GpuSphSimulation.
    if (IsGpuSphProjectActive()) {
        GpuSphSimulation::GetInstance().Record(fd->CommandBuffer, deltaSeconds);
    }

    
    // 设置视口和裁剪区域（提前设置，避免重复）
    VkViewport viewport = {};
    viewport.x = 0.0f;
    viewport.y = 0.0f;
    viewport.width = (float)wd->Width;
    viewport.height = (float)wd->Height;
    viewport.minDepth = 0.0f;
    viewport.maxDepth = 1.0f;
    
    VkRect2D scissor = {};
    scissor.offset = { 0, 0 };
    scissor.extent = { (uint32_t)wd->Width, (uint32_t)wd->Height };
    
    // 帧计时（统计块引用；编辑器/游戏分支内赋值）
    
    // UpdatePointLightBuffer 同时重建点光源 UBO 与阴影槽位映射。
    // 必须先于 shadow pass 执行，否则 shadow pass 会消费上一帧的
    // castShadow 状态，开关变化会表现为仍然无条件渲染阴影。
    const Core::VulkanGpuProfiler::ScopeId pointShadowScope =
        Core::g_VulkanGpuProfiler.BeginScope(fd->CommandBuffer, "point_shadows");
    const auto pointShadowStart = cpuProfileEnabled
        ? std::chrono::high_resolution_clock::now()
        : std::chrono::high_resolution_clock::time_point{};
    const bool rasterWorldNeeded=!ProjectManager::GetInstance().GetManifest().standalone2D && (g_RunMode==RunMode::Editor
        ? ((g_ShowSceneView && !g_SceneChain.UsesHardwareRayTracing()) || (g_ShowGameView && !g_GameChain.UsesHardwareRayTracing()))
        : !g_SwapChain.UsesHardwareRayTracing());
    if(rasterWorldNeeded){UpdatePointLightBuffer();RenderPointShadowMaps(fd->CommandBuffer);}
    if (cpuProfileEnabled) {
        pointShadowMs = std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - pointShadowStart).count();
    }
    Core::g_VulkanGpuProfiler.EndScope(fd->CommandBuffer, pointShadowScope);

    const bool rtWorldNeeded=!ProjectManager::GetInstance().GetManifest().standalone2D && (g_RunMode==RunMode::Editor
        ? ((g_ShowSceneView && g_SceneChain.UsesHardwareRayTracing()) || (g_ShowGameView && g_GameChain.UsesHardwareRayTracing()))
        : g_SwapChain.UsesHardwareRayTracing());
    if(rtWorldNeeded)PrepareHardwareRayTracingEnvironment(fd->CommandBuffer,glm::vec3(glm::inverse(view)[3]));

    // 根据模式选择渲染方式
    auto& gameHiZ = g_SceneRenderer.GetHiZShader();
    const uint64_t previousHiZGeneration = gameHiZ.GetGenerationSerial();
    if (g_RunMode == RunMode::Editor)
    {
        // 编辑器模式：物理天空全景图（相机无关，每帧渲染一次，SceneView/GameView 共用）
        // 天空图写入后已插入 barrier，所有视口合成可采样
        g_SkyboxRenderer.SyncFromRenderWorld(g_SceneRenderer.GetRenderWorld());
        // 说明：场景反射探针改为帧尾录制（见本函数末尾），本帧的水面合成读到的是
        // 上一帧的探针——探针片元自带光照，不再需要抢在 skyCube/SH 重建之前捕获。
        if (!rtWorldNeeded && rasterWorldNeeded && g_SkyboxRenderer.IsEnabled() && g_AtmosphereEnabled && g_AtmosphereRenderer.IsInitialized()) {
            glm::vec3 lightDir, lightColor(1.0f, 0.96f, 0.89f); float lightIntensity = 1.0f;
            glm::vec3 sunDir = g_AtmosphereRenderer.GetSunDirection();
            if (GetSceneDirectionalLight(g_SceneRenderer.GetRenderWorld(), lightDir, lightColor, lightIntensity)) sunDir = lightDir;
            const Core::VulkanGpuProfiler::ScopeId skyScope =
                Core::g_VulkanGpuProfiler.BeginScope(fd->CommandBuffer, "atmosphere_sky");
            g_AtmosphereRenderer.RenderCloudRT(
                fd->CommandBuffer, sunDir, glm::vec3(glm::inverse(view)[3]),
                g_SceneRenderer.GetRenderWorld());
            g_AtmosphereRenderer.RenderSkyRT(
                fd->CommandBuffer, sunDir, glm::vec3(glm::inverse(view)[3]),
                glm::vec4(lightColor * lightIntensity, 1.0f));
            g_AtmosphereRenderer.RenderSkyCubeRT(
                fd->CommandBuffer, sunDir, glm::vec3(glm::inverse(view)[3]),
                glm::vec4(lightColor * lightIntensity, 1.0f));
            Core::g_VulkanGpuProfiler.EndScope(fd->CommandBuffer, skyScope);
        }
        const Core::VulkanGpuProfiler::ScopeId sceneCullScope =
            Core::g_VulkanGpuProfiler.BeginScope(fd->CommandBuffer, "scene_light_cull");
        if(!g_SceneChain.UsesHardwareRayTracing())DispatchSceneClusterCull(fd->CommandBuffer, view, proj,
                            (float)g_SceneRenderTarget.GetWidth(), (float)g_SceneRenderTarget.GetHeight());
        Core::g_VulkanGpuProfiler.EndScope(fd->CommandBuffer, sceneCullScope);

        // 只有场景视图窗口可见且真正可见时才渲染Scene View
        if (g_ShowSceneView) {
            const Core::VulkanGpuProfiler::ScopeId sceneViewScope =
                Core::g_VulkanGpuProfiler.BeginScope(fd->CommandBuffer, "scene_view");
            RenderSceneToTarget(view, proj, wd->FrameIndex);
            Core::g_VulkanGpuProfiler.EndScope(fd->CommandBuffer, sceneViewScope);
        }
        
        // A hidden GameView renders depth only when SceneView's culling requested it.
        {
            glm::mat4 gameView, gameProj;
            glm::vec3 gameCameraPos;
            float aspectRatio = (float)g_GameRenderTarget.GetWidth() / (float)g_GameRenderTarget.GetHeight();
            bool hasGameCamera = g_SceneRenderer.GetMainCameraMatrices(aspectRatio, gameView, gameProj, gameCameraPos);
            
            // 无主 3D 相机(纯 2D 场景如 snake.json): 用编辑器相机矩阵占位,仍渲染游戏视图
            // (2D 世界层/UI 渲染不依赖 3D view/proj;3D 场景下无相机则渲染空场景)
            if (!hasGameCamera) {
                gameView = view;
                gameProj = proj;
                gameCameraPos = g_Camera.Position;
                hasGameCamera = true;
            }
            
            if (hasGameCamera) {
                glm::vec3 cameraFront = -glm::vec3(gameView[0][2], gameView[1][2], gameView[2][2]);
                glm::vec3 cameraRight = glm::vec3(gameView[0][0], gameView[1][0], gameView[2][0]);
                glm::vec3 cameraUp = -glm::vec3(gameView[0][1], gameView[1][1], gameView[2][1]);
                
                // SceneView's main-camera culling needs a fresh main-camera
                // depth source even while the GameView tab is hidden.
                const bool sceneNeedsMainHiZ = !ProjectManager::GetInstance().GetManifest().standalone2D && g_ShowSceneView && !g_SceneChain.UsesHardwareRayTracing() && !g_GameChain.UsesHardwareRayTracing() &&
                    HiZHistory::MainCameraDepthRequested();
                if (g_ShowGameView || sceneNeedsMainHiZ) {
                    // SceneView 和 GameView 使用独立的聚簇网格。编辑器路径之前
                    // 只更新了 g_SceneCluster，Game composite 读取的 g_GameCluster
                    // 会保留上一帧/空数据，导致大量点光源在游戏视图中剔除错误。
                    const Core::VulkanGpuProfiler::ScopeId gameCullScope =
                        Core::g_VulkanGpuProfiler.BeginScope(fd->CommandBuffer, "game_light_cull");
                    if(!ProjectManager::GetInstance().GetManifest().standalone2D&&!g_GameChain.UsesHardwareRayTracing())DispatchGameClusterCull(fd->CommandBuffer, gameView, gameProj,
                                        (float)g_GameRenderTarget.GetWidth(),
                                        (float)g_GameRenderTarget.GetHeight());
                    Core::g_VulkanGpuProfiler.EndScope(fd->CommandBuffer, gameCullScope);
                    const Core::VulkanGpuProfiler::ScopeId gameViewScope =
                        Core::g_VulkanGpuProfiler.BeginScope(fd->CommandBuffer, "game_view");
                    RenderGameToTarget(gameView, gameProj, gameCameraPos, cameraFront, cameraRight, cameraUp,
                                       wd->FrameIndex, !g_ShowGameView);
                    Core::g_VulkanGpuProfiler.EndScope(fd->CommandBuffer, gameViewScope);
                }
                // Hidden GameView skips postprocessing/UI; geometry is only
                // rendered when SceneView consumes main-camera Hi-Z.
            }
        }
        
        // 开始主渲染通道（只切换一次）
        VkRenderPassBeginInfo renderPassInfo = {};
        renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        renderPassInfo.renderPass = wd->RenderPass;
        renderPassInfo.framebuffer = fd->Framebuffer;
        renderPassInfo.renderArea.extent.width = wd->Width;
        renderPassInfo.renderArea.extent.height = wd->Height;
        renderPassInfo.clearValueCount = 1;
        renderPassInfo.pClearValues = &wd->ClearValue;
        vkCmdBeginRenderPass(fd->CommandBuffer, &renderPassInfo, VK_SUBPASS_CONTENTS_INLINE);
        
        vkCmdSetViewport(fd->CommandBuffer, 0, 1, &viewport);
        vkCmdSetScissor(fd->CommandBuffer, 0, 1, &scissor);
        
        // 渲染ImGui（draw_data 为 null 时跳过：非编辑器模式无 ImGui）
        if (draw_data && !(draw_data->DisplaySize.x <= 0.0f || draw_data->DisplaySize.y <= 0.0f))
        {
            ImGui_ImplVulkan_RenderDrawData(draw_data, fd->CommandBuffer);
        }
        
        vkCmdEndRenderPass(fd->CommandBuffer);
    }
    else
    {
        // 游戏模式：只解析场景声明的主游戏相机。
        // 编辑器相机(view/proj)只属于编辑器交互，绝不能作为游戏模式的渲染兜底。
        glm::mat4 gameView, gameProj;
        glm::vec3 gameCameraPos;
        float aspectRatio = (float)g_SceneRenderTarget.GetWidth() / (float)g_SceneRenderTarget.GetHeight();
        const bool hasGameCamera = g_SceneRenderer.GetMainCameraMatrices(aspectRatio, gameView, gameProj, gameCameraPos);
        static bool s_loggedMissingGameCamera = false;

        // 纯 2D 场景由 Canvas2D 自己的 Camera2D 矩阵驱动；这里使用中性矩阵
        // 仅完成 G-Buffer/后处理生命周期，不让编辑器相机参与任何游戏场景绘制。
        if (!hasGameCamera) {
            gameView = glm::mat4(1.0f);
            gameProj = glm::mat4(1.0f);
            gameCameraPos = glm::vec3(0.0f);
            if (!s_loggedMissingGameCamera) {
                LOGW("[VulkanManager] Game mode has no main camera; editor camera disabled, rendering only 2D Canvas/UI");
                s_loggedMissingGameCamera = true;
            }
        } else {
            s_loggedMissingGameCamera = false;
        }

        // geometry RenderPass → separate composite RenderPass → 后处理链 → swapchain
        const auto gameOutputStart = cpuProfileEnabled
            ? std::chrono::high_resolution_clock::now()
            : std::chrono::high_resolution_clock::time_point{};
        const Core::VulkanGpuProfiler::ScopeId gameOutputScope =
            Core::g_VulkanGpuProfiler.BeginScope(fd->CommandBuffer, "game_output");
        RenderGameComposite(gameView, gameProj, wd->FrameIndex, hasGameCamera);
        Core::g_VulkanGpuProfiler.EndScope(fd->CommandBuffer, gameOutputScope);
        if (cpuProfileEnabled) {
            gameOutputMs = std::chrono::duration<double, std::milli>(
                std::chrono::high_resolution_clock::now() - gameOutputStart).count();
        }
        // 编辑器托管的游戏模式直接输出到 swapchain；ImGui 必须使用 LOAD pass，
        // 不能再用默认 CLEAR 的窗口 pass，否则会清掉刚完成的游戏画面。
        if (draw_data && !(draw_data->DisplaySize.x <= 0.0f || draw_data->DisplaySize.y <= 0.0f))
        {
            const auto editorImGuiStart = cpuProfileEnabled
                ? std::chrono::high_resolution_clock::now()
                : std::chrono::high_resolution_clock::time_point{};
            const Core::VulkanGpuProfiler::ScopeId editorUiScope =
                Core::g_VulkanGpuProfiler.BeginScope(fd->CommandBuffer, "editor_imgui");
            VkRenderPassBeginInfo imguiPass = {};
            imguiPass.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
            const bool useSwapchainUiPass =
                g_EditorActive && g_RunMode == RunMode::Game &&
                g_CompositeUIPass != VK_NULL_HANDLE &&
                wd->FrameIndex < g_CompositeFramebuffers.size();
            imguiPass.renderPass = useSwapchainUiPass ? g_CompositeUIPass : wd->RenderPass;
            imguiPass.framebuffer = useSwapchainUiPass
                ? g_CompositeFramebuffers[wd->FrameIndex]
                : fd->Framebuffer;
            imguiPass.renderArea.extent.width = wd->Width;
            imguiPass.renderArea.extent.height = wd->Height;
            imguiPass.clearValueCount = useSwapchainUiPass ? 0 : 1;
            imguiPass.pClearValues = useSwapchainUiPass ? nullptr : &wd->ClearValue;
            vkCmdBeginRenderPass(fd->CommandBuffer, &imguiPass, VK_SUBPASS_CONTENTS_INLINE);
            vkCmdSetViewport(fd->CommandBuffer, 0, 1, &viewport);
            vkCmdSetScissor(fd->CommandBuffer, 0, 1, &scissor);
            ImGui_ImplVulkan_RenderDrawData(draw_data, fd->CommandBuffer);
            vkCmdEndRenderPass(fd->CommandBuffer);
            Core::g_VulkanGpuProfiler.EndScope(fd->CommandBuffer, editorUiScope);
            if (cpuProfileEnabled) {
                editorImGuiMs = std::chrono::duration<double, std::milli>(
                    std::chrono::high_resolution_clock::now() - editorImGuiStart).count();
            }
        }
    }
    
    // Publish the main camera's Hi-Z only when its write buffer was filled this frame.
    if (gameHiZ.GetGenerationSerial() != previousHiZGeneration) {
        gameHiZ.SwapBuffers();
    }

    // 场景反射探针：帧尾录制（本帧水面合成读到的是上一帧的捕获结果）。
    // 捕获点用 GameView 相机（水面反射出现在游戏视图里）；无主相机时退回编辑器
    // 相机位置。探针片元自带光照，因此这里不依赖任何本帧 IBL/后处理产物。
    if (sceneProbeNeeded) {
        glm::mat4 probeView, probeProj;
        glm::vec3 probeCapturePos = glm::vec3(glm::inverse(view)[3]);
        const float probeAspect =
            (float)g_GameRenderTarget.GetWidth() / (float)g_GameRenderTarget.GetHeight();
        if (g_SceneRenderer.GetMainCameraMatrices(probeAspect, probeView, probeProj,
                                                  probeCapturePos)) {
            (void)probeProj;
        }
        RenderSceneProbeCapture(fd->CommandBuffer, probeCapturePos);
    }

    if(g_RunMode==RunMode::Editor)Core::DlssFG::CaptureHudless(fd->CommandBuffer,fd->Backbuffer,wd->SurfaceFormat.format,wd->Width,wd->Height);
    // 所有游戏/编辑器 UI、调试叠加和 ImGui 都已经完成录制；截图必须位于这里，
    // 才能代表用户实际看到的最终 Swapchain 内容。
    Core::ScreenshotCapture::GetInstance().RecordSwapchainImage(
        fd->CommandBuffer, fd->Backbuffer, wd->SurfaceFormat.format,
        static_cast<uint32_t>(wd->Width), static_cast<uint32_t>(wd->Height),
        g_renderFrameSerial);
    Core::g_VulkanGpuProfiler.EndFrame(fd->CommandBuffer);
    
    VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    VkSubmitInfo submitInfo = {};
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submitInfo.waitSemaphoreCount = 1;
    submitInfo.pWaitSemaphores = &image_acquired_semaphore;
    submitInfo.pWaitDstStageMask = &wait_stage;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &fd->CommandBuffer;
    submitInfo.signalSemaphoreCount = 1;
    submitInfo.pSignalSemaphores = &render_complete_semaphore;

    err = vkEndCommandBuffer(fd->CommandBuffer);
    check_vk_result(err);
    { Core::CpuStageTrace submitTrace("swapchain.queue_submit");
    err = vkQueueSubmit(g_Queue, 1, &submitInfo, fd->Fence); }
    Core::DlssFG::Marker(3);
    check_vk_result(err);
    g_LastSharedRenderFence = fd->Fence;
    g_SceneRenderer.EndRenderFrame();

    if (cpuProfileEnabled) {
        const auto afterSubmit = std::chrono::high_resolution_clock::now();
        const double acquireWaitMs =
            std::chrono::duration<double, std::milli>(afterAcquire - beforeAcquire).count();
        const double fenceWaitMs =
            std::chrono::duration<double, std::milli>(afterFenceWait - afterAcquire).count();
        ++g_cpuProfileFrameCount;
        g_cpuProfileFrameWallMs +=
            std::chrono::duration<double, std::milli>(afterSubmit - t0).count();
        g_cpuProfileAcquireWaitMs += acquireWaitMs;
        g_cpuProfileFenceWaitMs += fenceWaitMs;
        if (fenceWaitMs > g_cpuProfileMaxFenceWaitMs) {
            g_cpuProfileMaxFenceWaitMs = fenceWaitMs;
        }
        g_cpuProfileCommandRecordMs +=
            std::chrono::duration<double, std::milli>(afterSubmit - afterFenceWait).count();
        g_cpuProfileScenePublishMs += scenePublishMs;
        g_cpuProfilePostProcessSetupMs += postProcessSetupMs;
        g_cpuProfilePointShadowMs += pointShadowMs;
        g_cpuProfileGameOutputMs += gameOutputMs;
        g_cpuProfileEditorImGuiMs += editorImGuiMs;

        if ((g_cpuProfileFrameCount % 60u) == 0u) {
            const double invFrames = 1.0 / static_cast<double>(g_cpuProfileFrameCount);
            LOGI("[VulkanManager][CPU] frames=%llu avg_frame_wall_ms=%.3f ""avg_acquire_wait_ms=%.3f avg_fence_wait_ms=%.3f ""max_fence_wait_ms=%.3f avg_command_record_ms=%.3f",
                   static_cast<unsigned long long>(g_cpuProfileFrameCount),
                   g_cpuProfileFrameWallMs * invFrames,
                   g_cpuProfileAcquireWaitMs * invFrames,
                   g_cpuProfileFenceWaitMs * invFrames,
                   g_cpuProfileMaxFenceWaitMs,
                   g_cpuProfileCommandRecordMs * invFrames);
            LOGI("[VulkanManager][CPU][Stages] frames=%llu ""scene_publish_ms=%.3f postprocess_setup_ms=%.3f ""point_shadow_ms=%.3f game_output_ms=%.3f editor_imgui_ms=%.3f",
                   static_cast<unsigned long long>(g_cpuProfileFrameCount),
                   g_cpuProfileScenePublishMs * invFrames,
                   g_cpuProfilePostProcessSetupMs * invFrames,
                   g_cpuProfilePointShadowMs * invFrames,
                   g_cpuProfileGameOutputMs * invFrames,
                   g_cpuProfileEditorImGuiMs * invFrames);
        }
    }
}

uint64_t GetCurrentFrameSerial()
{
    return g_renderFrameSerial;
}

// The render targets, post-process descriptor sets and mapped HUD vertices
// are shared. Retire their previous use before recording the second display
// pass. Keep the last fence for the next normal frame's existing wait.
VkResult Core::SubmitRealFrame(ImGui_ImplVulkanH_Window* wd, const DisplayPass& draw)
{
    const auto available=wd->FrameSemaphores[wd->SemaphoreIndex].ImageAcquiredSemaphore;
    VkResult err=AcquirePresentationImage(wd->Swapchain,available,&wd->FrameIndex);
    if(err!=VK_SUCCESS && err!=VK_SUBOPTIMAL_KHR)return err;
    const auto& fd=wd->Frames[wd->FrameIndex];
    VkFence fences[]={fd.Fence,g_LastSharedRenderFence};
    err=vkWaitForFences(g_Device,fences[0]==fences[1]?1:2,fences,VK_TRUE,UINT64_MAX);
    if(err!=VK_SUCCESS)return err;
    if((err=vkResetCommandPool(g_Device,fd.CommandPool,0))!=VK_SUCCESS)return err;
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if((err=vkBeginCommandBuffer(fd.CommandBuffer,&begin))!=VK_SUCCESS)return err;
    draw(fd.CommandBuffer,g_CompositeFramebuffers[wd->FrameIndex]);
    if((err=vkEndCommandBuffer(fd.CommandBuffer))!=VK_SUCCESS)return err;

    const auto complete=wd->FrameSemaphores[wd->FrameIndex].RenderCompleteSemaphore;
    const VkPipelineStageFlags stage=VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.waitSemaphoreCount=submit.signalSemaphoreCount=submit.commandBufferCount=1;
    submit.pWaitSemaphores=&available;
    submit.pWaitDstStageMask=&stage;
    submit.pCommandBuffers=&fd.CommandBuffer;
    submit.pSignalSemaphores=&complete;
    if((err=vkResetFences(g_Device,1,&fd.Fence))!=VK_SUCCESS)return err;
    if((err=vkQueueSubmit(g_Queue,1,&submit,fd.Fence))!=VK_SUCCESS)return err;
    g_LastSharedRenderFence=fd.Fence;

    VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    present.waitSemaphoreCount=present.swapchainCount=1;
    present.pWaitSemaphores=&complete;
    present.pSwapchains=&wd->Swapchain;
    present.pImageIndices=&wd->FrameIndex;
    return vkQueuePresentKHR(g_Queue,&present);
}
