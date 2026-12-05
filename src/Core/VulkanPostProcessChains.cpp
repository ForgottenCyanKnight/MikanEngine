#ifndef VK_ENABLE_BETA_EXTENSIONS
#define VK_ENABLE_BETA_EXTENSIONS
#endif

#include "Core/VulkanPostProcessChains.h"
#include "Core/PipelineSettings.h"

#include "EngineGlobal.h"
#include "Core/EngineAssets.h"
#include "Core/Log.h"
#include "Core/ProjectManager.h"
#include "Core/Utf8Path.h"
#include "Rendering/PostProcessChain.h"
#include "Rendering/RenderWorld.h"
#include "Rendering/RenderTarget.h"
#include "SceneRenderer.h"

#include <filesystem>

namespace {
bool BuildForView(PostProcessChain& chain, uint32_t width, uint32_t height, VkRenderPass renderPass)
{
    const auto& graphics = GetGameGraphicsOverrides();
    const auto& window = g_MainWindowData;
    const VkExtent2D renderSize{g_GameRenderTarget.GetWidth(), g_GameRenderTarget.GetHeight()};
    const VkExtent2D outputSize = &chain == &g_SwapChain
        ? VkExtent2D{uint32_t(std::max(window.Width, 0)), uint32_t(std::max(window.Height, 0))}
        : VkExtent2D{width, height};
    const bool canUpscale = (&chain == &g_SwapChain || &chain == &g_GameChain) &&
                            !graphics.rgbEmissionBuffer && !chain.UsesHardwareRayTracing();
    chain.ConfigureUpscaler(canUpscale && (graphics.fsr2 || graphics.nss),
                            canUpscale && graphics.nss, renderSize, outputSize);
#if defined(__ANDROID__) || defined(MIKAN_OPENHARMONY)
    // Keep the final swapchain/UI at output resolution; only intermediate
    // images opt into the same resolution as the geometry they consume.
    if (&chain == &g_SwapChain && chain.UsesRenderResolution()) {
        width = g_GameRenderTarget.GetWidth();
        height = g_GameRenderTarget.GetHeight();
    }
#endif
    return chain.Build(width, height, renderPass);
}

void ApplyPipelinePreferences(PostProcessChain& chain)
{
    PipelineSettings::GetInstance().ApplyToChain(chain);
    const auto& graphics = GetGameGraphicsOverrides();
    const auto restrictMotionInputs=[&]{if(graphics.rgbEmissionBuffer){
        // The attachment has no motion data in this profile. Disable any
        // explicit motion consumer, including project-authored temporal passes.
        for(const auto& pass:chain.GetPasses())for(const auto& input:pass.inputs)
            if(input.source=="gbuffer_motion")chain.SetPassEnabled(pass.name,false);
        chain.SetPassEnabled("taa",false);
    }};
    if (&chain != &g_GameChain && &chain != &g_SwapChain) {restrictMotionInputs();return;}
    if (graphics.bloom) chain.SetGroupEnabled("bloom", *graphics.bloom);
    if (graphics.fxaa) {
        for (const auto& profile : chain.GetAaProfiles()) {
            for (const auto& pass : profile.second) {
                chain.SetPassEnabled(pass, *graphics.fxaa && profile.first == "fxaa");
            }
        }
        chain.SetPassEnabled("fxaa", *graphics.fxaa);
    }
    restrictMotionInputs();
}
}

bool g_PostProcessRebuildRequested = false;

// 后处理链按相机/视图选择：SceneView 使用项目清单中的编辑器自由相机链；
// GameView 与游戏模式共享当前场景主相机的链配置。
std::string s_ActiveScenePostProcessChainPath;
std::string s_ActiveGamePostProcessChainPath;
std::string s_ActiveSwapPostProcessChainPath;
std::string s_RequestedScenePostProcessChainPath;
std::string s_RequestedGamePostProcessChainPath;
std::string s_RequestedSwapPostProcessChainPath;
std::string s_LastMissingCameraPostProcessChain;
ECS::Entity s_CachedCameraPostProcessEntity = ECS::INVALID_ENTITY;
std::string s_CachedCameraPostProcessInput;
std::string s_CachedCameraPostProcessFallback;
std::string s_CachedCameraPostProcessAssetsRoot;
std::string s_CachedCameraPostProcessPath;
std::string s_CachedEditorPostProcessChainInput;
std::string s_CachedEditorPostProcessChainFallback;
std::string s_CachedEditorPostProcessChainAssetsRoot;
std::string s_CachedEditorPostProcessChainPath;
std::string s_LastMissingEditorPostProcessChain;


