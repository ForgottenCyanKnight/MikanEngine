#include <cstdlib>
#include "Core/VulkanPresentation.h"
#include "Core/Log.h"
#include "Core/ProjectLoadProgress.h"
#include "Core/EngineShutdown.h"
#include "Core/LogStream.h"
#include "SceneRenderer.h"
#include "EngineGlobal.h"
#include "SkyboxRenderer.h"
#include "RenderTarget.h"
#include "FullscreenQuad.h"
#include "Rendering/InfiniteGridRenderer.h"
#include "AtmosphereRenderer.h"
#include "EngineConfig.h"
#include "PhysicsManager.h"
#include "Core/SceneManager.h"
#include "ECS/PhysicsSystem.h"
#include "World/WorldGlobals.h"
#include "World/WorldRenderer.h"
#include "ECS/Systems/WorldSystem.h"
#include "ECS/SceneECS.h"
#include "Core/ProjectManager.h"
#include "Core/VulkanManager.h"
#include "Core/VulkanPostProcessChains.h"
#include "Core/VulkanPostProcessHistory.h"
#include "Core/ViewportResolution.h"
#include "Game/GameManager.h"
#include "SceneSerializer.h"
#include "Core/Physics2DSystem.h"
#include "Core/Physics2DManager.h"
#include "Core/Camera2DSystem.h"
#include "Core/ThirdPersonCameraSystem.h"
#include "Core/TilemapSystem.h"
#include "Core/AudioManager.h"
#include "ECS/ScriptSystem.h"
#include "Rendering/DescriptorSetCache.h"
#include "Rendering/ParticleSystem.h"
#include "UI/Canvas2D.h"
#include "UI/RuntimeSettingsOverlay.h"
#include <chrono>
#include <algorithm>
#include <filesystem>
#include <system_error>
#include <SDL3/SDL.h>
#include <iostream>


SceneRenderer g_SceneRenderer;
SkyboxRenderer g_SkyboxRenderer;
RenderTarget g_SceneRenderTarget;
RenderTarget g_GameRenderTarget;
FullscreenQuad g_FullscreenQuad;
FullscreenQuad g_SceneCompositeQuad;      // 编辑器 SceneView 合成（SceneRT render pass subpass1 → 显示附件）
FullscreenQuad g_GameCompositeQuad;       // 编辑器 GameView 合成（GameRT render pass subpass1 → 显示附件）
FullscreenQuad g_SceneFilterQuad;         // 编辑器 SceneView final 后处理（黑白滤镜测试）
FullscreenQuad g_GameFilterQuad;          // 编辑器 GameView final 后处理
InfiniteGridRenderer g_InfiniteGridRenderer;

#include "Rendering/PostProcessChain.h"
PostProcessChain g_SceneChain;             // 编辑器 SceneView 后处理链（配置驱动）
PostProcessChain g_GameChain;              // 编辑器 GameView 后处理链
PostProcessChain g_SwapChain;              // 游戏模式 swapchain 后处理链
AtmosphereRenderer g_AtmosphereRenderer;   // physical sky (low-res sky RT)

// physical sky toggle (default on: 3D scenes with SkyboxComponent use atmosphere instead of cubemap)
bool g_AtmosphereEnabled = true;

World* g_World = nullptr;
WorldRenderer* g_WorldRenderer = nullptr;

bool g_EnableVoxelWorld = true;
int g_HandBlockId = 3;  // 手持方块类型（物品栏选中格写入；EngineMain 放置用）

std::shared_ptr<ECS::WorldSystem> g_WorldSystemPtr = nullptr;

struct GlobalDestructorTracker {
    ~GlobalDestructorTracker() {
        std::cout << "[GlobalDestructorTracker] All global objects destroyed" << std::endl;
    }
};
static GlobalDestructorTracker g_GlobalDestructorTracker;

SDL_Window* window = nullptr;

auto g_LastTime = std::chrono::high_resolution_clock::now();

extern bool g_IsPaused;

// 为 ECS 命名空间提供 g_SceneRenderer
namespace ECS {
    // 定义 g_SceneRenderer 为全局变量的引用
    SceneRenderer& g_SceneRenderer = ::g_SceneRenderer;
}

