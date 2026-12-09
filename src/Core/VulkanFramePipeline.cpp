#include "Core/VulkanPresentation.h"
#ifndef VK_ENABLE_BETA_EXTENSIONS
#define VK_ENABLE_BETA_EXTENSIONS
#endif

#include "Core/VulkanFramePipeline.h"
#include "Core/VulkanRayTracingPipeline.h"

#include <cstdlib>   // std::getenv（MIKAN_SCENE_PROBE_OFF 诊断开关）

#include "EngineGlobal.h"
#include "EngineConfig.h"
#include "Core/Log.h"
#include "Core/ProjectManager.h"
#include "Core/VulkanLightingCulling.h"
#include "Core/VulkanManager.h"
#include "Core/VulkanGpuProfiler.h"
#include "Core/RuntimeDiagnostics.h"
#include "Core/VulkanPostProcessHistory.h"
#include "Core/VulkanPostProcessChains.h"
#include "Core/VulkanRenderHelpers.h"
#include "Rendering/Denoising/DlssRayReconstruction.h"
#include "Rendering/ModelRendererInternals.h"
#include "AtmosphereRenderer.h"
#include "Game/GameManager.h"
#include "Rendering/CMAA2.h"
#include "Rendering/PostProcessChain.h"
#include "Rendering/RenderTarget.h"
#include "Rendering/HiZHistory.h"
#include "Rendering/PmxRenderer.h"
#include "Core/ScreenshotCapture.h"
#include "Rendering/SceneReflectionProbe.h"   // 反射探针视图（cubemap + 离屏目标）
#include "Rendering/Renderer2D.h"
#include "Rendering/InfiniteGridRenderer.h"
#include "SceneRenderer.h"
#include "SkyboxRenderer.h"
#include "UI/Canvas2D.h"
#include "UI/RuntimeSettingsOverlay.h"
#include "World/World.h"
#include "World/WorldGlobals.h"

#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <vector>

extern AtmosphereRenderer g_AtmosphereRenderer;
extern bool g_AtmosphereEnabled;
extern FullscreenQuad g_SceneCompositeQuad;
extern FullscreenQuad g_GameCompositeQuad;
extern CMAA2 g_SceneCMAA2;
extern CMAA2 g_GameCMAA2;
extern CMAA2 g_SwapCMAA2;
extern InfiniteGridRenderer g_InfiniteGridRenderer;

// 声明放全局区（Cleanup 在文件前部使用）；Ensure/Prepare/Copy 函数定义在 CopyAOHistory 之后
glm::mat4 s_PrevView = glm::mat4(1.0f);
glm::mat4 s_PrevProj = glm::mat4(1.0f);
glm::mat4 s_PrevViewProj = glm::mat4(1.0f);
glm::mat4 s_PrevCloudViewProjScene = glm::mat4(1.0f);
glm::mat4 s_PrevCloudViewProjGame = glm::mat4(1.0f);
glm::vec3 s_PrevCloudWindOffsetScene = glm::vec3(0.0f);
glm::vec3 s_PrevCloudWindOffsetGame = glm::vec3(0.0f);
glm::vec3 s_PrevCloudHighWindOffsetScene = glm::vec3(0.0f);
glm::vec3 s_PrevCloudHighWindOffsetGame = glm::vec3(0.0f);
// Previous sample position for the game TAA view.
glm::vec2 g_PreviousTAAJitterGame = glm::vec2(0.0f);
static struct {
    uint64_t serial = 0;
    VkImage output = VK_NULL_HANDLE;
    glm::mat4 projection{1.0f};
    glm::vec3 cameraPosition{0.0f};
    glm::vec3 cameraDirection{0.0f, 0.0f, 1.0f};
    std::string scene;
    std::chrono::steady_clock::time_point time;
} s_GameTaaFrame;

static glm::vec4 PrepareGameTaaHistory(VkCommandBuffer cmd, const PostProcessChain& chain,
                                       const glm::mat4& view, const glm::mat4& projection)
{
    if (g_ShowTriangleDebug || !chain.IsPassEnabled("taa")) return glm::vec4(0.0f);
    const auto output = chain.GetPassOutputImage("taa");
    if (!output) return glm::vec4(0.0f);
    EnsureTAAHistoryTexture(false, chain.GetWorkingWidth(), chain.GetWorkingHeight());
    if (!g_GameTAAHistory || !g_TAAHistorySampler) return glm::vec4(0.0f);

    const auto serial = GetCurrentFrameSerial();
    const auto camera = glm::inverse(view);
    const glm::vec3 position(camera[3]);
    const glm::vec3 direction = glm::normalize(glm::vec3(camera[2]));
    const auto scene = ProjectManager::GetInstance().GetActiveScenePath();
    const auto now = std::chrono::steady_clock::now();
    const bool discontinuity = s_GameTaaFrame.serial + 1 != serial || s_GameTaaFrame.output != output ||
        s_GameTaaFrame.scene != scene || s_GameTaaFrame.projection != projection ||
        glm::distance(s_GameTaaFrame.cameraPosition, position) > 5.0f ||
        glm::dot(s_GameTaaFrame.cameraDirection, direction) < 0.5f ||
        now - s_GameTaaFrame.time > std::chrono::seconds(1);
    g_GameTAAHistoryNeedsClear |= discontinuity;
    const bool valid = !g_GameTAAHistoryNeedsClear;
    {
        Core::VulkanGpuScope timing(cmd, "taa.history");
        PrepareTAAHistoryForRead(cmd, g_GameTAAHistory, output, g_GameTAAHistoryNeedsClear);
    }
    const glm::vec2 jitterDelta = g_PreviousTAAJitterGame - g_CurrentTAAJitter;
    s_GameTaaFrame = {serial, output, projection, position, direction, scene, now};
    g_PreviousTAAJitterGame = g_CurrentTAAJitter;
    return {0.0f, jitterDelta.x, jitterDelta.y, valid ? 1.0f : 0.0f};
}

// v2：投影矩阵保持无 jitter（projView/prevProjView/invViewProj 全部几何真实——motion 纯运动量），
// jitter 由 model.vert 在顶点内 `clipPos.xy += taaJitter·w` 实现（IDKEngine 语义，深度不变）；
// 每视图独立计数器（⚠️ 共享计数器会让 GUI 每帧 +2/+3 → Halton 跳步失真 → 抖动）
static float TAAHalton(int index, int base)
{
    float f = 1.0f, r = 0.0f;
    while (index > 0) { f /= (float)base; r += f * (float)(index % base); index /= base; }
    return r;
}
static glm::vec2 ComputeTAAJitter(uint32_t& frameCounter, float w, float h)
{
    uint32_t idx = frameCounter++;
    float jx = (TAAHalton((int)idx, 2) - 0.5f) * 2.0f / w;
    float jy = (TAAHalton((int)idx, 3) - 0.5f) * 2.0f / h;
    return glm::vec2(jx, jy);
}
static glm::vec2 ComputeRasterJitter(const PostProcessChain& chain, uint32_t& frameCounter,
                                     const RenderTarget& target)
{
    if (g_ShowTriangleDebug) return {};
    if (chain.IsTemporalUpscalerActive()) return chain.UpscalerJitter(frameCounter++);
    if (chain.IsPassEnabled("taa"))
        return ComputeTAAJitter(frameCounter, float(target.GetWidth()), float(target.GetHeight()));
    return {};
}

static glm::mat4 RasterSampleProjection(const PostProcessChain& chain, glm::mat4 projection)
{
    if (chain.IsTemporalUpscalerActive() || (g_World && chain.IsPassEnabled("taa"))) {
        // Match the clip-space offset used by the geometry shaders. Keep the
        // unjittered projection for motion vectors and for the FSR 2 camera.
        projection[2][0] += g_CurrentTAAJitter.x * projection[2][3];
        projection[2][1] += g_CurrentTAAJitter.y * projection[2][3];
    }
    return projection;
}

static float GetCausticsWaveTimeSeconds()
{
    // Match TerrainRenderer's timeWind.x source so the bake uses the exact
    // phase that generated the terrain-water mask normal this frame.
    const auto& capture = Core::ScreenshotCapture::GetInstance();
    return capture.IsVideo() ? capture.VideoTimeSeconds()
        : static_cast<float>(SDL_GetTicks()) * 0.001f;
}

// The lens-waterline is an isolated postprocess plane, active only near a real
// water mesh. While it is active, suppress the legacy full-frame underwater
// branch; fully submerged cameras continue to use that established path.
static void SetCameraWaterlineState(PostProcessChain::ExternalInputs& ext)
{
    ext.pushData.cameraPos = ext.cameraUBO.cameraPos;
    ext.pushData.cameraPos.w = 0.0f;
    ext.pushData.frameInfo.x = 0.0f;
    ext.waterlinePlane = glm::vec4(0.0f, 1.0f, 0.0f, 1e6f);
    if (g_World) {
        const glm::vec3 cameraCell = glm::floor(glm::vec3(ext.cameraUBO.cameraPos));
        const float cellLimit = static_cast<float>(std::numeric_limits<int>::max());
        if (cameraCell.y >= 0.0f && cameraCell.y < Chunk::HEIGHT &&
            glm::all(glm::lessThan(glm::abs(cameraCell), glm::vec3(cellLimit)))) {
            const auto cell = glm::ivec3(cameraCell);
            if (g_World->GetBlockAt(cell.x, cell.y, cell.z) == BlockManager::WATER) {
                // A negative value identifies voxel immersion in the water pass.
                ext.pushData.frameInfo.x = -1.0f;
                ext.pushData.cameraPos.w = 1.0f;
                return;
            }
        }
    }
    glm::vec3 airNormal(0.0f, 1.0f, 0.0f);
    float signedDistance = 1e6f;
    if (g_SceneRenderer.GetCameraWaterlinePlane(
            glm::vec3(ext.cameraUBO.cameraPos), airNormal, signedDistance)) {
        ext.waterlinePlane = glm::vec4(airNormal, signedDistance);
        return;
    }

    float depth = 0.0f;
    bool terrainWater = false;
    if (g_SceneRenderer.GetCameraSubmersionDepth(
            glm::vec3(ext.cameraUBO.cameraPos), depth, terrainWater)) {
        ext.pushData.cameraPos.w = terrainWater ? -depth : depth;
    }
}
// 当前渲染视图的 TAA jitter（NDC 偏移；ModelRenderer 填充 push constant 用；TAA 禁用时 = 0）
glm::vec2 g_CurrentTAAJitter = glm::vec2(0.0f);
// 每视图独立计数器：Scene（编辑器 SceneView）/ GameView（编辑器 GameView 面板）/ Game（游戏模式主输出）各一条 Halton 序列
// ⚠️ 编辑器模式三路径同帧执行——必须各持计数器，否则序列跳步失真
static uint32_t g_TAAJitterFrameScene = 0;
static uint32_t g_TAAJitterFrameGameView = 0;
static uint32_t g_TAAJitterFrameGame = 0;

void ResetFramePipelineTemporalState()
{
    ModelRendererDetail::ResetSharedBonePaletteMotion();
    for (auto* chain : {&g_SceneChain, &g_GameChain, &g_SwapChain})
        chain->ResetUpscalerHistory();
    s_PrevView = glm::mat4(1.0f);
    s_PrevProj = glm::mat4(1.0f);
    s_PrevViewProj = glm::mat4(1.0f);
    s_PrevCloudViewProjScene = glm::mat4(1.0f);
    s_PrevCloudViewProjGame = glm::mat4(1.0f);
    s_PrevCloudWindOffsetScene = glm::vec3(0.0f);
    s_PrevCloudWindOffsetGame = glm::vec3(0.0f);
    s_PrevCloudHighWindOffsetScene = glm::vec3(0.0f);
    s_PrevCloudHighWindOffsetGame = glm::vec3(0.0f);
    g_PreviousTAAJitterGame = glm::vec2(0.0f);
    s_GameTaaFrame = {};
    g_CurrentTAAJitter = glm::vec2(0.0f);
    g_TAAJitterFrameScene = 0;
    g_TAAJitterFrameGameView = 0;
    g_TAAJitterFrameGame = 0;
}

// 后处理链中的水面反射直接采样 skyCube IBL。物理天空未启用时沿用静态
// HDR 天空盒作为同类型的 samplerCube 回退，避免 water pass 的 binding 4 悬空。
static bool UseAtmosphereEnvironment()
{
    return g_AtmosphereRenderer.IsInitialized() &&
           !(g_TexturePool && g_TexturePool->HasEnvironmentMapOverride());
}

// Authored BRDF LUTs share the engine's linear RG split-sum contract. Their
// coordinate domain is clamped and level zero is used, without material bias.
static VkImageView EnvironmentBrdfView()
{
    const auto* texture=g_TexturePool?g_TexturePool->GetEnvironmentBrdfTexture():nullptr;
    return texture?texture->imageView:(g_AtmosphereRenderer.IsInitialized()?g_AtmosphereRenderer.GetBRDFLutView():VK_NULL_HANDLE);
}
static VkSampler EnvironmentBrdfSampler()
{
    if(g_TexturePool&&g_TexturePool->GetEnvironmentBrdfTexture())return g_TexturePool->GetSamplerByType(SamplerType::LinearEnvironmentNoMip);
    return g_AtmosphereRenderer.IsInitialized()?g_AtmosphereRenderer.GetBRDFLutSampler():VK_NULL_HANDLE;
}

static void FillSkyCubeIntoPostProcess(PostProcessChain::ExternalInputs& ext)
{
    const TextureInfo* specular=g_TexturePool?g_TexturePool->GetEnvironmentMap():nullptr;
    const TextureInfo* raw=g_TexturePool?g_TexturePool->GetEnvironmentReflectionMap():nullptr;
    if(UseAtmosphereEnvironment()){
        ext.skyCubeView=ext.skyboxView=g_AtmosphereRenderer.GetSkyCubeView();
        ext.skyCubeSampler=ext.skyboxSampler=g_AtmosphereRenderer.GetSkyCubeSampler();
    }else if(g_TexturePool){
        if(specular){ext.skyCubeView=specular->imageView;ext.skyCubeSampler=g_TexturePool->GetEnvironmentSampler();}
        if(raw){ext.skyboxView=raw->imageView;ext.skyboxSampler=g_TexturePool->GetEnvironmentSampler();}
    }
}

