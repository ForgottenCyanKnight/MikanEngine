#pragma once
// Renderer2D.h - 2D 渲染核心（UI 与 2D 玩法共用的图元合批渲染器）
// 设计：所有图元(四边形)收集后按纹理分组合批，纹理切换才 flush，
// 单帧以 1-N 个 draw call 提交；顶点由 CPU 完成节点树变换，shader 只做投影+采样。
// ===== 坐标系约定（与 Canvas2D 一致,勿误用数学 y）=====
// DrawRect/DrawSprite/DrawQuad 的坐标 = 画布坐标:左下原点, y 向下(顶部=0)。
// 原因: 本渲染器用 glm::ortho(GL 约定 y 向上) 但未做 Vulkan NDC y 翻转(proj[1][1]*=-1),
// 实际显示 y 向下。因此"屏幕上方"= y 较小;传入数学 y(向上)会视觉颠倒。
#include "Platform/Export.h"
#include "RendererBase.h"
#include "DrawState2D.h"
#include "ClipStack2D.h"
#include "FrameVertexArena2D.h"
#include "PrimitiveVisibility2D.h"
#include <vulkan/vulkan.h>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_inverse.hpp>
#include <vector>
#include <string>
#include <unordered_map>
#include <memory>

class TexturePool;
enum class SamplerType;

// 顶点格式（pos2 + uv2 + color4 + screenPxRange1，36B）
struct MIKAN_API Vertex2D {
    glm::vec2 pos;
    glm::vec2 uv;
    glm::vec4 color;
    float screenPxRange = 0.0f;  // 距离场过渡带屏幕像素（仅 shaderMode=1 用；位图模式忽略=0）
};

// 单个 2D 图元：四边形（世界/屏幕坐标，已由节点树变换到最终位置，逆时针）
struct MIKAN_API Quad2D {
    glm::vec2 p0, p1, p2, p3;   // 左下/右下/右上/左上
    glm::vec2 uv0, uv1;         // 源 UV（左下/右上）
    glm::vec4 color = glm::vec4(1.0f);
    VkDescriptorSet texture = VK_NULL_HANDLE;  // 纹理描述符（Renderer2D 的布局）
    int layer = 0;              // 渲染层（整数；数字越大越在上层）
    int shaderMode = 0;         // 0=位图/默认, 1=SDF（距离场，用 ui2d_sdf.frag 管线）
    uint32_t clipKey = 0; // Submission-time clip scope; assigned by Renderer2D.
    float screenPxRange = 0.0f; // 距离场过渡带屏幕像素（shaderMode=1；SDF≈2.67×缩放, MSDF=2×缩放）
};

// shaderMode 常量（inline constexpr：编译期常量，C++17 单一定义，无需 dllimport——
// 带 MIKAN_API(dllimport) 的 constexpr 定义会触发 MSVC C2491）
inline constexpr int SHADER_MODE_BITMAP = 0;
inline constexpr int SHADER_MODE_SDF = 1;
inline constexpr int SHADER_MODE_MASK = 4;
inline constexpr int SHADER_MODE_MASK_ADDITIVE = 5;
inline constexpr int SHADER_MODE_PREMULTIPLIED = 6;
inline constexpr int SHADER_MODE_MASK_PREMULTIPLIED = 7;
inline constexpr int SHADER_MODE_LIQUID_GLASS = 8;
inline constexpr int SHADER_MODE_GLASS_SDF = 9;

// 三角形图元：3 个显式顶点，各自携带 UV。quad 的 uv0/uv1 是"角点对"插值模型，
// 无法表达任意三角形 UV；tight sprite mesh 必须逐顶点 UV，故单独立类型。
// 注意：uv0/uv1/uv2 是【最终采样 UV】（v=1 对应原图顶部，与 Flush 的 v 翻转约定一致），
// 不再经过 quad 那套"上下边对调"发射逻辑。
struct MIKAN_API Tri2D {
    glm::vec2 p0, p1, p2;
    glm::vec2 uv0, uv1, uv2;
    glm::vec4 color = glm::vec4(1.0f);
    VkDescriptorSet texture = VK_NULL_HANDLE;
    int layer = 0;
    int shaderMode = 0;
    uint32_t clipKey = 0; // Submission-time clip scope; assigned by Renderer2D.
    float screenPxRange = 0.0f;
    // Optional gradient colors; multiplied by color (the common tint).
    glm::vec4 vertexColors[3] = {glm::vec4(1), glm::vec4(1), glm::vec4(1)};
};