std::string DefaultPostProcessChainPath()
{
#if defined(__ANDROID__) || defined(MIKAN_OPENHARMONY)
    if (EngineAssets::IsAndroidVoxelPrototype()) {
        return ProjectManager::GetInstance().GetEngineAssetPath("postprocess_raster.json");
    }
    if (EngineAssets::IsAndroid2DProfile()) {
        return ProjectManager::GetInstance().GetEngineAssetPath("postprocess_chain_android_2d.json");
    }
    return ProjectManager::GetInstance().GetEngineAssetPath("postprocess_chain_mobile.json");
#else
    return ProjectManager::GetInstance().GetEngineAssetPath("postprocess_chain.json");
#endif
}

std::string ResolveEditorPostProcessChainPath()
{
    const std::string fallback = DefaultPostProcessChainPath();
    const auto& manifest = ProjectManager::GetInstance().GetManifest();
    const std::string input = manifest.editorPostProcessChain;
    const std::string assetsRoot = ProjectManager::GetInstance().GetAssetsDir();
    if (s_CachedEditorPostProcessChainInput == input &&
        s_CachedEditorPostProcessChainFallback == fallback &&
        s_CachedEditorPostProcessChainAssetsRoot == assetsRoot) {
        return s_CachedEditorPostProcessChainPath;
    }

    s_CachedEditorPostProcessChainInput = input;
    s_CachedEditorPostProcessChainFallback = fallback;
    s_CachedEditorPostProcessChainAssetsRoot = assetsRoot;
    s_CachedEditorPostProcessChainPath = fallback;
    if (input.empty()) return fallback;

    const std::string resolved = ProjectManager::GetInstance().ResolveAssetPath(input);
    if (resolved.empty()) return fallback;

#if !defined(__ANDROID__) && !defined(MIKAN_OPENHARMONY)
    std::error_code ec;
    if (!std::filesystem::is_regular_file(Utf8Path(resolved), ec)) {
        if (s_LastMissingEditorPostProcessChain != input) {
            LOGW("[PostProcess] editor chain missing: %s; using default chain: %s",
                 input.c_str(), fallback.c_str());
            s_LastMissingEditorPostProcessChain = input;
        }
        return s_CachedEditorPostProcessChainPath;
    }
    s_LastMissingEditorPostProcessChain.clear();
#endif

    s_CachedEditorPostProcessChainPath = resolved;
    return s_CachedEditorPostProcessChainPath;
}

std::string ResolveCameraPostProcessChainPath(const RenderWorld& world,
                                                     ECS::Entity cameraEntity)
{
    const std::string fallback = DefaultPostProcessChainPath();
    if (cameraEntity == ECS::INVALID_ENTITY) return fallback;

    const RenderWorldEntity* cameraEntityData = world.Find(cameraEntity);
    if (cameraEntityData == nullptr || !cameraEntityData->hasCamera) return fallback;

    const RenderCameraData& camera = cameraEntityData->camera;
    const std::string assetsRoot = ProjectManager::GetInstance().GetAssetsDir();
    if (s_CachedCameraPostProcessEntity == cameraEntity &&
        s_CachedCameraPostProcessInput == camera.postProcessChain &&
        s_CachedCameraPostProcessFallback == fallback &&
        s_CachedCameraPostProcessAssetsRoot == assetsRoot) {
        return s_CachedCameraPostProcessPath;
    }

    s_CachedCameraPostProcessEntity = cameraEntity;
    s_CachedCameraPostProcessInput = camera.postProcessChain;
    s_CachedCameraPostProcessFallback = fallback;
    s_CachedCameraPostProcessAssetsRoot = assetsRoot;
    s_CachedCameraPostProcessPath = fallback;
    if (camera.postProcessChain.empty()) return fallback;

    const std::string resolved = ProjectManager::GetInstance().ResolveAssetPath(camera.postProcessChain);
    if (resolved.empty()) return fallback;

#if !defined(__ANDROID__) && !defined(MIKAN_OPENHARMONY)
    std::error_code ec;
    if (!std::filesystem::is_regular_file(Utf8Path(resolved), ec)) {
        // 属性被逐帧检查，缺失路径只报告一次，避免把日志刷满。
        if (s_LastMissingCameraPostProcessChain != camera.postProcessChain) {
            LOGW("[PostProcess] camera chain missing: %s; using default chain: %s",
                 camera.postProcessChain.c_str(), fallback.c_str());
            s_LastMissingCameraPostProcessChain = camera.postProcessChain;
        }
        return s_CachedCameraPostProcessPath;
    }
    s_LastMissingCameraPostProcessChain.clear();
#endif
    s_CachedCameraPostProcessPath = resolved;
    return s_CachedCameraPostProcessPath;
}