// 场景反射探针捕获（帧尾调用）。捕获点 = 主相机。探针 = **第三个视图**（viewSlot 2），
// 每个面包一次「切相机 → 跑完整视图管线」：真身几何渲染器写真身 G-buffer，再用真身
// 合成着色器（fullscreen.frag：方向光 + CSM + IBL/SH + 点光 + 大气/云/雾）出图。
// 因此它**依赖**本帧已备好的全部共享光照输入（CSM slot 0、SH9、点光缓冲、聚簇
// 光照剔除栅格、大气/云 LUT）——见下方「复用而非重渲」的说明。
// 放到帧尾的唯一理由是时序：本帧水面合成在命令缓冲里更早的位置 ⇒ 采样端读到的
// 永远是上一帧的解析结果（与 AO / SSGI / Cloud / TAA history 的「单张、读上一帧」一致）。
void RenderSceneProbeCapture(VkCommandBuffer commandBuffer,
                             const glm::vec3& capturePosition)
{
    if (commandBuffer == VK_NULL_HANDLE) {
        return;
    }
    // 诊断开关：MIKAN_SCENE_PROBE_OFF=1 时整帧不录制探针（6 面保持初始化时
    // 清零的状态）。用于确认水面读到的内容确实来自探针——关闭后水面反射应
    // 全部回退天空（探针 alpha 恒为 0），若仍有几何倒影说明来源串了。
    if (const char* probeOff = std::getenv("MIKAN_SCENE_PROBE_OFF")) {
        if (probeOff[0] == '1') {
            return;
        }
    }
    // ===== 反射探针 = 第三个视图 =====
    // 与 SceneView(viewSlot 0) / GameView(viewSlot 1) 同级：每个面一次「切相机 →
    // 跑完整视图管线」——光照剔除 → MRT 几何（地形/草/模型/体素，真身渲染器与
    // 真身 G-buffer）→ 独立合成 pass（fullscreen.frag：方向光 + CSM + IBL/SH +
    // 点光 + 大气/云/雾）→ 解析进 cubemap 面。没有任何探针专用着色器。
    SceneReflectionProbe& probe = g_SceneRenderer.GetReflectionProbe();
    if (!probe.IsInitialized()) {
        return;
    }
    RenderTarget& probeTarget = probe.GetTarget();
    if (probeTarget.GetCompositeRenderPass() == VK_NULL_HANDLE) {
        return;
    }
    const uint32_t faceSize = probe.GetFaceSize();
    const int faceSizeI = static_cast<int>(faceSize);

    glm::vec3 lightDir, lightColor(1.0f, 0.96f, 0.89f);
    float lightIntensity = 1.0f;
    glm::vec3 sunDir = g_AtmosphereRenderer.GetSunDirection();
    if (GetSceneDirectionalLight(g_SceneRenderer.GetRenderWorld(),
                                 lightDir, lightColor, lightIntensity)) {
        sunDir = lightDir;
    }
    const bool usePhysicalSky = g_SkyboxRenderer.IsEnabled() && g_AtmosphereEnabled &&
                                g_AtmosphereRenderer.IsInitialized();
    g_SkyboxRenderer.SyncFromRenderWorld(g_SceneRenderer.GetRenderWorld());

    // 合成 quad 的描述符：探针自己的 G-buffer + 全体共享的天空/大气/点光/IBL/
    // 聚簇栅格。CSM 绑 **slot 0**（见下方注释，探针不重渲阴影）。
    const TextureInfo* skyHDR = g_TexturePool ? g_TexturePool->GetEnvironmentMap() : nullptr;
    const TextureInfo* skyIrr = g_TexturePool ? g_TexturePool->GetEnvironmentIrradiance() : nullptr;
    const TextureInfo* galaxy = g_TexturePool ? g_TexturePool->GetTexture("end_sky") : nullptr;
    const VkImageView probeSkyCube = UseAtmosphereEnvironment()
        ? g_AtmosphereRenderer.GetSkyCubeView()
        : (skyHDR ? skyHDR->imageView : VK_NULL_HANDLE);
    const VkSampler probeSkyCubeSamp = UseAtmosphereEnvironment()
        ? g_AtmosphereRenderer.GetSkyCubeSampler()
        : g_TexturePool->GetEnvironmentSampler();
    CascadeShadowRenderer* csm = g_SceneRenderer.EnsureCascadeShadows();
    probe.GetCompositeQuad().UpdateDescriptorSet(
        probeTarget.GetColorImageView(), probeTarget.GetDepthImageView(),
        g_AtmosphereRenderer.IsInitialized() ? g_AtmosphereRenderer.GetSkyImageView() : VK_NULL_HANDLE,
        g_AtmosphereRenderer.IsInitialized() ? g_AtmosphereRenderer.GetSkySampler() : VK_NULL_HANDLE,
        probeTarget.GetColorImageView(1), probeTarget.GetColorImageView(2),
        galaxy ? galaxy->imageView : VK_NULL_HANDLE,
        g_AtmosphereRenderer.IsInitialized() ? g_AtmosphereRenderer.GetTransmittanceView() : VK_NULL_HANDLE,
        g_AtmosphereRenderer.IsInitialized() ? g_AtmosphereRenderer.GetScatteringView() : VK_NULL_HANDLE,
        probeSkyCube, probeSkyCubeSamp,
        skyIrr ? skyIrr->imageView : (skyHDR ? skyHDR->imageView : VK_NULL_HANDLE),
        g_TexturePool->GetEnvironmentSampler(),
        GetShIrradianceBuffer(), UpdatePointLightBuffer(), GetSceneClusterGridBuffer(),
        (g_SceneRenderer.EnsurePointShadows() && g_SceneRenderer.EnsurePointShadows()->IsInitialized())
            ? g_SceneRenderer.EnsurePointShadows()->GetCubeArrayView() : VK_NULL_HANDLE,
        (csm && csm->IsInitialized()) ? csm->GetArrayView(0) : VK_NULL_HANDLE,
        g_TexturePool->GetSamplerByType(SamplerType::ShadowCompare),
        (csm && csm->IsInitialized()) ? csm->GetCascadeBuffer(0, (int)g_MainWindowData.FrameIndex) : VK_NULL_HANDLE,
        EnvironmentBrdfView(),
        EnvironmentBrdfSampler(),
        g_AtmosphereRenderer.IsInitialized() ? g_AtmosphereRenderer.GetCloudImageView() : VK_NULL_HANDLE,
        g_AtmosphereRenderer.IsInitialized() ? g_AtmosphereRenderer.GetCloudSampler() : VK_NULL_HANDLE);

    std::array<glm::mat4, SceneReflectionProbe::kFaceCount> faceViews{};
    std::array<glm::mat4, SceneReflectionProbe::kFaceCount> faceProjs{};
    SceneReflectionProbe::ComputeFaceViewProjs(capturePosition, SceneReflectionProbe::kFarPlane,
                                              faceViews, faceProjs);

    // ===== 时间切片：本帧只捕获部分面 =====
    // 6 个面每帧全重渲的净成本实测 11~13 ms/帧（-22% fps；那是 128² 面时的数，
    // 256² 的填充量是它的 4 倍，全量只会更贵），而探针面上大部分方向几帧内的变化
    // 肉眼不可见。改成每帧捕 1 个面、按面号轮转，一轮 6 帧覆盖全部方向；cubemap
    // 每层持久，跳过时保留上一轮内容，天然正确。
    // 首帧以及捕获点变化时全量捕获（AcquireFrameFaces 内部保证）：探针跟随主相机，
    // 不能把不同捕获位置的六个面混在同一张 cubemap 中。
    uint32_t frameFaces[SceneReflectionProbe::kFaceCount] = {};
    const uint32_t frameFaceCount = probe.AcquireFrameFaces(capturePosition, frameFaces);
    if (std::getenv("MIKAN_TERRAIN_DIAG")) {
        LOGI("[TerrainDiag] ProbeCapture frame=%u faces=%u first=%u pos=(%.2f,%.2f,%.2f)",
             static_cast<unsigned>(g_MainWindowData.FrameIndex), frameFaceCount,
             frameFaceCount > 0 ? frameFaces[0] : 0u,
             capturePosition.x, capturePosition.y, capturePosition.z);
    }

    // 探针视图不写「上一帧矩阵」/渲染统计：一帧里多个面的 projView 若落进主视图的
    // 历史，下一帧的运动矢量与 TAA 会整片错乱。
    g_SceneRenderer.SetSuppressViewHistory(true);
    for (uint32_t fi = 0; fi < frameFaceCount; ++fi) {
        const uint32_t face = frameFaces[fi];
        // 每个面按自己的相机做一次光照剔除（与 GameView 同一个机制）。
        // 复用 scene 栅格：探针在帧尾录制，SceneView 的合成早已录制完毕，GPU 按
        // 录制顺序执行不会读到错的数据；下一帧 SceneView 会在自己的合成前重发。
        DispatchSceneClusterCull(commandBuffer, faceViews[face], faceProjs[face],
                                 static_cast<float>(faceSize), static_cast<float>(faceSize));

        // 探针**刻意不走** RecordTerrainGpuCull / RecordGrassBladeCull（即不走地形
        // MDI 与叶片级草剔除），实测踩过坑：探针远平面远大于主视图，单面 90° 视锥
        // 的 tile 候选就有 300~434 个（主视图只有 98），会迫使 terrainMdi 缓冲在
        // **帧内**扩容重建 —— 而主视图的地形 MDI 绘制命令此时已经录进同一个命令
        // 缓冲，重建直接导致崩溃（日志里的「帧内重建会作废已录制的地形绘制命令」
        // 就是这个坑）。探针因此走 CPU chunk 回退路径：可见性由按视图分段的
        // m_VisibilityCaches[2] 给出，本身就是本面视锥剔除后的结果，正确且不共享
        // 可写的 GPU 缓冲。
        probeTarget.BeginRender(commandBuffer);
        if (g_EnableZPrepass && !probeTarget.UsesSeparateComposite()) {
            // 第三视图身份（viewSlot=2 + probeFace）必须透传：z-prepass 内部会写
            // 「主视图剔除参考系缓存」，漏传会让本面视锥污染下一帧主视图剔除。
            g_SceneRenderer.RenderDepthPrepass(commandBuffer, faceSizeI, faceSizeI,
                                               faceViews[face], faceProjs[face], false,
                                               2, static_cast<int>(face));
        }
        probeTarget.NextSubpass(commandBuffer);   // 进入几何阶段
        if (g_SkyboxRenderer.IsEnabled() && !usePhysicalSky) {
            g_SkyboxRenderer.Render(commandBuffer, faceViews[face], faceProjs[face]);
        }
        g_SceneRenderer.RenderProbeView(commandBuffer, faceSizeI, faceSizeI,
                                        faceViews[face], faceProjs[face],
                                        static_cast<int>(face));
        RenderPmxMaterials(g_SceneRenderer,commandBuffer,probeTarget.GetRenderPass(),
            faceSizeI,faceSizeI,faceViews[face],faceProjs[face],sunDir,
            lightColor*lightIntensity,glm::vec2(0),2+face);
        probeTarget.NextSubpass(commandBuffer);   // 结束几何、开始独立合成
        probe.GetCompositeQuad().Render(
            commandBuffer, faceSizeI, faceSizeI,
            glm::inverse(faceProjs[face] * faceViews[face]), capturePosition, sunDir,
            faceProjs[face], faceViews[face],
            glm::vec4(lightColor * lightIntensity, 1.0f));
        probeTarget.EndRender(commandBuffer);
        probeTarget.BeginParticleRender(commandBuffer);
        RenderPmxScene(g_SceneRenderer, commandBuffer, probeTarget.GetParticleRenderPass(),
            faceSizeI, faceSizeI, faceViews[face], faceProjs[face], sunDir,
            lightColor * lightIntensity, glm::vec2(0.0f), 2 + face);
        probeTarget.EndParticleRender(commandBuffer);

        // 解析进 cubemap 的该面（alpha 由深度决定：几何方向 1 / 天空方向 0）
        probe.ResolveFace(commandBuffer, face, probeTarget);
        // 该层写完立即转 SHADER_READ_ONLY —— **必须按层**：降频下本帧可能只写了
        // 这一个面，按整图发 barrier 会把没写过的层声明成错误的 oldLayout。
        probe.RecordShaderReadBarrier(commandBuffer, face);
    }
    g_SceneRenderer.SetSuppressViewHistory(false);

    // 本帧的水面合成在命令缓冲里更早的位置，因此它读到的永远是本帧之前的探针
    // 结果（降频轮转下 = 各面最近一次被解析的那一帧，最坏 kFaceCount 帧前）。
}

// Produce the depth pyramid after geometry for next-frame raster occlusion.
static bool GenerateGrassHiZ(VkCommandBuffer commandBuffer,
                             RenderTarget& target,
                             HiZComputeShader& hiZ)
{
    if (commandBuffer == VK_NULL_HANDLE || !hiZ.IsInitialized()) {
        return false;
    }

    if (target.GetHiZOccluderImage() == VK_NULL_HANDLE ||
        target.GetHiZOccluderImageView() == VK_NULL_HANDLE ||
        target.GetHiZSampler() == VK_NULL_HANDLE) {
        return false;
    }

    hiZ.GenerateMipLevelsFromColor(commandBuffer,
                                   target.GetHiZOccluderImage(),
                                   target.GetHiZOccluderImageView(),
                                   target.GetHiZSampler(),
                                   hiZ.GetMipLevels());
    return true;
}

static bool GenerateGameHiZ(VkCommandBuffer commandBuffer, const glm::mat4& mainViewProj)
{
    if (!HiZHistory::MainCameraDepthRequested() || !g_SceneRenderer.IsGameGrassHiZCullingEnabled()) {
        return false;
    }
    Core::VulkanGpuScope timing(commandBuffer, "game_hiz");
    auto& hiZ = g_SceneRenderer.GetHiZShader();
    const uint64_t before = hiZ.GetGenerationSerial();
    const bool generated = GenerateGrassHiZ(commandBuffer, g_GameRenderTarget, hiZ);
    if (generated && hiZ.GetGenerationSerial() != before) {
        const auto& world = g_SceneRenderer.GetRenderWorld();
        hiZ.SetCullingHistory(mainViewProj, g_CurrentTAAJitter,
                              HiZHistory::OccluderRevision(world), world.frameNumber);
        HiZHistory::MarkMainCameraDepthGenerated();
    }
    return generated;
}

static bool GenerateGrassSceneHiZ(VkCommandBuffer commandBuffer)
{
    if (!g_SceneRenderer.IsSceneGrassHiZCullingEnabled()) {
        return false;
    }
    HiZComputeShader& hiZ = g_SceneRenderer.GetSceneHiZShader();
    const bool generated = GenerateGrassHiZ(commandBuffer, g_SceneRenderTarget, hiZ);
    if (generated) {
        // SceneView 使用独立的 Hi-Z 对象，生成后立即切换其读写索引；这是
        // CPU 侧句柄交换，不会改变本命令缓冲中已录制的上一帧读图绑定。
        hiZ.SwapBuffers();
    }
    return generated;
}
// TAA fragment pass 需要上一帧与当前帧 jitter 的差值，把排除了 jitter 的运动矢量
// 重新对齐到两帧实际写入的屏幕位置。Android 游戏路径每帧只渲染一次，单独保存即可。
// 上一帧的 view*proj（GTAO 相机重投影 UBO）

// An explicitly 2D project uses the same Canvas/custom-module output in the
// editor, without running unrelated 3D shadows, clouds or temporal effects.
static void RenderProject2DView(RenderTarget& target,bool sceneView,const glm::mat4& view,const glm::mat4& proj){
    auto cmd=g_MainWindowData.Frames[g_MainWindowData.FrameIndex].CommandBuffer;
    target.BeginFinalRender(cmd);target.EndFinalRender(cmd);
    RenderUIOverlay(cmd,target.GetWidth(),target.GetHeight(),target.GetDisplayUIRenderPass(),target.GetFinalFramebuffer(),false,
        sceneView?&view:nullptr,sceneView?&proj:nullptr,&view,&proj);
}