// Sprite 轮廓网格（CPU 一次性生成，按名字缓存；overdraw 优化）。
// positions 归一化到 [0,1]^2：(0,0)=精灵左上角（画布 y 向下约定）、(1,1)=右下，
// 与 DrawSpriteMesh(pos,size) 的映射 pos+position*size 一致；
// uvs 为最终采样 UV（v=1=原图顶部），与 positions 一一对应；
// coverage = 网格面积/包围盒面积，越低相对整块 quad 省下的填充越多。
struct MIKAN_API SpriteMesh2D {
    std::vector<glm::vec2> positions;
    std::vector<glm::vec2> uvs;
    std::vector<uint32_t> indices;   // 三角形索引（3 的倍数）
    uint32_t triangleCount = 0;
    float coverage = 1.0f;
};

class MIKAN_API Renderer2D {
public:
    struct FrameStatistics {
        uint64_t vertices = 0, quads = 0, triangles = 0;
        uint32_t flushes = 0, bufferGrowths = 0, allocationFailures = 0;
        uint64_t submittedQuads = 0, submittedTriangles = 0;
        uint64_t culledQuads = 0, culledTriangles = 0;
        uint64_t transparentPrimitives = 0, degeneratePrimitives = 0, invalidPrimitives = 0;
        uint32_t drawCalls = 0, pipelineBinds = 0, textureBinds = 0, orderSorts = 0;
    };
    const FrameStatistics& GetFrameStatistics() const;
    const FrameStatistics& GetPreviousFrameStatistics() const;
    // Capture only world geometry. Diagnostic lines are rendered after bloom,
    // before HUD; neither lines nor UI recursively enter the capture.
    void SetWorldDebugVisualization(bool bounds, bool triangles);
    void BeginWorldDebugCapture();
    void EndWorldDebugCapture();
    void RenderWorldDebugOverlay(uint32_t width, uint32_t height);
    uint64_t GetWorldDebugLineCount() const;
    void SetPrimitiveCullingEnabled(bool enabled);
    bool IsPrimitiveCullingEnabled() const { return m_PrimitiveCullingEnabled; }
    // Same coordinates as DrawQuad, before the current DrawState transform.
    // Callers may reject an offscreen sprite before texture/layout work. This
    // query does not count as a submitted or culled draw in FrameStatistics.
    bool IsQuadVisible(glm::vec2 p0,glm::vec2 p1,glm::vec2 p2,glm::vec2 p3) const;
    struct RenderViewContext {
        glm::mat4 view = glm::mat4(1.0f);
        glm::mat4 projection = glm::mat4(1.0f);
        glm::vec3 cameraPosition = glm::vec3(0.0f);
        bool has3DCamera = false;
        bool isSceneView = false;
    };

    static Renderer2D& GetInstance();

    bool Init(VkRenderPass offscreenPass, VkRenderPass overlayPass, VkRenderPass displayUIPass, VkRenderPass swapchainUIPass);
    void Cleanup();

    // ===== 每帧流程 =====
    // viewProj: 正交投影矩阵; overlay=false 用离屏管线(世界层,后处理前), true 用主窗口管线(UI 层,后处理后)
    void BeginFrame(VkCommandBuffer cmd, const glm::mat4& viewProj, uint32_t width, uint32_t height, bool overlay);
    // 每帧 2D 渲染开始前调用：重置顶点写入位置。
    // 关键：一帧内可能多次 BeginFrame/Flush（世界层、UI 层、文本等），
    // 顶点缓冲必须按周期递增写入，否则后写的 Flush 会覆盖先前 draw 引用的顶点数据
    // （Vulkan 命令缓冲统一提交后，所有 draw 读取的是缓冲最终状态）。
    void ResetFrame();
    void DrawQuad(const Quad2D& quad);
    void PushTransform(const glm::mat3& transform, float opacity = 1, BlendMode2D blend = BlendMode2D::Inherit) { m_DrawState.Push(transform, opacity, blend); }
    void PopTransform() { m_DrawState.Pop(); }
    const DrawState2D::State& GetDrawState() const { return m_DrawState.Current(); }
    // Rectangles are in target pixels. Nested scopes intersect. Quads, glyphs,
    // meshes and triangles retain the active scope through deferred batching.
    void PushClipRect(glm::vec2 position,glm::vec2 size){m_Clips.Push(position,size);}
    void PopClipRect(){m_Clips.Pop();}
    const Rendering2D::ClipRect& GetClipRect()const{return m_Clips.Current();}
    struct StateDepth{size_t transform,clip;};
    StateDepth SaveStateDepth()const{return {m_DrawState.Depth(),m_Clips.Depth()};}
    void RestoreStateDepth(StateDepth depth){m_DrawState.RestoreDepth(depth.transform);m_Clips.RestoreDepth(depth.clip);}

