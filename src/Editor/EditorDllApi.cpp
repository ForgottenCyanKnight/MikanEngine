// EditorDllApi.cpp - Editor.dll entry points
// The runtime (Game.dll) loads this module at startup if present and calls
// these functions to enter editor mode. Everything editor-specific lives here:
// ImGui, docking windows, gizmos, asset browser, previews.
#include "EditorManager.h"
#include "Editor/HierarchyWindow.h"

#include "Editor/MRTDebugWindow.h"
#include "Editor/MaterialEditorWindow.h"
#include "Editor/SceneViewWindow.h"
#include "Editor/GameViewWindow.h"
#include "Editor/PropertiesWindow.h"
#include "Editor/ControlPanelWindow.h"
#include "Editor/CommandConsoleWindow.h"
#include "Editor/ProjectManagerWindow.h"
#include "Editor/UndoManager.h"
#include "Editor/ToolbarWindow.h"
#include <algorithm>
#include "SceneSerializer.h"
#include "Core/ProjectManager.h"
#include "Core/AssetHotReload.h"
#include "Core/Utf8Path.h"
#include "Core/Log.h"
#include "Core/I18n.h"
#include "Rendering/PostProcessChain.h"
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#endif
#include "EngineGlobal.h"
#include "EngineConfig.h"
#include "VulkanManager.h"
#include "Camera.h"
#include "ECS/SceneECS.h"
#include "RenderTarget.h"
#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_vulkan.h>
#include "ImGuizmo.h"
#include <glm/gtc/matrix_transform.hpp>

// Game.dll globals consumed by the editor
extern MIKAN_API RenderTarget g_SceneRenderTarget;
extern MIKAN_API RenderTarget g_GameRenderTarget;


#ifdef _WIN32
#define MIKAN_EDITOR_EXPORT __declspec(dllexport)
extern "C" MIKAN_API bool MikanEngine_ReloadCurrentGame();
#else
#define MIKAN_EDITOR_EXPORT __attribute__((visibility("default")))
#endif

// Last compile error log (shown in an editor popup when auto-recompile fails)
static std::string g_compileErrorLog;

const std::string& GetLastCompileErrorLog() { return g_compileErrorLog; }
void ClearCompileError() { g_compileErrorLog.clear(); }

// Editor-side: compile games/ plugins and hot-reload the current game (needs game stopped)
void ReloadGamePluginAction() {
#ifdef _WIN32
    LOGI("[Editor] F5 hot-reload triggered");
    if (Editor::ToolbarWindow::GetInstance().IsGameRunning()) {
        LOGW("[Editor] Stop the game first, then reload plugin");
        return;
    }
    // 使用引擎工具脚本，但把当前项目传入，避免重新扫描仓库内其他 games/。
    const std::string root = ProjectManager::GetInstance().GetEngineRoot();
    const std::string projectRoot = ProjectManager::GetInstance().GetProjectRoot();
    if (projectRoot.empty()) {
        g_compileErrorLog = "No project selected; gameplay compilation skipped";
        LOGE("[Editor] Cannot compile gameplay without a selected project");
        return;
    }
    const std::string logPath = root + "out/build/games_compile.log";
    const std::string cmd = "powershell -NoProfile -ExecutionPolicy Bypass -File \"" +
        root + "tools/compile_games.ps1\" -ProjectPath \"" + projectRoot +
        "\" > \"" + logPath + "\" 2>&1";
    int rc = std::system(cmd.c_str());
    if (rc == 0) {
        g_compileErrorLog.clear();
        if (MikanEngine_ReloadCurrentGame()) {
            LOGI("[Editor] Game plugin hot-reloaded (engine not restarted)");
        } else {
            LOGE("[Editor] Reload failed (active game is not a plugin)");
        }
    } else {
        // Read the compile log for the popup
        std::ifstream in(logPath);
        if (in.is_open()) {
            g_compileErrorLog.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        }
        if (g_compileErrorLog.empty()) {
            g_compileErrorLog = "compile_games.ps1 failed (rc=" + std::to_string(rc) + ")";
        }
        LOGE("[Editor] Plugin compile failed (code=%d), see %s", rc, logPath.c_str());
    }
#else
    g_compileErrorLog = "Gameplay plugin compilation and hot reload require Windows.";
#endif
}