void RenderSceneToTarget(const glm::mat4& view, const glm::mat4& proj, uint32_t frameIndex)
{
    if(ProjectManager::GetInstance().GetManifest().standalone2D){RenderProject2DView(g_SceneRenderTarget,true,view,proj);return;}
    if(RenderPureRayTracingView(g_MainWindowData.Frames[g_MainWindowData.FrameIndex].CommandBuffer,g_SceneChain,
        g_SceneRenderTarget.GetWidth(),g_SceneRenderTarget.GetHeight(),g_SceneRenderTarget.GetWidth(),g_SceneRenderTarget.GetHeight(),
        g_SceneRenderTarget.GetFinalRenderPass(),g_SceneRenderTarget.GetFinalFramebuffer(),g_SceneRenderTarget.GetDisplayUIRenderPass(),view,proj,0,false))return;
    // 诊断（临时）：首帧确认编辑器 SceneView 渲染执行
    static bool s_loggedScene = false;
    if (!s_loggedScene) {
        LOGI("[VulkanManager] RenderSceneToTarget executed (g_ShowSceneView=%d g_SceneIs2D=%d)", (int)g_ShowSceneView, (int)g_SceneIs2D);
        s_loggedScene = true;
    }

    // 使用主命令缓冲区进行场景渲染
    VkCommandBuffer commandBuffer = g_MainWindowData.Frames[g_MainWindowData.FrameIndex].CommandBuffer;
    g_CurrentTAAJitter = !g_ShowTriangleDebug && g_SceneChain.IsPassEnabled("taa") ? ComputeTAAJitter(g_TAAJitterFrameScene, (float)g_SceneRenderTarget.GetWidth(), (float)g_SceneRenderTarget.GetHeight()) : glm::vec2(0.0f);
    (void)proj;   // 后续渲染调用换 proj

    
    // 物理天空全景图已由 FrameRender 统一渲染（相机无关）——此处只判断 usePhysicalSky
    g_SkyboxRenderer.SyncFromRenderWorld(g_SceneRenderer.GetRenderWorld());
    bool usePhysicalSky = false;
    if (g_SkyboxRenderer.IsEnabled() && g_AtmosphereEnabled && g_AtmosphereRenderer.IsInitialized()) {
        usePhysicalSky = true;
    }
    
    glm::vec3 lightDir, lightColor(1.0f, 0.96f, 0.89f); float lightIntensity = 1.0f;
    glm::vec3 sunDir = g_AtmosphereRenderer.GetSunDirection();
    if (GetSceneDirectionalLight(g_SceneRenderer.GetRenderWorld(), lightDir, lightColor, lightIntensity)) sunDir = lightDir;

    // 合成描述符：SceneRT 颜色0/深度 + 天空 RT（独立 descriptor set，勿与 GameView 共用）
    if (!g_TexturePool->GetEnvironmentMap()) g_TexturePool->LoadHDRCubemap("sky_hdr", EngineConfig::GetEngineTexturePath("skybox") + "/EnvironmentMap/snow_field_puresky_1k.hdr");
    const TextureInfo* skyHDR2 = g_TexturePool->GetEnvironmentMap();
    const TextureInfo* skyIrr2 = g_TexturePool->GetEnvironmentIrradiance();
    VkImageView sceneSkyCube = UseAtmosphereEnvironment() ? g_AtmosphereRenderer.GetSkyCubeView() : (skyHDR2 ? skyHDR2->imageView : VK_NULL_HANDLE);
    VkSampler sceneSkyCubeSamp = UseAtmosphereEnvironment() ? g_AtmosphereRenderer.GetSkyCubeSampler() : g_TexturePool->GetEnvironmentSampler();
    CascadeShadowRenderer* csmScene = g_SceneRenderer.EnsureCascadeShadows();
    g_SceneCompositeQuad.UpdateDescriptorSet(g_SceneRenderTarget.GetColorImageView(), g_SceneRenderTarget.GetDepthImageView(), g_AtmosphereRenderer.IsInitialized() ? g_AtmosphereRenderer.GetSkyImageView() : VK_NULL_HANDLE, g_AtmosphereRenderer.IsInitialized() ? g_AtmosphereRenderer.GetSkySampler() : VK_NULL_HANDLE, g_SceneRenderTarget.GetColorImageView(1), g_SceneRenderTarget.GetColorImageView(2), (g_TexturePool->GetTexture("end_sky")) ? g_TexturePool->GetTexture("end_sky")->imageView : VK_NULL_HANDLE, g_AtmosphereRenderer.IsInitialized() ? g_AtmosphereRenderer.GetTransmittanceView() : VK_NULL_HANDLE, g_AtmosphereRenderer.IsInitialized() ? g_AtmosphereRenderer.GetScatteringView() : VK_NULL_HANDLE, sceneSkyCube, sceneSkyCubeSamp, skyIrr2 ? skyIrr2->imageView : (skyHDR2 ? skyHDR2->imageView : VK_NULL_HANDLE), g_TexturePool->GetEnvironmentSampler(), GetShIrradianceBuffer(), UpdatePointLightBuffer(), GetSceneClusterGridBuffer(),
        (g_SceneRenderer.EnsurePointShadows() && g_SceneRenderer.EnsurePointShadows()->IsInitialized()) ? g_SceneRenderer.EnsurePointShadows()->GetCubeArrayView() : VK_NULL_HANDLE,
         (csmScene && csmScene->IsInitialized()) ? csmScene->GetArrayView(0) : VK_NULL_HANDLE,
         g_TexturePool->GetSamplerByType(SamplerType::ShadowCompare),
         (csmScene && csmScene->IsInitialized()) ? csmScene->GetCascadeBuffer(0, (int)g_MainWindowData.FrameIndex) : VK_NULL_HANDLE,
         EnvironmentBrdfView(),
         EnvironmentBrdfSampler(),
         g_AtmosphereRenderer.IsInitialized() ? g_AtmosphereRenderer.GetCloudImageView() : VK_NULL_HANDLE,
         g_AtmosphereRenderer.IsInitialized() ? g_AtmosphereRenderer.GetCloudSampler() : VK_NULL_HANDLE);

    csmScene->SetFrameIndex((int)g_MainWindowData.FrameIndex);   // per-frame UBO 双缓冲（帧竞争修复）
    const Core::VulkanGpuProfiler::ScopeId sceneCascadeShadowScope =
        Core::g_VulkanGpuProfiler.BeginScope(commandBuffer, "scene_cascade_shadows");
    // 叶片级草剔除 dispatch（必须 render pass 外录制，见 RecordGrassBladeCull 注释）；
    // 叶片级未启用时本调用为 no-op，主 pass 走桶级/CPU 路径。
    g_SceneRenderer.GetTerrainRenderer().RecordGrassBladeCull(commandBuffer, view, proj, 0);
    // Terrain 4x4 tile MDI 也必须在 render pass 外录制；不可用时内部回退
    // 到原有 CPU chunk draw。
    g_SceneRenderer.GetTerrainRenderer().RecordTerrainGpuCull(commandBuffer, view, proj, 0);
    g_SceneRenderer.RecordVoxelGpuCull(commandBuffer, g_SceneRenderTarget.GetWidth(), g_SceneRenderTarget.GetHeight(), view, proj, 0);
    g_SceneRenderer.RenderCascadeShadowMaps(commandBuffer, 0, view, proj, sunDir);
    Core::g_VulkanGpuProfiler.EndScope(commandBuffer, sceneCascadeShadowScope);
    
    // 场景渲染阶段(2D 游戏:渲染 2D 画布内容供编辑器查看——与游戏视图同世界层/相机)
    const Core::VulkanGpuProfiler::ScopeId sceneGeometryScope =
        Core::g_VulkanGpuProfiler.BeginScope(commandBuffer, "scene_geometry");
    g_SceneRenderTarget.BeginRender(commandBuffer);
    // z-prepass（subpass 0，depth-only）：提前写 3D 深度，MRT 几何阶段被遮挡片元在 fragment shader 前剔除
    if (g_EnableZPrepass && !g_SceneRenderTarget.UsesSeparateComposite()) {
        g_SceneRenderer.RenderDepthPrepass(commandBuffer, g_SceneRenderTarget.GetWidth(), g_SceneRenderTarget.GetHeight(), view, proj, true);
    }
    g_SceneRenderTarget.NextSubpass(commandBuffer);   // 兼容调用序列：进入 geometry pass
    // 统一 3D 管线（2D/3D 场景共用，取消 g_SceneIs2D 分支）：
    // 3D 场景 + 2D 世界层（玩法层/精灵）→ G-Buffer → 独立合成 pass → 链 → UI 链后叠加
    if (g_SkyboxRenderer.IsEnabled() && !usePhysicalSky) {
        g_SkyboxRenderer.Render(commandBuffer, view, proj);   // 物理天空时天空由合成 subpass 还原
    }
    // 使用 ECS 渲染系统渲染模型（场景视图，启用可视化；2D 场景无 3D 实体 → 空提交）
    g_SceneRenderer.RenderSceneView(commandBuffer, g_SceneRenderTarget.GetWidth(), g_SceneRenderTarget.GetHeight(), view, proj);
    RenderPmxMaterials(g_SceneRenderer,commandBuffer,g_SceneRenderTarget.GetRenderPass(),
        g_SceneRenderTarget.GetWidth(),g_SceneRenderTarget.GetHeight(),view,proj,
        sunDir,lightColor*lightIntensity,g_CurrentTAAJitter);
    // 2D 玩法层（普通精灵/Canvas 世界层实体）与 UI：已移到链后 RenderUIOverlay（后处理之外，玩法层在 UI 之前）
    // 结束 geometry pass，开始独立 composite pass；全屏四边形通过普通纹理
    // 采样读取颜色0/深度/法线/材质并写入中间附件。
    g_SceneRenderTarget.NextSubpass(commandBuffer);
    {
        static bool s_pcLogged = false;
        if (!s_pcLogged) {
            s_pcLogged = true;
            glm::mat4 ivp = glm::inverse(proj * view);
            LOGI("[PC] proj: p00=%.4f p11=%.4f p22=%.4f p23=%.4f p32=%.4f p33=%.4f",
                 proj[0][0], proj[1][1], proj[2][2], proj[2][3], proj[3][2], proj[3][3]);
            LOGI("[PC] invViewProj: m00=%.4f m11=%.4f m22=%.4f m23=%.4f m32=%.4f m33=%.4f",
                 ivp[0][0], ivp[1][1], ivp[2][2], ivp[2][3], ivp[3][2], ivp[3][3]);
        }
    }
    if (g_ShowTriangleDebug || g_SceneChain.NeedsNativeLighting())
    g_SceneCompositeQuad.Render(commandBuffer, g_SceneRenderTarget.GetWidth(), g_SceneRenderTarget.GetHeight(),
        glm::inverse(proj * view), glm::vec3(glm::inverse(view)[3]), sunDir, proj, view,
        glm::vec4(lightColor * lightIntensity, 1.0f));   // 场景平行光进合成：调强度/颜色立即生效
    if (!g_SceneIs2D) {
        InfiniteGridRenderer::Settings gridSettings;
        // 编辑器工具栏"网格"开关：网格线与原点 X/Z/Y 坐标轴同属网格 pass，一起隐藏
        gridSettings.enabled = g_ShowGrid;
        g_InfiniteGridRenderer.Render(commandBuffer,
            g_SceneRenderTarget.GetWidth(), g_SceneRenderTarget.GetHeight(),
            view, proj, gridSettings);
    }
    g_SceneRenderTarget.EndRender(commandBuffer);
    GenerateGrassSceneHiZ(commandBuffer);
    Core::g_VulkanGpuProfiler.EndScope(commandBuffer, sceneGeometryScope);
    if (!g_ShowTriangleDebug && g_SceneChain.UsesInput("watertarget")) {
        g_SceneRenderer.RenderWaterTargets(commandBuffer,
            static_cast<uint32_t>(g_SceneRenderTarget.GetWidth()),
            static_cast<uint32_t>(g_SceneRenderTarget.GetHeight()),
            proj * view, proj * view, glm::vec3(glm::inverse(view)[3]));
    }
    // 独立透明前向粒子 pass：加载 HDR composite，读取几何深度，随后统一进入 bloom/TAA/tonemap/FXAA。
    const Core::VulkanGpuProfiler::ScopeId sceneParticleScope =
        Core::g_VulkanGpuProfiler.BeginScope(commandBuffer, "scene_particles");
    g_SceneRenderTarget.BeginParticleRender(commandBuffer);
    RenderPmxScene(g_SceneRenderer, commandBuffer, g_SceneRenderTarget.GetParticleRenderPass(),
        g_SceneRenderTarget.GetWidth(), g_SceneRenderTarget.GetHeight(),
        view, proj, sunDir, lightColor * lightIntensity, g_CurrentTAAJitter);
    RenderParticlePass(commandBuffer, g_SceneRenderTarget.GetWidth(),
        g_SceneRenderTarget.GetHeight(), g_SceneRenderTarget.GetParticleRenderPass(),
        0, view, proj, glm::vec3(glm::inverse(view)[3]), g_CurrentTAAJitter);
    g_SceneRenderTarget.EndParticleRender(commandBuffer);
    Core::g_VulkanGpuProfiler.EndScope(commandBuffer, sceneParticleScope);
    // 后处理链（配置驱动）：SceneRT composite → 链逐 pass → 显示附件
    const Core::VulkanGpuProfiler::ScopeId scenePostProcessScope =
        Core::g_VulkanGpuProfiler.BeginScope(commandBuffer, "scene_postprocess");
    CompositeToFinalBarrier(commandBuffer, g_SceneRenderTarget.GetCompositeImage());
    const uint32_t sceneHistoryW = std::max(1u, g_SceneRenderTarget.GetWidth() / 2);
    const uint32_t sceneHistoryH = std::max(1u, g_SceneRenderTarget.GetHeight() / 2);
    const bool sceneGtaoEnabled = g_SceneChain.IsPassEnabled("gtao");
    const bool sceneSsgiEnabled = g_SceneChain.IsPassEnabled("ssgi");
    const bool sceneCloudEnabled = g_SceneChain.IsPassEnabled("cloud_view");
    const bool sceneTaaEnabled = g_SceneChain.IsPassEnabled("taa");
    bool sceneCloudHistoryValid = false;
    bool sceneTaaHistoryValid = false;
    if (sceneGtaoEnabled) {
        EnsureAOHistoryTexture(true, sceneHistoryW, sceneHistoryH);
        PrepareAOHistoryForRead(commandBuffer, g_SceneAOHistory, g_SceneAOHistoryNeedsClear);
    }
    if (sceneSsgiEnabled) {
        EnsureSSGIHistoryTexture(true, sceneHistoryW, sceneHistoryH);
        PrepareSSGIHistoryForRead(commandBuffer, g_SceneSSGIHistory, g_SceneSSGIHistoryNeedsClear);
    }
    if (sceneCloudEnabled) {
        EnsureCloudHistoryTexture(true, sceneHistoryW, sceneHistoryH);
        // EnsureCloudHistoryTexture may recreate the image on resize. Capture
        // validity after that check but before Prepare clears a new image.
        sceneCloudHistoryValid = !g_SceneCloudHistoryNeedsClear;
        PrepareCloudHistoryForRead(commandBuffer, g_SceneCloudHistory, g_SceneCloudHistoryNeedsClear);
    }
    if (sceneTaaEnabled) {
        EnsureTAAHistoryTexture(true, sceneHistoryW, sceneHistoryH);
        sceneTaaHistoryValid = !g_SceneTAAHistoryNeedsClear;
        PrepareTAAHistoryForRead(commandBuffer, g_SceneTAAHistory,
            g_SceneChain.GetPassOutputImage("taa"), g_SceneTAAHistoryNeedsClear);   // TAA：上帧输出→历史（帧首串行，防 3 帧 in-flight 竞态）
    }
    PostProcessChain::ExternalInputs ext;
    ext.compositeImage = g_SceneRenderTarget.GetCompositeImage();
    ext.compositeView = g_SceneRenderTarget.GetCompositeImageView();
    ext.depthView = g_SceneRenderTarget.GetDepthImageView();
    ext.gbuffer1View = g_SceneRenderTarget.GetColorImageView(1);
    ext.gbuffer2View = g_SceneRenderTarget.GetColorImageView(2);
    ext.gbufferView = g_SceneRenderTarget.GetColorImageView(0);   // gbuffer0（gtao_apply 重建 emissive 用 albedo）
    ext.skyView = g_AtmosphereRenderer.GetSkyImageView();   // skyrt（gtao_apply 雾色）
    ext.skySampler = g_AtmosphereRenderer.GetSkySampler();
    FillSkyCubeIntoPostProcess(ext);
    ext.cloudView = g_AtmosphereRenderer.IsInitialized() ? g_AtmosphereRenderer.GetCloudImageView() : VK_NULL_HANDLE;
    ext.cloudSampler = g_AtmosphereRenderer.IsInitialized() ? g_AtmosphereRenderer.GetCloudSampler() : VK_NULL_HANDLE;
    ext.waterTargetView = g_SceneRenderer.GetWaterTargetView(0);   // watertarget（water_composite 双深度合成）
    ext.sceneProbeView = g_SceneRenderer.GetReflectionProbeView();
    ext.sceneProbeSampler = g_SceneRenderer.GetReflectionProbeSampler();
    FillAtmosphereTransmittanceIntoExt(ext);
    ext.historyView = g_SceneAOHistoryView;   // 时序 GTAO 历史
    ext.historySampler = g_AOHistorySampler;
    ext.ssgiHistoryView = g_SceneSSGIHistoryView;
    ext.ssgiHistorySampler = g_SSGIHistorySampler;
    ext.cloudHistoryView = g_SceneCloudHistoryView;
    ext.cloudHistorySampler = g_CloudHistorySampler;
    ext.taaHistoryView = g_SceneTAAHistoryView;   // TAA：上帧输出历史
    ext.gbufferMotionView = g_SceneRenderTarget.GetColorImageView(3);   // TAA depth-guided：运动向量附件
    ext.taaHistorySampler = g_TAAHistorySampler;
    {
        ext.cmaaWeightView = g_SceneCMAA2.GetWeightView();
        ext.cmaaWeightSampler = g_SceneCMAA2.GetWeightSampler();
    }
    ext.cameraUBO.cameraPos = glm::vec4(glm::vec3(glm::inverse(view)[3]), 1.0f);
    ext.cameraUBO.proj = proj;
    ext.cameraUBO.view = view;
    ext.cameraUBO.prevViewProj = s_PrevViewProj;
    ext.cameraUBO.invProj = glm::inverse(proj);
    ext.cameraUBO.invView = glm::inverse(view);
    ext.cameraUBO.cloudPrevViewProj = s_PrevCloudViewProjScene;
    // CSM 级联数据（gtao 半分辨率体积光采样阴影）——场景 slot 0
    FillCsmIntoUExt(ext, csmScene, 0, g_TexturePool->GetSamplerByType(SamplerType::ShadowCompare));
    FillCloudSettings(g_SceneRenderer.GetRenderWorld(), ext.cameraUBO);
    ext.cameraUBO.cloudPrevWindOffsetKm = glm::vec4(s_PrevCloudWindOffsetScene, 0.0f);
    ext.cameraUBO.cloudHighPrevWindOffsetKm = glm::vec4(s_PrevCloudHighWindOffsetScene, 0.0f);
    ext.cameraUBO.cloudNoiseOffsetKm.w = sceneCloudHistoryValid ? 1.0f : 0.0f;
    ext.pushData.sunDir = glm::vec4(sunDir, kSceneExposure);   // .w = 场景曝光（gtao_apply / cloud_view 读取）
    ext.pushData.lightColor = glm::vec4(lightColor * lightIntensity, GetCausticsWaveTimeSeconds());
    // TAA 首帧不能把清空的历史当成有效结果；resize 后保持当前帧直出，
    // 下一帧才恢复正常时序累积。
    ext.pushData.frameInfo = glm::vec4(0.0f, 0.0f, 0.0f,
        sceneTaaEnabled && sceneTaaHistoryValid ? 1.0f : 0.0f);
    SetCameraWaterlineState(ext);
    g_SceneChain.Execute(commandBuffer, g_SceneRenderTarget.GetWidth(), g_SceneRenderTarget.GetHeight(),
        ext, g_SceneRenderTarget.GetFinalFramebuffer());
    if (sceneGtaoEnabled) {
        CopyAOHistory(commandBuffer, g_SceneChain.GetPassOutputImage("gtao"), g_SceneAOHistory,
            sceneHistoryW, sceneHistoryH);
    }
    if (sceneSsgiEnabled) {
        CopySSGIHistory(commandBuffer, g_SceneChain.GetPassOutputImage("ssgi"), g_SceneSSGIHistory,
            sceneHistoryW, sceneHistoryH);
    }
    if (sceneCloudEnabled) {
        CopyCloudHistory(commandBuffer, g_SceneChain.GetPassOutputImage("cloud_view"),
                         g_SceneCloudHistory, sceneHistoryW, sceneHistoryH);
    }
    s_PrevViewProj = proj * view;
    s_PrevCloudViewProjScene = proj * view;
    s_PrevCloudWindOffsetScene = glm::vec3(ext.cameraUBO.cloudWindOffsetKm);
    s_PrevCloudHighWindOffsetScene = glm::vec3(ext.cameraUBO.cloudHighWindOffsetKm);
    Core::g_VulkanGpuProfiler.EndScope(commandBuffer, scenePostProcessScope);
    // UI 叠加（链末 tonemap 后）：UI alpha 混合叠加在离屏结果之上，不受后处理/光照影响
    // 无限刻度网格也在此叠加（SceneView 专属：用户拍板画到后处理之后，不进 G-Buffer/合成）
    const Core::VulkanGpuProfiler::ScopeId sceneUiScope =
        Core::g_VulkanGpuProfiler.BeginScope(commandBuffer, "scene_ui_overlay");
    RenderUIOverlay(commandBuffer, g_SceneRenderTarget.GetWidth(), g_SceneRenderTarget.GetHeight(),
        g_SceneRenderTarget.GetDisplayUIRenderPass(), g_SceneRenderTarget.GetFinalFramebuffer(), false,
        &view, &proj, &view, &proj);
    Core::g_VulkanGpuProfiler.EndScope(commandBuffer, sceneUiScope);
}

