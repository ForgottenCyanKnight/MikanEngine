#include "Core/AssetIO.h"
#include "Platform/SystemFont.h"
// Editor Manager
// Manages the ImGui docking layout and asset/resource windows
#define IMGUI_DEFINE_MATH_OPERATORS
#define GLM_ENABLE_EXPERIMENTAL
#include "EditorManager.h"

#include "Editor/MaterialEditorWindow.h"
#include "Editor/MRTDebugWindow.h"
#include "Editor/ControlPanelWindow.h"
#include "Editor/PropertiesWindow.h"
#include "Editor/HierarchyWindow.h"
#include "Editor/ToolbarWindow.h"
#include "Editor/MainMenuBar.h"
#include "Editor/GameViewWindow.h"
#include "Editor/SceneViewWindow.h"
#include "Editor/DockingLayout.h"
#include "Editor/AssetsWindow.h"
#include "Editor/LogWindow.h"
#include "Editor/TextureCacheManager.h"
#include "Editor/MaterialEditor.h"
#include "Editor/PreviewGeneratorHelper.h"
#include "Editor/GizmoMode.h"
#include "Editor/EditorUiScale.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_vulkan.h"
#include "ImGuizmo.h"
#include "EngineGlobal.h"
#include "EngineConfig.h"
#include "Core/ProjectManager.h"
#include "Core/Log.h"
#include "ECS/ECS.h"
#include "ECS/SceneECS.h"
#include "SceneSerializer.h"
#include "Camera.h"
#include "RenderTarget.h"
#include "SceneRenderer.h"
#include "PreviewGenerator.h"
#include "RendererBase.h"
#include "ModelLoader.h"
#include "ECS/PhysicsSystem.h"
#include "AABB.h"
#include <SDL3/SDL.h>
#include <SDL3/SDL_filesystem.h>
#ifdef _WIN32
#include <windows.h>
#include <commdlg.h>
#endif

extern MIKAN_API SceneRenderer g_SceneRenderer;
extern MIKAN_API std::shared_ptr<ECS::PhysicsSystem> g_PhysicsSystemPtr;

#include <SDL3_image/SDL_image.h>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <filesystem>
#include <cstdarg>
#include <glm/gtc/type_ptr.hpp>
#include <glm/gtx/matrix_decompose.hpp>