void RefreshPostProcessChainSelection()
{
    const std::string fallback = DefaultPostProcessChainPath();
    const ECS::Entity mainCamera = g_SceneRenderer.GetMainCameraEntity();
    const std::string requestedScene = ResolveEditorPostProcessChainPath();
    const std::string requestedGame = ResolveCameraPostProcessChainPath(
        g_SceneRenderer.GetRenderWorld(), mainCamera);
    const std::string requestedSwap = requestedGame;

    if (s_RequestedScenePostProcessChainPath != requestedScene ||
        s_RequestedGamePostProcessChainPath != requestedGame ||
        s_RequestedSwapPostProcessChainPath != requestedSwap) {
        s_RequestedScenePostProcessChainPath = requestedScene;
        s_RequestedGamePostProcessChainPath = requestedGame;
        s_RequestedSwapPostProcessChainPath = requestedSwap;
        g_PostProcessRebuildRequested = true;
        LOGI("[Graphics] post-process selection pending: editor=%s game=%s",
             requestedScene.c_str(), requestedGame.c_str());
    }
}

bool LoadAndBuildPostProcessChain(PostProcessChain& chain,
                                  const std::string& path,
                                  uint32_t workingWidth,
                                  uint32_t workingHeight,
                                  VkRenderPass finalRenderPass,
                                  bool preserveRuntimeStates)
{
    // LoadFromJson 只在同一配置的重建场景保留运行时开关；切换相机配置时
    // 使用新 JSON 的 enable 值，避免旧 profile 的 pass 状态泄漏过来。
    chain.Cleanup();
    if (!chain.LoadFromJson(path, preserveRuntimeStates)) return false;
    // 用户偏好（模块组开关 + AA 槽位）必须在 Build 之前翻转 enable——
    // Build 按 enabled 决定中间附件是否创建；Build 之后再翻转会导致
    // 新启用 pass 无附件（rp/fb 为空被跳过、新禁用 pass 白白占内存）。
    ApplyPipelinePreferences(chain);
    return BuildForView(chain, workingWidth, workingHeight, finalRenderPass);
}

bool BuildPostProcessChainWithFallback(PostProcessChain& chain,
                                       std::string& activePath,
                                       const std::string& requestedPath,
                                       const std::string& fallbackPath,
                                       uint32_t workingWidth,
                                       uint32_t workingHeight,
                                       VkRenderPass finalRenderPass,
                                       const char* label,
                                       bool preserveRuntimeStates)
{
    const std::string target = requestedPath.empty() ? fallbackPath : requestedPath;
    const bool samePath = activePath == target;
    if (LoadAndBuildPostProcessChain(chain, target, workingWidth, workingHeight, finalRenderPass,
                                      preserveRuntimeStates && samePath)) {
        activePath = target;
        return true;
    }

    if (target != fallbackPath &&
        LoadAndBuildPostProcessChain(chain, fallbackPath, workingWidth, workingHeight, finalRenderPass, false)) {
        activePath = fallbackPath;
        LOGW("[PostProcess] %s chain failed, using default chain: %s", label, fallbackPath.c_str());
        return true;
    }

    activePath = fallbackPath;
    LOGE("[PostProcess] %s chain could not be built: %s", label, target.c_str());
    return false;
}

void RebuildSelectedPostProcessChain(PostProcessChain& chain,
                                     std::string& activePath,
                                     const std::string& requestedPath,
                                     const std::string& fallbackPath,
                                     uint32_t workingWidth,
                                     uint32_t workingHeight,
                                     VkRenderPass finalRenderPass,
                                     const char* label)
{
    const std::string target = requestedPath.empty() ? fallbackPath : requestedPath;
    if (activePath != target || !chain.IsBuilt()) {
        BuildPostProcessChainWithFallback(chain, activePath, target, fallbackPath,
                                          workingWidth, workingHeight, finalRenderPass, label, false);
        return;
    }

    // 同路径重建（分辨率变化等）：重应用用户偏好——幂等（组开关/AA 状态未变
    // 则无操作），保证外部修改 pipeline_settings.json 后触发重建即可生效。
    ApplyPipelinePreferences(chain);
    if (!BuildForView(chain, workingWidth, workingHeight, finalRenderPass)) {
        BuildPostProcessChainWithFallback(chain, activePath, target, fallbackPath,
                                          workingWidth, workingHeight, finalRenderPass, label, false);
    }
}

void RequestPostProcessRebuild()
{
    g_PostProcessRebuildRequested = true;
}