// 绘制游戏视图内容（3D 几何 + 2D 世界层 + UI 层 + 游戏 UI）
// 在"已开始的 render pass 的 subpass 0"内调用；编辑器离屏路径与游戏合并路径共用
// usePhysicalSky=true 时：skybox 位置画背景 quad 采样低分辨率天空 RT（物理天空）
void RenderGameContent(VkCommandBuffer commandBuffer, const glm::mat4& view, const glm::mat4& proj,
                       bool usePhysicalSky, bool renderGameplayScene)
{
    // 每帧 2D 渲染开始：重置顶点写入位置（本帧内 RenderWorld/RenderUI/文本多次 Flush 接续写入，
    // 避免后写覆盖先前 draw 引用的顶点数据 —— Vulkan 命令缓冲统一提交后所有 draw 读缓冲最终状态）
    Renderer2D::GetInstance().ResetFrame();

    g_SkyboxRenderer.SyncFromRenderWorld(g_SceneRenderer.GetRenderWorld());
    bool skyboxVisible = g_SkyboxRenderer.IsEnabled();
    // 统一 3D 管线（2D/3D 场景共用）：3D 内容（skybox/模型/体素）2D 场景为空提交，2D 世界层总是绘制
    if (renderGameplayScene && skyboxVisible && !usePhysicalSky) {
        g_SkyboxRenderer.Render(commandBuffer, view, proj);   // 物理天空时天空由合成 subpass 还原
    }
    if (renderGameplayScene) {
        g_SceneRenderer.RenderGameView(commandBuffer, g_GameRenderTarget.GetWidth(), g_GameRenderTarget.GetHeight(), view, proj);
    }
    // 2D 玩法层（世界层）与 UI：已移到链后 RenderUIOverlay（后处理之外，玩法层在 UI 之前）——不经过 G-Buffer/合成
}