namespace {
// 统一缩放模型状态：s_BaseStyle 保存未缩放的基准样式（间距/圆角/配色），
// DPI 变化时用它整体重建 style，避免 ScaleAllSizes 叠乘。s_UiScale 为当前
// 设备缩放（1.0 = 100%），经 EditorUi::GetUiScale 暴露给需要缩放像素值的窗口。
ImGuiStyle s_BaseStyle;
float s_UiScale = 1.0f;
EditorManager::Theme s_Theme = EditorManager::Theme::BlueBlack;
ImGuiStyle s_BlueBlackStyle;
bool s_ThemeDirty = false;
std::string ThemeSettingsPath()
{
    char* pref = SDL_GetPrefPath("MikanEngine", "Editor");
    const std::string path = pref ? std::string(pref) + "theme.txt" : std::string();
    SDL_free(pref);
    return path;
}
void ApplyThemeColors()
{
    // Restore the exact existing dark palette; only colors change, preserving DPI geometry.
    std::copy(std::begin(s_BlueBlackStyle.Colors), std::end(s_BlueBlackStyle.Colors),
              std::begin(s_BaseStyle.Colors));
    if (s_Theme == EditorManager::Theme::BlueBlack) return;
    ImGui::StyleColorsLight(&s_BaseStyle);
    auto* c = s_BaseStyle.Colors;
    const ImVec4 accent(0.82f, 0.32f, 0.06f, 1.0f);
    const ImVec4 hover(1.0f, 0.80f, 0.60f, 1.0f);
    const ImVec4 active(1.0f, 0.66f, 0.34f, 1.0f);
    c[ImGuiCol_Text] = ImVec4(0.16f, 0.16f, 0.17f, 1.0f);
    c[ImGuiCol_TextDisabled] = ImVec4(0.48f, 0.48f, 0.50f, 1.0f);
    c[ImGuiCol_WindowBg] = ImVec4(0.99f, 0.99f, 0.99f, 1.0f);
    c[ImGuiCol_ChildBg] = ImVec4(1.0f, 1.0f, 1.0f, 1.0f);
    c[ImGuiCol_PopupBg] = ImVec4(1.0f, 1.0f, 1.0f, 0.98f);
    c[ImGuiCol_Border] = ImVec4(0.80f, 0.80f, 0.82f, 1.0f);
    c[ImGuiCol_FrameBg] = ImVec4(0.94f, 0.94f, 0.95f, 1.0f);
    c[ImGuiCol_TitleBg] = c[ImGuiCol_TitleBgCollapsed] = ImVec4(0.94f, 0.94f, 0.95f, 1.0f);
    c[ImGuiCol_TitleBgActive] = ImVec4(0.97f, 0.97f, 0.98f, 1.0f);
    c[ImGuiCol_MenuBarBg] = ImVec4(0.98f, 0.98f, 0.98f, 1.0f);
    c[ImGuiCol_Button] = c[ImGuiCol_Header] = ImVec4(0.96f, 0.96f, 0.97f, 1.0f);
    for (auto slot : {ImGuiCol_FrameBgHovered, ImGuiCol_ButtonHovered, ImGuiCol_HeaderHovered,
                      ImGuiCol_TabHovered, ImGuiCol_SeparatorHovered, ImGuiCol_ResizeGripHovered}) c[slot] = hover;
    for (auto slot : {ImGuiCol_FrameBgActive, ImGuiCol_ButtonActive, ImGuiCol_HeaderActive,
                      ImGuiCol_SeparatorActive, ImGuiCol_ResizeGripActive}) c[slot] = active;
    c[ImGuiCol_CheckMark] = c[ImGuiCol_SliderGrab] = c[ImGuiCol_SliderGrabActive] = accent;
    c[ImGuiCol_Tab] = c[ImGuiCol_TabUnfocused] = ImVec4(0.96f, 0.96f, 0.97f, 1.0f);
    c[ImGuiCol_TabActive] = c[ImGuiCol_TabUnfocusedActive] = ImVec4(1.0f, 0.90f, 0.80f, 1.0f);
    c[ImGuiCol_TabSelectedOverline] = c[ImGuiCol_TabDimmedSelectedOverline] = accent;
    c[ImGuiCol_TextSelectedBg] = ImVec4(1.0f, 0.65f, 0.30f, 0.35f);
    c[ImGuiCol_DockingPreview] = ImVec4(1.0f, 0.48f, 0.12f, 0.35f);
    c[ImGuiCol_DockingEmptyBg] = ImVec4(0.95f, 0.95f, 0.96f, 1.0f);
    c[ImGuiCol_NavCursor] = accent;
    c[ImGuiCol_Separator] = ImVec4(0.82f, 0.82f, 0.84f, 1.0f);
    c[ImGuiCol_ResizeGrip] = ImVec4(1.0f, 0.48f, 0.12f, 0.18f);
    c[ImGuiCol_NavWindowingHighlight] = ImVec4(1.0f, 0.48f, 0.12f, 0.70f);
}

SDL_Window* s_UiWindow = nullptr;

// 把基准样式按 scale 整体重建（间距 + 字体 DPI）。必须在 ImGui NewFrame 之前调用。
void ApplyUiScale(float scale)
{
    ImGuiStyle& style = ImGui::GetStyle();
    style = s_BaseStyle;
    style.ScaleAllSizes(scale);
    style.FontScaleDpi = scale;
    s_UiScale = scale;
}
} // anonymous namespace

namespace EditorUi {
float GetUiScale() { return s_UiScale; }
} // namespace EditorUi

EditorManager& EditorManager::GetInstance() {
    static EditorManager instance;
    return instance;
}

EditorManager::EditorManager() 
{
}