Physics::PhysicsManager g_PhysicsManager;
std::shared_ptr<ECS::PhysicsSystem> g_PhysicsSystemPtr = nullptr;

void CleanupPhysicsSystem() {
    LOGSTREAM(Info) << "[EngineGlobals] Cleaning up physics system...";
    g_PhysicsSystemPtr.reset();
    LOGSTREAM(Info) << "[EngineGlobals] Physics system cleanup completed";
}

// DLL module globals (declared in Core/EngineGlobal.h)
TexturePool* g_TexturePool = nullptr;
bool g_ShowSceneView = false;
bool g_ShowGameView = false;
bool g_ShowGrid = true;                  // 无限网格默认可见（地面网格线 + 原点三色坐标轴）
bool g_ProjectSelectionPending = false;
bool g_SceneIs2D = false;
bool g_Standalone2DRuntime = false;
bool g_EnableZPrepass = false;
bool g_ShowTriangleDebug = [] { const char* value = std::getenv("MIKAN_TRIANGLE_DEBUG"); return value && value[0] == '1'; }();
bool g_RasterVisibility = [] { const char* value=std::getenv("MIKAN_VISIBILITY");return value&&std::strcmp(value,"raster")==0; }();
bool g_TriangleDebugSupported = false;
bool g_UseSeparateMrtRenderPass = false;
bool g_ShowFPS = true;
bool g_ShowPhysics2DDebug = false;
float g_FPS = 0.0f;
float g_UIOpacity = 0.6f;                // 运行时全局 UI 不透明度（0.2 到 1.0），默认 60%

float GetUIOpacity() {
    return g_UIOpacity;
}

void SetUIOpacity(float opacity) {
    g_UIOpacity = std::clamp(opacity, 0.2f, 1.0f);
}

extern "C" MIKAN_API void MikanEngine_RequestViewportResolutionApply()
{
    // 设置页只更新离屏渲染目标；由主循环在安全的帧边界执行资源重建。
    if (g_Device != VK_NULL_HANDLE && g_MainWindowData.Surface != VK_NULL_HANDLE) {
        g_SwapChainRebuild = true;
    }
}

namespace {
GameGraphicsOverrides g_GameGraphicsOverrides;
bool g_SimpleVoxelWater = false;
}

const GameGraphicsOverrides& GetGameGraphicsOverrides()
{
    return g_GameGraphicsOverrides;
}

bool IsSimpleVoxelWaterEnabled()
{
    return g_SimpleVoxelWater;
}

void SetSimpleVoxelWaterEnabled(bool enabled)
{
    if (g_SimpleVoxelWater == enabled) return;
    g_SimpleVoxelWater = enabled;
    g_GameTAAHistoryNeedsClear = true;
    g_SwapChain.ResetUpscalerHistory();
    g_GameChain.ResetUpscalerHistory();
}

bool IsRgbEmissionBufferActive()
{
    return g_GameRenderTarget.GetMotionVectorFormat() == VK_FORMAT_R16G16B16A16_SFLOAT;
}

int ScaleGameRenderDimension(int size)
{
    float scale = g_GameGraphicsOverrides.renderScale;
    if (g_GameGraphicsOverrides.nss) {
        // Keep the SDK's dynamic LUT small by using the same reduced ratio on both axes.
        if (scale == 0.75f) return std::max(1, (size + 2) / 4) * 3;
        scale = ViewportResolution::NssInputScale(scale);
    }
    return std::max(1, static_cast<int>(size * scale + 0.5f));
}