// 渲染游戏视图到离屏目标并生成 Hi-ZB（编辑器模式：GameView 面板采样显示附件——统一合成管线）
void RenderGameToTarget(const glm::mat4& view, const glm::mat4& proj, const glm::vec3& cameraPos,
                               const glm::vec3& cameraFront, const glm::vec3& cameraRight, const glm::vec3& cameraUp,
                               uint32_t frameIndex, bool occluderOnly)
{
    if(ProjectManager::GetInstance().GetManifest().standalone2D){if(!occluderOnly)RenderProject2DView(g_GameRenderTarget,false,view,proj);return;}
    if(g_GameChain.UsesHardwareRayTracing() && occluderOnly)return;
    if(RenderPureRayTracingView(g_MainWindowData.Frames[g_MainWindowData.FrameIndex].CommandBuffer,g_GameChain,
        g_GameRenderTarget.GetWidth(),g_GameRenderTarget.GetHeight(),g_GameRenderTarget.GetWidth(),g_GameRenderTarget.GetHeight(),
        g_GameRenderTarget.GetFinalRenderPass(),g_GameRenderTarget.GetFinalFramebuffer(),g_GameRenderTarget.GetDisplayUIRenderPass(),view,proj,1,false))return;
    (void)cameraPos; (void)cameraFront; (void)cameraRight; (void)cameraUp;
    VkCommandBuffer commandBuffer = g_MainWindowData.Frames[g_MainWindowData.FrameIndex].CommandBuffer;
    g_CurrentTAAJitter = ComputeRasterJitter(g_GameChain, g_TAAJitterFrameGameView, g_GameRenderTarget);
    const glm::mat4 sampleProj = RasterSampleProjection(g_GameChain, proj);
    (void)proj;


    // 物理天空全景图已由 FrameRender 统一渲染（相机无关）——此处只判断 usePhysicalSky
    g_SkyboxRenderer.SyncFromRenderWorld(g_SceneRenderer.GetRenderWorld());
    bool usePhysicalSky = false;
    if (g_SkyboxRenderer.IsEnabled() && g_AtmosphereEnabled && g_AtmosphereRenderer.IsInitialized()) {
        usePhysicalSky = true;
    }

    // 场景方向光收集（函数级：CSM 阴影 + 合成共用；无光源回退太阳方向/白光/1 强度）
    glm::vec3 lightDir, lightColor(1.0f, 0.96f, 0.89f); float lightIntensity = 1.0f;
    glm::vec3 sunDir = g_AtmosphereRenderer.GetSunDirection();
    if (GetSceneDirectionalLight(g_SceneRenderer.GetRenderWorld(), lightDir, lightColor, lightIntensity)) sunDir = lightDir;

    // 合成描述符：GameRT 颜色0/深度 + 天空 RT（独立 descriptor set，勿与 SceneView 共用）
    if (!g_TexturePool->GetEnvironmentMap()) g_TexturePool->LoadHDRCubemap("sky_hdr", EngineConfig::GetEngineTexturePath("skybox") + "/EnvironmentMap/snow_field_puresky_1k.hdr");
    const TextureInfo* skyHDR3 = g_TexturePool->GetEnvironmentMap();
    const TextureInfo* skyIrr3 = g_TexturePool->GetEnvironmentIrradiance();
    VkImageView gameSkyCube = UseAtmosphereEnvironment() ? g_AtmosphereRenderer.GetSkyCubeView() : (skyHDR3 ? skyHDR3->imageView : VK_NULL_HANDLE);
    VkSampler gameSkyCubeSamp = UseAtmosphereEnvironment() ? g_AtmosphereRenderer.GetSkyCubeSampler() : g_TexturePool->GetEnvironmentSampler();
    CascadeShadowRenderer* csmGame = g_SceneRenderer.EnsureCascadeShadows();
    g_GameCompositeQuad.UpdateDescriptorSet(g_GameRenderTarget.GetColorImageView(), g_GameRenderTarget.GetDepthImageView(), g_AtmosphereRenderer.IsInitialized() ? g_AtmosphereRenderer.GetSkyImageView() : VK_NULL_HANDLE, g_AtmosphereRenderer.IsInitialized() ? g_AtmosphereRenderer.GetSkySampler() : VK_NULL_HANDLE, g_GameRenderTarget.GetColorImageView(1), g_GameRenderTarget.GetColorImageView(2), (g_TexturePool->GetTexture("end_sky")) ? g_TexturePool->GetTexture("end_sky")->imageView : VK_NULL_HANDLE, g_AtmosphereRenderer.IsInitialized() ? g_AtmosphereRenderer.GetTransmittanceView() : VK_NULL_HANDLE, g_AtmosphereRenderer.IsInitialized() ? g_AtmosphereRenderer.GetScatteringView() : VK_NULL_HANDLE, gameSkyCube, gameSkyCubeSamp, skyIrr3 ? skyIrr3->imageView : (skyHDR3 ? skyHDR3->imageView : VK_NULL_HANDLE), g_TexturePool->GetEnvironmentSampler(), GetShIrradianceBuffer(), UpdatePointLightBuffer(), GetGameClusterGridBuffer(),
        (g_SceneRenderer.EnsurePointShadows() && g_SceneRenderer.EnsurePointShadows()->IsInitialized()) ? g_SceneRenderer.EnsurePointShadows()->GetCubeArrayView() : VK_NULL_HANDLE,
         (csmGame && csmGame->IsInitialized()) ? csmGame->GetArrayView(kGameCsmSlot) : VK_NULL_HANDLE,
         g_TexturePool->GetSamplerByType(SamplerType::ShadowCompare),
         (csmGame && csmGame->IsInitialized()) ? csmGame->GetCascadeBuffer(kGameCsmSlot, (int)g_MainWindowData.FrameIndex) : VK_NULL_HANDLE,
         EnvironmentBrdfView(),
         EnvironmentBrdfSampler(),
         g_AtmosphereRenderer.IsInitialized() ? g_AtmosphereRenderer.GetCloudImageView() : VK_NULL_HANDLE,
         g_AtmosphereRenderer.IsInitialized() ? g_AtmosphereRenderer.GetCloudSampler() : VK_NULL_HANDLE);

    csmGame->SetFrameIndex((int)g_MainWindowData.FrameIndex);   // per-frame UBO 双缓冲（帧竞争修复）
    const Core::VulkanGpuProfiler::ScopeId gameViewCascadeShadowScope =
        Core::g_VulkanGpuProfiler.BeginScope(commandBuffer, "game_view_cascade_shadows");
    // 叶片级草剔除 dispatch（render pass 外；段 1 = 编辑器游戏视图）。
    g_SceneRenderer.GetTerrainRenderer().RecordGrassBladeCull(commandBuffer, view, proj, kGameCsmSlot);
    g_SceneRenderer.GetTerrainRenderer().RecordTerrainGpuCull(commandBuffer, view, proj, kGameCsmSlot);
    g_SceneRenderer.RecordVoxelGpuCull(commandBuffer, g_GameRenderTarget.GetWidth(), g_GameRenderTarget.GetHeight(), view, proj, 1);
    g_SceneRenderer.RenderCascadeShadowMaps(commandBuffer, kGameCsmSlot, view, proj, sunDir);
    Core::g_VulkanGpuProfiler.EndScope(commandBuffer, gameViewCascadeShadowScope);

    const Core::VulkanGpuProfiler::ScopeId gameViewGeometryScope =
        Core::g_VulkanGpuProfiler.BeginScope(commandBuffer, "game_view_geometry");
    g_GameRenderTarget.BeginRender(commandBuffer);
    if (g_EnableZPrepass && !g_GameRenderTarget.UsesSeparateComposite()) {
        g_SceneRenderer.RenderDepthPrepass(commandBuffer, g_GameRenderTarget.GetWidth(), g_GameRenderTarget.GetHeight(), view, proj);
    }
    g_GameRenderTarget.NextSubpass(commandBuffer);   // 兼容调用序列：进入 geometry pass
    RenderGameContent(commandBuffer, view, proj, usePhysicalSky);
    RenderPmxMaterials(g_SceneRenderer,commandBuffer,g_GameRenderTarget.GetRenderPass(),
        g_GameRenderTarget.GetWidth(),g_GameRenderTarget.GetHeight(),view,proj,
        sunDir,lightColor*lightIntensity,g_CurrentTAAJitter,1,kGameCsmSlot);

    // 结束 geometry pass，开始独立 composite pass，写入中间附件。
    g_GameRenderTarget.NextSubpass(commandBuffer);
    {
        static bool s_pcLogged = false;
        if (!s_pcLogged) {
            s_pcLogged = true;
            glm::mat4 ivp = glm::inverse(proj * view);
            LOGI("[PC] proj: p00=%.4f p11=%.4f p22=%.4f p23=%.4f p32=%.4f p33=%.4f",
                 proj[0][0], proj[1][1], proj[2][2], proj[2][3], proj[3][2], proj[3][3]);
            LOGI("[PC] invViewProj: m00=%.4f m11=%.4f m22=%.4f m23=%.4f m32=%.4f m33=%.4f",
                 ivp[0][0], ivp[1][1], ivp[2][2], ivp[2][3], ivp[3][2], ivp[3][3]);
        }
    }
    if (g_ShowTriangleDebug || g_GameChain.NeedsNativeLighting())
    g_GameCompositeQuad.Render(commandBuffer, g_GameRenderTarget.GetWidth(), g_GameRenderTarget.GetHeight(),
        glm::inverse(sampleProj * view), glm::vec3(glm::inverse(view)[3]), sunDir, sampleProj, view,
        glm::vec4(lightColor * lightIntensity, 1.0f));   // 场景平行光进合成：调强度/颜色立即生效
    g_GameRenderTarget.EndRender(commandBuffer);
    GenerateGameHiZ(commandBuffer, proj * view);
    Core::g_VulkanGpuProfiler.EndScope(commandBuffer, gameViewGeometryScope);
    // A hidden GameView still supplies main-camera occlusion to SceneView.
    // Only its geometry/depth source is required; skip presentation effects.
    if (occluderOnly) return;
    if (!g_ShowTriangleDebug && g_GameChain.UsesInput("watertarget")) {
        const glm::mat4 sampleProjView = sampleProj * view;
        g_SceneRenderer.RenderWaterTargets(commandBuffer,
            static_cast<uint32_t>(g_GameRenderTarget.GetWidth()),
            static_cast<uint32_t>(g_GameRenderTarget.GetHeight()),
            sampleProjView, sampleProjView, glm::vec3(glm::inverse(view)[3]), 1);
    }
    // 独立透明前向粒子 pass：粒子读几何深度、写入 HDR composite，后续由 Game 后处理链统一处理。
    const Core::VulkanGpuProfiler::ScopeId gameViewParticleScope =
        Core::g_VulkanGpuProfiler.BeginScope(commandBuffer, "game_view_particles");
    g_GameRenderTarget.BeginParticleRender(commandBuffer);
    RenderPmxScene(g_SceneRenderer, commandBuffer, g_GameRenderTarget.GetParticleRenderPass(),
        g_GameRenderTarget.GetWidth(), g_GameRenderTarget.GetHeight(),
        view, proj, sunDir, lightColor * lightIntensity, g_CurrentTAAJitter, 1, kGameCsmSlot);
    RenderParticlePass(commandBuffer, g_GameRenderTarget.GetWidth(),
        g_GameRenderTarget.GetHeight(), g_GameRenderTarget.GetParticleRenderPass(),
        0, view, proj, glm::vec3(glm::inverse(view)[3]), g_CurrentTAAJitter);
    g_GameRenderTarget.EndParticleRender(commandBuffer);
    Core::g_VulkanGpuProfiler.EndScope(commandBuffer, gameViewParticleScope);
    // 后处理链（配置驱动）：GameRT composite → 链逐 pass → 显示附件
    const Core::VulkanGpuProfiler::ScopeId gameViewPostProcessScope =
        Core::g_VulkanGpuProfiler.BeginScope(commandBuffer, "game_view_postprocess");
    CompositeToFinalBarrier(commandBuffer, g_GameRenderTarget.GetCompositeImage());
    const uint32_t gameHistoryW = std::max(1u, g_GameRenderTarget.GetWidth() / 2);
    const uint32_t gameHistoryH = std::max(1u, g_GameRenderTarget.GetHeight() / 2);
    const bool gameGtaoEnabled = g_GameChain.IsPassEnabled("gtao");
    const bool gameSsgiEnabled = g_GameChain.IsPassEnabled("ssgi");
    const bool gameCloudEnabled = g_GameChain.IsPassEnabled("cloud_view");
    const bool gameTaaEnabled = g_GameChain.IsPassEnabled("taa");
    bool gameCloudHistoryValid = false;
    if (gameGtaoEnabled) {
        EnsureAOHistoryTexture(false, gameHistoryW, gameHistoryH);
        PrepareAOHistoryForRead(commandBuffer, g_GameAOHistory, g_GameAOHistoryNeedsClear);
    }
    if (gameSsgiEnabled) {
        EnsureSSGIHistoryTexture(false, gameHistoryW, gameHistoryH);
        PrepareSSGIHistoryForRead(commandBuffer, g_GameSSGIHistory, g_GameSSGIHistoryNeedsClear);
    }
    if (gameCloudEnabled) {
        EnsureCloudHistoryTexture(false, gameHistoryW, gameHistoryH);
        gameCloudHistoryValid = !g_GameCloudHistoryNeedsClear;
        PrepareCloudHistoryForRead(commandBuffer, g_GameCloudHistory, g_GameCloudHistoryNeedsClear);
    }
    PostProcessChain::ExternalInputs ext;
    ext.compositeImage = g_GameRenderTarget.GetCompositeImage();
    ext.compositeView = g_GameRenderTarget.GetCompositeImageView();
    ext.depthView = g_GameRenderTarget.GetDepthImageView();
    ext.gbuffer1View = g_GameRenderTarget.GetColorImageView(1);
    ext.gbuffer2View = g_GameRenderTarget.GetColorImageView(2);
    ext.gbufferView = g_GameRenderTarget.GetColorImageView(0);   // gbuffer0（gtao_apply 重建 emissive 用 albedo）
    ext.skyView = g_AtmosphereRenderer.GetSkyImageView();   // skyrt（gtao_apply 雾色）
    ext.skySampler = g_AtmosphereRenderer.GetSkySampler();
    FillSkyCubeIntoPostProcess(ext);
    ext.cloudView = g_AtmosphereRenderer.IsInitialized() ? g_AtmosphereRenderer.GetCloudImageView() : VK_NULL_HANDLE;
    ext.cloudSampler = g_AtmosphereRenderer.IsInitialized() ? g_AtmosphereRenderer.GetCloudSampler() : VK_NULL_HANDLE;
    ext.waterTargetView = g_SceneRenderer.GetWaterTargetView(1);   // watertarget（water_composite 双深度合成）
    ext.sceneProbeView = g_SceneRenderer.GetReflectionProbeView();
    ext.sceneProbeSampler = g_SceneRenderer.GetReflectionProbeSampler();
    FillAtmosphereTransmittanceIntoExt(ext);
    ext.historyView = g_GameAOHistoryView;   // 时序 GTAO 历史
    ext.historySampler = g_AOHistorySampler;
    ext.ssgiHistoryView = g_GameSSGIHistoryView;
    ext.ssgiHistorySampler = g_SSGIHistorySampler;
    ext.cloudHistoryView = g_GameCloudHistoryView;
    ext.cloudHistorySampler = g_CloudHistorySampler;
    ext.pushData.frameInfo = PrepareGameTaaHistory(commandBuffer, g_GameChain, view, proj);
    ext.taaHistoryView = gameTaaEnabled ? g_GameTAAHistoryView : VK_NULL_HANDLE;
    ext.gbufferMotionView = g_GameRenderTarget.GetColorImageView(3);   // TAA depth-guided：运动向量附件
    ext.gbufferMotionImage = g_GameRenderTarget.GetColorImage(3);
    ext.rasterJitter = g_CurrentTAAJitter;
    ext.taaHistorySampler = g_TAAHistorySampler;
    {
        ext.cmaaWeightView = g_GameCMAA2.GetWeightView();
        ext.cmaaWeightSampler = g_GameCMAA2.GetWeightSampler();
    }
    ext.cameraUBO.cameraPos = glm::vec4(glm::vec3(glm::inverse(view)[3]), 1.0f);
    ext.cameraUBO.proj = proj;
    ext.cameraUBO.view = view;
    ext.cameraUBO.prevViewProj = s_PrevViewProj;
    ext.cameraUBO.invProj = glm::inverse(proj);
    ext.cameraUBO.invView = glm::inverse(view);
    ext.cameraUBO.cloudPrevViewProj = s_PrevCloudViewProjGame;
    FillCsmIntoUExt(ext, csmGame, kGameCsmSlot, g_TexturePool->GetSamplerByType(SamplerType::ShadowCompare));
    FillCloudSettings(g_SceneRenderer.GetRenderWorld(), ext.cameraUBO);
    ext.cameraUBO.cloudPrevWindOffsetKm = glm::vec4(s_PrevCloudWindOffsetGame, 0.0f);
    ext.cameraUBO.cloudHighPrevWindOffsetKm = glm::vec4(s_PrevCloudHighWindOffsetGame, 0.0f);
    ext.cameraUBO.cloudNoiseOffsetKm.w = gameCloudHistoryValid ? 1.0f : 0.0f;
    ext.pushData.sunDir = glm::vec4(sunDir, kSceneExposure);   // .w = 场景曝光（gtao_apply / cloud_view 读取）
    ext.pushData.lightColor = glm::vec4(lightColor * lightIntensity, GetCausticsWaveTimeSeconds());
    SetCameraWaterlineState(ext);
    g_GameChain.Execute(commandBuffer, g_GameRenderTarget.GetWidth(), g_GameRenderTarget.GetHeight(),
        ext, g_GameRenderTarget.GetFinalFramebuffer());
    if (gameGtaoEnabled) {
        CopyAOHistory(commandBuffer, g_GameChain.GetPassOutputImage("gtao"), g_GameAOHistory,
            gameHistoryW, gameHistoryH);
    }
    if (gameSsgiEnabled) {
        CopySSGIHistory(commandBuffer, g_GameChain.GetPassOutputImage("ssgi"), g_GameSSGIHistory,
            gameHistoryW, gameHistoryH);
    }
    if (gameCloudEnabled) {
        CopyCloudHistory(commandBuffer, g_GameChain.GetPassOutputImage("cloud_view"),
                         g_GameCloudHistory, gameHistoryW, gameHistoryH);
    }
    s_PrevViewProj = proj * view;
    s_PrevCloudViewProjGame = proj * view;
    s_PrevCloudWindOffsetGame = glm::vec3(ext.cameraUBO.cloudWindOffsetKm);
    s_PrevCloudHighWindOffsetGame = glm::vec3(ext.cameraUBO.cloudHighWindOffsetKm);
    Core::g_VulkanGpuProfiler.EndScope(commandBuffer, gameViewPostProcessScope);
    // 保存当前帧 VP 供下一帧 GTAO 重投影
    // UI 叠加（链末 tonemap 后）：UI alpha 混合叠加在 GameRT 显示附件（编辑器 GameView 面板）之上
    const Core::VulkanGpuProfiler::ScopeId gameViewUiScope =
        Core::g_VulkanGpuProfiler.BeginScope(commandBuffer, "game_view_ui_overlay");
    RenderUIOverlay(commandBuffer, g_GameRenderTarget.GetWidth(), g_GameRenderTarget.GetHeight(),
        g_GameRenderTarget.GetDisplayUIRenderPass(), g_GameRenderTarget.GetFinalFramebuffer(), false,
        nullptr, nullptr, &view, &proj);
    Core::g_VulkanGpuProfiler.EndScope(commandBuffer, gameViewUiScope);

}