void EditorManager::Init() {
    std::string assetsRootPath;
    
#ifdef __ANDROID__
    assetsRootPath = "assets";
#else
    // 桌面端资产窗口只显示当前选定项目的 resourceRoot。
    assetsRootPath = ProjectManager::GetInstance().GetAssetsDir();
    if (!assetsRootPath.empty() && (assetsRootPath.back() == '/' || assetsRootPath.back() == '\\')) {
        assetsRootPath.pop_back(); // 去掉尾斜杠，与旧的 "…/assets" 形态一致
    }
#endif
    
    Editor::AssetsWindow::GetInstance().SetAssetsRootPath(assetsRootPath);
    
    m_TexturePool = std::make_unique<TexturePool>(g_Device, g_PhysicalDevice, g_CommandPool, g_Queue, g_Allocator);
    
    Editor::AssetsWindow::GetInstance().SetTexturePool(m_TexturePool.get());
    
    // 资产窗口图标 = 引擎系统资产（engine/textures/，见 EngineAssets 校验清单）
    std::string folder1Path = EngineConfig::GetEngineTexturePath("folder1.png");
    std::string folder2Path = EngineConfig::GetEngineTexturePath("folder2.png");
    std::string filePath = EngineConfig::GetEngineTexturePath("file.png");
    std::string materialPath = EngineConfig::GetEngineTexturePath("material.png");
    
    m_TexturePool->LoadTexture2D("folder_icon", folder1Path);
    m_TexturePool->LoadTexture2D("folder_back_icon", folder2Path);
    m_TexturePool->LoadTexture2D("file_icon", filePath);
    m_TexturePool->LoadTexture2D("material_icon", materialPath);
    
    Editor::AssetsWindow::GetInstance().SetIconNames("folder_icon", "folder_back_icon", "file_icon", "material_icon");
    Editor::TextureCacheManager::GetInstance().SetIconNames("folder_icon", "folder_back_icon", "file_icon", "material_icon");
    
}