void SetGameGraphicsOverrides(const GameGraphicsOverrides& overrides)
{
    const auto previous = g_GameGraphicsOverrides;
    g_GameGraphicsOverrides = overrides;
    g_GameGraphicsOverrides.renderScale = std::clamp(overrides.renderScale, overrides.nss ? 0.33f : 0.25f, 1.0f);
    g_GameGraphicsOverrides.directionalShadowSize =
        std::clamp(overrides.directionalShadowSize, 0, 4096);
    g_GameGraphicsOverrides.voxelViewDistanceChunks =
        std::clamp(overrides.voxelViewDistanceChunks, 0, 64);
    if (previous.voxelViewDistanceChunks != g_GameGraphicsOverrides.voxelViewDistanceChunks) {
        g_GameTAAHistoryNeedsClear = true;
        g_SwapChain.ResetUpscalerHistory();
        g_GameChain.ResetUpscalerHistory();
    }
    bool standaloneFsr2Changed = false;
#if !defined(__ANDROID__) && !defined(MIKAN_OPENHARMONY)
    standaloneFsr2Changed = !g_EditorActive && previous.fsr2 != overrides.fsr2;
#endif
    if (standaloneFsr2Changed || previous.nss != overrides.nss ||
        previous.renderScale != g_GameGraphicsOverrides.renderScale ||
        previous.directionalShadowSize != g_GameGraphicsOverrides.directionalShadowSize ||
        previous.rgbEmissionBuffer != g_GameGraphicsOverrides.rgbEmissionBuffer) {
        MikanEngine_RequestViewportResolutionApply();
    }
    if (previous.bloom != overrides.bloom || previous.fxaa != overrides.fxaa ||
        previous.fsr2 != overrides.fsr2 || previous.nss != overrides.nss ||
        previous.rgbEmissionBuffer != overrides.rgbEmissionBuffer) {
        // Reload only the game chains so a removed override restores asset/user defaults.
        s_ActiveGamePostProcessChainPath.clear();
        s_ActiveSwapPostProcessChainPath.clear();
        if(previous.rgbEmissionBuffer != overrides.rgbEmissionBuffer)s_ActiveScenePostProcessChainPath.clear();
        RequestPostProcessRebuild();
    }
}

void Core::ClearProjectScene()
{
    UI::RuntimeSettingsOverlay::GetInstance().Reset();
    if (auto* game = Game::GameManager::GetInstance().GetCurrent()) {
        game->OnGameStop();
    }
    AudioManager::GetInstance().StopAll();

    // 先销毁脚本实例和外部运行时对象，再销毁 ECS 实体；插件脚本的
    // OnDestroy 仍能安全访问当前场景和自己的 DLL 代码。
    ECS::ScriptSystem::GetInstance().DestroyAll();
    Physics2DSystem::GetInstance().ClearBodies();
    TilemapSystem::GetInstance().ClearAll();
    if (g_WorldSystemPtr) {
        g_WorldSystemPtr->Shutdown();
    }

    // SceneSerializer::ClearScene 是序列化器内部实现，不把它暴露为项目
    // 生命周期 API；这里通过 SceneECS 的公共层级接口销毁当前场景实体。
    auto clearEntity = [&](auto&& self, ECS::Entity entity) -> void {
        const auto children = ECS::SceneECS::GetInstance().GetChildren(entity);
        for (const ECS::Entity child : children) {
            self(self, child);
        }
        ECS::SceneECS::GetInstance().DestroyEntity(entity);
    };
    const auto roots = ECS::SceneECS::GetInstance().GetRootEntities();
    for (const ECS::Entity root : roots) {
        clearEntity(clearEntity, root);
    }
    ECS::SceneECS::GetInstance().SetSceneGameModule({});
    Camera2DSystem::GetInstance().Reset();
    ThirdPersonCameraSystem::GetInstance().Reset();
    ParticleSystem::GetInstance().Clear();
    UI::Canvas2D::GetInstance().Clear();
    ECS::SceneECS::GetInstance().ClearSelection();

    // 清掉插件工厂后再卸载模块，避免 ScriptSystem/GameManager 留下悬空
    // std::function。下一项目会在 Activate 时重新加载自己的插件。
#if defined(__linux__) && !defined(__ANDROID__) && !defined(MIKAN_OPENHARMONY)
    if (Game::GameManager::GetInstance().HasLoadedPlugins()) {
        SceneManager::GetInstance().SetOnSceneChanged({});
        ECS::ScriptSystem::GetInstance().ClearRegisteredScripts();
    }
#else
    ECS::ScriptSystem::GetInstance().ClearRegisteredScripts();
#endif
    Game::GameManager::GetInstance().UnloadPlugins();
}