// Editor-side: assemble a standalone game package for the selected project.
static std::string g_publishMessage;

const std::string& GetLastPublishMessage() { return g_publishMessage; }
void ClearPublishMessage() { g_publishMessage.clear(); }

#ifdef _WIN32
namespace {

std::wstring QuoteProcessArgument(const std::wstring& value) {
    return L"\"" + value + L"\"";
}

bool RunPublishScript(const std::string& engineRoot,
                      const std::string& projectRoot,
                      const std::string& outputDirectory,
                      const std::string& logPath,
                      DWORD& exitCode,
                      std::string& errorMessage) {
    const std::wstring engineRootWide = mikanpath::Utf8ToWide(engineRoot);
    const std::wstring scriptWide = mikanpath::Utf8ToWide(engineRoot + "tools/publish.ps1");
    const std::wstring projectWide = mikanpath::Utf8ToWide(projectRoot);
    const std::wstring outputWide = mikanpath::Utf8ToWide(outputDirectory);
    const std::wstring logWide = mikanpath::Utf8ToWide(logPath);

    SECURITY_ATTRIBUTES securityAttributes{};
    securityAttributes.nLength = sizeof(securityAttributes);
    securityAttributes.bInheritHandle = TRUE;
    HANDLE logFile = CreateFileW(logWide.c_str(), GENERIC_WRITE,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE,
                                 &securityAttributes, CREATE_ALWAYS,
                                 FILE_ATTRIBUTE_NORMAL, nullptr);
    if (logFile == INVALID_HANDLE_VALUE) {
        errorMessage = "无法创建发布日志文件: " + logPath;
        return false;
    }

    HANDLE nullInput = CreateFileW(L"NUL", GENERIC_READ,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE,
                                   &securityAttributes, OPEN_EXISTING,
                                   FILE_ATTRIBUTE_NORMAL, nullptr);
    if (nullInput == INVALID_HANDLE_VALUE) {
        CloseHandle(logFile);
        errorMessage = "无法初始化发布进程输入句柄";
        return false;
    }

    std::wstring command = L"powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -File " +
        QuoteProcessArgument(scriptWide) + L" -ProjectPath " +
        QuoteProcessArgument(projectWide) + L" -OutDir " +
        QuoteProcessArgument(outputWide);
    std::vector<wchar_t> commandLine(command.begin(), command.end());
    commandLine.push_back(L'\0');

    STARTUPINFOW startupInfo{};
    startupInfo.cb = sizeof(startupInfo);
    startupInfo.dwFlags = STARTF_USESTDHANDLES;
    startupInfo.hStdInput = nullInput;
    startupInfo.hStdOutput = logFile;
    startupInfo.hStdError = logFile;

    PROCESS_INFORMATION processInfo{};
    const BOOL started = CreateProcessW(
        nullptr,
        commandLine.data(),
        nullptr,
        nullptr,
        TRUE,
        CREATE_NO_WINDOW,
        nullptr,
        engineRootWide.c_str(),
        &startupInfo,
        &processInfo);
    const DWORD createProcessError = started ? ERROR_SUCCESS : GetLastError();
    CloseHandle(nullInput);
    CloseHandle(logFile);

    if (!started) {
        errorMessage = "无法启动发布脚本（Win32 error=" +
            std::to_string(createProcessError) + ")";
        return false;
    }

    WaitForSingleObject(processInfo.hProcess, INFINITE);
    if (!GetExitCodeProcess(processInfo.hProcess, &exitCode)) {
        exitCode = 1;
        errorMessage = "无法读取发布脚本退出码";
    }
    CloseHandle(processInfo.hThread);
    CloseHandle(processInfo.hProcess);
    return errorMessage.empty();
}

} // namespace
#endif