void EditorManager::InitImGui(SDL_Window* window, int width, int height, float main_scale) {
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO(); (void)io;
#ifndef __ANDROID__
    // 将 imgui.ini 锁到可执行文件目录。默认 "imgui.ini" 相对进程工作目录解析,
    // 不同启动方式(双击 / 脚本 / IDE)会写到不同位置,布局时灵时不灵。
    // Android 不设:SDL_GetBasePath 返回 APK 内部只读路径,保持默认行为。
    if (const char* basePath = SDL_GetBasePath()) {
        static std::string iniPath = std::string(basePath) + "imgui.ini";
        io.IniFilename = iniPath.c_str(); // io 不拷贝字符串,须 static 保生命周期
    }
#endif
    // 编辑器不使用 ImGui 的键盘导航，避免 Tab 焦点框和 Space 激活控件造成误触。
    // 这只关闭 ImGui 导航，不影响编辑器/游戏自己的键盘输入处理。
    io.ConfigFlags &= ~ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    io.Framerate = 0.0f;
    
#ifndef _WIN32
    std::string fontPath;
#ifdef __ANDROID__
    fontPath = EngineConfig::GetDefaultFontPath();
#else
    fontPath = EngineConfig::GetDefaultFontPath();
#endif
#endif

    ImFontConfig config;
    config.OversampleH = 1;
    config.OversampleV = 1;
    config.PixelSnapH = true;
    
    // 统一缩放模型：字体按固定基准字号加载，设备缩放全部交给 style.FontScaleDpi
    // （ImGui 1.92 动态字体按需重栅格化），窗口 DPI 变化由 UpdateUiScale 每帧同步。
    // 不再按屏幕对角线/DPI clamp 推导字号——那会让字号随系统缩放平方增长，
    // 是各设备编辑器界面大小不一的根因。
    s_UiWindow = window;
    float dpiScale = std::clamp(main_scale, 1.0f, 4.0f);
    float fontScale = EditorUi::kBaseFontSize;
    
    bool fontLoaded = false;
#ifdef _WIN32
    if (const auto* font = SystemFonts::GetChineseFont()) {
        config.FontNo = font->faceIndex;
        config.FontDataOwnedByAtlas = false; // SystemFonts retains immutable bytes for process lifetime.
        fontLoaded = io.Fonts->AddFontFromMemoryTTF(const_cast<std::uint8_t*>(font->bytes.data()),
            int(font->bytes.size()), fontScale, &config, io.Fonts->GetGlyphRangesChineseFull()) != nullptr;
        if (fontLoaded) LOGI("[Editor font] Windows system family=%s face=%d", font->family.c_str(), font->faceIndex);
    }
#else
    SDL_IOStream* fontIo = Core::AssetIO::OpenFile(fontPath.c_str(), "rb");
    if (fontIo != nullptr) {
        Sint64 fileSize = SDL_GetIOSize(fontIo);
        if (fileSize > 0) {
            void* fontData = SDL_malloc((size_t)fileSize);
            if (fontData && SDL_ReadIO(fontIo, fontData, (size_t)fileSize) == (size_t)fileSize) {
                config.FontDataOwnedByAtlas = true;
                if (io.Fonts->AddFontFromMemoryTTF(fontData, (int)fileSize, fontScale, &config, io.Fonts->GetGlyphRangesChineseFull())) {
                    fontLoaded = true;
                }
            }
        }
        SDL_CloseIO(fontIo);
    }
#endif
    
    if (!fontLoaded) {
        LOGW("Warning: Failed to load Chinese font. Using default font instead.");
    }

    ImGui::StyleColorsDark();
    ImGuiStyle& style = ImGui::GetStyle();

    // Unified professional spacing (scaled by DPI below)
    style.WindowPadding     = ImVec2(8.0f, 8.0f);
    style.FramePadding      = ImVec2(6.0f, 4.0f);
    style.ItemSpacing       = ImVec2(6.0f, 5.0f);
    style.ItemInnerSpacing  = ImVec2(5.0f, 5.0f);
    style.WindowRounding    = 6.0f;
    style.FrameRounding     = 4.0f;
    style.GrabRounding      = 4.0f;
    style.TabRounding       = 4.0f;
    style.ChildRounding     = 4.0f;
    style.PopupRounding     = 4.0f;
    style.ScrollbarRounding = 4.0f;
    style.WindowBorderSize  = 1.0f;
    style.FrameBorderSize   = 0.0f;
    style.ChildBorderSize   = 1.0f;
    style.TabBorderSize     = 0.0f;
    style.WindowTitleAlign  = ImVec2(0.5f, 0.5f);

    // Professional dark palette (VS Code / Unity style)
    ImVec4* c = style.Colors;
    c[ImGuiCol_WindowBg]            = ImVec4(0.09f, 0.10f, 0.12f, 1.00f);
    c[ImGuiCol_ChildBg]             = ImVec4(0.11f, 0.12f, 0.14f, 1.00f);
    c[ImGuiCol_PopupBg]             = ImVec4(0.11f, 0.12f, 0.14f, 0.98f);
    c[ImGuiCol_Border]              = ImVec4(0.20f, 0.22f, 0.25f, 1.00f);
    c[ImGuiCol_FrameBg]             = ImVec4(0.15f, 0.16f, 0.19f, 1.00f);
    c[ImGuiCol_FrameBgHovered]      = ImVec4(0.20f, 0.22f, 0.26f, 1.00f);
    c[ImGuiCol_FrameBgActive]       = ImVec4(0.26f, 0.28f, 0.32f, 1.00f);
    c[ImGuiCol_TitleBg]             = ImVec4(0.13f, 0.14f, 0.17f, 1.00f);
    c[ImGuiCol_TitleBgActive]       = ImVec4(0.18f, 0.20f, 0.24f, 1.00f);
    c[ImGuiCol_TitleBgCollapsed]    = ImVec4(0.13f, 0.14f, 0.17f, 1.00f);
    c[ImGuiCol_MenuBarBg]           = ImVec4(0.11f, 0.12f, 0.15f, 1.00f);
    c[ImGuiCol_Header]              = ImVec4(0.20f, 0.22f, 0.26f, 1.00f);
    c[ImGuiCol_HeaderHovered]       = ImVec4(0.24f, 0.26f, 0.30f, 1.00f);
    c[ImGuiCol_HeaderActive]        = ImVec4(0.28f, 0.30f, 0.35f, 1.00f);
    c[ImGuiCol_Tab]                 = ImVec4(0.14f, 0.15f, 0.18f, 1.00f);
    c[ImGuiCol_TabHovered]          = ImVec4(0.24f, 0.26f, 0.30f, 1.00f);
    c[ImGuiCol_TabActive]           = ImVec4(0.20f, 0.22f, 0.26f, 1.00f);
    c[ImGuiCol_TabUnfocused]        = ImVec4(0.12f, 0.13f, 0.16f, 1.00f);
    c[ImGuiCol_TabUnfocusedActive]  = ImVec4(0.17f, 0.18f, 0.22f, 1.00f);
    c[ImGuiCol_Button]              = ImVec4(0.17f, 0.18f, 0.22f, 1.00f);
    c[ImGuiCol_ButtonHovered]       = ImVec4(0.26f, 0.28f, 0.32f, 1.00f);
    c[ImGuiCol_ButtonActive]        = ImVec4(0.30f, 0.32f, 0.37f, 1.00f);
    c[ImGuiCol_Separator]           = ImVec4(0.24f, 0.26f, 0.29f, 1.00f);
    c[ImGuiCol_Text]                = ImVec4(0.88f, 0.89f, 0.92f, 1.00f);
    c[ImGuiCol_TextDisabled]        = ImVec4(0.45f, 0.47f, 0.52f, 1.00f);
    c[ImGuiCol_CheckMark]           = ImVec4(0.30f, 0.62f, 1.00f, 1.00f);
    c[ImGuiCol_SliderGrab]          = ImVec4(0.30f, 0.62f, 1.00f, 0.80f);
    c[ImGuiCol_SliderGrabActive]    = ImVec4(0.36f, 0.68f, 1.00f, 1.00f);
    c[ImGuiCol_ScrollbarBg]         = ImVec4(0.09f, 0.10f, 0.12f, 1.00f);
    c[ImGuiCol_ScrollbarGrab]       = ImVec4(0.28f, 0.30f, 0.35f, 1.00f);
    c[ImGuiCol_ScrollbarGrabHovered]= ImVec4(0.34f, 0.36f, 0.42f, 1.00f);
    c[ImGuiCol_ScrollbarGrabActive] = ImVec4(0.40f, 0.42f, 0.48f, 1.00f);
    c[ImGuiCol_DockingPreview]      = ImVec4(0.30f, 0.62f, 1.00f, 0.30f);
    c[ImGuiCol_DockingEmptyBg]      = ImVec4(0.15f, 0.16f, 0.19f, 1.00f);
    c[ImGuiCol_ModalWindowDimBg]  = ImVec4(0.0f, 0.0f, 0.0f, 0.60f);

    // 保存基准样式后按当前设备缩放整体重建：间距与字体走同一倍率，保证各设备
    // 上"文字/留白"比例一致。后续 DPI 变化经 UpdateUiScale 从 s_BaseStyle 重建。
    s_BaseStyle = style;
    s_BlueBlackStyle = style;
    s_Theme = Theme::BlueBlack;
    std::ifstream themeIn(std::filesystem::u8path(ThemeSettingsPath()));
    std::string themeName;
    if (themeIn >> themeName && themeName == "orange-white") s_Theme = Theme::OrangeWhite;
    ApplyThemeColors();
    s_ThemeDirty = false;
    ApplyUiScale(dpiScale);
    LOGI("[Editor] UI scale: %.2f (base font %.1fpx -> %.1fpx)",
         dpiScale, fontScale, fontScale * dpiScale);

    ImGui_ImplSDL3_InitForVulkan(window);
    
    ImGui_ImplVulkan_InitInfo init_info = {};
    init_info.ApiVersion = g_VulkanApiVersion;
    init_info.Instance = g_Instance;
    init_info.PhysicalDevice = g_PhysicalDevice;
    init_info.Device = g_Device;
    init_info.QueueFamily = g_QueueFamily;
    init_info.Queue = g_Queue;
    init_info.DescriptorPool = VK_NULL_HANDLE;
    init_info.DescriptorPoolSize = IMGUI_IMPL_VULKAN_MINIMUM_IMAGE_SAMPLER_POOL_SIZE * 4;
    init_info.MinImageCount = g_MinImageCount;
    init_info.ImageCount = g_MainWindowData.ImageCount;
    init_info.Allocator = g_Allocator;
    init_info.PipelineInfoMain.RenderPass = g_MainWindowData.RenderPass;
    init_info.PipelineInfoMain.Subpass = 0;
    init_info.PipelineInfoMain.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
    init_info.CheckVkResultFn = check_vk_result;
    ImGui_ImplVulkan_Init(&init_info);
}