extern "C" MIKAN_API void MikanEngine_CloseProject()
{
    // 项目切换发生在编辑器帧的 CPU 阶段；先等待上一帧，确保模型、阴影
    // 和地形等 Vulkan 资源不再被 GPU 使用，然后再销毁场景资源。
    if (g_Device != VK_NULL_HANDLE) {
        Core::WaitForDeviceIdle(g_Device);
    }

    Core::ClearProjectScene();
    if (g_Device != VK_NULL_HANDLE) {
        g_SceneRenderer.Cleanup();
        DescriptorSetCache::GetInstance().Cleanup();
    }

    ProjectManager::GetInstance().ClearProjectRoot();
    g_ProjectSelectionPending = true;
    g_RunMode = RunMode::Editor;
    g_ShowSceneView = false;
    g_ShowGameView = false;
    g_ShowPhysics2DDebug = false;
    g_SceneIs2D = false;
    g_IsPaused = false;
    LOGI("[MikanEngine] Project unloaded; waiting for project manager selection");
}

extern "C" MIKAN_API bool MikanEngine_OpenProject(const char* dir)
{
    if (!dir || !dir[0]) return false;
    Core::ProjectLoadProgress::Get().Begin();
    struct LoadingFailureGuard { bool success=false; ~LoadingFailureGuard(){if(!success)Core::ProjectLoadProgress::Get().Finish();} } loadingGuard;

    // ProjectManager can invoke this during the editor/UI phase while the
    // previous project-manager frame is still in flight.  The first project
    // selection has no existing project to route through CloseProject(), so
    // explicitly close that GPU lifetime before changing scenes/descriptors.
    if (g_Device != VK_NULL_HANDLE) {
        const VkResult idleResult = Core::WaitForDeviceIdle(g_Device);
        if (idleResult != VK_SUCCESS) {
            LOGE("[MikanEngine] Cannot open project: vkDeviceWaitIdle failed (%d)",
                 static_cast<int>(idleResult));
            return false;
        }
    }

    if (!g_ProjectSelectionPending && ProjectManager::GetInstance().HasActiveProject()) {
        MikanEngine_CloseProject();
    }
    if (!ProjectManager::GetInstance().SetProjectRoot(dir)) {
        LOGE("[MikanEngine] OpenProject failed: %s", dir);
        return false;
    }
    LOGI("[MikanEngine] Opening project, loading scene...");
    Core::ProjectLoadProgress::Get().Update("Reading project and scene...");
    const auto& projectManager = ProjectManager::GetInstance();
    const ProjectManifest& mf = projectManager.GetManifest();

    // 项目场景必须由 project.json.scene 指定；不再回退到根目录或旧式 sence.json。
    std::string scenePath;
    if (mf.valid && !mf.scene.empty()) {
        scenePath = projectManager.ResolveAssetPath(mf.scene);
    }

    if (scenePath.empty()) {
        LOGI("[MikanEngine] Project has no scene: %s", dir);
        return false;
    }

    if (mf.valid) {
        for (const auto& asset : mf.assets) {
            std::error_code ec;
            const std::string assetPath = projectManager.ResolveAssetPath(asset);
            if (assetPath.empty() || !std::filesystem::exists(assetPath, ec)) {
                LOGE("[MikanEngine] Project asset MISSING (add to project.json assets[]?): %s", asset.c_str());
            }
        }
    }

    // 场景反序列化会预加载模型并申请材质 descriptor。首次启动时这些资源
    // 已由引擎初始化；从项目管理器切换回来后则需要在加载场景前重建它们。
    const bool renderResourcesNeedInit =
        DescriptorSetCache::GetInstance().GetLayout() == VK_NULL_HANDLE;
    if (renderResourcesNeedInit) {
        DescriptorSetCache::GetInstance().Init();
        DescriptorSetCache::GetInstance().CreateDescriptorSetLayout();
        DescriptorSetCache::GetInstance().CreateDescriptorPool(1000);
        g_SceneRenderer.Init(g_SceneRenderTarget.GetRenderPass());
        UpdateFullscreenQuadDescriptors();
    }

    if (!SceneManager::GetInstance().ChangeScene(scenePath)) {
        LOGE("[MikanEngine] Project scene FAILED: %s", scenePath.c_str());
        if (renderResourcesNeedInit) {
            g_SceneRenderer.Cleanup();
            DescriptorSetCache::GetInstance().Cleanup();
        }
        ProjectManager::GetInstance().ClearProjectRoot();
        return false;
    }

#if !defined(__linux__) || defined(__ANDROID__) || defined(MIKAN_OPENHARMONY)
    // 场景没有覆盖 game 时，允许 project.json 提供项目默认玩法模块。
    const std::string& sceneGame = ECS::SceneECS::GetInstance().GetSceneGameModule();
    if (sceneGame.empty() && mf.valid && !mf.game.empty()) {
        if (auto* gm = Game::GameManager::GetInstance().Activate(mf.game)) {
            gm->OnSceneLoaded();
        }
    }
#endif

    Physics2DSystem::GetInstance().ClearBodies();
    g_ProjectSelectionPending = false;
    Core::ProjectLoadProgress::Get().Update("Preparing scene resources and first frame...");
    loadingGuard.success=true;
    LOGI("[MikanEngine] Project opened: %s", dir);
    return true;
}