void PublishProjectAction(const std::string& outputDirectory) {
    g_publishMessage.clear();
    if (outputDirectory.empty()) return;

    const std::string projectRoot = ProjectManager::GetInstance().GetProjectRoot();
    if (projectRoot.empty() || !ProjectManager::GetInstance().HasManifest()) {
        g_publishMessage = "发布失败：当前没有打开项目清单（project.json）。";
        return;
    }

    const std::string engineRoot = ProjectManager::GetInstance().GetEngineRoot();
    if (engineRoot.empty()) {
        g_publishMessage = "发布失败：无法定位引擎根目录。";
        return;
    }

    const std::string logPath = engineRoot + "out/build/publish.log";
#ifdef _WIN32
    DWORD exitCode = 1;
    std::string launchError;
    if (!RunPublishScript(engineRoot, projectRoot, outputDirectory, logPath,
                          exitCode, launchError)) {
        g_publishMessage = "发布失败：" + launchError + "\n日志：" + logPath;
        return;
    }
    if (exitCode == 0) {
        g_publishMessage = "发布完成。\n输出目录：" + outputDirectory +
                           "\nEditor.dll 未包含在发布包中。";
        LOGI("[Editor] Project package created: %s", outputDirectory.c_str());
    } else {
        g_publishMessage = "发布失败（退出码 " + std::to_string(exitCode) +
                           "）。\n日志：" + logPath;
        LOGE("[Editor] Project package failed (exit=%lu), see %s",
                static_cast<unsigned long>(exitCode), logPath.c_str());
    }
#else
    g_publishMessage = "发布失败：当前平台暂未实现系统发布进程调用。";
#endif
}