EditorManager::Theme EditorManager::GetTheme() const { return s_Theme; }

void EditorManager::SetTheme(Theme theme)
{
    if (theme == s_Theme) return;
    s_Theme = theme;
    s_ThemeDirty = true; // Apply before NewFrame, never halfway through rendering a menu.
    const std::string path = ThemeSettingsPath();
    std::ofstream out(std::filesystem::u8path(path));
    out << (theme == Theme::OrangeWhite ? "orange-white" : "blue-black") << '\n';
    out.flush();
    if (!out) LOGW("[Editor] Failed to save theme preference: %s", path.c_str());
}

void EditorManager::UpdateUiScale()
{
    if (s_ThemeDirty) {
        ApplyThemeColors();
        ApplyUiScale(s_UiScale);
        s_ThemeDirty = false;
    }
    if (s_UiWindow == nullptr) return;

    // 每帧跟随窗口实际所在显示器的缩放：覆盖"窗口拖到不同 DPI 的显示器"、
    // "运行中修改系统缩放"两类启动时无法预知的变化。
    float scale = SDL_GetWindowDisplayScale(s_UiWindow);
    if (scale <= 0.0f) {
        SDL_DisplayID displayId = SDL_GetDisplayForWindow(s_UiWindow);
        if (displayId != 0) scale = SDL_GetDisplayContentScale(displayId);
    }
    if (scale <= 0.0f) return;
    scale = std::clamp(scale, 1.0f, 4.0f);
    if (std::fabs(scale - s_UiScale) < 0.01f) return;

    LOGI("[Editor] UI scale changed: %.2f -> %.2f (monitor/DPI change)", s_UiScale, scale);
    ApplyUiScale(scale);
}