    // 便捷：纯色矩形 / 带纹理精灵（pos 为左下角, size 为宽高）
    void DrawRect(glm::vec2 pos, glm::vec2 size, const glm::vec4& color, int layer = 0);
    // Opt-in UI-only capture of this view's final scene colour, before any UI.
    // Disabled by default; retained GPU resources are freed by Cleanup().
    void SetBackdropEnabled(bool enabled);
    bool IsBackdropEnabled() const;
    // Same local coordinates, transform, opacity and clipping as DrawRect.
    // Uses real background refraction/dispersion/frost/specular, not a tint
    // substitute. With backdrop disabled it draws the ordinary rounded tint.
    void DrawGlassRect(glm::vec2 pos, glm::vec2 size, float radius,
                       const glm::vec4& tint, int layer = 0);
    void DrawSprite(glm::vec2 pos, glm::vec2 size, VkDescriptorSet texture,
                    const glm::vec2& uv0 = glm::vec2(0.0f), const glm::vec2& uv1 = glm::vec2(1.0f),
                    const glm::vec4& color = glm::vec4(1.0f), int layer = 0);
    // 九宫格精灵：border=(左,右,上,下) 源纹理像素边框，srcSize=源纹理像素尺寸
    void DrawSlice9(glm::vec2 pos, glm::vec2 size, VkDescriptorSet texture,
                    const glm::vec4& border, const glm::vec2& srcSize,
                    const glm::vec2& uv0 = glm::vec2(0.0f), const glm::vec2& uv1 = glm::vec2(1.0f),
                    const glm::vec4& color = glm::vec4(1.0f), int layer = 0);
    // ===== 线/圆图元（同样走 quad 合批；纯色，白色纹理）=====
    // 线段 a→b：旋转细长矩形实现，width 为线宽（画布像素）
    void DrawLine(glm::vec2 a, glm::vec2 b, float width, const glm::vec4& color, int layer = 0);
    // 实心圆：扇形逐段展开为退化 quad（每段 1 quad），segments 越多边缘越圆
    void DrawCircle(glm::vec2 center, float radius, const glm::vec4& color,
                    int layer = 0, int segments = 40);
    // 空心圆环：thickness 为环宽（画布像素），适合轮廓/瞄准圈/调试
    void DrawRing(glm::vec2 center, float radius, float thickness, const glm::vec4& color,
                  int layer = 0, int segments = 40);
    // 任意三角形（tight mesh 的基础原语；同样走合批，1 tri = 3 顶点）
    void DrawTriangle(const Tri2D& tri);
    // Sprite 轮廓网格绘制：用按 alpha 轮廓三角化的 tight mesh 替代整块 quad，
    // 透明区域不再产生 overdraw。meshName 同时作为纹理名（GetTexture 语义）；
    // 网格未生成时回退为整块 DrawSprite。
    void DrawSpriteMesh(glm::vec2 pos, glm::vec2 size, const std::string& meshName,
                        const glm::vec4& color = glm::vec4(1.0f), int layer = 0,
                        int shaderMode = 0, float screenPxRange = 0.0f);
    // ===== Sprite 轮廓网格生成（alpha 阈值 → marching squares → RDP 简化 → 耳切三角化）=====
    // 从 RGBA8 像素缓冲生成（行 0 = 图像顶部；纯 CPU，无需 Vulkan）。
    // 成功后按 name 缓存；alphaThreshold ∈ (0,1]，alpha/255 ≥ 阈值视为不透明。
    bool GenerateSpriteMeshFromPixels(const std::string& name, const uint8_t* rgba, int w, int h,
                                      float alphaThreshold = 0.5f);
    // 从已加载纹理的源文件重解码生成（SDL_image，CPU 一次性；需先 LoadTexture 记录源路径）
    bool GenerateSpriteMesh(const std::string& name, float alphaThreshold = 0.5f);
    const SpriteMesh2D* GetSpriteMesh(const std::string& name) const;
    // 当前已收集未 Flush 的图元数（调试/测试用）
    uint32_t GetPendingQuadCount() const { return (uint32_t)m_Quads.size(); }
    uint32_t GetPendingTriangleCount() const { return (uint32_t)m_Tris.size(); }
    // 提交全部图元（纹理分组合批）
    void Flush();
    // Explicit requests only: shader modes 2..7, render-pass bits
    // 0=offscreen,1=overlay,2=display UI,3=swapchain UI. Deferred until Init
    // when necessary, and replayed on compatible render-pass recreation.
    bool PrewarmMaterialPipelines(uint32_t shaderModes,uint32_t passMask);
    // Explicit color-only FP16 target. Linear shaders decode sprite RGB before
    // blending; ordinary/UI pipelines are unaffected. Call outside a render pass.
    bool PrepareLinearTarget(VkRenderPass pass,uint32_t shaderModes);
    // Explicit offscreen color target. Gamma mode accepts only bitmap alpha
    // (bit 0) and bitmap additive (bit 2); linear mode accepts all 8 modes.
    bool PrepareColorTarget(VkRenderPass pass,uint32_t shaderModes,bool linear);
    void SetColorTargetActive(bool active);
    void SetLinearTargetActive(bool active);
    void ReleaseLinearTarget();
    // 场景视图 pass 隔离：切换到第二顶点缓冲（与游戏视图共享缓冲会互相覆盖）
    void UseSecondaryBuffer(bool use) { m_UseSecondaryBuffer = use; }
    // UI 叠加模式：链末 tonemap 之后画 UI，alpha 混合叠加在离屏结果之上
    // SetDisplayUI：编辑器路径（显示附件 loadOp=LOAD pass）；SetSwapchainUI：游戏模式（swapchain loadOp=LOAD pass）
    void SetDisplayUI(bool use) { m_IsDisplayUI = use; }
    void SetSwapchainUI(bool use) { m_IsSwapchainUI = use; }