extern "C" MIKAN_API void MikanEngine_LoadSceneFile(const char* path)
{
    if (!path || !path[0]) return;
    if (!SceneManager::GetInstance().ChangeScene(path)) {
        LOGE("[MikanEngine] LoadSceneFile failed: %s", path);
    } else {
        // 显式导入的场景即成为"当前场景"：工具栏保存/重载与自动快照都跟随它，
        // 否则保存会写回 manifest 场景，把导入的编辑结果静默丢到别的文件里。
        ProjectManager::GetInstance().SetActiveScenePath(path);
        LOGI("[MikanEngine] Scene imported: %s", path);
    }
    g_ProjectSelectionPending = false;
}

extern "C" MIKAN_API bool MikanEngine_ReloadCurrentGame()
{
    auto* gm = Game::GameManager::GetInstance().GetCurrent();
    if (!gm) {
        LOGI("[MikanEngine] Reload: no active game");
        return false;
    }
    std::string name = gm->GetName();
    if (!Game::GameManager::GetInstance().ReloadPlugin(name)) {
        LOGE("[MikanEngine] Reload failed (not a plugin or missing): %s", name.c_str());
        return false;
    }
    if (auto* fresh = Game::GameManager::GetInstance().Activate(name)) {
        fresh->OnSceneLoaded();
        LOGI("[MikanEngine] Game plugin hot-reloaded: %s", name.c_str());
        return true;
    }
    return false;
}

// GPU skinning master switch (--cpu-skinning forces CPU fallback)
// NOTE: GPU skinning breaks after swapchain rebuild (VSync toggle) - skinned models
// become invisible. Temporarily defaulted to CPU skinning until the GPU path is fixed.
bool g_UseGpuSkinning = true;

// 模型纹理 mipmap 开关：true=三线性 mip（默认）；false=强制 level0（禁用 mip，模型纹理用 LinearNoMip 采样器）。
// 关闭后远处会锯齿闪烁（无 mip 滤波），但近处保持 level0 原分辨率清晰。
bool g_ModelMipmap = true;

// 模型 mip LOD 偏置：负值让采样偏向高分辨率 mip（过渡距离拉远——更远处才切到低 mip）。
// 近/中距离更清晰；代价是远处低 mip 覆盖不足可能轻微闪缩。
float g_ModelMipLodBias = -1.0f;

// 模型纹理环绕方式：默认 REPEAT（obj/gltf 未指定 sampler 时的标准，平铺纹理安全）。
// 纹理自身的环绕由模型/gltf 的 sampler 定义决定（per-texture，见 ModelLoader 的 gltf sampler 解析），
// 不要全局改 CLAMP（会破坏 UV>1 的平铺纹理）。
bool g_ModelAddressRepeat = true;
