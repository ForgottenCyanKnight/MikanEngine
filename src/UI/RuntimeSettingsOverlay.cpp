#include "UI/RuntimeSettingsOverlay.h"

#include "Core/EngineAssets.h"
#include "Core/InputGlobals.h"
#include "Core/ProjectManager.h"
#include "Core/RenderGlobals.h"
#include "Core/RuntimeDiagnostics.h"
#include "Core/Utf8.h"
#include "Core/VulkanContext.h"
#include "Core/VulkanManager.h"
#include "Core/VulkanPostProcessChains.h"
#include "Rendering/PostProcessChain.h"
#include "Rendering/Renderer2D.h"
#include "Rendering/RenderTarget.h"
#include "Rendering/TextRenderer.h"
#include "Rendering/RayTracing/RayTracingQualityOptions.h"
#include "World/WorldGlobals.h"
#include "World/WorldRenderer.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <span>
#include <string>

namespace UI {

namespace {

constexpr int kRowCount = 9;
constexpr int kOpacityRow = kRowCount - 1;
constexpr float kMinUIOpacity = 0.2f;
constexpr float kMaxUIOpacity = 1.0f;
constexpr float kGearWidth = 116.0f;
constexpr float kGearHeight = 58.0f;
constexpr float kScreenMargin = 24.0f;
constexpr float kPanelMaxWidth = 760.0f;
constexpr float kPanelMaxHeight = 610.0f;
constexpr float kRowHeight = 58.0f;
constexpr float kRowGap = 10.0f;
constexpr float kContentTop = 92.0f;
constexpr float kContentBottomPadding = 24.0f;
constexpr float kScrollDragThreshold = 10.0f;
constexpr float kVoxelPanelWidth = 712.0f;
constexpr float kVoxelRowHeight = 44.0f;
constexpr float kVoxelRowGap = 6.0f;
constexpr float kVoxelContentTop = 70.0f;
constexpr std::array kVoxelScales{1.0f, 0.75f, 0.5f, 0.33f};
constexpr std::array kVoxelScaleLabels{"100%", "75%", "50%", "33%"};
constexpr std::array kVoxelAaLabels{"无 AA", "FXAA", "FSR 2", "NSS"};
constexpr std::array kVoxelDistances{12, 18, 32};
constexpr std::array kVoxelDistanceLabels{"12 区块", "18 区块", "32 区块"};
constexpr std::array kVoxelToggleLabels{"关闭", "开启"};
enum VoxelRow { VoxelAA, VoxelResolution, VoxelDistance, VoxelSimpleWater, VoxelPhysics, VoxelGravity, VoxelDiagnostics };
struct VoxelSetting {
    const char* label;
    std::span<const char* const> options;
};
constexpr VoxelSetting kVoxelSettings[] = {
    {"抗锯齿", kVoxelAaLabels}, {"渲染比例", kVoxelScaleLabels}, {"区块视距", kVoxelDistanceLabels},
    {"简约水面", kVoxelToggleLabels},
    {"物理模拟", kVoxelToggleLabels}, {"重力", kVoxelToggleLabels}, {"性能面板", kVoxelToggleLabels},
};
constexpr float kVoxelPanelHeight = kVoxelContentTop +
    std::size(kVoxelSettings) * (kVoxelRowHeight + kVoxelRowGap) + 12.0f;

constexpr auto kVoxelFontName = "voxel_hud_font";
constexpr auto kVoxelFontPath = "ui/voxel_hud_font.png";
constexpr glm::vec2 kVoxelFontAtlasSize(448, 280);
constexpr float kVoxelFontCell = 28.0f;
// Atlas cells 0-94 are printable ASCII. The remaining cells use this order.
constexpr std::u32string_view kVoxelChineseGlyphs =
    U"不使例关制前化区启围图块备开当形性抗持控支无未板染比流渲用置能范视设距送锐锯闭面齿，物理模拟重力简约水";

float VoxelAdvance(uint32_t codepoint)
{
    return codepoint < 128 ? 14.0f : 24.0f;
}

float MeasureVoxelText(std::string_view text, float size)
{
    float width = 0.0f;
    for (uint32_t cp : Core::DecodeUtf8(text)) width += VoxelAdvance(cp);
    return width * size / 24.0f;
}

void DrawVoxelText(Renderer2D& renderer, std::string_view text, float x, float top,
                   float size, const glm::vec4& color, int layer)
{
    const auto texture = renderer.GetTexture(kVoxelFontName);
    if (!texture || texture == renderer.GetWhiteTexture()) return;
    const float scale = size / 24.0f;
    for (uint32_t cp : Core::DecodeUtf8(text)) {
        const auto chinese = kVoxelChineseGlyphs.find(char32_t(cp));
        const size_t glyph = cp >= 32 && cp <= 126 ? cp - 32 :
            chinese == std::u32string_view::npos ? '?' - 32 : 95 + chinese;
        if (cp != ' ') {
            const glm::vec2 cell = kVoxelFontCell * glm::vec2(glyph % 16, glyph / 16);
            const glm::vec2 start = cell / kVoxelFontAtlasSize;
            const glm::vec2 end = (cell + kVoxelFontCell) / kVoxelFontAtlasSize;
            renderer.DrawSprite({x - 2.0f * scale, top}, glm::vec2(kVoxelFontCell * scale), texture,
                                {start.x, 1.0f - end.y}, {end.x, 1.0f - start.y}, color, layer);
        }
        x += VoxelAdvance(cp) * scale;
    }
}

bool UsesVoxelSettings()
{
    return EngineAssets::IsAndroidVoxelPrototype() || (g_EnableVoxelWorld && g_World);
}

const PostProcessChain& RuntimeOutputChain()
{
    return g_EditorActive && g_RunMode == RunMode::Editor ? g_GameChain : g_SwapChain;
}

glm::vec2 MousePositionInOverlay(glm::vec2 position, SDL_WindowID id, int width, int height)
{
    int windowWidth = 0, windowHeight = 0;
    if (auto* window = SDL_GetWindowFromID(id);
        window && SDL_GetWindowSize(window, &windowWidth, &windowHeight) &&
        windowWidth > 0 && windowHeight > 0) {
        position *= glm::vec2(float(width) / windowWidth, float(height) / windowHeight);
    }
    return position;
}

float RightSafeMargin(float width, float height)
{
#if defined(__ANDROID__)
    // Android 设备的右侧可能包含系统手势区、圆角或挖孔区域；
    // 设置入口不能贴着物理边缘绘制。按横屏 2400x1080 基准随窗口缩放，
    // 同时保留一个与屏幕宽度相关的下限，避免窄屏再次被裁剪。
    const float scale = std::clamp(height / 1080.0f, 0.70f, 1.0f);
    return std::clamp(std::max(192.0f * scale, width * 0.10f),
                      128.0f * scale, 320.0f * scale);
#else
    (void)width;
    (void)height;
    return kScreenMargin;
#endif
}

struct RowInfo {
    const char* label;
    const char* description;
};

constexpr RowInfo kRows[kRowCount] = {
    {"TAA", "时序抗锯齿"},
    {"GTAO", "屏幕空间环境光遮蔽"},
    {"Bloom", "全屏泛光链"},
    {"Tonemap", "HDR 色调映射"},
    {"FXAA", "快速抗锯齿"},
    {"VSync", "垂直同步"},
    {"Triple Buffer", "三重缓冲"},
    {"光追档次", "性能半分辨率；支持 NEE / ReSTIR；主命中与阴影完整"},
    {"UI Opacity", "全局 UI 透明度"},
};

const glm::vec4 kTextPrimary(0.94f, 0.95f, 0.96f, 1.0f);
const glm::vec4 kTextSecondary(0.72f, 0.74f, 0.77f, 1.0f);
const glm::vec4 kPanelColor(0.14f, 0.15f, 0.17f, 0.92f);
const glm::vec4 kRowColor(0.25f, 0.26f, 0.28f, 0.78f);
const glm::vec4 kRowOnColor(0.38f, 0.40f, 0.43f, 0.88f);
const glm::vec4 kAccent(0.72f, 0.74f, 0.78f, 0.92f);

glm::vec4 ApplyUIOpacity(glm::vec4 color)
{
    color.a *= GetUIOpacity();
    return color;
}

void DrawText(Renderer2D& renderer, const std::string& text, float x, float top,
              float size, const glm::vec4& color, int layer)
{
    if (UsesVoxelSettings()) {
        DrawVoxelText(renderer, text, x, top, size, ApplyUIOpacity(color), layer);
        return;
    }
    TextRenderer& textRenderer = TextRenderer::GetInstance();
    if (!textRenderer.IsReady()) return;
    const float baseline = top + size * 0.82f;
    textRenderer.DrawStringMsdf(text, x, baseline, size, ApplyUIOpacity(color), layer);
}

} // namespace

RuntimeSettingsOverlay& RuntimeSettingsOverlay::GetInstance()
{
    static RuntimeSettingsOverlay instance;
    return instance;
}

bool RuntimeSettingsOverlay::IsEnabledForGame()
{
    return EngineAssets::IsAndroidVoxelPrototype() ||
           ProjectManager::GetInstance().GetManifest().runtimeSettingsOverlay;
}

RuntimeSettingsOverlay::Rect RuntimeSettingsOverlay::GearRect() const
{
    const float rightSafeMargin = RightSafeMargin(
        static_cast<float>(m_Width), static_cast<float>(m_Height));
    return Rect{
        std::max(kScreenMargin, static_cast<float>(m_Width) - kGearWidth - rightSafeMargin),
        kScreenMargin,
        kGearWidth,
        kGearHeight};
}

RuntimeSettingsOverlay::Rect RuntimeSettingsOverlay::PanelRect() const
{
    if (UsesVoxelSettings()) {
        const float scale = VoxelScale();
        const float width = kVoxelPanelWidth * scale;
        const float height = kVoxelPanelHeight * scale;
        return {(m_Width - width) * 0.5f, (m_Height - height) * 0.5f, width, height};
    }
    const float width = std::min(kPanelMaxWidth,
                                 std::max(320.0f, static_cast<float>(m_Width) - 2.0f * kScreenMargin));
    const float height = std::min(kPanelMaxHeight,
                                  std::max(430.0f, static_cast<float>(m_Height) - 2.0f * kScreenMargin));
    return Rect{
        (static_cast<float>(m_Width) - width) * 0.5f,
        (static_cast<float>(m_Height) - height) * 0.5f,
        width,
        height};
}

RuntimeSettingsOverlay::Rect RuntimeSettingsOverlay::ContentRect() const
{
    const Rect panel = PanelRect();
    if (UsesVoxelSettings()) {
        const float scale = VoxelScale();
        return {panel.x + 16 * scale, panel.y + kVoxelContentTop * scale,
                panel.w - 32 * scale, panel.h - (kVoxelContentTop + 8) * scale};
    }
    return Rect{
        panel.x + 20.0f,
        panel.y + kContentTop - 8.0f,
        panel.w - 40.0f,
        std::max(1.0f, panel.h - kContentTop - kContentBottomPadding + 8.0f)};
}

float RuntimeSettingsOverlay::MaxScrollOffset() const
{
    if (UsesVoxelSettings()) return 0.0f;
    const Rect panel = PanelRect();
    const float contentHeight = static_cast<float>(kRowCount) * kRowHeight +
                                static_cast<float>(kRowCount - 1) * kRowGap;
    const float contentBottom = kContentTop + contentHeight;
    const float viewportBottom = panel.h - kContentBottomPadding;
    return std::max(0.0f, contentBottom - viewportBottom);
}

void RuntimeSettingsOverlay::ScrollBy(float delta)
{
    m_ScrollOffset = std::clamp(m_ScrollOffset + delta, 0.0f, MaxScrollOffset());
}

RuntimeSettingsOverlay::Rect RuntimeSettingsOverlay::CloseRect() const
{
    const Rect panel = PanelRect();
    if (UsesVoxelSettings()) {
        const float scale = VoxelScale();
        return {panel.x + panel.w - 113 * scale, panel.y + 16 * scale, 96 * scale, 42 * scale};
    }
    return Rect{panel.x + panel.w - 126.0f, panel.y + 22.0f, 96.0f, 42.0f};
}

RuntimeSettingsOverlay::Rect RuntimeSettingsOverlay::RowRect(int row) const
{
    const Rect panel = PanelRect();
    if (UsesVoxelSettings()) {
        const float scale = VoxelScale();
        return {panel.x + 16 * scale, panel.y + (kVoxelContentTop + row * (kVoxelRowHeight + kVoxelRowGap)) * scale,
                panel.w - 32 * scale, kVoxelRowHeight * scale};
    }
    return Rect{
        panel.x + 28.0f,
        panel.y + kContentTop - m_ScrollOffset +
            static_cast<float>(row) * (kRowHeight + kRowGap),
        panel.w - 56.0f,
        kRowHeight};
}

float RuntimeSettingsOverlay::VoxelScale() const
{
    return std::min({m_Width / (kVoxelPanelWidth + 36.0f), m_Height / (kVoxelPanelHeight + 24.0f), 2.5f});
}

RuntimeSettingsOverlay::Rect RuntimeSettingsOverlay::VoxelOptionRect(int row, int option, int count) const
{
    const Rect bounds = RowRect(row);
    const float scale = VoxelScale();
    const float gap = 6.0f * scale;
    const float width = (bounds.w - 145.0f * scale - (count - 1) * gap) / count;
    return {bounds.x + 137.0f * scale + option * (width + gap), bounds.y + 2.0f * scale,
            width, bounds.h - 4.0f * scale};
}

void RuntimeSettingsOverlay::RenderVoxelOptions(Renderer2D& renderer) const
{
    const auto& graphics = GetGameGraphicsOverrides();
    const int activeAa = ActivePassEnabled("fsr2") ? 2 : ActivePassEnabled("nss") ? 3 :
                         ActivePassEnabled("fxaa") ? 1 : 0;
    const bool fsrAvailable = Rendering::IsRasterFsr2Supported();
    const bool nssAvailable = Rendering::IsRasterNssSupported();
    const float scale = VoxelScale();
    const int distance = graphics.voxelViewDistanceChunks > 0 ? graphics.voxelViewDistanceChunks
        : g_World ? g_World->renderRadius : kVoxelDistances.front();
    for (int row = 0; row < int(std::size(kVoxelSettings)); ++row) {
        const auto& setting = kVoxelSettings[row];
        const Rect bounds = RowRect(row);
        renderer.DrawRect({bounds.x, bounds.y}, {bounds.w, bounds.h}, ApplyUIOpacity(kRowColor), 204);
        DrawText(renderer, setting.label, bounds.x + 12.0f * scale, bounds.y + 10.0f * scale,
                 20.0f * scale, kTextPrimary, 205);
        const int count = int(setting.options.size());
        for (int option = 0; option < count; ++option) {
            const Rect button = VoxelOptionRect(row, option, count);
            bool selected = false;
            switch (row) {
            case VoxelAA: selected = option == activeAa; break;
            case VoxelResolution: selected = std::abs(graphics.renderScale - kVoxelScales[option]) < 0.01f; break;
            case VoxelDistance: selected = distance == kVoxelDistances[option]; break;
            case VoxelSimpleWater: selected = IsSimpleVoxelWaterEnabled() == (option != 0); break;
            case VoxelPhysics: selected = g_InputController.IsVoxelCameraCollisionEnabled() == (option != 0); break;
            case VoxelGravity: selected = g_InputController.IsVoxelCameraGravityEnabled() == (option != 0); break;
            case VoxelDiagnostics: selected = m_VoxelDiagnostics == (option != 0); break;
            }
            const bool unavailable = (row == VoxelAA && option == 2 && !fsrAvailable) ||
                                     (row == VoxelAA && option == 3 && !nssAvailable);
            const glm::vec4 color = selected ? glm::vec4(0.20f, 0.44f, 0.35f, 0.98f)
                                              : glm::vec4(0.19f, 0.20f, 0.22f, 0.94f);
            renderer.DrawRect({button.x, button.y}, {button.w, button.h}, ApplyUIOpacity(color), 206);
            const char* label = setting.options[option];
            const float fontSize = 18.0f * scale;
            const float textWidth = MeasureVoxelText(label, fontSize);
            DrawText(renderer, label, button.x + (button.w - textWidth) * 0.5f, button.y + 8.0f * scale,
                     fontSize, unavailable ? glm::vec4(0.52f, 0.54f, 0.57f, 1.0f) : kTextPrimary, 207);
        }
    }
}

void RuntimeSettingsOverlay::RenderVoxelDiagnostics(Renderer2D& renderer) const
{
    const float scale = VoxelScale();
    glm::vec2 origin(12.0f * scale);
    if (auto* window = SDL_GetKeyboardFocus()) {
        SDL_Rect safe{};
        int width = 0, height = 0;
        if (SDL_GetWindowSafeArea(window, &safe) && SDL_GetWindowSize(window, &width, &height) &&
            width > 0 && height > 0) {
            origin += glm::vec2(safe.x * float(m_Width) / width, safe.y * float(m_Height) / height);
        }
    }
    constexpr int layer = 198;
    if (!m_VoxelDiagnostics) {
        if (g_ShowFPS && g_FPS > 0.0f) {
            char fps[24];
            std::snprintf(fps, sizeof(fps), "%.0f FPS", g_FPS);
            DrawVoxelText(renderer, fps, origin.x + scale, origin.y + scale, 16 * scale,
                          {0, 0, 0, 0.9f}, layer - 1);
            DrawVoxelText(renderer, fps, origin.x, origin.y, 16 * scale, kTextPrimary, layer);
        }
        return;
    }

    const auto d = Core::GetRuntimeDiagnosticsSnapshot();
    const auto find = [](const auto& timings, uint32_t count, const char* key) {
        for (uint32_t i = 0; i < count; ++i)
            if (std::strcmp(timings[i].name, key) == 0) return timings[i].milliseconds;
        return -1.0;
    };
    const auto number = [](double value) {
        std::array<char, 20> result{};
        if (value >= 0.0) std::snprintf(result.data(), result.size(), "%.2f", value);
        else std::memcpy(result.data(), "--", 3);
        return result;
    };
    const auto cpu = [&](const char* key) { return number(find(d.cpu, d.cpuCount, key)); };
    const auto gpu = [&](const char* key, const char* fallback = nullptr) {
        const double value = find(d.gpu, d.gpuCount, key);
        return number(value >= 0.0 || !fallback ? value : find(d.gpu, d.gpuCount, fallback));
    };
    const auto& graphics = GetGameGraphicsOverrides();
    const bool fsr2 = ActivePassEnabled("fsr2");
    const bool nss = ActivePassEnabled("nss");
    const auto& chain = RuntimeOutputChain();
    const auto stats = g_WorldRenderer ? g_WorldRenderer->GetGameViewStats() : WorldRenderer::ViewStats{};
    const bool hasStats = stats.serial == GetCurrentFrameSerial();
    const int sceneRadius = g_World->renderRadius;
    const int radius = graphics.voxelViewDistanceChunks > 0
        ? std::min(graphics.voxelViewDistanceChunks, sceneRadius) : sceneRadius;

    constexpr float lineHeight = 17.0f;
    constexpr float panelWidth = 416.0f;
    float y = origin.y + 6.0f * scale;
    const auto line = [&](const char* value, glm::vec4 color = kTextPrimary) {
        DrawVoxelText(renderer, value, origin.x + 9.0f * scale, y, 16.0f * scale, color, layer);
        y += lineHeight * scale;
    };
    const glm::vec4 cpuColor(1.0f, 0.86f, 0.58f, 1.0f);
    const glm::vec4 gpuColor(0.61f, 1.0f, 0.83f, 1.0f);
    char value[96];
    std::snprintf(value, sizeof(value), "FPS %.1f   FRAME %s ms   %s", g_FPS,
                  number(d.cpuFrames ? d.frameMs : -1.0).data(),
                  fsr2 ? "FSR 2" : nss ? "NSS" : ActivePassEnabled("fxaa") ? "FXAA" : "NO AA");
    line(value);
    std::snprintf(value, sizeof(value), "CPU UPDATE %s   RENDER WALL %s",
                  number(d.cpuFrames ? d.updateMs : -1.0).data(), number(d.cpuFrames ? d.renderWallMs : -1.0).data());
    line(value, cpuColor);
    std::snprintf(value, sizeof(value), "WORLD %s   LOGIC %s   PHYS %s",
                  cpu("cpu.world").data(), cpu("cpu.logic").data(), cpu("cpu.physics").data());
    line(value);
    std::snprintf(value, sizeof(value), "CULL %s   RECORD %s   SUBMIT %s",
                  cpu("raster.voxel_cull").data(), cpu("raster.voxel_record").data(), cpu("swapchain.queue_submit").data());
    line(value);
    const double frameFence = find(d.cpu, d.cpuCount, "swapchain.frame_fence");
    const double sharedFence = find(d.cpu, d.cpuCount, "swapchain.offscreen_fence");
    std::snprintf(value, sizeof(value), "FENCE %s   ACQ %s   PRESENT %s",
                  number(frameFence < 0 && sharedFence < 0 ? -1.0 : std::max(0.0, frameFence) + std::max(0.0, sharedFence)).data(),
                  cpu("swapchain.acquire").data(), number(d.cpuFrames ? d.presentMs : -1.0).data());
    line(value);
    if (d.gpuCount) {
        std::snprintf(value, sizeof(value), "GPU FRAME %s ms   1/%u   AGE %.1fs", gpu("frame").data(),
                      d.gpuSampleIntervalFrames, d.gpuReadbackAgeMs * 0.001);
        line(value, gpuColor);
    } else {
        line("GPU TIMESTAMPS PENDING / UNAVAILABLE", gpuColor);
    }
    std::snprintf(value, sizeof(value), "GEO %s   VOXEL %s   SHADOW %s", gpu("mobile.geometry", "raster.gbuffer_geometry").data(),
                  gpu("raster.voxel").data(), gpu("mobile.shadows", "raster.shadows").data());
    line(value);
    std::snprintf(value, sizeof(value), "LIGHT %s   WATER MASK %s   WATER %s", gpu("mobile.native_lighting", "raster.lighting").data(),
                  gpu("raster.voxel_water_mask").data(), gpu("pp.water").data());
    line(value);
    if (nss) {
        std::snprintf(value, sizeof(value), "NSS %s   DEP %s   BALANCED %.0f%%",
                      gpu("pp.nss").data(), gpu("nss.depth").data(), graphics.renderScale * 100.0f);
    } else {
        std::snprintf(value, sizeof(value), "FSR2 %s  DEP %s  SDK %s  RCAS %s", gpu("pp.fsr2").data(), gpu("fsr2.depth").data(),
                      gpu("fsr2.reconstruct").data(), fsr2 ? (graphics.fsr2Sharpening ? "ON" : "OFF") : "--");
    }
    line(value);
    std::snprintf(value, sizeof(value), "TONE %s  FXAA %s  UI CPU/GPU %s/%s", gpu("pp.tonemap").data(), gpu("pp.fxaa").data(),
                  cpu("ui.draw.wall").data(), gpu("ui.draw").data());
    line(value);
    std::snprintf(value, sizeof(value), "G %ux%u   PP %ux%u   OUT %dx%d", g_GameRenderTarget.GetWidth(), g_GameRenderTarget.GetHeight(),
                  chain.GetWorkingWidth(), chain.GetWorkingHeight(), m_Width, m_Height);
    line(value);
    std::snprintf(value, sizeof(value), "DIST %d CHUNKS   LOADED %zu/%zu", radius,
                  g_World->chunks.size(), g_World->streamOffsets.size());
    line(value);
    if (hasStats) {
        std::snprintf(value, sizeof(value), "CHUNKS VIS/RES %llu/%zu",
                      static_cast<unsigned long long>(stats.visibleChunks), stats.residentChunks);
        line(value);
        std::snprintf(value, sizeof(value), "FACES %llu   DRAWS %llu/%llu",
                      static_cast<unsigned long long>(stats.faces), static_cast<unsigned long long>(stats.apiDraws),
                      static_cast<unsigned long long>(stats.indirectDraws));
        line(value);
    }
    std::snprintf(value, sizeof(value), "SWAP REBUILDS %llu   DEVICE IDLES %llu",
                  static_cast<unsigned long long>(d.swapchainRebuilds), static_cast<unsigned long long>(d.deviceIdleCalls));
    line(value);
    renderer.DrawRect(origin, {panelWidth * scale, y - origin.y + 4.0f * scale},
                      {0.055f, 0.07f, 0.09f, 0.90f}, layer - 1);
}

RuntimeSettingsOverlay::Rect RuntimeSettingsOverlay::OpacitySliderRect() const
{
    const Rect row = RowRect(kOpacityRow);
    // Keep the label/description on the left and leave room for the percentage
    // value on the right. The proportional fallback keeps the control usable
    // on narrow windows where the panel reaches its minimum width.
    const float sliderX = row.x + std::min(300.0f, row.w * 0.48f);
    const float sliderRight = row.x + row.w - 88.0f;
    return Rect{
        sliderX,
        row.y + 8.0f,
        std::max(48.0f, sliderRight - sliderX),
        row.h - 16.0f};
}

bool RuntimeSettingsOverlay::IsRowFullyVisible(int row) const
{
    const Rect rect = RowRect(row);
    const Rect content = ContentRect();
    return rect.y >= content.y && rect.y + rect.h <= content.y + content.h;
}

void RuntimeSettingsOverlay::SetUIOpacityFromPosition(float x)
{
    const Rect slider = OpacitySliderRect();
    if (slider.w <= 0.0f) return;
    const float normalized = std::clamp((x - slider.x) / slider.w, 0.0f, 1.0f);
    SetUIOpacity(kMinUIOpacity + normalized * (kMaxUIOpacity - kMinUIOpacity));
}

void RuntimeSettingsOverlay::SetOpen(bool open)
{
    if (m_Open == open) return;
    m_Open = open;
    m_MousePressed = false;
    m_IgnoreMouseRelease = false;
    m_MouseScrollCandidate = false;
    m_MouseDragging = false;
    m_MouseOpacityDragging = false;
    m_TouchFinger = static_cast<SDL_FingerID>(-1);
    m_IgnoreTouchRelease = false;
    m_TouchScrollCandidate = false;
    m_TouchDragging = false;
    m_TouchOpacityDragging = false;
    m_ScrollOffset = 0.0f;
}

void RuntimeSettingsOverlay::Reset()
{
    SetOpen(false);
    g_InputController.SetVoxelCameraCollision(false);
    SetSimpleVoxelWaterEnabled(false);
    if (UsesVoxelSettings() && GetGameGraphicsOverrides().voxelViewDistanceChunks != 0) {
        auto graphics = GetGameGraphicsOverrides();
        graphics.voxelViewDistanceChunks = 0;
        SetGameGraphicsOverrides(graphics);
    }
    if (m_VoxelDiagnostics) {
        Core::SetRuntimeDiagnosticsEnabled(false);
        m_VoxelDiagnostics = false;
    }
}

bool RuntimeSettingsOverlay::ActivePassEnabled(const char* name) const
{
    const auto& chain = RuntimeOutputChain();
    return chain.IsBuilt() && chain.IsPassEnabled(name);
}

bool RuntimeSettingsOverlay::GTAOEnabled() const
{
    // gtao_apply consumes the generated AO texture. Treat the feature as on
    // only when both halves are enabled so the UI cannot report a broken pair.
    return ActivePassEnabled("gtao") && ActivePassEnabled("gtao_apply");
}

bool RuntimeSettingsOverlay::BloomEnabled() const
{
    return ActivePassEnabled("bloom_ds1");
}

void RuntimeSettingsOverlay::TogglePass(const char* name)
{
    const bool currentlyEnabled = ActivePassEnabled(name);
    const auto& activeChain = RuntimeOutputChain();
    // 至少保留一个 pass 写入最终 framebuffer，避免用户把整条链全部关掉后
    // 最终交换链没有任何全屏绘制。
    if (currentlyEnabled && activeChain.GetEnabledPassCount() <= 1) return;

    const bool enabled = !currentlyEnabled;
    bool changed = false;
    changed |= g_SceneChain.SetPassEnabled(name, enabled);
    changed |= g_GameChain.SetPassEnabled(name, enabled);
    changed |= g_SwapChain.SetPassEnabled(name, enabled);
    if (changed) RequestPostProcessRebuild();
}

void RuntimeSettingsOverlay::ToggleGTAO()
{
    static constexpr std::array<const char*, 2> kGTAOPasses = {
        "gtao", "gtao_apply"};
    const bool currentlyEnabled = GTAOEnabled();
    const auto& activeChain = RuntimeOutputChain();

    // Preserve at least one enabled full-screen pass when disabling the pair.
    if (currentlyEnabled && activeChain.GetEnabledPassCount() <= static_cast<int>(kGTAOPasses.size())) {
        return;
    }

    const bool enabled = !currentlyEnabled;
    bool changed = false;
    for (const char* name : kGTAOPasses) {
        changed |= g_SceneChain.SetPassEnabled(name, enabled);
        changed |= g_GameChain.SetPassEnabled(name, enabled);
        changed |= g_SwapChain.SetPassEnabled(name, enabled);
    }
    if (changed) RequestPostProcessRebuild();
}

void RuntimeSettingsOverlay::ToggleBloom()
{
    static constexpr std::array<const char*, 11> kBloomPasses = {
        "bloom_ds1", "bloom_ds2", "bloom_ds3", "bloom_ds4", "bloom_ds5", "bloom_ds6",
        "bloom_up5", "bloom_up4", "bloom_up3", "bloom_up2", "bloom_up1"};
    const bool currentlyEnabled = BloomEnabled();
    const auto& activeChain = RuntimeOutputChain();
    if (currentlyEnabled) {
        int activeBloomPasses = 0;
        for (const char* name : kBloomPasses) {
            if (activeChain.IsPassEnabled(name)) ++activeBloomPasses;
        }
        if (activeChain.GetEnabledPassCount() <= activeBloomPasses) return;
    }
    const bool enabled = !currentlyEnabled;
    bool changed = false;
    for (const char* name : kBloomPasses) {
        changed |= g_SceneChain.SetPassEnabled(name, enabled);
        changed |= g_GameChain.SetPassEnabled(name, enabled);
        changed |= g_SwapChain.SetPassEnabled(name, enabled);
    }
    if (changed) RequestPostProcessRebuild();
}

bool RuntimeSettingsOverlay::HandleClick(glm::vec2 position)
{
    if (!m_Open) {
        if (GearRect().Contains(position)) {
            SetOpen(true);
            return true;
        }
        return false;
    }

    if (CloseRect().Contains(position) || !PanelRect().Contains(position)) {
        SetOpen(false);
        return true;
    }

    if(!ContentRect().Contains(position))return true;
    if (UsesVoxelSettings()) {
        auto graphics = GetGameGraphicsOverrides();
        for (int row = 0; row < int(std::size(kVoxelSettings)); ++row) {
            if (!RowRect(row).Contains(position)) continue;
            const int count = int(kVoxelSettings[row].options.size());
            for (int option = 0; option < count; ++option) {
                if (!VoxelOptionRect(row, option, count).Contains(position)) continue;
                switch (row) {
                case VoxelAA:
                    if (option == 2 && !Rendering::IsRasterFsr2Supported()) return true;
                    if (option == 3 && !Rendering::IsRasterNssSupported()) return true;
                    graphics.fsr2 = option == 2;
                    graphics.nss = option == 3;
                    graphics.fxaa = option != 0; // Fallback if the selected upscaler cannot initialize.
                    break;
                case VoxelResolution:
                    graphics.renderScale = kVoxelScales[option];
                    break;
                case VoxelDistance: graphics.voxelViewDistanceChunks = kVoxelDistances[option]; break;
                case VoxelSimpleWater:
                    SetSimpleVoxelWaterEnabled(option != 0);
                    return true;
                case VoxelPhysics:
                    g_InputController.SetVoxelCameraCollision(option != 0);
                    return true;
                case VoxelGravity:
                    g_InputController.SetVoxelCameraGravity(option != 0);
                    return true;
                case VoxelDiagnostics:
                    m_VoxelDiagnostics = option != 0;
                    Core::SetRuntimeDiagnosticsEnabled(m_VoxelDiagnostics);
                    return true;
                }
                SetGameGraphicsOverrides(graphics);
                return true;
            }
            return true;
        }
        return true;
    }
    for (int row = 0; row < kRowCount; ++row) {
        if (!RowRect(row).Contains(position)) continue;
        switch (row) {
        case 0: TogglePass("taa"); break;
        case 1: ToggleGTAO(); break;
        case 2: ToggleBloom(); break;
        case 3: TogglePass("tonemap"); break;
        case 4: TogglePass("fxaa"); break;
        case 5: SetVSync(!g_VSyncEnabled); break;
        case 6: SetTripleBuffering(!g_TripleBufferingEnabled); break;
        case 7: mikan::rt::SetNeeQualityTier(mikan::rt::NeeQualityTier((uint32_t(mikan::rt::GetNeeQualityTier())+1u)%3u)); break;
        case kOpacityRow:
            if (ContentRect().Contains(position) && OpacitySliderRect().Contains(position)) {
                SetUIOpacityFromPosition(position.x);
            }
            break;
        default: break;
        }
        return true;
    }
    return true;
}

bool RuntimeSettingsOverlay::ProcessEvent(const SDL_Event& event)
{
    if (event.type == SDL_EVENT_KEY_DOWN) {
        if (UsesVoxelSettings() && event.key.key == SDLK_F3) {
            if (!event.key.repeat) {
                m_VoxelDiagnostics = !m_VoxelDiagnostics;
                Core::SetRuntimeDiagnosticsEnabled(m_VoxelDiagnostics);
            }
            return true;
        }
        if (event.key.key == SDLK_F10 || (m_Open && event.key.key == SDLK_ESCAPE)) {
            SetOpen(!m_Open);
            return true;
        }
        return m_Open;
    }
    if (event.type == SDL_EVENT_KEY_UP) return m_Open;

    if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
        event.type == SDL_EVENT_MOUSE_BUTTON_UP) {
        // SDL 默认会为触摸额外生成一套虚拟鼠标事件。触摸路径已经在
        // FINGER_* 分支处理过，若再次处理这里的 BUTTON_UP，会把打开面板
        // 的那次释放误判为“点面板外”，导致菜单刚打开就关闭。
        if (event.button.which == SDL_TOUCH_MOUSEID) return m_Open;
        if (event.button.button != SDL_BUTTON_LEFT) return m_Open;
        const auto position = MousePositionInOverlay({event.button.x, event.button.y},
                                                     event.button.windowID, m_Width, m_Height);
        if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
            if (!m_Open) {
                if (!GearRect().Contains(position)) return false;
                // 设置入口使用普通点按：按下时打开，后续释放只结束这次点按，
                // 不能被当成“点面板外”而立即关闭。
                SetOpen(true);
                m_IgnoreMouseRelease = true;
                return true;
            }
            m_MousePressed = true;
            m_MouseDownPosition = position;
            m_MouseDownScrollOffset = m_ScrollOffset;
            m_MouseOpacityDragging = !UsesVoxelSettings() && ContentRect().Contains(position) &&
                                     OpacitySliderRect().Contains(position);
            if (m_MouseOpacityDragging) {
                SetUIOpacityFromPosition(position.x);
                m_MouseScrollCandidate = false;
            } else {
                m_MouseScrollCandidate = ContentRect().Contains(position);
            }
            m_MouseDragging = false;
            return true;
        }
        if (m_IgnoreMouseRelease) {
            m_IgnoreMouseRelease = false;
            return true;
        }
        if (!m_MousePressed) return m_Open;
        if (m_MouseOpacityDragging) {
            m_MousePressed = false;
            m_MouseOpacityDragging = false;
            m_MouseScrollCandidate = false;
            return true;
        }
        if (m_MouseDragging) {
            m_MousePressed = false;
            m_MouseScrollCandidate = false;
            m_MouseDragging = false;
            return true;
        }
        m_MousePressed = false;
        m_MouseScrollCandidate = false;
        return HandleClick(position);
    }

    if (event.type == SDL_EVENT_MOUSE_MOTION) {
        if (event.motion.which == SDL_TOUCH_MOUSEID) return m_Open;
        const auto position = MousePositionInOverlay({event.motion.x, event.motion.y},
                                                     event.motion.windowID, m_Width, m_Height);
        if (m_Open && m_MousePressed && m_MouseOpacityDragging) {
            SetUIOpacityFromPosition(position.x);
            return m_Open;
        }
        if (m_Open && m_MousePressed && m_MouseScrollCandidate) {
            const float deltaY = position.y - m_MouseDownPosition.y;
            if (!m_MouseDragging && std::fabs(deltaY) >= kScrollDragThreshold) {
                m_MouseDragging = true;
            }
            if (m_MouseDragging) {
                ScrollBy(-deltaY - (m_ScrollOffset - m_MouseDownScrollOffset));
                m_MouseDownPosition.y = position.y;
                m_MouseDownScrollOffset = m_ScrollOffset;
            }
        }
        return m_Open;
    }
    if (event.type == SDL_EVENT_MOUSE_WHEEL) {
        if (!m_Open) return false;
        ScrollBy(-event.wheel.y * 48.0f);
        return m_Open;
    }

    if (event.type == SDL_EVENT_FINGER_DOWN ||
        event.type == SDL_EVENT_FINGER_MOTION ||
        event.type == SDL_EVENT_FINGER_UP ||
        event.type == SDL_EVENT_FINGER_CANCELED) {
        const glm::vec2 position(
            event.tfinger.x * static_cast<float>(std::max(1, m_Width)),
            event.tfinger.y * static_cast<float>(std::max(1, m_Height)));
        const SDL_FingerID finger = event.tfinger.fingerID;

        if (event.type == SDL_EVENT_FINGER_DOWN) {
            if (!m_Open) {
                if (!GearRect().Contains(position)) return false;
                // 与鼠标入口一致：触摸按下立即打开，释放不关闭菜单。
                SetOpen(true);
                m_TouchFinger = finger;
                m_IgnoreTouchRelease = true;
                return true;
            }
            if (m_TouchFinger != static_cast<SDL_FingerID>(-1) && m_TouchFinger != finger) {
                return true;
            }
            m_TouchFinger = finger;
            m_TouchDownPosition = position;
            m_TouchDownScrollOffset = m_ScrollOffset;
            m_TouchOpacityDragging = !UsesVoxelSettings() && ContentRect().Contains(position) &&
                                     OpacitySliderRect().Contains(position);
            if (m_TouchOpacityDragging) {
                SetUIOpacityFromPosition(position.x);
                m_TouchScrollCandidate = false;
            } else {
                m_TouchScrollCandidate = ContentRect().Contains(position);
            }
            m_TouchDragging = false;
            return true;
        }
        if (!m_Open || m_TouchFinger != finger) return m_Open;
        if (event.type == SDL_EVENT_FINGER_MOTION) {
            if (m_TouchOpacityDragging) {
                SetUIOpacityFromPosition(position.x);
                return true;
            }
            if (m_TouchScrollCandidate) {
                const float deltaY = position.y - m_TouchDownPosition.y;
                if (!m_TouchDragging && std::fabs(deltaY) >= kScrollDragThreshold) {
                    m_TouchDragging = true;
                }
                if (m_TouchDragging) {
                    ScrollBy(m_TouchDownPosition.y - position.y -
                             (m_ScrollOffset - m_TouchDownScrollOffset));
                    m_TouchDownPosition.y = position.y;
                    m_TouchDownScrollOffset = m_ScrollOffset;
                }
            }
            return true;
        }

        m_TouchFinger = static_cast<SDL_FingerID>(-1);
        m_TouchScrollCandidate = false;
        if (event.type == SDL_EVENT_FINGER_CANCELED) {
            m_TouchDragging = false;
            m_TouchOpacityDragging = false;
            m_IgnoreTouchRelease = false;
            return true;
        }
        if (m_IgnoreTouchRelease) {
            m_IgnoreTouchRelease = false;
            m_TouchDragging = false;
            m_TouchOpacityDragging = false;
            return true;
        }
        if (m_TouchOpacityDragging) {
            m_TouchOpacityDragging = false;
            return true;
        }
        if (m_TouchDragging) {
            m_TouchDragging = false;
            return true;
        }
        return HandleClick(position);
    }

    return m_Open;
}