    // 当前 UI pass 对应的 3D 视口相机；游戏模块可用它把世界锚点投影到
    // 本次 SceneView/GameView 的屏幕坐标，而不必改变 IGameModule ABI。
    void SetRenderViewContext(const glm::mat4* view, const glm::mat4* projection,
                              bool isSceneView) {
        m_RenderViewContext = RenderViewContext{};
        m_RenderViewContext.isSceneView = isSceneView;
        if (view != nullptr && projection != nullptr) {
            m_RenderViewContext.view = *view;
            m_RenderViewContext.projection = *projection;
            m_RenderViewContext.cameraPosition = glm::vec3(glm::inverse(*view)[3]);
            m_RenderViewContext.has3DCamera = true;
            m_RenderViewContext.isSceneView = isSceneView;
        }
    }
    const RenderViewContext& GetRenderViewContext() const { return m_RenderViewContext; }

    // ===== 纹理管理（2D 专用描述符：从 TexturePool 取图像，用本渲染器布局建描述符）=====
    VkDescriptorSetLayout GetTextureLayout() const { return m_TextureLayout; }
    bool LoadTexture(const std::string& name, const std::string& filePath);
    bool LoadTexture(const std::string& name, const std::string& filePath, SamplerType sampler);
    VkDescriptorSet GetTexture(const std::string& name) const;  // 未找到返回白色
    VkDescriptorSet GetWhiteTexture() const { return m_WhiteDescriptor; }

private:
    Renderer2D() = default;
    Renderer2D(const Renderer2D&) = delete;
    Renderer2D& operator=(const Renderer2D&) = delete;

    bool InitDeviceResources();
    bool InitPipelines(VkRenderPass offscreenPass, VkRenderPass overlayPass,
                       VkRenderPass displayUIPass, VkRenderPass swapchainUIPass);
    void CleanupPipelines();
    bool CreateWhiteTexture();
    VulkanPipeline* GetMaterialPipeline(int pass, int shaderMode);
    VulkanPipeline* GetGlassPipeline(int pass, bool sdf);
    struct GlassParameters {glm::vec4 shape,screen,options;};
    std::vector<GlassParameters> m_GlassParameters;
    VulkanPipeline m_GlassPipelines[4][2];
    VulkanPipeline* GetColorTargetPipeline(int shaderMode);
    VulkanPipeline* GetLinearTargetPipeline(int shaderMode);
    VulkanPipeline m_MaterialPipelines[4][6]; // modes 2..7; lazily created when used
    PipelineConfig m_BitmapConfig, m_OffscreenBitmapConfig;
    void SyncVertexFrame();