void EditorManager::ShutdownImGui() {
    s_UiWindow = nullptr; // DPI 跟随停止；重新 Attach 时由 InitImGui 重新绑定
    ImGui_ImplVulkan_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
}

void EditorManager::Cleanup() {
    m_TexturePool.reset();
    Editor::TextureCacheManager::GetInstance().ClearCache();
}

void EditorManager::RenderDockingLayout() {
    Editor::DockingLayout::GetInstance().RenderDockingLayout();
    
    m_showSceneView = Editor::DockingLayout::GetInstance().m_showSceneView;
    m_showGameView = Editor::DockingLayout::GetInstance().m_showGameView;
    m_showAssetsWindow = Editor::DockingLayout::GetInstance().m_showAssetsWindow;
    m_showLogWindow = Editor::DockingLayout::GetInstance().m_showLogWindow;
    m_showGizmoAxis = Editor::DockingLayout::GetInstance().m_showGizmoAxis;
    m_isGameRunning = Editor::DockingLayout::GetInstance().m_isGameRunning;
    m_isGamePaused = Editor::DockingLayout::GetInstance().m_isGamePaused;
}

void EditorManager::RenderSceneView() {
    Editor::SceneViewWindow::GetInstance().Render(m_showSceneView);
}

void EditorManager::RenderSceneViewWithGizmo(const glm::mat4& view, const glm::mat4& proj, ECS::Entity selectedEntity, GizmoMode gizmoMode, bool showAxis) {
    Editor::SceneViewWindow::GetInstance().SetGizmoMode(static_cast<Editor::GizmoMode>(gizmoMode));
    Editor::SceneViewWindow::GetInstance().SetShowGizmoAxis(showAxis);
    Editor::SceneViewWindow::GetInstance().RenderWithGizmo(m_showSceneView, view, proj, selectedEntity);
}

