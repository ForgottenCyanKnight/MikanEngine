#include "Rendering/SceneEnvironmentPass.h"

#include "AABB.h"
#include "Core/VulkanContext.h"
#include "World/WorldGlobals.h"

#include <array>

void SceneEnvironmentPass::RenderTerrainWater(SceneRenderer& sceneRenderer, RenderFrameContext& context)
{
    // 地形已经在 PrepareFrame 中完成资源/可见 chunk 准备；这里写入 G-buffer，
    // 与模型、体素共享同一个不透明几何 subpass。
    // viewSlot / probeFace 必须传下去：地形相机 UBO 按视图+探针面分段，传默认值
    // 会让探针面绑到主视图 UBO（用主相机矩阵出图，整片地形偏到视锥外）。
    sceneRenderer.m_TerrainRenderer.Render(
        context.commandBuffer,
        context.width,
        context.height,
        context.projView,
        context.prevProjView,
        context.cameraPos,
        context.viewSlot,
        context.probeFace);
    // 水面不再写入 G-buffer/主深度（deferred water compositing）：不透明场景
    // 保持"无水"状态，水底几何与颜色完整保留；水面在几何 pass 结束后由
    // WaterRenderer::RenderTargets 写独立目标 RT，供后处理 water_composite 合成。
}

void SceneEnvironmentPass::RenderVoxelWorld(SceneRenderer& sceneRenderer, RenderFrameContext& context)
{
    // ---- 体素世界渲染（从 OpenGL 版迁移的无限世界）----
    if (!sceneRenderer.m_WorldRenderEnabled ||
        !sceneRenderer.m_WorldRenderer ||
        !sceneRenderer.m_WorldRenderer->IsInitialized() ||
        g_World == nullptr) {
        return;
    }

    // 与 model 渲染一致：世界剔除基于"游戏相机（Main Camera）"的视锥，
    // 这样 SceneView 预览的是游戏相机视野内的世界；无主相机时用渲染相机视锥兜底。
    std::array<Plane, 6> worldFrustum = context.mainCameraFrustumPlanes;
    if (!context.useMainCameraCulling) {
        worldFrustum = AABBUtils::ExtractFrustumPlanes(context.proj * context.view, -10.0f);
    }
    const bool reflectionProbe = context.viewSlot == 2;
    sceneRenderer.m_WorldRenderer->RenderWorld(
        context.commandBuffer,
        context.width,
        context.height,
        context.view,
        context.proj,
        context.cameraPos,
        worldFrustum,
        context.viewSlot,
        context.probeFace,
        reflectionProbe ? nullptr : &context.prevProjView,
        reflectionProbe ? glm::vec2(0.0f) : g_CurrentTAAJitter);
}