    // 描述符
    VkDescriptorSetLayout m_TextureLayout = VK_NULL_HANDLE;
    VkDescriptorPool m_TexturePoolHandle = VK_NULL_HANDLE;   // 2D 专用池
    VkDescriptorSet m_WhiteDescriptor = VK_NULL_HANDLE;
    VkImage m_WhiteImage = VK_NULL_HANDLE;
    VkDeviceMemory m_WhiteMemory = VK_NULL_HANDLE;
    VkImageView m_WhiteView = VK_NULL_HANDLE;
    VkSampler m_WhiteSampler = VK_NULL_HANDLE;
    std::unordered_map<std::string, VkDescriptorSet> m_Textures;

    // 渲染
    VulkanPipeline m_Pipeline;          // 离屏(世界层, 后处理前) 位图
    VulkanPipeline m_OverlayPipeline;   // 主窗口(UI 层, 后处理后) 位图
    VulkanPipeline m_SdfPipeline;       // 离屏 SDF（距离场 shader）
    VulkanPipeline m_SdfOverlayPipeline;// 主窗口 SDF
    VulkanPipeline m_DisplayUIPipeline; // UI 叠加（链末 tonemap 后，显示附件 loadOp=LOAD pass）位图
    VulkanPipeline m_DisplayUISdfPipeline; // UI 叠加 SDF
    VulkanPipeline m_SwapchainUIPipeline; // UI 叠加（swapchain loadOp=LOAD pass，游戏模式）位图
    VulkanPipeline m_SwapchainUISdfPipeline; // UI 叠加 swapchain SDF
    VulkanPipeline* m_CurrentPipeline = nullptr;
    // 三重缓冲：每个交换链帧使用独立的 host-visible 顶点缓冲，避免 CPU
    // 重写本帧 UI 时覆盖 GPU 仍在读取的上一/上上帧文字和图元。
    static constexpr uint32_t MAX_FRAMES_IN_FLIGHT = 3;
    struct VertexPage { std::unique_ptr<VulkanBuffer> buffer; uint32_t capacity = 0; };
    std::vector<VertexPage> m_VertexPages[MAX_FRAMES_IN_FLIGHT][2];
    Rendering2D::FrameVertexArena m_VertexArena;
    uint64_t m_VertexFrameSerial = ~uint64_t(0);
    FrameStatistics m_FrameStatistics;
    bool m_UseSecondaryBuffer = false;
    uint32_t m_CurrentFrameIndex = 0;
    VkRenderPass m_OffscreenPass = VK_NULL_HANDLE;
    VkRenderPass m_OverlayPass = VK_NULL_HANDLE;
    VkRenderPass m_DisplayUIPass = VK_NULL_HANDLE;
    VkRenderPass m_SwapchainUIPass = VK_NULL_HANDLE;
    VkCommandBuffer m_Cmd = VK_NULL_HANDLE;
    bool m_IsOverlay = false;           // 当前周期用 overlay(主窗口) 管线还是离屏管线
    bool m_IsDisplayUI = false;         // 当前周期用 UI 叠加管线（编辑器：显示附件 pass）
    bool m_IsSwapchainUI = false;       // 当前周期用 UI 叠加管线（游戏模式：swapchain pass）
    glm::mat4 m_ViewProj = glm::mat4(1.0f);
    RenderViewContext m_RenderViewContext;
    DrawState2D m_DrawState;
    Rendering2D::ClipStack m_Clips;
    uint32_t m_TargetWidth=0,m_TargetHeight=0;
    std::vector<Quad2D> m_Quads;   // 每帧收集
    std::vector<Tri2D> m_Tris;     // 每帧收集（Flush 与 m_Quads 合流排序，保持层序）
    Rendering2D::PrimitiveVisibility2D m_PrimitiveVisibility;
    bool m_PrimitiveCullingEnabled = true;
    struct PrimitiveRef { uint32_t index; bool isTri; };
    std::vector<PrimitiveRef> m_PrimitiveOrder;
    std::vector<uint32_t> m_PrimitiveStarts;
    // Sprite 轮廓网格缓存（GenerateSpriteMesh* 生成）与纹理源路径记录
    std::unordered_map<std::string, SpriteMesh2D> m_SpriteMeshes;
    std::unordered_map<std::string, std::string> m_TexturePaths;

    static constexpr uint32_t MAX_2D_TEXTURES = 256;  // 2D 纹理描述符上限
};
