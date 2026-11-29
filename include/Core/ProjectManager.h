#pragma once
// ProjectManager.h - engine root + selected project + asset path resolution.
// Engine assets (shaders, fonts, default textures) always come from the engine
// install root. Desktop project assets and gameplay code come from the selected
// project root; no project is selected implicitly.
// Supports:
//   --project <dir>   explicit project root (project.json)
//   auto-detect       walk up from the exe dir to find the engine root only.
#include <string>
#include <vector>

// 资源区=项目目录本身（Unity 式）；assets[] 记录项目资源（新增资源时加入，构建/打包仅需必要文件）。
struct ProjectManifest {
    bool valid = false;
    int formatVersion = 1;       // missing on legacy manifests; written as v1
    std::string name;      // 项目名（项目列表显示）
    std::string scene;     // 场景文件，相对项目目录
    std::string game;      // 游戏插件名
    std::string resourceRoot; // 资源区（相对项目目录；默认 "."）
    std::string codeRoot;     // 玩法源码根（相对项目目录；默认 "games"）
    bool runtimeSettingsOverlay = false; // 是否启用项目专属的运行时图形设置面板
    bool standalone2D = false;
    bool runtimePhysics2D = false;
    bool runtimeWorldSprites = false;
    bool runtimeAudio = false;
    std::vector<std::string> assets; // 资源清单：内部资源相对项目目录，外部链接为绝对路径
    // 编辑器 SceneView 自由相机使用的后处理链；为空时使用引擎默认链。
    std::string editorPostProcessChain;
};

// 引擎启动窗口与编辑器 SceneView/GameView 内部渲染目标的显示设置。
// 两者刻意分开：前者保存后下次启动生效，后者可在运行中的编辑器请求资源重建后生效。
struct EngineDisplaySettings {
    static constexpr int kDefaultEngineWidth = 1920;
    static constexpr int kDefaultEngineHeight = 1040;
    static constexpr int kDefaultViewportWidth = 1920;
    static constexpr int kDefaultViewportHeight = 1080;

    int engineWidth = kDefaultEngineWidth;
    int engineHeight = kDefaultEngineHeight;
    int viewportWidth = kDefaultViewportWidth;
    int viewportHeight = kDefaultViewportHeight;
};

class ProjectManager {
public:
    static ProjectManager& GetInstance();

    // Parse argc/argv for --project; auto-detect only the engine install root.
    bool Initialize(int argc, char* argv[]);

    // 运行时切换项目根（项目管理器选择项目后调用）。
    // 项目目录必须含 project.json；资源区按清单中的 resourceRoot 解析。
    bool SetProjectRoot(const std::string& dir);
    // 进入项目管理器时清除当前项目上下文，避免旧项目继续被解析或访问。
    void ClearProjectRoot();

    // Project asset path: <project>/<path>（项目根相对，与写盘侧
    // SceneSerializer::ConvertToRelativePath 构成闭环；resourceRoot 只划定
    // 编辑器内容浏览器范围，不参与解析）。engine/ 前缀解析到引擎根。
    // ../ 引用与未选择项目时的相对路径均返回空字符串（后者防止误读 CWD）。
    std::string ResolveAssetPath(const std::string& path) const;

    // Engine asset path: <engine>/engine/<path> (shaders, fonts, default textures)
    std::string GetEngineAssetPath(const std::string& path) const;

    bool IsExplicitProject() const { return m_explicitProject; }
    bool HasActiveProject() const { return !m_projectRoot.empty(); }
    const std::string& GetProjectRoot() const { return m_projectRoot; }
    const std::string& GetEngineRoot() const { return m_engineRoot; }
    const EngineDisplaySettings& GetEngineDisplaySettings() const {
        return m_engineDisplaySettings;
    }
    bool SetEngineDisplaySettings(const EngineDisplaySettings& settings,
                                  std::string* errorMessage = nullptr);
    std::string GetAssetsDir() const { return m_assetsDir; }
    std::string GetCodeDir() const;

    // ===== 当前场景 =====
    // 项目场景的规范绝对路径：project.json 的 scene 字段经资源区解析后的结果。
    // 项目未选或清单未声明 scene 时为空。工具栏「保存/重载」、Ctrl+S 与自动快照
    // 都以它为准；不再使用旧式 auto_save.json。
    std::string GetManifestScenePath() const;

    // 当前正在编辑的场景路径。项目打开时取自 manifest.scene；用户经
    // 「文件 → 加载场景」打开别的文件后随之更新。为空时回退到 manifest 场景，
    // 因此调用方只需读这一个函数即可拿到"当前该存到哪儿"。
    std::string GetActiveScenePath() const;
    // 设置当前场景；传空则回退到 manifest 场景。路径原样保存（Android 为
    // APK 内相对路径，不可绝对化），调用方负责传入已解析的路径。
    void SetActiveScenePath(const std::string& path);

    const ProjectManifest& GetManifest() const { return m_manifest; }
    bool HasManifest() const { return m_manifest.valid; }
    bool IsManifestProject() const { return m_manifest.valid; }

    // 项目资产白名单：只允许清单 assets[] 中的文件/目录进入资产浏览器。
    bool IsProjectAsset(const std::string& path, bool directory) const;
    // True for source paths outside resourceRoot (including elsewhere in the project).
    bool IsLinkedAsset(const std::string& path) const;
    std::string GetProjectRelativePath(const std::string& path) const;
    bool RegisterProjectAsset(const std::string& path);
    bool UnregisterProjectAsset(const std::string& path);
    bool RenameProjectAsset(const std::string& oldPath, const std::string& newPath);
    bool SaveManifest();
    bool ReloadManifest();

    // 创建标准项目目录：project.json + scenes/main.json，返回创建出的项目目录是否成功。
    bool CreateProject(const std::string& parentDirectory,
                       const std::string& projectName,
                       std::string* errorMessage = nullptr);

    //   - 绝对路径 → 原样；相对路径 → 拼到引擎根（projects.json 与引擎根同目录）。
    //   发布目录移动后相对路径仍有效，绝对路径会失效。
    std::string ResolveProjectPath(const std::string& path) const;

    // 把引擎根内的绝对路径转成相对（存 projects.json 用）；根外路径保持绝对。
    std::string ToProjectRelativePath(const std::string& path) const;

private:
    ProjectManager() = default;
    std::string DetectEngineRoot() const;
    void LoadManifest(const std::string& manifestPath);
    void LoadEngineDisplaySettings();
    bool m_explicitProject = false;
    std::string m_engineRoot;
    std::string m_projectRoot;
    std::string m_assetsDir;
    std::string m_activeScenePath; // 当前编辑场景（绝对路径）；空=用 manifest 场景
    ProjectManifest m_manifest;
    EngineDisplaySettings m_engineDisplaySettings;
};