extern "C" {

MIKAN_EDITOR_EXPORT bool MikanEditor_Attach(SDL_Window* window, int w, int h, float scale)
{
    EditorManager::GetInstance().InitImGui(window, w, h, scale);
    EditorManager::GetInstance().Init();
    // 视口面板采样"显示附件"（合成 subpass 输出）——编辑视口与游戏输出同一管线
    EditorManager::GetInstance().SetSceneViewDescriptorSet(g_SceneRenderTarget.GetDisplayDescriptorSet());
    EditorManager::GetInstance().SetGameViewDescriptorSet(g_GameRenderTarget.GetDisplayDescriptorSet());
    return true;
}

MIKAN_EDITOR_EXPORT void MikanEditor_RenderFrame()
{
    // DPI 跟随：系统缩放/窗口跨显示器变化时重建样式与字体缩放，必须在 NewFrame 之前。
    EditorManager::GetInstance().UpdateUiScale();
    ImGui_ImplSDL3_NewFrame();
    ImGui_ImplVulkan_NewFrame();
    ImGui::NewFrame();

    // Game mode keeps only the lightweight control-panel overlay. Gizmo state
    // and editor interaction are not consumed by the direct game output path.
    const bool editorGameMode = g_RunMode == RunMode::Game;
    if (!editorGameMode) {
        ImGuizmo::BeginFrame();
    }

    {
        const bool running = Editor::ToolbarWindow::GetInstance().IsGameRunning() &&
                             !Editor::ToolbarWindow::GetInstance().IsGamePaused();
        // Switching to direct Game mode is also a non-editable runtime view,
        // even when the toolbar's Play button is not active. Otherwise the
        // undo detector serializes the whole scene every few frames while the
        // user is only measuring game-mode performance.
        const bool recordUndo = !editorGameMode && !running;
        static bool s_wasRecording = true;
        if (recordUndo != s_wasRecording) {
            Editor::UndoManager::GetInstance().SetRecordingEnabled(recordUndo);
        }
        s_wasRecording = recordUndo;
        if (recordUndo) {
            Editor::UndoManager::GetInstance().UpdateFrameDetection();
        }
    }

    // Keyboard equivalents of the toolbar, also usable by editor automation.
    if(!editorGameMode&&!g_ProjectSelectionPending&&!ImGui::GetIO().WantTextInput){
        auto& toolbar=Editor::ToolbarWindow::GetInstance();
        if(ImGui::IsKeyPressed(ImGuiKey_F7,false)){
            if(!toolbar.IsGameRunning()){toolbar.SetGameRunning(true);toolbar.SetGamePaused(false);Editor::GameViewWindow::GetInstance().RequestFocus();}
            else toolbar.SetGamePaused(!toolbar.IsGamePaused());
        }
        if(ImGui::IsKeyPressed(ImGuiKey_F8,false)){toolbar.SetGameRunning(false);toolbar.SetGamePaused(false);}
    }

    if (!editorGameMode && !g_ProjectSelectionPending && ImGui::IsKeyPressed(ImGuiKey_F5, false)) {
        ReloadGamePluginAction();
    }

    // F6：手动触发资产热重载扫描。只置请求标志，真正的扫描/重载在下一帧
    // VulkanFrameLoop 的 GPU 空闲安全点执行（与 ShaderHotReload 同一位置）。
    if (!editorGameMode && !g_ProjectSelectionPending && ImGui::IsKeyPressed(ImGuiKey_F6, false)) {
        AssetHotReload::GetInstance().RequestManualRescan();
    }

    {
        ImGuiIO& io = ImGui::GetIO();
        if (!editorGameMode && !g_ProjectSelectionPending && io.KeyCtrl && !io.WantTextInput) {
            if (ImGui::IsKeyPressed(ImGuiKey_Z, false)) {
                Editor::UndoManager::GetInstance().Undo();
            } else if (ImGui::IsKeyPressed(ImGuiKey_Y, false)) {
                Editor::UndoManager::GetInstance().Redo();
            } else if (ImGui::IsKeyPressed(ImGuiKey_S, false)) {
                // Ctrl+S 与工具栏「保存」共用同一实现：写回当前项目场景文件
                // （project.json 的 scene 字段），不再落到旧式 auto_save.json。
                Editor::ToolbarWindow::GetInstance().SaveActiveScene();
            }
        }
    }

    if (g_ProjectSelectionPending) {
        Editor::ProjectManagerWindow::GetInstance().SetVisible(true);
        Editor::ProjectManagerWindow::GetInstance().Render();
    }
    else if (g_RunMode == RunMode::Game)
    {
        // Game mode is rendered directly into the swapchain. Only the control
        // panel remains as an ImGui overlay; do not sample GameRT a second time.
        Editor::ControlPanelWindow::GetInstance().Render();
    }
    else
    {
        // Editor mode: full UI
        // Docking layout + modular editor windows
        EditorManager::GetInstance().RenderDockingLayout();
        if (g_ProjectSelectionPending) {
            // 项目菜单可能在 RenderDockingLayout 内被点击；同一帧立即切换
            // 到项目管理器，避免旧场景窗口和控制面板再绘制一帧。
            Editor::ProjectManagerWindow::GetInstance().Render();
        } else {
            Editor::HierarchyWindow::GetInstance().Render();
            Editor::MRTDebugWindow::GetInstance().Render();
            Editor::MaterialEditorWindow::GetInstance().Render();

            // Scene view (with gizmo) 鈥斺€?2D 娓告垙涓嶆樉绀?3D gizmo(2D 瀹炰綋鐢?GameView 鐨?2D gizmo 澶勭悊)
            ECS::Entity selectedEntity = ECS::SceneECS::GetInstance().GetSelectedEntity();
            if (!g_SceneIs2D) {
                glm::mat4 view = g_Camera.GetViewMatrix();
                const float renderWidth = g_SceneRenderTarget.GetWidth() > 0
                    ? static_cast<float>(g_SceneRenderTarget.GetWidth()) : static_cast<float>(g_MainWindowData.Width);
                const float renderHeight = g_SceneRenderTarget.GetHeight() > 0
                    ? static_cast<float>(g_SceneRenderTarget.GetHeight()) : static_cast<float>(g_MainWindowData.Height);
                glm::mat4 proj = glm::perspective(glm::radians(g_Camera.FieldOfView),
                    renderWidth / std::max(renderHeight, 1.0f),
                    EngineConfig::NEAR_PLANE, g_Camera.FarPlane);
                Editor::SceneViewWindow::GetInstance().SetGizmoMode(static_cast<Editor::GizmoMode>(g_GizmoMode));
                Editor::SceneViewWindow::GetInstance().SetShowGizmoAxis(g_ShowAxis);
                Editor::SceneViewWindow::GetInstance().RenderWithGizmo(EditorManager::GetInstance().m_showSceneView, view, proj, selectedEntity);
            } else {
                Editor::SceneViewWindow::GetInstance().Render(EditorManager::GetInstance().m_showSceneView);
            }

            if (EditorManager::GetInstance().m_showGameView)
                Editor::GameViewWindow::GetInstance().Render(EditorManager::GetInstance().m_showGameView);

            EditorManager::GetInstance().RenderAssetsWindow();
            EditorManager::GetInstance().RenderLogWindow();
            Editor::PropertiesWindow::GetInstance().Render();
            Editor::CommandConsoleWindow::GetInstance().Render();
            Editor::ControlPanelWindow::GetInstance().Render();
            // 编辑器运行中也可从“项目”菜单打开项目管理器，切换或导入项目。
            Editor::ProjectManagerWindow::GetInstance().Render();
        }
    }

    // Virtual joystick overlay (drawn before ImGui::Render so the draw list is valid)
    if (!g_ProjectSelectionPending) {
        g_InputController.RenderTouchControls();
    }

    // Sync editor settings to Game.dll globals for the render pipeline
    // 仅当窗口可见且为激活标签页时才渲染对应视图（后台/未激活标签不渲染内容）
    if (g_ProjectSelectionPending || g_RunMode == RunMode::Game) {
        g_ShowSceneView = false;
        g_ShowGameView = false;
        g_EditorPlayViewActive = false;
    } else {
        g_ShowSceneView = EditorManager::GetInstance().m_showSceneView && Editor::SceneViewWindow::GetInstance().IsVisible();
        g_ShowGameView = EditorManager::GetInstance().m_showGameView && Editor::GameViewWindow::GetInstance().IsVisible();
        // Dock visibility alone allows both split viewports to trace every frame.
        // Keep the last focused viewport when editing another panel; only its RT
        // chain advances. Raster viewports retain their existing Hi-Z behavior.
        static bool activeGameViewport = false;
        ImGuiWindow* sceneWindow = ImGui::FindWindowByName(I18n::WindowTitle("场景视图", "editor.scene_view").c_str());
        ImGuiWindow* gameWindow = ImGui::FindWindowByName(I18n::WindowTitle("游戏视图", "editor.game_view").c_str());
        for (ImGuiWindow* focused = ImGui::GetCurrentContext()->NavWindow; focused; focused = focused->ParentWindow) {
            if (focused == sceneWindow) { activeGameViewport = false; break; }
            if (focused == gameWindow) { activeGameViewport = true; break; }
        }
        if (activeGameViewport && !g_ShowGameView && g_ShowSceneView) activeGameViewport = false;
        else if (!activeGameViewport && !g_ShowSceneView && g_ShowGameView) activeGameViewport = true;
        if (g_SceneChain.UsesHardwareRayTracing() && activeGameViewport) g_ShowSceneView = false;
        if (g_GameChain.UsesHardwareRayTracing() && !activeGameViewport) g_ShowGameView = false;
        // 仅"播放中 + 游戏视图为前台激活窗口"才允许 WASD 切换输入目标到游戏内
        // 场景相机；编辑态恒为 false，游戏相机保持场景摆放位置。与 g_ShowGameView
        // 同帧同步，主循环下一帧相机更新时读取（ImGui NewFrame 之前，读取安全）。
        g_EditorPlayViewActive =
            g_ShowGameView && Editor::ToolbarWindow::GetInstance().IsGameRunning();
    }

    // 无限网格开关：网格（含原点三色坐标轴）由 Core 侧的 InfiniteGridRenderer 绘制，
    // 工具栏状态每帧同步过去（与上面的视图可见性同步同一时机）。
    g_ShowGrid = Editor::ToolbarWindow::GetInstance().IsShowGrid();

    ImGui::Render();
}

MIKAN_EDITOR_EXPORT void MikanEditor_Detach()
{
    EditorManager::GetInstance().Cleanup();
    EditorManager::GetInstance().ShutdownImGui();
}

MIKAN_EDITOR_EXPORT void MikanEditor_SetSceneViewDescriptor(VkDescriptorSet ds)
{
    EditorManager::GetInstance().SetSceneViewDescriptorSet(ds);
}

MIKAN_EDITOR_EXPORT void MikanEditor_SetGameViewDescriptor(VkDescriptorSet ds)
{
    EditorManager::GetInstance().SetGameViewDescriptorSet(ds);
}

MIKAN_EDITOR_EXPORT bool MikanEditor_IsGameRunning()
{
    return Editor::ToolbarWindow::GetInstance().IsGameRunning();
}

MIKAN_EDITOR_EXPORT bool MikanEditor_IsGamePaused()
{
    return Editor::ToolbarWindow::GetInstance().IsGamePaused();
}

} // extern "C"