// 游戏模式：几何写 GameRT G-Buffer（与编辑器 GameView 同一路径）→ 独立合成 pass
// 通过普通纹理采样读 GameRT 颜色0/深度/法线/材质并写入中间附件 → 后处理链 → swapchain
void RenderGameComposite(const glm::mat4& view, const glm::mat4& proj, uint32_t frameIndex,
                         bool renderGameplayScene)
{
    ImGui_ImplVulkanH_Window* wd = &g_MainWindowData;
    VkCommandBuffer commandBuffer = wd->Frames[wd->FrameIndex].CommandBuffer;

#if !defined(__ANDROID__) && !defined(MIKAN_OPENHARMONY)
    // Diagnostic-only visibility measurement: retain the real MRT geometry
    // pass, but do not run lighting, shadows, post processing or ray tracing.
    const char* gbufferOnly=std::getenv("MIKAN_RASTER_GBUFFER_ONLY");
    const char* hybridEnv=std::getenv("MIKAN_HWRT_HYBRID_SUN");
    const char* primarySunEnv=std::getenv("MIKAN_HWRT_PRIMARY_SUN_ONLY");
    const char* hybridFullEnv=std::getenv("MIKAN_HWRT_HYBRID");
    const bool hybridFull=hybridFullEnv&&hybridFullEnv[0]=='1'&&Core::VulkanGpuProfiler::IsRequested();
    const bool hybridSun=hybridEnv&&hybridEnv[0]=='1'&&primarySunEnv&&primarySunEnv[0]=='1'&&Core::VulkanGpuProfiler::IsRequested();
    if(hybridFull||hybridSun||(gbufferOnly&&gbufferOnly[0]=='1'&&Core::VulkanGpuProfiler::IsRequested())){
        auto dimension=[](const char* name,uint32_t fallback){
            const char* v=std::getenv(name);if(!v)return fallback;
            char* end=nullptr;const auto n=std::strtoul(v,&end,10);
            return end!=v&&*end=='\0'&&n>=16&&n<=8192?uint32_t(n):fallback;
        };
        const uint32_t width=dimension("MIKAN_RASTER_WIDTH",960),height=dimension("MIKAN_RASTER_HEIGHT",540);
        if(g_GameRenderTarget.GetWidth()!=width||g_GameRenderTarget.GetHeight()!=height){
            Core::WaitForDeviceIdle(g_Device);g_GameRenderTarget.Resize(width,height);
        }
        static bool reported=false;if(!reported){
            LOGW("[Raster GBuffer cost] %ux%u; MRT albedo/normal/material/motion + depth + HiZ occluder; CSM/post off; mode=%s",width,height,hybridFull?"hybrid full":(hybridSun?"hybrid sun":"geometry only, swapchain clear"));
            if(hybridSun)LOGW("[Hybrid Sun] raster MRT visibility + existing RT sun shadow; no primary ray dispatch");
            if(hybridFull)LOGW("[Hybrid Full] raster MRT primary surfaces; shared DI/GI/specular and NRD; no primary ray dispatch");
            reported=true;
        }
        g_CurrentTAAJitter=glm::vec2(0);
        if(hybridFull){
            auto enabled=[](const char* name,bool fallback){const char* v=std::getenv(name);return v?v[0]!='0':fallback;};
            if((!enabled("MIKAN_HWRT_RAW_OUTPUT",false)&&enabled("MIKAN_HWRT_TAA",true))||enabled("MIKAN_HWRT_DLSS_RR",false)||enabled("MIKAN_HWRT_DLSS_SR",false)){
                const auto output=mikan::denoising::GetDlssOutputResolution(1,{width,height});
                const float ratio=float(std::max(output.width,width))/float(width);
                const uint32_t phases=uint32_t(std::ceil(8.0f*ratio*ratio));
                const uint32_t phase=uint32_t(GetCurrentFrameSerial()%phases)+1;
                // RT samples unjittered UV + jitter; raster clips move by -2*jitter.
                g_CurrentTAAJitter=-glm::vec2(TAAHalton(int(phase),2)-.5f,TAAHalton(int(phase),3)-.5f)*2.0f/glm::vec2(width,height);
            }
        }
        {
            Core::VulkanGpuScope geometryTiming(commandBuffer,"raster.gbuffer_geometry");
            g_GameRenderTarget.BeginRender(commandBuffer);
            g_GameRenderTarget.NextSubpass(commandBuffer);
            if(renderGameplayScene)g_SceneRenderer.RenderGameView(commandBuffer,width,height,view,proj);
            g_GameRenderTarget.EndRender(commandBuffer);
        }
        if(hybridFull||hybridSun){
            if(hybridFull){
                // The otherwise-unused composite attachment carries independent
                // emission and transport metadata in the hybrid geometry pass.
                VkImageMemoryBarrier transport{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
                transport.srcAccessMask=VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;transport.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
                transport.oldLayout=VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;transport.newLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                transport.srcQueueFamilyIndex=transport.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
                transport.image=g_GameRenderTarget.GetCompositeImage();transport.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
                vkCmdPipelineBarrier(commandBuffer,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,0,0,nullptr,0,nullptr,1,&transport);
            }
            // Explicitly make stored color/depth available to compute texture reads.
            VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            ready.srcAccessMask=VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT|VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
            ready.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
            vkCmdPipelineBarrier(commandBuffer,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT|VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT|VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,0,1,&ready,0,nullptr,0,nullptr);
            if(RenderPureRayTracingView(commandBuffer,g_SwapChain,width,height,uint32_t(wd->Width),uint32_t(wd->Height),
                g_CompositeRenderPass,g_CompositeFramebuffers[wd->FrameIndex],g_CompositeUIPass,view,proj,1,true))return;
        }
        // Presentation is kept valid without sampling or modifying the MRTs.
        VkClearValue clear{};clear.color={{0,0,0,1}};
        VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        begin.renderPass=g_CompositeRenderPass;begin.framebuffer=g_CompositeFramebuffers[wd->FrameIndex];
        begin.renderArea.extent={uint32_t(wd->Width),uint32_t(wd->Height)};begin.clearValueCount=1;begin.pClearValues=&clear;
        vkCmdBeginRenderPass(commandBuffer,&begin,VK_SUBPASS_CONTENTS_INLINE);vkCmdEndRenderPass(commandBuffer);
        return;
    }
#endif

    if(RenderPureRayTracingView(commandBuffer,g_SwapChain,g_GameRenderTarget.GetWidth(),g_GameRenderTarget.GetHeight(),
        uint32_t(wd->Width),uint32_t(wd->Height),g_CompositeRenderPass,g_CompositeFramebuffers[wd->FrameIndex],g_CompositeUIPass,view,proj,1,true))return;

#if defined(__ANDROID__) || defined(MIKAN_OPENHARMONY)
    {
        if (Core::RuntimeDiagnosticsEnabled())
            Core::RecordRuntimeRenderSizes(g_GameRenderTarget.GetWidth(), g_GameRenderTarget.GetHeight(),
                g_SwapChain.GetWorkingWidth(), g_SwapChain.GetWorkingHeight());
        VkViewport viewport = {};
        viewport.x = 0.0f; viewport.y = 0.0f;
        viewport.width = (float)wd->Width; viewport.height = (float)wd->Height;
        viewport.minDepth = 0.0f; viewport.maxDepth = 1.0f;
        vkCmdSetViewport(commandBuffer, 0, 1, &viewport);
        VkRect2D scissor = {};
        scissor.offset = { 0, 0 };
        scissor.extent = { (uint32_t)wd->Width, (uint32_t)wd->Height };
        vkCmdSetScissor(commandBuffer, 0, 1, &scissor);

        // 场景方向光（合成光照用；无光源回退默认太阳方向/白光 1 强度）
        glm::vec3 lightDir, lightColor(1.0f, 0.96f, 0.89f); float lightIntensity = 1.0f;
        glm::vec3 sunDir = g_AtmosphereRenderer.GetSunDirection();
        if (GetSceneDirectionalLight(g_SceneRenderer.GetRenderWorld(), lightDir, lightColor, lightIntensity)) sunDir = lightDir;

        // 合成 quad descriptor（G-Buffer textures + 天空/IBL/光源/CSM）。
        // CSM 先绑定当前帧对应的 UBO 槽；阴影图在主场景 render pass 前准备并转为可采样布局。
        // 保留 CSM 描述符资源，避免纯 2D 项目的默认 GTAO 链出现未解析输入；
        // 是否真正录制级联阴影由 renderGameplayScene 控制。
        CascadeShadowRenderer* csmGame0 = g_SceneRenderer.EnsureCascadeShadows();
        g_GameCompositeQuad.UpdateDescriptorSet(
            g_GameRenderTarget.GetColorImageView(), g_GameRenderTarget.GetDepthImageView(),
            g_AtmosphereRenderer.IsInitialized() ? g_AtmosphereRenderer.GetSkyImageView() : VK_NULL_HANDLE,
            g_AtmosphereRenderer.IsInitialized() ? g_AtmosphereRenderer.GetSkySampler() : VK_NULL_HANDLE,
            g_GameRenderTarget.GetColorImageView(1), g_GameRenderTarget.GetColorImageView(2),
            (g_TexturePool->GetTexture("end_sky")) ? g_TexturePool->GetTexture("end_sky")->imageView : VK_NULL_HANDLE,
            g_AtmosphereRenderer.IsInitialized() ? g_AtmosphereRenderer.GetTransmittanceView() : VK_NULL_HANDLE, g_AtmosphereRenderer.IsInitialized() ? g_AtmosphereRenderer.GetScatteringView() : VK_NULL_HANDLE,
            (UseAtmosphereEnvironment() ? g_AtmosphereRenderer.GetSkyCubeView() : (g_TexturePool->GetEnvironmentMap() ? g_TexturePool->GetEnvironmentMap()->imageView : VK_NULL_HANDLE)),
            g_TexturePool->GetEnvironmentSampler(),
            (g_TexturePool->GetEnvironmentIrradiance()) ? g_TexturePool->GetEnvironmentIrradiance()->imageView : VK_NULL_HANDLE,
            g_TexturePool->GetEnvironmentSampler(),
            GetShIrradianceBuffer(), UpdatePointLightBuffer(), GetGameClusterGridBuffer(),
            (g_SceneRenderer.EnsurePointShadows() && g_SceneRenderer.EnsurePointShadows()->IsInitialized()) ? g_SceneRenderer.EnsurePointShadows()->GetCubeArrayView() : VK_NULL_HANDLE,
            (csmGame0 && csmGame0->IsInitialized()) ? csmGame0->GetArrayView(0) : VK_NULL_HANDLE,
            g_TexturePool->GetSamplerByType(SamplerType::ShadowCompare),
            (csmGame0 && csmGame0->IsInitialized()) ? csmGame0->GetCascadeBuffer(0, (int)g_MainWindowData.FrameIndex) : VK_NULL_HANDLE,
            EnvironmentBrdfView(),
            EnvironmentBrdfSampler(),
            g_AtmosphereRenderer.IsInitialized() ? g_AtmosphereRenderer.GetCloudImageView() : VK_NULL_HANDLE,
            g_AtmosphereRenderer.IsInitialized() ? g_AtmosphereRenderer.GetCloudSampler() : VK_NULL_HANDLE);

        // 物理天空（大气渲染）：合成 pass 前生成 skyRT（compute dispatch LUT + pano→cube IBL）
        if (renderGameplayScene && g_SkyboxRenderer.IsEnabled() && g_AtmosphereEnabled && g_AtmosphereRenderer.IsInitialized()) {
            Core::VulkanGpuScope gpuTiming(commandBuffer, "mobile.atmosphere");
            g_AtmosphereRenderer.RenderCloudRT(
                commandBuffer, sunDir, glm::vec3(glm::inverse(view)[3]),
                g_SceneRenderer.GetRenderWorld());
            g_AtmosphereRenderer.RenderSkyRT(
                commandBuffer, sunDir, glm::vec3(glm::inverse(view)[3]));
            g_AtmosphereRenderer.RenderSkyCubeRT(
                commandBuffer, sunDir, glm::vec3(glm::inverse(view)[3]));
        }

        // History must capture the jitter actually used by this geometry pass.
        g_CurrentTAAJitter = ComputeRasterJitter(g_SwapChain, g_TAAJitterFrameGame, g_GameRenderTarget);
        const glm::mat4 sampleProj = RasterSampleProjection(g_SwapChain, proj);
        if (renderGameplayScene) {
            g_SceneRenderer.GetTerrainRenderer().RecordTerrainGpuCull(commandBuffer, view, proj, 0);
    g_SceneRenderer.RecordVoxelGpuCull(commandBuffer, g_GameRenderTarget.GetWidth(), g_GameRenderTarget.GetHeight(), view, proj, 1);
        }

        // 必须先设置同一帧的 CSM UBO 槽，再由 RenderCascadeShadowMaps 更新级联矩阵并完成 depth→shader-read barrier。
        if (renderGameplayScene && csmGame0 && csmGame0->IsInitialized()) {
            Core::VulkanGpuScope gpuTiming(commandBuffer, "mobile.shadows");
            csmGame0->SetFrameIndex((int)g_MainWindowData.FrameIndex);
            // 叶片级草剔除 dispatch（render pass 外；段 0 = 移动端游戏相机）。
            g_SceneRenderer.GetTerrainRenderer().RecordGrassBladeCull(commandBuffer, view, proj, 0);
            g_SceneRenderer.RenderCascadeShadowMaps(commandBuffer, 0, view, proj, sunDir);
            static int s_mobileCsmDiag = 0;
            if (s_mobileCsmDiag < 3) {
                s_mobileCsmDiag++;
                LOGI("[CSM-DIAG] android render=1 slot=0 frame=%u arrayView=%p ubo=%p",
                    g_MainWindowData.FrameIndex, (void*)csmGame0->GetArrayView(0),
                    (void*)csmGame0->GetCascadeBuffer(0, (int)g_MainWindowData.FrameIndex));
            }
        } else if (renderGameplayScene) {
            static bool s_mobileCsmUnavailableLogged = false;
            if (!s_mobileCsmUnavailableLogged) {
                s_mobileCsmUnavailableLogged = true;
                LOGE("[CSM-DIAG] android renderer unavailable; CSM sampling remains inactive");
            }
        }

        // 几何 render pass（单 subpass）：GameRT 写 G-Buffer（4 颜色附件 + depth）
        // 跳过 z-prepass——几何 subpass 自身做深度测试，正确性不受影响（Adreno 多 subpass 的 vkCreateRenderPass 即崩）
        {
            Core::VulkanGpuScope gpuTiming(commandBuffer, "mobile.geometry");
            g_GameRenderTarget.BeginRender(commandBuffer);
            RenderGameContent(commandBuffer, view, proj, false, renderGameplayScene);
            if (renderGameplayScene) RenderPmxMaterials(g_SceneRenderer,commandBuffer,g_GameRenderTarget.GetRenderPass(),
                g_GameRenderTarget.GetWidth(),g_GameRenderTarget.GetHeight(),view,proj,
                sunDir,lightColor*lightIntensity,g_CurrentTAAJitter,1);
            g_GameRenderTarget.EndRender(commandBuffer);
            GenerateGameHiZ(commandBuffer, proj * view);
        }
        // 水面目标 RT（独立 pass）：水面已移出 G-buffer（deferred water compositing）。
        if (renderGameplayScene && !g_ShowTriangleDebug && g_SwapChain.UsesInput("watertarget")) {
            const glm::mat4 sampleProjView = sampleProj * view;
            g_SceneRenderer.RenderWaterTargets(commandBuffer,
                static_cast<uint32_t>(g_GameRenderTarget.GetWidth()),
                static_cast<uint32_t>(g_GameRenderTarget.GetHeight()),
                sampleProjView, sampleProjView, glm::vec3(glm::inverse(view)[3]), 1);
        }

        // 分离合成通道（独立单 subpass render pass）：全屏四边形 texture 采样 G-Buffer → 光照 → composite
        {
            Core::VulkanGpuScope gpuTiming(commandBuffer, "mobile.native_lighting");
            g_GameRenderTarget.BeginCompositeRender(commandBuffer);
            // A project may supply all deferred lighting itself. The clear and
            // layout transitions remain valid for forward/particle consumers.
            if (g_ShowTriangleDebug || g_SwapChain.NeedsNativeLighting())
            g_GameCompositeQuad.Render(commandBuffer, g_GameRenderTarget.GetWidth(), g_GameRenderTarget.GetHeight(),
                glm::inverse(sampleProj * view), glm::vec3(glm::inverse(view)[3]), sunDir, sampleProj, view, glm::vec4(lightColor * lightIntensity, 1.0f));
            g_GameRenderTarget.EndCompositeRender(commandBuffer);
        }
        // PMX owns alpha/depth in the same dedicated forward pass as desktop.
        if (renderGameplayScene) {
            g_GameRenderTarget.BeginParticleRender(commandBuffer);
            RenderPmxScene(g_SceneRenderer, commandBuffer, g_GameRenderTarget.GetParticleRenderPass(),
                g_GameRenderTarget.GetWidth(), g_GameRenderTarget.GetHeight(),
                view, proj, sunDir, lightColor * lightIntensity, g_CurrentTAAJitter, 1);
            RenderParticlePass(commandBuffer, g_GameRenderTarget.GetWidth(),
                g_GameRenderTarget.GetHeight(), g_GameRenderTarget.GetParticleRenderPass(),
                0, view, proj, glm::vec3(glm::inverse(view)[3]), g_CurrentTAAJitter);
            g_GameRenderTarget.EndParticleRender(commandBuffer);
        }
        // 完整移动端后处理链：composite → TAA → bloom → tonemap → FXAA → swapchain。
        // Transition the lit scene color for sampling by the chain.
        CompositeToFinalBarrier(commandBuffer, g_GameRenderTarget.GetCompositeImage());
        const bool mobileGtaoEnabled = g_SwapChain.IsPassEnabled("gtao");
        const bool mobileTaaEnabled = !g_ShowTriangleDebug && g_SwapChain.IsPassEnabled("taa");
        const bool mobileCloudEnabled = g_SwapChain.IsPassEnabled("cloud_view");
        const uint32_t mobileAOHistoryW = std::max(1u, g_SwapChain.GetWorkingWidth() / 2);
        const uint32_t mobileAOHistoryH = std::max(1u, g_SwapChain.GetWorkingHeight() / 2);
        bool mobileCloudHistoryValid = false;
        glm::vec3 mobileCloudWindOffset(0.0f);
        glm::vec3 mobileCloudHighWindOffset(0.0f);
        if (mobileGtaoEnabled) {
            // gtao 是移动链中的半分辨率 pass；历史尺寸必须与其输出附件一致。
            EnsureAOHistoryTexture(false, mobileAOHistoryW, mobileAOHistoryH);
            PrepareAOHistoryForRead(commandBuffer, g_GameAOHistory, g_GameAOHistoryNeedsClear);
        }
        if (mobileCloudEnabled) {
            EnsureCloudHistoryTexture(false, mobileAOHistoryW, mobileAOHistoryH);
            mobileCloudHistoryValid = !g_GameCloudHistoryNeedsClear;
            PrepareCloudHistoryForRead(commandBuffer, g_GameCloudHistory, g_GameCloudHistoryNeedsClear);
        }
        {
            PostProcessChain::ExternalInputs ext;
            ext.pushData.frameInfo = PrepareGameTaaHistory(commandBuffer, g_SwapChain, view, proj);
            ext.compositeImage = g_GameRenderTarget.GetCompositeImage();
    ext.compositeView = g_GameRenderTarget.GetCompositeImageView();
            ext.depthView = g_GameRenderTarget.GetDepthImageView();
            ext.gbufferView = g_GameRenderTarget.GetColorImageView(0);
            ext.gbuffer1View = g_GameRenderTarget.GetColorImageView(1);
            ext.gbuffer2View = g_GameRenderTarget.GetColorImageView(2);
            ext.gbufferMotionView = g_GameRenderTarget.GetColorImageView(3);
            ext.gbufferMotionImage = g_GameRenderTarget.GetColorImage(3);
            ext.rasterJitter = g_CurrentTAAJitter;
            ext.skyView = g_AtmosphereRenderer.IsInitialized() ? g_AtmosphereRenderer.GetSkyImageView() : VK_NULL_HANDLE;
            ext.skySampler = g_AtmosphereRenderer.IsInitialized() ? g_AtmosphereRenderer.GetSkySampler() : VK_NULL_HANDLE;
            FillSkyCubeIntoPostProcess(ext);
            ext.cloudView = g_AtmosphereRenderer.IsInitialized() ? g_AtmosphereRenderer.GetCloudImageView() : VK_NULL_HANDLE;
            ext.cloudSampler = g_AtmosphereRenderer.IsInitialized() ? g_AtmosphereRenderer.GetCloudSampler() : VK_NULL_HANDLE;
            ext.waterTargetView = g_SceneRenderer.GetWaterTargetView(1);
            ext.sceneProbeView = g_SceneRenderer.GetReflectionProbeView();
            ext.sceneProbeSampler = g_SceneRenderer.GetReflectionProbeSampler();
            FillAtmosphereTransmittanceIntoExt(ext);
            // Android 的 GTAO/TAA 历史与运动矢量由当前 GameRT/常驻纹理提供；其他未启用的时序 pass 保持空句柄。
            ext.historyView = mobileGtaoEnabled ? g_GameAOHistoryView : VK_NULL_HANDLE;
            ext.historySampler = mobileGtaoEnabled ? g_AOHistorySampler : VK_NULL_HANDLE;
            ext.ssgiHistoryView = VK_NULL_HANDLE; ext.ssgiHistorySampler = VK_NULL_HANDLE;
            ext.cloudHistoryView = mobileCloudEnabled ? g_GameCloudHistoryView : VK_NULL_HANDLE;
            ext.cloudHistorySampler = mobileCloudEnabled ? g_CloudHistorySampler : VK_NULL_HANDLE;
            ext.taaHistoryView = mobileTaaEnabled ? g_GameTAAHistoryView : VK_NULL_HANDLE;
            ext.taaHistorySampler = mobileTaaEnabled ? g_TAAHistorySampler : VK_NULL_HANDLE;
            ext.cmaaWeightView = VK_NULL_HANDLE; ext.cmaaWeightSampler = VK_NULL_HANDLE;
            ext.cameraUBO.cameraPos = glm::vec4(glm::vec3(glm::inverse(view)[3]), 1.0f);
            ext.cameraUBO.proj = proj;
            ext.cameraUBO.view = view;
            ext.cameraUBO.prevViewProj = s_PrevViewProj;
            ext.cameraUBO.invProj = glm::inverse(proj);
            ext.cameraUBO.invView = glm::inverse(view);
            ext.cameraUBO.cloudPrevViewProj = s_PrevCloudViewProjGame;
            // GTAO 的 CSM descriptor 与主合成共用本帧已完成 barrier 的阴影图；恢复体积光的 CSM 遮挡采样。
            FillCsmIntoUExt(ext, csmGame0, 0, g_TexturePool->GetSamplerByType(SamplerType::ShadowCompare));
            FillCloudSettings(g_SceneRenderer.GetRenderWorld(), ext.cameraUBO);
            ext.cameraUBO.cloudPrevWindOffsetKm = glm::vec4(s_PrevCloudWindOffsetGame, 0.0f);
            ext.cameraUBO.cloudHighPrevWindOffsetKm = glm::vec4(s_PrevCloudHighWindOffsetGame, 0.0f);
            ext.cameraUBO.cloudNoiseOffsetKm.w = mobileCloudHistoryValid ? 1.0f : 0.0f;
            mobileCloudWindOffset = glm::vec3(ext.cameraUBO.cloudWindOffsetKm);
            mobileCloudHighWindOffset = glm::vec3(ext.cameraUBO.cloudHighWindOffsetKm);
            static int s_mobileGtaoDiag = 0;
            if (mobileGtaoEnabled && s_mobileGtaoDiag < 3) {
                s_mobileGtaoDiag++;
                LOGI("[GTAO-DIAG] enabled=%d historyView=%p historySampler=%p csmView=%p csmEnabled=1",
                    mobileGtaoEnabled ? 1 : 0, (void*)ext.historyView, (void*)ext.historySampler,
                    (void*)ext.csmShadowView);
            }
            ext.pushData.sunDir = glm::vec4(sunDir, kSceneExposure);   // .w = 场景曝光（gtao_apply / cloud_view 读取）
            ext.pushData.lightColor = glm::vec4(lightColor * lightIntensity, GetCausticsWaveTimeSeconds());
            SetCameraWaterlineState(ext);
            g_SwapChain.Execute(commandBuffer, wd->Width, wd->Height, ext, g_CompositeFramebuffers[wd->FrameIndex]);
            if (mobileGtaoEnabled) {
                CopyAOHistory(commandBuffer, g_SwapChain.GetPassOutputImage("gtao"), g_GameAOHistory,
                    mobileAOHistoryW, mobileAOHistoryH);
            }
            if (mobileCloudEnabled) {
                CopyCloudHistory(commandBuffer, g_SwapChain.GetPassOutputImage("cloud_view"),
                                 g_GameCloudHistory, mobileAOHistoryW, mobileAOHistoryH);
            }
        }
        // 链末 tonemap/FXAA 后叠加移动端 UI，不改变后处理结果。
        RenderUIOverlay(commandBuffer, wd->Width, wd->Height, g_CompositeUIPass, g_CompositeFramebuffers[wd->FrameIndex], true,
            nullptr, nullptr, &view, &proj);
        s_PrevViewProj = proj * view;
        s_PrevCloudViewProjGame = proj * view;
        s_PrevCloudWindOffsetGame = mobileCloudWindOffset;
        s_PrevCloudHighWindOffsetGame = mobileCloudHighWindOffset;
        return;
    }
#endif
    const bool useSwapChainOutput = (g_RunMode == RunMode::Game) || !g_EditorActive;
    const auto& outputChain = useSwapChainOutput ? g_SwapChain : g_GameChain;
    g_CurrentTAAJitter = ComputeRasterJitter(outputChain, g_TAAJitterFrameGame, g_GameRenderTarget);
    const glm::mat4 sampleProj = RasterSampleProjection(outputChain, proj);


    VkViewport viewport = {};
    viewport.x = 0.0f; viewport.y = 0.0f;
    viewport.width = (float)wd->Width; viewport.height = (float)wd->Height;
    viewport.minDepth = 0.0f; viewport.maxDepth = 1.0f;
    vkCmdSetViewport(commandBuffer, 0, 1, &viewport);
    VkRect2D scissor = {};
    scissor.offset = {0, 0};
    scissor.extent = {(uint32_t)wd->Width, (uint32_t)wd->Height};
    vkCmdSetScissor(commandBuffer, 0, 1, &scissor);

    // 物理天空：全景天空图（独立 render pass，在合并 render pass 前；天空图可被 SSR fallback 采样）
    g_SkyboxRenderer.SyncFromRenderWorld(g_SceneRenderer.GetRenderWorld());
    bool usePhysicalSky = false;
    glm::vec3 lightDir, lightColor(1.0f, 0.96f, 0.89f); float lightIntensity = 1.0f;
    glm::vec3 sunDir = g_AtmosphereRenderer.GetSunDirection();
    if (GetSceneDirectionalLight(g_SceneRenderer.GetRenderWorld(), lightDir, lightColor, lightIntensity)) sunDir = lightDir;
    if (renderGameplayScene && g_SkyboxRenderer.IsEnabled() && g_AtmosphereEnabled && g_AtmosphereRenderer.IsInitialized()) {
        usePhysicalSky = true;
        const Core::VulkanGpuProfiler::ScopeId gameSkyScope =
            Core::g_VulkanGpuProfiler.BeginScope(commandBuffer, "game_atmosphere_sky");
        g_AtmosphereRenderer.RenderCloudRT(
            commandBuffer, sunDir, glm::vec3(glm::inverse(view)[3]),
            g_SceneRenderer.GetRenderWorld());   // 云 RT 随相机/风场实时变化
        g_AtmosphereRenderer.RenderSkyRT(
            commandBuffer, sunDir, glm::vec3(glm::inverse(view)[3]),
            glm::vec4(lightColor * lightIntensity, 1.0f));
        g_AtmosphereRenderer.RenderSkyCubeRT(
            commandBuffer, sunDir, glm::vec3(glm::inverse(view)[3]),
            glm::vec4(lightColor * lightIntensity, 1.0f));
        Core::g_VulkanGpuProfiler.EndScope(commandBuffer, gameSkyScope);
    }
    if (renderGameplayScene) {
        const Core::VulkanGpuProfiler::ScopeId gameCullScope =
            Core::g_VulkanGpuProfiler.BeginScope(commandBuffer, "game_light_cull");
        DispatchGameClusterCull(commandBuffer, view, proj,
                            (float)g_GameRenderTarget.GetWidth(), (float)g_GameRenderTarget.GetHeight());
        Core::g_VulkanGpuProfiler.EndScope(commandBuffer, gameCullScope);
    }

    // 资源/描述符可继续复用，但只有主游戏相机存在时才录制 CSM。
    CascadeShadowRenderer* csmGame0 = g_SceneRenderer.EnsureCascadeShadows();
    g_GameCompositeQuad.UpdateDescriptorSet(g_GameRenderTarget.GetColorImageView(), g_GameRenderTarget.GetDepthImageView(), g_AtmosphereRenderer.IsInitialized() ? g_AtmosphereRenderer.GetSkyImageView() : VK_NULL_HANDLE, g_AtmosphereRenderer.IsInitialized() ? g_AtmosphereRenderer.GetSkySampler() : VK_NULL_HANDLE, g_GameRenderTarget.GetColorImageView(1), g_GameRenderTarget.GetColorImageView(2), (g_TexturePool->GetTexture("end_sky")) ? g_TexturePool->GetTexture("end_sky")->imageView : VK_NULL_HANDLE, g_AtmosphereRenderer.IsInitialized() ? g_AtmosphereRenderer.GetTransmittanceView() : VK_NULL_HANDLE, g_AtmosphereRenderer.IsInitialized() ? g_AtmosphereRenderer.GetScatteringView() : VK_NULL_HANDLE, (UseAtmosphereEnvironment() ? g_AtmosphereRenderer.GetSkyCubeView() : (g_TexturePool->GetEnvironmentMap() ? g_TexturePool->GetEnvironmentMap()->imageView : VK_NULL_HANDLE)), g_TexturePool->GetEnvironmentSampler(), (g_TexturePool->GetEnvironmentIrradiance()) ? g_TexturePool->GetEnvironmentIrradiance()->imageView : VK_NULL_HANDLE, g_TexturePool->GetEnvironmentSampler(), GetShIrradianceBuffer(), UpdatePointLightBuffer(), GetGameClusterGridBuffer(),
        (g_SceneRenderer.EnsurePointShadows() && g_SceneRenderer.EnsurePointShadows()->IsInitialized()) ? g_SceneRenderer.EnsurePointShadows()->GetCubeArrayView() : VK_NULL_HANDLE,
        (csmGame0 && csmGame0->IsInitialized()) ? csmGame0->GetArrayView(0) : VK_NULL_HANDLE,
         g_TexturePool->GetSamplerByType(SamplerType::ShadowCompare),
         (csmGame0 && csmGame0->IsInitialized()) ? csmGame0->GetCascadeBuffer(0, (int)g_MainWindowData.FrameIndex) : VK_NULL_HANDLE,
         EnvironmentBrdfView(),
         EnvironmentBrdfSampler(),
         g_AtmosphereRenderer.IsInitialized() ? g_AtmosphereRenderer.GetCloudImageView() : VK_NULL_HANDLE,
         g_AtmosphereRenderer.IsInitialized() ? g_AtmosphereRenderer.GetCloudSampler() : VK_NULL_HANDLE);
    if (renderGameplayScene) {
        g_SceneRenderer.GetTerrainRenderer().RecordTerrainGpuCull(commandBuffer, view, proj, 0);
    g_SceneRenderer.RecordVoxelGpuCull(commandBuffer, g_GameRenderTarget.GetWidth(), g_GameRenderTarget.GetHeight(), view, proj, 1);
    }
    if (renderGameplayScene && csmGame0 && csmGame0->IsInitialized()) {
        csmGame0->SetFrameIndex((int)g_MainWindowData.FrameIndex);   // per-frame UBO 双缓冲（帧竞争修复）
        const Core::VulkanGpuProfiler::ScopeId gameCascadeShadowScope =
            Core::g_VulkanGpuProfiler.BeginScope(commandBuffer, "game_cascade_shadows");
        // 叶片级草剔除 dispatch（render pass 外；段 0 = 游戏相机）。
        g_SceneRenderer.GetTerrainRenderer().RecordGrassBladeCull(commandBuffer, view, proj, 0);
        g_SceneRenderer.RenderCascadeShadowMaps(commandBuffer, 0, view, proj, sunDir);
        Core::g_VulkanGpuProfiler.EndScope(commandBuffer, gameCascadeShadowScope);
    }

    // GameRT geometry RenderPass（与编辑器 GameView 同一路径）——几何/2D/UI → G-Buffer
    const Core::VulkanGpuProfiler::ScopeId gameGeometryScope =
        Core::g_VulkanGpuProfiler.BeginScope(commandBuffer, "game_geometry");
    {
        Core::VulkanGpuScope geometryTiming(commandBuffer, "raster.gbuffer_geometry");
        g_GameRenderTarget.BeginRender(commandBuffer);
        if (renderGameplayScene && g_EnableZPrepass && !g_GameRenderTarget.UsesSeparateComposite()) {
            g_SceneRenderer.RenderDepthPrepass(commandBuffer, g_GameRenderTarget.GetWidth(), g_GameRenderTarget.GetHeight(), view, proj);
        }
        RenderGameContent(commandBuffer, view, proj, usePhysicalSky, renderGameplayScene);
        if (renderGameplayScene) RenderPmxMaterials(g_SceneRenderer,commandBuffer,g_GameRenderTarget.GetRenderPass(),
            g_GameRenderTarget.GetWidth(),g_GameRenderTarget.GetHeight(),view,proj,
            sunDir,lightColor*lightIntensity,g_CurrentTAAJitter,1);
        g_GameRenderTarget.EndRender(commandBuffer);
    }

    {
        Core::VulkanGpuScope lightingTiming(commandBuffer, "raster.lighting");
        g_GameRenderTarget.BeginCompositeRender(commandBuffer);
        if (g_ShowTriangleDebug || ((g_RunMode == RunMode::Game) || !g_EditorActive ? g_SwapChain : g_GameChain).NeedsNativeLighting())
        g_GameCompositeQuad.Render(commandBuffer, g_GameRenderTarget.GetWidth(), g_GameRenderTarget.GetHeight(),
            glm::inverse(sampleProj * view), glm::vec3(glm::inverse(view)[3]), sunDir, sampleProj, view,
            glm::vec4(lightColor * lightIntensity, 1.0f));
        g_GameRenderTarget.EndCompositeRender(commandBuffer);
    }
    GenerateGameHiZ(commandBuffer, proj * view);
    Core::g_VulkanGpuProfiler.EndScope(commandBuffer, gameGeometryScope);
    if (renderGameplayScene && !g_ShowTriangleDebug && outputChain.UsesInput("watertarget")) {
        const glm::mat4 sampleProjView = sampleProj * view;
        g_SceneRenderer.RenderWaterTargets(commandBuffer,
            static_cast<uint32_t>(g_GameRenderTarget.GetWidth()),
            static_cast<uint32_t>(g_GameRenderTarget.GetHeight()),
            sampleProjView, sampleProjView, glm::vec3(glm::inverse(view)[3]), 1);
    }
    // 独立透明前向粒子 pass：在后处理前读取深度并写入 HDR composite。
    if (renderGameplayScene && HasForwardRenderWork()) {
        const Core::VulkanGpuProfiler::ScopeId gameParticleScope =
            Core::g_VulkanGpuProfiler.BeginScope(commandBuffer, "game_particles");
        g_GameRenderTarget.BeginParticleRender(commandBuffer);
        RenderPmxScene(g_SceneRenderer, commandBuffer, g_GameRenderTarget.GetParticleRenderPass(),
            g_GameRenderTarget.GetWidth(), g_GameRenderTarget.GetHeight(),
            view, proj, sunDir, lightColor * lightIntensity, g_CurrentTAAJitter, 1);
        RenderParticlePass(commandBuffer, g_GameRenderTarget.GetWidth(),
            g_GameRenderTarget.GetHeight(), g_GameRenderTarget.GetParticleRenderPass(),
            0, view, proj, glm::vec3(glm::inverse(view)[3]), g_CurrentTAAJitter);
        g_GameRenderTarget.EndParticleRender(commandBuffer);
        Core::g_VulkanGpuProfiler.EndScope(commandBuffer, gameParticleScope);
    }

    // 后处理链（配置驱动）：GameRT composite → 链逐 pass → swapchain（游戏模式主输出）。
    // GameRT 仍然承载 G-Buffer/合成附件；游戏模式直接执行 SwapChain，避免
    // 再写一套 GameRT 最终附件后由 ImGui 全屏采样，控制面板只作为 UI 叠加。
    const Core::VulkanGpuProfiler::ScopeId gamePostProcessScope =
        Core::g_VulkanGpuProfiler.BeginScope(commandBuffer, "raster.post_process",
                                            VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
    CompositeToFinalBarrier(commandBuffer, g_GameRenderTarget.GetCompositeImage());
    // RenderGameComposite 当前只从 RunMode::Game 进入。保留 g_EditorActive
    // 的兼容分支，避免将来被其他调用方复用时错误选择输出链。
    // Desktop 的 SwapChain 链也以 GameRT 为工作尺寸构建；只有末 pass 写入窗口。
    // AO/云历史必须跟随链内 half-resolution 附件，而不是跟随窗口高度。
    const uint32_t activeWidth = g_GameRenderTarget.GetWidth();
    const uint32_t activeHeight = g_GameRenderTarget.GetHeight();
    const uint32_t activeHistoryW = std::max(1u, activeWidth / 2);
    const uint32_t activeHistoryH = std::max(1u, activeHeight / 2);
    const bool activeGtaoEnabled = useSwapChainOutput
        ? g_SwapChain.IsPassEnabled("gtao")
        : g_GameChain.IsPassEnabled("gtao");
    const bool activeSsgiEnabled = useSwapChainOutput
        ? g_SwapChain.IsPassEnabled("ssgi")
        : g_GameChain.IsPassEnabled("ssgi");
    const bool activeCloudEnabled = useSwapChainOutput
        ? g_SwapChain.IsPassEnabled("cloud_view")
        : g_GameChain.IsPassEnabled("cloud_view");
    const bool activeTaaEnabled = useSwapChainOutput
        ? g_SwapChain.IsPassEnabled("taa")
        : g_GameChain.IsPassEnabled("taa");
    bool activeCloudHistoryValid = false;
    if (activeGtaoEnabled) {
        EnsureAOHistoryTexture(false, activeHistoryW, activeHistoryH);
        PrepareAOHistoryForRead(commandBuffer, g_GameAOHistory, g_GameAOHistoryNeedsClear);
    }
    if (activeSsgiEnabled) {
        EnsureSSGIHistoryTexture(false, activeHistoryW, activeHistoryH);
        PrepareSSGIHistoryForRead(commandBuffer, g_GameSSGIHistory, g_GameSSGIHistoryNeedsClear);
    }
    if (activeCloudEnabled) {
        EnsureCloudHistoryTexture(false, activeHistoryW, activeHistoryH);
        activeCloudHistoryValid = !g_GameCloudHistoryNeedsClear;
        PrepareCloudHistoryForRead(commandBuffer, g_GameCloudHistory, g_GameCloudHistoryNeedsClear);
    }

    PostProcessChain::ExternalInputs ext;
    ext.pushData.frameInfo = PrepareGameTaaHistory(commandBuffer, outputChain, view, proj);
    ext.compositeImage = g_GameRenderTarget.GetCompositeImage();
    ext.compositeView = g_GameRenderTarget.GetCompositeImageView();
    ext.depthView = g_GameRenderTarget.GetDepthImageView();
    ext.gbuffer1View = g_GameRenderTarget.GetColorImageView(1);
    ext.gbuffer2View = g_GameRenderTarget.GetColorImageView(2);
    ext.gbufferView = g_GameRenderTarget.GetColorImageView(0);   // gbuffer0（gtao_apply 重建 emissive 用 albedo）
    ext.skyView = g_AtmosphereRenderer.GetSkyImageView();   // skyrt（gtao_apply 雾色）
    ext.skySampler = g_AtmosphereRenderer.GetSkySampler();
    FillSkyCubeIntoPostProcess(ext);
    ext.cloudView = g_AtmosphereRenderer.IsInitialized() ? g_AtmosphereRenderer.GetCloudImageView() : VK_NULL_HANDLE;
    ext.cloudSampler = g_AtmosphereRenderer.IsInitialized() ? g_AtmosphereRenderer.GetCloudSampler() : VK_NULL_HANDLE;
    ext.waterTargetView = g_SceneRenderer.GetWaterTargetView(1);   // watertarget（water_composite 双深度合成）
    ext.sceneProbeView = g_SceneRenderer.GetReflectionProbeView();
    ext.sceneProbeSampler = g_SceneRenderer.GetReflectionProbeSampler();
    FillAtmosphereTransmittanceIntoExt(ext);
    ext.historyView = g_GameAOHistoryView;   // 时序 GTAO 历史
    ext.historySampler = g_AOHistorySampler;
    ext.ssgiHistoryView = g_GameSSGIHistoryView;
    ext.ssgiHistorySampler = g_SSGIHistorySampler;
    ext.cloudHistoryView = g_GameCloudHistoryView;
    ext.cloudHistorySampler = g_CloudHistorySampler;
    ext.taaHistoryView = activeTaaEnabled ? g_GameTAAHistoryView : VK_NULL_HANDLE;
    ext.gbufferMotionView = g_GameRenderTarget.GetColorImageView(3);   // TAA depth-guided：运动向量附件
    ext.gbufferMotionImage = g_GameRenderTarget.GetColorImage(3);
    ext.rasterJitter = g_CurrentTAAJitter;
    ext.taaHistorySampler = g_TAAHistorySampler;
    {
        ext.cmaaWeightView = g_GameCMAA2.GetWeightView();
        ext.cmaaWeightSampler = g_GameCMAA2.GetWeightSampler();
    }
    ext.cameraUBO.cameraPos = glm::vec4(glm::vec3(glm::inverse(view)[3]), 1.0f);
    ext.cameraUBO.proj = proj;
    ext.cameraUBO.view = view;
    ext.cameraUBO.prevViewProj = s_PrevViewProj;
    ext.cameraUBO.invProj = glm::inverse(proj);
    ext.cameraUBO.invView = glm::inverse(view);
    ext.cameraUBO.cloudPrevViewProj = s_PrevCloudViewProjGame;
    FillCsmIntoUExt(ext, csmGame0, 0, g_TexturePool->GetSamplerByType(SamplerType::ShadowCompare));
    FillCloudSettings(g_SceneRenderer.GetRenderWorld(), ext.cameraUBO);
    ext.cameraUBO.cloudPrevWindOffsetKm = glm::vec4(s_PrevCloudWindOffsetGame, 0.0f);
    ext.cameraUBO.cloudHighPrevWindOffsetKm = glm::vec4(s_PrevCloudHighWindOffsetGame, 0.0f);
    ext.cameraUBO.cloudNoiseOffsetKm.w = activeCloudHistoryValid ? 1.0f : 0.0f;
    ext.pushData.sunDir = glm::vec4(sunDir, kSceneExposure);   // .w = 场景曝光（gtao_apply / cloud_view 读取）
    ext.pushData.lightColor = glm::vec4(lightColor * lightIntensity, GetCausticsWaveTimeSeconds());
    SetCameraWaterlineState(ext);
    if (!useSwapChainOutput) {
        g_GameChain.Execute(commandBuffer, g_GameRenderTarget.GetWidth(), g_GameRenderTarget.GetHeight(),
            ext, g_GameRenderTarget.GetFinalFramebuffer());
        if (activeGtaoEnabled) {
            CopyAOHistory(commandBuffer, g_GameChain.GetPassOutputImage("gtao"), g_GameAOHistory,
                activeHistoryW, activeHistoryH);
        }
        if (activeSsgiEnabled) {
            CopySSGIHistory(commandBuffer, g_GameChain.GetPassOutputImage("ssgi"), g_GameSSGIHistory,
                activeHistoryW, activeHistoryH);
        }
        if (activeCloudEnabled) {
            CopyCloudHistory(commandBuffer, g_GameChain.GetPassOutputImage("cloud_view"),
                             g_GameCloudHistory, activeHistoryW, activeHistoryH);
        }
        Core::g_VulkanGpuProfiler.EndScope(commandBuffer, gamePostProcessScope);
        // 兼容非游戏模式复用：GameRT 最终附件上的游戏 UI。
        const Core::VulkanGpuProfiler::ScopeId gameUiScope =
            Core::g_VulkanGpuProfiler.BeginScope(commandBuffer, "game_ui_overlay");
        RenderUIOverlay(commandBuffer, g_GameRenderTarget.GetWidth(), g_GameRenderTarget.GetHeight(),
            g_GameRenderTarget.GetDisplayUIRenderPass(), g_GameRenderTarget.GetFinalFramebuffer(), false,
            nullptr, nullptr, &view, &proj);
        Core::g_VulkanGpuProfiler.EndScope(commandBuffer, gameUiScope);
    }
    if (useSwapChainOutput) {
        g_SwapChain.Execute(commandBuffer, wd->Width, wd->Height, ext, g_CompositeFramebuffers[wd->FrameIndex]);
        if (activeGtaoEnabled) {
            CopyAOHistory(commandBuffer, g_SwapChain.GetPassOutputImage("gtao"), g_GameAOHistory,
                activeHistoryW, activeHistoryH);
        }
        if (activeSsgiEnabled) {
            CopySSGIHistory(commandBuffer, g_SwapChain.GetPassOutputImage("ssgi"), g_GameSSGIHistory,
                activeHistoryW, activeHistoryH);
        }
        if (activeCloudEnabled) {
            CopyCloudHistory(commandBuffer, g_SwapChain.GetPassOutputImage("cloud_view"),
                             g_GameCloudHistory, activeHistoryW, activeHistoryH);
        }
        Core::g_VulkanGpuProfiler.EndScope(commandBuffer, gamePostProcessScope);
    }
    // 游戏模式的 UI 直接叠加到 swapchain；控制面板的 ImGui pass 随后以 LOAD 方式继续叠加。
    if (useSwapChainOutput) {
        const Core::VulkanGpuProfiler::ScopeId gameUiScope =
            Core::g_VulkanGpuProfiler.BeginScope(commandBuffer, "game_ui_overlay");
        RenderUIOverlay(commandBuffer, wd->Width, wd->Height, g_CompositeUIPass, g_CompositeFramebuffers[wd->FrameIndex], true,
            nullptr, nullptr, &view, &proj);
        Core::g_VulkanGpuProfiler.EndScope(commandBuffer, gameUiScope);
    }

    // GameChain/SwapChain 都在上面完成了本帧的唯一游戏输出。提交同一帧
    // 的 VP 与云风偏移，下一帧的 TAA/GTAO/cloud reprojection 才不会继续
    // 使用编辑器帧或初始化时的旧矩阵。
    const glm::mat4 currentGameViewProj = proj * view;
    s_PrevViewProj = currentGameViewProj;
    s_PrevCloudViewProjGame = currentGameViewProj;
    // 记录本次实际送入云 pass 的位移；下一帧历史重投影会用它补回云的运动。
    s_PrevCloudWindOffsetGame = glm::vec3(ext.cameraUBO.cloudWindOffsetKm);
    s_PrevCloudHighWindOffsetGame = glm::vec3(ext.cameraUBO.cloudHighWindOffsetKm);
}