void EditorManager::RenderGizmo(const glm::mat4& view, const glm::mat4& proj, ECS::Entity selectedEntity, GizmoMode gizmoMode, bool showAxis) {
    if (selectedEntity == ECS::INVALID_ENTITY || !showAxis) return;
    
    auto& coordinator = ECS::Coordinator::GetInstance();
    if (!coordinator.HasComponent<ECS::TransformComponent>(selectedEntity)) return;
    
    ImGuizmo::SetOrthographic(false);
    ImGuizmo::SetDrawlist(ImGui::GetWindowDrawList());
    
    ImVec2 windowPos = ImGui::GetWindowPos();
    ImVec2 contentMin = ImGui::GetCursorScreenPos();
    ImVec2 contentMax = ImGui::GetContentRegionAvail();
    
    ImGuizmo::SetRect(contentMin.x, contentMin.y, contentMax.x, contentMax.y);
    
    glm::mat4 modelMatrix = ECS::SceneECS::GetInstance().GetWorldMatrix(selectedEntity);
    
    ImGuizmo::OPERATION operation = ImGuizmo::TRANSLATE;
    switch (gizmoMode) {
        case GizmoMode::Translate: operation = ImGuizmo::TRANSLATE; break;
        case GizmoMode::Rotate: operation = ImGuizmo::ROTATE; break;
        case GizmoMode::Scale: operation = ImGuizmo::SCALE; break;
    }
    
    ImGuizmo::MODE mode = ImGuizmo::LOCAL;
    
    float deltaMatrix[16] = {0};
    bool manipulated = ImGuizmo::Manipulate(
        glm::value_ptr(view),
        glm::value_ptr(proj),
        operation,
        mode,
        glm::value_ptr(modelMatrix),
        deltaMatrix
    );
    
    if (manipulated || ImGuizmo::IsUsing()) {
        auto& transform = coordinator.GetComponent<ECS::TransformComponent>(selectedEntity);
        glm::vec3 skew;
        glm::vec4 perspective;
        glm::decompose(modelMatrix, transform.scale, transform.rotation, transform.position, skew, perspective);
        transform.MarkDirty(); // ImGuizmo 写回 scale/rotation/position,世界矩阵缓存需失效
        if (g_PhysicsSystemPtr) {
            g_PhysicsSystemPtr->SyncModelTransforms();
        }
    }
}

void EditorManager::RenderAssetsWindow() {
    Editor::AssetsWindow::GetInstance().Render(m_showAssetsWindow);
}

void EditorManager::RenderLogWindow() {
    Editor::LogWindow::GetInstance().Render(m_showLogWindow);
    // Begin 的关闭按钮直接修改传入引用；写回布局状态，避免下一帧被旧值重新打开。
    Editor::DockingLayout::GetInstance().m_showLogWindow = m_showLogWindow;
}

void EditorManager::RenderGameView() {
    Editor::DockingLayout::GetInstance().RenderGameView();
}

void EditorManager::RenderMainToolbar() {
    Editor::DockingLayout::GetInstance().RenderMainToolbar();
}

void EditorManager::SetAssetsRootPath(const std::string& path) {
    Editor::AssetsWindow::GetInstance().SetAssetsRootPath(path);
}

bool EditorManager::SaveMaterialToFile(const std::string& filePath, const ECS::MaterialComponent& material) {
    return Editor::MaterialEditor::GetInstance().SaveMaterialToFile(filePath, material);
}

bool EditorManager::LoadMaterialFromFile(const std::string& filePath, ECS::MaterialComponent& material) {
    return Editor::MaterialEditor::GetInstance().LoadMaterialFromFile(filePath, material);
}

void EditorManager::EditMaterial(const std::string& filePath) {
    Editor::MaterialEditor::GetInstance().EditMaterial(filePath);
}

void EditorManager::UpdateAssetCache() {
    Editor::AssetsWindow::GetInstance().UpdateAssetCache();
}