void RuntimeSettingsOverlay::Render(Renderer2D& renderer, int viewWidth, int viewHeight)
{
    if (viewWidth <= 0 || viewHeight <= 0) return;
    m_Width = viewWidth;
    m_Height = viewHeight;
    const bool voxel = UsesVoxelSettings();
    if (voxel && !m_VoxelFontLoadFailed && renderer.GetTexture(kVoxelFontName) == renderer.GetWhiteTexture()) {
        m_VoxelFontLoadFailed = !renderer.LoadTexture(kVoxelFontName,
            ProjectManager::GetInstance().GetEngineAssetPath(kVoxelFontPath));
    }

    if (!m_Open) {
        if (voxel && g_World) RenderVoxelDiagnostics(renderer);
        const Rect gear = GearRect();
        renderer.DrawRect({gear.x + 2.0f, gear.y + 4.0f}, {gear.w, gear.h},
                          ApplyUIOpacity(glm::vec4(0.05f, 0.05f, 0.06f, 0.62f)), 200);
        renderer.DrawRect({gear.x, gear.y}, {gear.w, gear.h},
                          ApplyUIOpacity(glm::vec4(0.30f, 0.31f, 0.34f, 0.78f)), 201);
        DrawText(renderer, "设置", gear.x + 30.0f, gear.y + 13.0f, 26.0f, kTextPrimary, 202);
        return;
    }

    renderer.DrawRect({0.0f, 0.0f},
                      {static_cast<float>(m_Width), static_cast<float>(m_Height)},
                      ApplyUIOpacity(glm::vec4(0.03f, 0.03f, 0.04f, 0.52f)), 200);

    const Rect panel = PanelRect();
    renderer.DrawRect({panel.x + 5.0f, panel.y + 7.0f}, {panel.w, panel.h},
                      ApplyUIOpacity(glm::vec4(0.03f, 0.03f, 0.04f, 0.58f)), 201);
    renderer.DrawRect({panel.x, panel.y}, {panel.w, panel.h}, ApplyUIOpacity(kPanelColor), 202);
    renderer.DrawRect({panel.x, panel.y}, {panel.w, 6.0f}, ApplyUIOpacity(kAccent), 203);
    if (voxel) {
        const float scale = VoxelScale();
        DrawText(renderer, "图形设置", panel.x + 22.0f * scale, panel.y + 10.0f * scale,
                 30.0f * scale, kTextPrimary, 204);
        const auto& graphics = GetGameGraphicsOverrides();
        const char* fsrUnavailable = Rendering::GetRasterFsr2UnavailableReason();
        const char* nssUnavailable = Rendering::GetRasterNssUnavailableReason();
        const bool nssEmulated = Rendering::IsRasterNssEmulated();
        const char* status = graphics.nss ? (ActivePassEnabled("fsr2") ? "NSS unavailable / FSR 2" : "NSS unavailable / FXAA")
            : graphics.fsr2 && !ActivePassEnabled("fsr2") ? "FSR 2 未启用，使用 FXAA"
            : fsrUnavailable ? fsrUnavailable
            : nssUnavailable ? nssUnavailable
            : nssEmulated ? "NSS Emulation available"
            : "区块视距控制流送范围";
        char nssStatus[64];
        if (ActivePassEnabled("nss")) {
            const bool fp16 = Rendering::IsRasterNssFp16Enabled();
            std::snprintf(nssStatus, sizeof(nssStatus), "NSS%s %s / %.0f%%", nssEmulated ? " Emulated" : "",
                          fp16 ? "FP16" : "FP32", graphics.renderScale * 100.0f);
            status = nssStatus;
        }
        const std::string unavailable = fsrUnavailable && nssUnavailable && status == fsrUnavailable
            ? std::string(fsrUnavailable) + " / " + nssUnavailable : std::string{};
        if (!unavailable.empty() && MeasureVoxelText(unavailable, 17.0f) <= 548.0f) status = unavailable.c_str();
        DrawText(renderer, status, panel.x + 22.0f * scale, panel.y + 45.0f * scale,
                 17.0f * scale, kTextSecondary, 204);
        const Rect close = CloseRect();
        renderer.DrawRect({close.x, close.y}, {close.w, close.h}, ApplyUIOpacity(kRowOnColor), 204);
        const float size = 20.0f * scale;
        DrawText(renderer, "关闭", close.x + (close.w - MeasureVoxelText("关闭", size)) * 0.5f,
                 close.y + 8.0f * scale, size, kTextPrimary, 205);
        RenderVoxelOptions(renderer);
        return;
    }
    DrawText(renderer, "图形设置", panel.x + 28.0f, panel.y + 24.0f, 34.0f, kTextPrimary, 204);
    DrawText(renderer, "修改会在下一帧安全应用", panel.x + 30.0f, panel.y + 61.0f,
             18.0f, kTextSecondary, 204);

    const Rect close = CloseRect();
    renderer.DrawRect({close.x, close.y}, {close.w, close.h},
                      ApplyUIOpacity(glm::vec4(0.34f, 0.35f, 0.38f, 0.84f)), 204);
    DrawText(renderer, "关闭", close.x + 23.0f, close.y + 8.0f, 22.0f, kTextPrimary, 205);

    const Rect rowClip=ContentRect();
    renderer.PushClipRect({rowClip.x,rowClip.y},{rowClip.w,rowClip.h});
    for (int row = 0; row < kRowCount; ++row) {
        const Rect rect = RowRect(row);
        if(rect.y+rect.h<=rowClip.y||rect.y>=rowClip.y+rowClip.h)continue;
        bool enabled = false;
        switch (row) {
        case 0: enabled = ActivePassEnabled("taa"); break;
        case 1: enabled = GTAOEnabled(); break;
        case 2: enabled = BloomEnabled(); break;
        case 3: enabled = ActivePassEnabled("tonemap"); break;
        case 4: enabled = ActivePassEnabled("fxaa"); break;
        case 5: enabled = g_VSyncEnabled; break;
        case 6: enabled = g_TripleBufferingEnabled; break;
        case 7: enabled = true; break;
        default: break;
        }
        const bool isOpacityRow = row == kOpacityRow;
        renderer.DrawRect({rect.x, rect.y}, {rect.w, rect.h},
                          ApplyUIOpacity(isOpacityRow ? kRowOnColor
                                                       : (enabled ? kRowOnColor : kRowColor)), 204);
        DrawText(renderer, kRows[row].label, rect.x + 20.0f, rect.y + 8.0f,
                 23.0f, kTextPrimary, 205);
        DrawText(renderer, kRows[row].description, rect.x + 20.0f, rect.y + 34.0f,
                 15.0f, kTextSecondary, 205);

        if (isOpacityRow) {
            const Rect slider = OpacitySliderRect();
            const float normalized = std::clamp(
                (GetUIOpacity() - kMinUIOpacity) / (kMaxUIOpacity - kMinUIOpacity),
                0.0f, 1.0f);
            const float trackY = rect.y + (rect.h - 8.0f) * 0.5f;
            renderer.DrawRect({slider.x, trackY}, {slider.w, 8.0f},
                              ApplyUIOpacity(glm::vec4(0.12f, 0.13f, 0.14f, 0.90f)), 206);
            renderer.DrawRect({slider.x, trackY}, {slider.w * normalized, 8.0f},
                              ApplyUIOpacity(glm::vec4(0.68f, 0.70f, 0.74f, 0.92f)), 207);
            const float thumbWidth = 16.0f;
            const float thumbX = std::clamp(slider.x + slider.w * normalized - thumbWidth * 0.5f,
                                            slider.x, slider.x + slider.w - thumbWidth);
            renderer.DrawRect({thumbX, rect.y + 12.0f}, {thumbWidth, 34.0f},
                              ApplyUIOpacity(glm::vec4(0.88f, 0.89f, 0.91f, 0.96f)), 208);

            char value[16] = {};
            std::snprintf(value, sizeof(value), "%d%%",
                          static_cast<int>(std::lround(GetUIOpacity() * 100.0f)));
            const float valueWidth = TextRenderer::GetInstance().MeasureString(value, 19.0f);
            DrawText(renderer, value, rect.x + rect.w - valueWidth - 18.0f,
                     rect.y + 18.0f, 19.0f, kTextPrimary, 209);
            continue;
        }

        const float toggleWidth = 112.0f;
        const float toggleHeight = 38.0f;
        const float toggleX = rect.x + rect.w - toggleWidth - 16.0f;
        const float toggleY = rect.y + (rect.h - toggleHeight) * 0.5f;
        renderer.DrawRect({toggleX, toggleY}, {toggleWidth, toggleHeight},
                          ApplyUIOpacity(enabled ? glm::vec4(0.56f, 0.58f, 0.61f, 0.90f)
                                                 : glm::vec4(0.24f, 0.25f, 0.27f, 0.82f)), 206);
        const char* state = enabled ? "开启" : "关闭";
        if(row==7){
            constexpr const char* tiers[]={"性能","平衡","质量"};
            state=tiers[uint32_t(mikan::rt::GetNeeQualityTier())];
        }
        const float stateWidth = TextRenderer::GetInstance().MeasureString(state, 19.0f);
        DrawText(renderer, state, toggleX + (toggleWidth - stateWidth) * 0.5f,
                 toggleY + 7.0f, 19.0f, kTextPrimary, 207);
    }

    renderer.PopClipRect();
    const float maxScroll = MaxScrollOffset();
    if (maxScroll > 0.0f) {
        const Rect content = ContentRect();
        const float trackWidth = 6.0f;
        const float thumbHeight = std::max(24.0f,
            content.h * content.h / (content.h + maxScroll));
        const float thumbTravel = std::max(0.0f, content.h - thumbHeight);
        const float thumbY = content.y + thumbTravel * (m_ScrollOffset / maxScroll);
        renderer.DrawRect({panel.x + panel.w - 14.0f, content.y},
                          {trackWidth, content.h},
                          ApplyUIOpacity(glm::vec4(0.12f, 0.13f, 0.14f, 0.52f)), 210);
        renderer.DrawRect({panel.x + panel.w - 14.0f, thumbY},
                          {trackWidth, thumbHeight},
                          ApplyUIOpacity(glm::vec4(0.66f, 0.68f, 0.71f, 0.82f)), 211);
    }
}

} // namespace UI
