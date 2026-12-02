#include "Core/AssetIO.h"
// ProjectManager.cpp - engine root + project root + asset path resolution
#include "Core/Log.h"
#include "Core/LogStream.h"
#include "Core/EngineConfig.h"
#include "Core/ProjectManager.h"
#include "Core/ShaderBuildPlan.h"
#include "Core/Utf8Path.h"
#include "Core/ViewportResolution.h"
#include <SDL3/SDL.h>
#include <filesystem>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <memory>
#include <set>
#include <sstream>
#include <stdexcept>
#include <unordered_map>
#include <utility>
#include "json.hpp"

#ifdef _WIN32
#include <windows.h>
#endif

namespace {

namespace fs = std::filesystem;
constexpr int kCurrentProjectFormatVersion = 1;
constexpr int kCurrentEngineDisplaySettingsVersion = 1;
constexpr int kMinDisplayWidth = 640;
constexpr int kMinDisplayHeight = 360;
constexpr int kMaxDisplayWidth = 7680;
constexpr int kMaxDisplayHeight = 4320;
std::atomic<std::uint64_t> g_AtomicManifestSequence{0};

void EnableRuntimeFeature(ProjectManifest& manifest, const std::string& feature)
{
    if (feature == "physics2d") manifest.runtimePhysics2D = true;
    else if (feature == "world2d") manifest.runtimeWorldSprites = true;
    else if (feature == "audio") manifest.runtimeAudio = true;
    else throw std::invalid_argument("Unknown runtime feature: " + feature);
}

EngineDisplaySettings SanitizeEngineDisplaySettings(EngineDisplaySettings settings)
{
    settings.engineWidth = std::clamp(
        settings.engineWidth, kMinDisplayWidth, kMaxDisplayWidth);
    settings.engineHeight = std::clamp(
        settings.engineHeight, kMinDisplayHeight, kMaxDisplayHeight);
    const auto& preset = ViewportResolution::Closest(settings.viewportWidth, settings.viewportHeight);
    settings.viewportWidth = preset.width;
    settings.viewportHeight = preset.height;
    return settings;
}

bool WriteFileAtomically(const fs::path& destination, const std::string& contents)
{
    if (destination.empty()) return false;
    fs::path temporary = destination;
    temporary += ".tmp." +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) +
        "." + std::to_string(g_AtomicManifestSequence.fetch_add(1));

    auto removeTemporary = [&]() {
        std::error_code cleanupError;
        fs::remove(temporary, cleanupError);
    };

    {
        std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
        if (!output.is_open()) return false;
        output.write(contents.data(), static_cast<std::streamsize>(contents.size()));
        output.flush();
        if (!output.good()) {
            output.close();
            removeTemporary();
            return false;
        }
        output.close();
        if (!output.good()) {
            removeTemporary();
            return false;
        }
    }

#ifdef _WIN32
    HANDLE handle = CreateFileW(
        temporary.wstring().c_str(), GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        removeTemporary();
        return false;
    }
    const BOOL flushed = FlushFileBuffers(handle);
    CloseHandle(handle);
    if (!flushed || !MoveFileExW(
            temporary.wstring().c_str(), destination.wstring().c_str(),
            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        removeTemporary();
        return false;
    }
    return true;
#else
    std::error_code renameError;
    fs::rename(temporary, destination, renameError);
    if (renameError) {
        removeTemporary();
        return false;
    }
    return true;
#endif
}

std::string LowerAscii(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return value;
}

std::string PathComparisonKey(std::string value) {
#ifdef _WIN32
    return LowerAscii(std::move(value));
#else
    // Linux/Android paths are case-sensitive. Case folding merges distinct
    // assets and can incorrectly treat a different directory as a descendant.
    return value;
#endif
}

fs::path AbsoluteNormalizedPath(const std::string& value, std::error_code& ec) {
    fs::path path = fs::absolute(Utf8Path(value), ec);
    if (ec) return {};
    return path.lexically_normal();
}

std::string ComparablePathText(const fs::path& path) {
    std::string result = PathComparisonKey(GenericUtf8String(path.lexically_normal()));
    // m_projectRoot/m_assetsDir are intentionally stored with a trailing '/'.
    // Remove it before adding the separator used by the descendant check.
    while (result.size() > 1 && result.back() == '/') result.pop_back();
    return result;
}

bool IsSameOrDescendantPath(const fs::path& candidate, const fs::path& root) {
    const std::string candidateText = ComparablePathText(candidate);
    const std::string rootText = ComparablePathText(root);
    if (candidateText.empty() || rootText.empty()) return false;
    if (candidateText == rootText) return true;
    if (rootText == "/") return candidateText.front() == '/';
    return candidateText.size() > rootText.size() &&
           candidateText.rfind(rootText + "/", 0) == 0;
}

bool IsSameOrDescendantRelative(const std::string& candidate, const std::string& root) {
    const std::string candidateText = PathComparisonKey(candidate);
    const std::string rootText = PathComparisonKey(root);
    return candidateText == rootText ||
           (candidateText.size() > rootText.size() &&
            candidateText.rfind(rootText + "/", 0) == 0);
}

std::string NormalizeManifestPath(const std::string& value) {
    if (value.empty()) return {};
    fs::path path = Utf8Path(value).lexically_normal();
    if (path.is_absolute()) return {};
    std::string normalized = GenericUtf8String(path);
    while (normalized.rfind("./", 0) == 0) normalized.erase(0, 2);
    if (normalized == "." || normalized.empty() ||
        normalized == ".." || normalized.rfind("../", 0) == 0) {
        return {};
    }
    return normalized;
}

std::string WithTrailingSlash(const fs::path& path) {
    std::string result = GenericUtf8String(path.lexically_normal());
    if (!result.empty() && result.back() != '/') result.push_back('/');
    return result;
}

bool IsParentRelativePath(const std::string& path) {
    return path == ".." || path.rfind("../", 0) == 0 || path.rfind("..\\", 0) == 0;
}

fs::path ResolveResourceRoot(const std::string& projectRoot,
                             const std::string& resourceRoot) {
    std::error_code ec;
    const fs::path root = AbsoluteNormalizedPath(projectRoot, ec);
    if (ec || root.empty()) return {};

    const std::string normalizedResourceRoot =
        NormalizeManifestPath(resourceRoot.empty() ? "." : resourceRoot);
    const fs::path candidate = normalizedResourceRoot.empty()
        ? root
        : (root / Utf8Path(normalizedResourceRoot)).lexically_normal();
    return IsSameOrDescendantPath(candidate, root) ? candidate : root;
}

} // namespace

ProjectManager& ProjectManager::GetInstance() {
    static ProjectManager instance;
    return instance;
}

std::string ProjectManager::DetectEngineRoot() const {
    // Walk up from the exe dir, skipping build output dirs. The engine root is
    // the first directory whose engine/ contains compiled shaders (spv).
    // Build-output copies (x64-Release/engine) lack spv, so they are skipped.
    const char* base = SDL_GetBasePath();
    if (base) {
        // SDL returns UTF-8.  Constructing a Windows path from char* would
        // reinterpret Chinese characters through the active ANSI code page.
        std::filesystem::path p = Utf8Path(base);
        while (!p.empty()) {
            const std::string dir = Utf8String(p);
            const std::string lower = LowerAscii(GenericUtf8String(p));
            bool isBuildDir = lower.find("out/build") != std::string::npos ||
                              lower.find("x64-release") != std::string::npos ||
                              lower.find("x64-debug") != std::string::npos;
            if ((!isBuildDir && std::filesystem::exists(p / "engine" / "shaders" / "spv")) ||
                std::filesystem::is_regular_file(p / "resources.pak")) {
                return WithTrailingSlash(p);
            }
            const std::filesystem::path parent = p.parent_path();
            if (parent.empty() || parent == p) break;
            p = parent;
        }
    }
    return "";
}

bool ProjectManager::Initialize(int argc, char* argv[]) {
#if defined(__ANDROID__) || defined(MIKAN_OPENHARMONY)
    if (!Core::AssetIO::MountDefault("")) {
        LOGE("[ProjectManager] Resource pack mount failed: %s", SDL_GetError());
        return false;
    }
    m_manifest = ProjectManifest{};
    m_engineDisplaySettings = EngineDisplaySettings{};
    m_engineRoot = "";
    m_projectRoot = "";
    m_assetsDir = "";
#ifdef __ANDROID__
    constexpr const char* marker = "mikan_runtime_2d.txt";
    SDL_PathInfo markerInfo{};
    if (Core::AssetIO::GetPathInfo(marker, &markerInfo) && markerInfo.type == SDL_PATHTYPE_FILE) {
        size_t length = 0;
        std::unique_ptr<void, decltype(&SDL_free)> data(Core::AssetIO::LoadFile(marker, &length), SDL_free);
        if (!data) {
            LOGE("[ProjectManager] Could not read packaged runtime profile: %s", SDL_GetError());
            return false;
        }
        try {
            std::istringstream contents(std::string(static_cast<const char*>(data.get()), length));
            std::string token;
            if (!(contents >> token) || token != "2d") {
                throw std::invalid_argument("Expected 2d profile marker");
            }
            m_manifest.standalone2D = true;
            while (contents >> token) EnableRuntimeFeature(m_manifest, token);
        } catch (const std::exception& ex) {
            LOGE("[ProjectManager] Invalid packaged runtime profile: %s", ex.what());
            return false;
        }
    }
#endif
    return true;
#else
    m_engineDisplaySettings = EngineDisplaySettings{};
    m_manifest = ProjectManifest{};
    m_explicitProject = false;
    m_projectRoot.clear();
    m_assetsDir.clear();

    // 1. Engine root: always auto-detected (contains compiled shaders)
    m_engineRoot = DetectEngineRoot();
    if (m_engineRoot.empty()) {
        LOGSTREAM(Error) << "[ProjectManager] Could not locate engine root (engine/shaders/spv).";
        m_engineRoot = "";
    }
    if (!m_engineRoot.empty() && !Core::AssetIO::MountDefault(m_engineRoot)) {
        LOGE("[ProjectManager] Resource pack mount failed: %s", SDL_GetError());
        return false;
    }
    LoadEngineDisplaySettings();

    // 2. Project root: only --project selects a desktop project. The engine
    // install root is never treated as a project or asset root implicitly.
    std::string projectArg;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i] ? argv[i] : "";
        if (a == "--project" && i + 1 < argc) { projectArg = argv[i + 1] ? argv[i + 1] : ""; i++; }
        else if (a.rfind("--project=", 0) == 0) { projectArg = a.substr(10); }
    }
    if (!projectArg.empty()) {
        if (!SetProjectRoot(projectArg)) {
            LOGSTREAM(Error) << "[ProjectManager] invalid --project directory: " << projectArg;
            return false;
        }
        LOGSTREAM(Info) << "[ProjectManager] Project root (explicit): " << m_projectRoot;
    }

    if (m_projectRoot.empty()) {
        LOGSTREAM(Info) << "[ProjectManager] No desktop project selected; waiting for project manager or --project.";
    }
    return !m_engineRoot.empty();
#endif
}

void ProjectManager::LoadEngineDisplaySettings()
{
    m_engineDisplaySettings = EngineDisplaySettings{};
    if (m_engineRoot.empty()) return;

    const fs::path settingsPath = Utf8Path(m_engineRoot) / "engine_settings.json";
    std::ifstream input(settingsPath);
    if (!input.is_open()) return;

    try {
        nlohmann::json json;
        input >> json;

        EngineDisplaySettings loaded;
        const auto readResolution = [&](const char* key, int& width, int& height) {
            if (!json.contains(key) || !json.at(key).is_object()) return;
            const auto& resolution = json.at(key);
            if (resolution.contains("width") &&
                (resolution.at("width").is_number_integer() ||
                 resolution.at("width").is_number_unsigned())) {
                width = resolution.at("width").get<int>();
            }
            if (resolution.contains("height") &&
                (resolution.at("height").is_number_integer() ||
                 resolution.at("height").is_number_unsigned())) {
                height = resolution.at("height").get<int>();
            }
        };

        readResolution("engineResolution", loaded.engineWidth, loaded.engineHeight);
        readResolution("viewportResolution", loaded.viewportWidth, loaded.viewportHeight);
        m_engineDisplaySettings = SanitizeEngineDisplaySettings(loaded);
        LOGSTREAM(Info) << "[ProjectManager] Display settings loaded: engine="
                  << m_engineDisplaySettings.engineWidth << "x"
                  << m_engineDisplaySettings.engineHeight << ", viewport="
                  << m_engineDisplaySettings.viewportWidth << "x"
                  << m_engineDisplaySettings.viewportHeight;
    } catch (const std::exception& ex) {
        LOGSTREAM(Error) << "[ProjectManager] Failed to parse engine_settings.json: "
                  << ex.what() << "; using defaults";
    }
}

bool ProjectManager::SetEngineDisplaySettings(const EngineDisplaySettings& settings,
                                               std::string* errorMessage)
{
    if (errorMessage) errorMessage->clear();
    const auto fail = [&](const std::string& message) {
        if (errorMessage) *errorMessage = message;
        return false;
    };

    if (m_engineRoot.empty()) {
        return fail("引擎根目录不可用，无法保存显示设置");
    }

    const EngineDisplaySettings sanitized = SanitizeEngineDisplaySettings(settings);
    nlohmann::json json;
    json["formatVersion"] = kCurrentEngineDisplaySettingsVersion;
    json["engineResolution"] = {
        {"width", sanitized.engineWidth},
        {"height", sanitized.engineHeight}
    };
    json["viewportResolution"] = {
        {"width", sanitized.viewportWidth},
        {"height", sanitized.viewportHeight}
    };

    try {
        const fs::path settingsPath = Utf8Path(m_engineRoot) / "engine_settings.json";
        if (!WriteFileAtomically(settingsPath, json.dump(2) + "\n")) {
            return fail("无法写入 engine_settings.json");
        }
        m_engineDisplaySettings = sanitized;
        LOGSTREAM(Info) << "[ProjectManager] Display settings saved: engine="
                  << sanitized.engineWidth << "x" << sanitized.engineHeight
                  << ", viewport=" << sanitized.viewportWidth << "x"
                  << sanitized.viewportHeight;
        return true;
    } catch (const std::exception& ex) {
        return fail(std::string("保存显示设置失败: ") + ex.what());
    }
}

bool ProjectManager::SetProjectRoot(const std::string& dir) {
    if (dir.empty()) return false;
    std::error_code ec;
    const std::filesystem::path projectPath = AbsoluteNormalizedPath(dir, ec);
    if (ec || projectPath.empty()) return false;
    const std::string d = WithTrailingSlash(projectPath);

    const ProjectManifest previousManifest = m_manifest;
    const bool previousExplicitProject = m_explicitProject;
    const std::string previousProjectRoot = m_projectRoot;
    const std::string previousAssetsDir = m_assetsDir;
    const std::string previousActiveScenePath = m_activeScenePath;
    const auto restorePreviousProject = [&]() {
        m_manifest = previousManifest;
        m_explicitProject = previousExplicitProject;
        m_projectRoot = previousProjectRoot;
        m_assetsDir = previousAssetsDir;
        m_activeScenePath = previousActiveScenePath;
    };

    m_manifest = ProjectManifest{}; // 切换项目时重置清单

    const std::string manifestPath = d + "project.json";
    SDL_PathInfo manifestInfo{};
    if (Core::AssetIO::GetPathInfo(manifestPath.c_str(), &manifestInfo) && manifestInfo.type == SDL_PATHTYPE_FILE) {
        LoadManifest(manifestPath);
        if (!m_manifest.valid) {
            restorePreviousProject();
            return false;
        }
        m_projectRoot = d;
        m_assetsDir = WithTrailingSlash(ResolveResourceRoot(d, m_manifest.resourceRoot));
        m_explicitProject = true;
        // 新项目默认编辑它自己声明的场景（必须在 m_assetsDir 就绪后解析）。
        m_activeScenePath = GetManifestScenePath();
        LOGSTREAM(Info) << "[ProjectManager] Project root (manifest): " << m_projectRoot
                  << " scene=" << m_manifest.scene << " game=" << m_manifest.game;
        return true;
    }

    restorePreviousProject();
    LOGSTREAM(Error) << "[ProjectManager] SetProjectRoot: project.json not found: " << d;
    return false;
}

std::string ProjectManager::GetManifestScenePath() const {
    if (!m_manifest.valid || m_manifest.scene.empty()) return {};
    return ResolveAssetPath(m_manifest.scene);
}

std::string ProjectManager::GetActiveScenePath() const {
    if (!m_activeScenePath.empty()) return m_activeScenePath;
    return GetManifestScenePath();
}

void ProjectManager::SetActiveScenePath(const std::string& path) {
    // 原样保存调用方给来的路径：桌面端是 ResolveAssetPath 解析出的绝对路径，
    // Android 端则是 APK 内的相对路径（如 scenes/main.json），不能在这里绝对化。
    m_activeScenePath = path;
}

std::string ProjectManager::ResolveProjectPath(const std::string& path) const {
    if (path.empty()) return path;
    // Windows 盘符或 UNC/绝对：原样
    if (path.size() > 1 && path[1] == ':') return path;
    if (path[0] == '/' || path[0] == '\\') return path;
    // 相对 → 拼引擎根
    std::string root = m_engineRoot.empty() ? std::string() : m_engineRoot;
    return root + path;
}

std::string ProjectManager::ToProjectRelativePath(const std::string& path) const {
    if (path.empty() || m_engineRoot.empty()) return path;
    std::error_code ec;
    std::filesystem::path abs =
        std::filesystem::absolute(Utf8Path(path), ec);
    std::filesystem::path root =
        std::filesystem::absolute(Utf8Path(m_engineRoot), ec);
    if (ec) return path;
    std::string absStr = GenericUtf8String(abs.lexically_normal());
    std::string rootStr = GenericUtf8String(root.lexically_normal());
    // Match complete path components using the platform's case rules.
    if (IsSameOrDescendantPath(abs, root) && absStr.size() > rootStr.size()) {
        std::string rel = absStr.substr(rootStr.size());
        if (!rel.empty() && rel[0] == '/') rel = rel.substr(1);
        return rel; // 如 "projects/example"
    }
    return path; // 引擎根外：保持绝对
}

void ProjectManager::LoadManifest(const std::string& manifestPath) {
    size_t size=0;
    std::unique_ptr<void,decltype(&SDL_free)> data(Core::AssetIO::LoadFile(manifestPath.c_str(),&size),SDL_free);
    if (!data) return;
    try {
        const auto* begin=static_cast<const char*>(data.get());
        nlohmann::json j=nlohmann::json::parse(begin,begin+size);
        if (j.contains("formatVersion")) {
            const auto& version = j.at("formatVersion");
            if ((!version.is_number_integer() && !version.is_number_unsigned()) ||
                version.get<int>() != kCurrentProjectFormatVersion) {
                LOGSTREAM(Error) << "[ProjectManager] Unsupported project formatVersion in "
                          << manifestPath << ": expected "
                          << kCurrentProjectFormatVersion;
                return;
            }
        }
        ProjectManifest loaded;
        loaded.valid = true;
        loaded.formatVersion = kCurrentProjectFormatVersion;
        loaded.name = j.value("name", std::string());
        loaded.scene = NormalizeManifestPath(j.value("scene", std::string()));
        loaded.game = j.value("game", std::string());
        loaded.resourceRoot = NormalizeManifestPath(
            j.value("resourceRoot", std::string(".")));
        if (loaded.resourceRoot.empty()) loaded.resourceRoot = ".";
        loaded.codeRoot = NormalizeManifestPath(
            j.value("codeRoot", std::string("games")));
        if (loaded.codeRoot.empty()) loaded.codeRoot = "games";
        loaded.runtimeSettingsOverlay = j.value("runtimeSettingsOverlay", false);
        const std::string runtimeProfile = j.value("runtimeProfile", std::string("full"));
        if (runtimeProfile != "full" && runtimeProfile != "2d") {
            throw std::invalid_argument("Unknown runtimeProfile: " + runtimeProfile);
        }
        loaded.standalone2D = runtimeProfile == "2d";
        if (j.contains("runtimeFeatures")) {
            const auto& features = j.at("runtimeFeatures");
            if (!loaded.standalone2D || !features.is_array()) {
                throw std::invalid_argument("runtimeFeatures must be an array in the 2d profile");
            }
            for (const auto& feature : features) EnableRuntimeFeature(loaded, feature.get<std::string>());
        }
        loaded.editorPostProcessChain = NormalizeManifestPath(
            j.value("editorPostProcessChain", std::string()));

        std::set<std::string> uniqueAssets;
        for (const auto& a : j.value("assets", nlohmann::json::array())) {
            if (!a.is_string()) continue;
            const auto path = Utf8Path(a.get<std::string>()).lexically_normal();
            const std::string asset = path.is_absolute()
                ? GenericUtf8String(path) : NormalizeManifestPath(a.get<std::string>());
            if (!asset.empty() && uniqueAssets.insert(PathComparisonKey(asset)).second) {
                loaded.assets.push_back(asset);
            }
        }
        std::sort(loaded.assets.begin(), loaded.assets.end());
        m_manifest = std::move(loaded);
        LOGSTREAM(Info) << "[ProjectManager] Manifest loaded: " << manifestPath
                  << " (assets=" << m_manifest.assets.size() << ")";
    } catch (const std::exception& ex) {
        m_manifest = ProjectManifest{};
        LOGSTREAM(Error) << "[ProjectManager] Failed to parse manifest " << manifestPath << ": " << ex.what();
    }
}

std::string ProjectManager::ResolveAssetPath(const std::string& path) const {
#if defined(__ANDROID__) || defined(MIKAN_OPENHARMONY)
    if (path.rfind("engine/", 0) == 0) return path.substr(7);
    return path;
#else
    if (path.empty()) return path;
    if (path[0] == '/' || path[0] == '\\' || (path.size() > 1 && path[1] == ':'))
        return path;
    // 序列化约定：场景里存储的相对路径一律为项目相对（写盘侧由
    // SceneSerializer::ConvertToRelativePath 保证），engine/ 前缀是唯一的
    // 引擎资产命名空间。此前对 ../ 前缀做静默剥离会把 ../../x 改写为 x
    // 再在项目内解析，语义被静默改变——现在直接拒绝。
    if (IsParentRelativePath(path)) {
        LOGSTREAM(Warn) << "[ProjectManager] ResolveAssetPath rejected parent-relative path: " << path;
        return {};
    }
    if (path.rfind("engine/", 0) == 0)
        return m_engineRoot.empty() ? path : m_engineRoot + path;
    if (m_projectRoot.empty()) {
        // A desktop relative project path is meaningful only after a project
        // has been selected. Returning an empty path prevents accidental
        // reads from the process working directory or the engine checkout.
        return {};
    }
    return m_projectRoot + path;
#endif
}

std::string ProjectManager::GetEngineAssetPath(const std::string& path) const {
#if defined(__ANDROID__) || defined(MIKAN_OPENHARMONY)
    // Mobile packages place engine assets at the same root as project assets.
    return path;
#else
    if (path.empty()) return path;
    if (path[0] == '/' || path[0] == '\\' || (path.size() > 1 && path[1] == ':'))
        return path;
    // 与 ResolveAssetPath 同策略：../ 引用直接拒绝，不做静默剥离。
    if (IsParentRelativePath(path)) {
        LOGSTREAM(Warn) << "[ProjectManager] GetEngineAssetPath rejected parent-relative path: " << path;
        return {};
    }
    if (path.rfind("engine/", 0) == 0)
        return m_engineRoot.empty() ? path : m_engineRoot + path;
    std::string engineAssets = m_engineRoot.empty() ? std::string("engine/") : (m_engineRoot + "engine/");
    return engineAssets + path;
#endif
}

std::vector<ShaderBuildPlan::Entry> ShaderBuildPlan::Read(const std::string& path) {
    size_t size = 0;
    std::unique_ptr<void, decltype(&SDL_free)> contents(Core::AssetIO::LoadFile(path.c_str(), &size), SDL_free);
    if (!contents) return {};

    // The CMake recipe writes output, source, target and compiler defines as TSV.
    std::istringstream rows(std::string(static_cast<const char*>(contents.get()), size));
    std::vector<Entry> entries;
    std::string row;
    while (std::getline(rows, row)) {
        std::istringstream fields(row);
        Entry entry;
        if (!std::getline(fields, entry.output, '\t') ||
            !std::getline(fields, entry.source, '\t') ||
            !std::getline(fields, entry.target, '\t') ||
            entry.output.empty() || entry.source.empty() || entry.target.empty()) {
            return {};
        }
        std::string define;
        while (fields >> define) entry.defines.push_back(std::move(define));
        entries.push_back(std::move(entry));
    }
    return entries;
}

std::string EngineConfig::GetShaderPath(const char* shaderName) {
    if(std::string_view(shaderName).starts_with("project:"))return ProjectManager::GetInstance().ResolveAssetPath(std::string(shaderName).substr(8));
    const auto root = ProjectManager::GetInstance().GetEngineAssetPath(SHADERS_SPV_PATH);
    const std::string name(shaderName);
    if (name.find_first_of("/\\") != std::string::npos) return root + name;

    static const auto paths = [&root] {
        std::unordered_map<std::string, std::string> result;
        for (auto& entry : ShaderBuildPlan::Read(root + ShaderBuildPlan::kFilename)) {
            const auto basename = entry.output.substr(entry.output.find_last_of('/') + 1);
            result.emplace(basename, std::move(entry.output));
        }
        return result;
    }();

    const auto path = paths.find(name);
    return root + (path != paths.end() ? path->second : name);
}

std::string ProjectManager::GetCodeDir() const {
    if (m_projectRoot.empty()) return {};
    const std::string codeRoot =
        m_manifest.codeRoot.empty() ? std::string("games") : m_manifest.codeRoot;
    return m_projectRoot + codeRoot + "/";
}

std::string ProjectManager::GetProjectRelativePath(const std::string& path) const {
    if (path.empty() || m_projectRoot.empty()) return {};

    std::error_code ec;
    const fs::path candidate = AbsoluteNormalizedPath(path, ec);
    if (ec || candidate.empty()) return {};
    const fs::path root = AbsoluteNormalizedPath(m_projectRoot, ec);
    if (ec || root.empty() || !IsSameOrDescendantPath(candidate, root)) return {};

    const fs::path relative = candidate.lexically_relative(root);
    std::string result = GenericUtf8String(relative);
    if (result.empty() || result == ".") return {};
    if (result == ".." || result.rfind("../", 0) == 0) return {};
    return result;
}

bool ProjectManager::IsLinkedAsset(const std::string& path) const {
    if (path.empty() || m_assetsDir.empty()) return false;
    std::error_code ec;
    const auto candidate = AbsoluteNormalizedPath(path, ec);
    if (ec) return false;
    const auto root = AbsoluteNormalizedPath(m_assetsDir, ec);
    return !ec && !IsSameOrDescendantPath(candidate, root);
}

bool ProjectManager::IsProjectAsset(const std::string& path, bool directory) const {
    if (path.empty() || m_assetsDir.empty()) return false;

    std::error_code ec;
    const fs::path candidate = AbsoluteNormalizedPath(path, ec);
    if (ec || candidate.empty()) return false;
    for (const auto& asset : m_manifest.assets) {
        const fs::path link = Utf8Path(asset);
        if (link.is_absolute() && IsSameOrDescendantPath(candidate, link)) {
            if (PathComparisonKey(GenericUtf8String(candidate)) == PathComparisonKey(GenericUtf8String(link)) ||
                fs::is_directory(link, ec)) return true;
            ec.clear();
        }
    }
    const fs::path assetRoot = AbsoluteNormalizedPath(m_assetsDir, ec);
    if (ec || assetRoot.empty() || !IsSameOrDescendantPath(candidate, assetRoot)) {
        return false;
    }

    const std::string relative = GetProjectRelativePath(path);
    if (relative.empty()) return directory;

    for (const auto& asset : m_manifest.assets) {
        // 清单中的目录覆盖其所有后代文件；清单中的文件只匹配自身。
        if (IsSameOrDescendantRelative(relative, asset)) return true;
        // 目录只要是某个已登记文件/目录的祖先，就应显示在目录树中。
        if (directory && IsSameOrDescendantRelative(asset, relative)) return true;
    }
    return false;
}

bool ProjectManager::RegisterProjectAsset(const std::string& path) {
    if (path.empty() || m_assetsDir.empty()) return false;

    std::error_code ec;
    const fs::path candidate = AbsoluteNormalizedPath(path, ec);
    const fs::path assetRoot = AbsoluteNormalizedPath(m_assetsDir, ec);
    if (ec || candidate.empty() || assetRoot.empty() ||
        !fs::exists(candidate, ec)) {
        return false;
    }
    // Linking an ancestor of the project would recursively expose the project
    // through its own virtual root and also package it as a shared asset.
    if (fs::is_directory(candidate, ec) && IsSameOrDescendantPath(assetRoot, candidate)) {
        return false;
    }

    std::string relative = GetProjectRelativePath(path);
    if (!IsSameOrDescendantPath(candidate, assetRoot)) {
        relative = GenericUtf8String(candidate);
    }
    if (relative.empty()) return false;
    for (const auto& asset : m_manifest.assets) {
        if (PathComparisonKey(asset) == PathComparisonKey(relative) ||
            IsSameOrDescendantRelative(relative, asset)) {
            return true;
        }
    }

    const std::vector<std::string> previous = m_manifest.assets;
    if (fs::is_directory(candidate, ec)) {
        m_manifest.assets.erase(std::remove_if(m_manifest.assets.begin(), m_manifest.assets.end(),
            [&](const std::string& asset) { return IsSameOrDescendantRelative(asset, relative); }),
            m_manifest.assets.end());
    }
    m_manifest.assets.push_back(relative);
    std::sort(m_manifest.assets.begin(), m_manifest.assets.end());
    if (!SaveManifest()) {
        m_manifest.assets = previous;
        return false;
    }
    return true;
}

void ProjectManager::ClearProjectRoot() {
    m_explicitProject = false;
    m_projectRoot.clear();
    m_assetsDir.clear();
    m_activeScenePath.clear();
    m_manifest = ProjectManifest{};
}

bool ProjectManager::UnregisterProjectAsset(const std::string& path) {
    if (!m_manifest.valid || m_projectRoot.empty()) return false;
    std::string relative = GetProjectRelativePath(path);
    if (IsLinkedAsset(path)) {
        std::error_code ec;
        const auto absolute = AbsoluteNormalizedPath(path, ec);
        if (ec) return false;
        relative = GenericUtf8String(absolute);
    }
    if (relative.empty()) return false;

    const std::vector<std::string> previous = m_manifest.assets;
    m_manifest.assets.erase(
        std::remove_if(m_manifest.assets.begin(), m_manifest.assets.end(),
            [&](const std::string& asset) {
                return PathComparisonKey(asset) == PathComparisonKey(relative) ||
                       IsSameOrDescendantRelative(asset, relative);
            }),
        m_manifest.assets.end());
    if (m_manifest.assets == previous) return true;
    if (!SaveManifest()) {
        m_manifest.assets = previous;
        return false;
    }
    return true;
}

bool ProjectManager::RenameProjectAsset(const std::string& oldPath,
                                        const std::string& newPath) {
    if (!m_manifest.valid || m_projectRoot.empty()) return false;

    const std::string oldRelative = GetProjectRelativePath(oldPath);
    const std::string newRelative = GetProjectRelativePath(newPath);
    if (oldRelative.empty() || newRelative.empty()) return false;

    const std::vector<std::string> previous = m_manifest.assets;
    bool changed = false;
    for (auto& asset : m_manifest.assets) {
        const std::string lowerAsset = PathComparisonKey(asset);
        const std::string lowerOld = PathComparisonKey(oldRelative);
        if (lowerAsset == lowerOld) {
            asset = newRelative;
            changed = true;
        } else if (IsSameOrDescendantRelative(asset, oldRelative)) {
            asset = newRelative + asset.substr(oldRelative.size());
            changed = true;
        }
    }

    if (!changed) return true;
    std::sort(m_manifest.assets.begin(), m_manifest.assets.end());
    if (!SaveManifest()) {
        m_manifest.assets = previous;
        return false;
    }
    return true;
}

bool ProjectManager::SaveManifest() {
    if (!m_manifest.valid || m_projectRoot.empty()) return false;
    if (Core::AssetIO::IsPacked(m_projectRoot + "project.json")) return false;

    try {
        std::sort(m_manifest.assets.begin(), m_manifest.assets.end());
        m_manifest.assets.erase(
            std::unique(m_manifest.assets.begin(), m_manifest.assets.end(),
                [](const std::string& a, const std::string& b) {
                    return PathComparisonKey(a) == PathComparisonKey(b);
                }),
            m_manifest.assets.end());

        nlohmann::json j;
        // Build dependency choices belong to the project, even when editor UI
        // changes only assets/settings. Do not silently reset them on save.
        {
            std::ifstream input(Utf8Path(m_projectRoot) / "project.json");
            if (input) {
                const auto original = nlohmann::json::parse(input, nullptr, false);
                if (original.is_object()) {
                    for (const char* key : {"nativeDependencies", "audioCompression", "textureCompression", "assetPack", "android"})
                        if (original.contains(key)) j[key] = original.at(key);
                }
            }
        }
        j["formatVersion"] = kCurrentProjectFormatVersion;
        j["name"] = m_manifest.name;
        j["scene"] = m_manifest.scene;
        j["game"] = m_manifest.game;
        j["resourceRoot"] = m_manifest.resourceRoot.empty() ? "." : m_manifest.resourceRoot;
        j["codeRoot"] = m_manifest.codeRoot.empty() ? "games" : m_manifest.codeRoot;
        j["runtimeSettingsOverlay"] = m_manifest.runtimeSettingsOverlay;
        if (m_manifest.standalone2D) {
            j["runtimeProfile"] = "2d";
            nlohmann::json features = nlohmann::json::array();
            if (m_manifest.runtimePhysics2D) features.push_back("physics2d");
            if (m_manifest.runtimeWorldSprites) features.push_back("world2d");
            if (m_manifest.runtimeAudio) features.push_back("audio");
            if (!features.empty()) j["runtimeFeatures"] = std::move(features);
        }
        j["editorPostProcessChain"] = m_manifest.editorPostProcessChain;
        j["assets"] = m_manifest.assets;

        const fs::path manifestPath = Utf8Path(m_projectRoot) / "project.json";
        const bool ok = WriteFileAtomically(manifestPath, j.dump(2) + "\n");
        if (ok) {
            LOGSTREAM(Info) << "[ProjectManager] Manifest saved: "
                      << Utf8String(manifestPath)
                      << " (assets=" << m_manifest.assets.size() << ")";
        }
        return ok;
    } catch (const std::exception& ex) {
        // Keep editor actions recoverable: an invalid path/JSON encoding must
        // reject the manifest update instead of escaping into the main loop.
        LOGSTREAM(Error) << "[ProjectManager] Failed to save manifest: "
                  << ex.what();
        return false;
    }
}

bool ProjectManager::ReloadManifest() {
    if (!m_manifest.valid || m_projectRoot.empty()) return false;
    const ProjectManifest previous = m_manifest;
    m_manifest = ProjectManifest{};
    LoadManifest(m_projectRoot + "project.json");
    if (!m_manifest.valid) {
        m_manifest = previous;
        return false;
    }
    m_assetsDir = WithTrailingSlash(
        ResolveResourceRoot(m_projectRoot, m_manifest.resourceRoot));
    return true;
}

bool ProjectManager::CreateProject(const std::string& parentDirectory,
                                   const std::string& projectName,
                                   std::string* errorMessage) {
    if (errorMessage) errorMessage->clear();
    const auto fail = [&](const std::string& message) {
        if (errorMessage) *errorMessage = message;
        return false;
    };

    if (parentDirectory.empty()) return fail("项目父目录不能为空");
    if (projectName.empty() || projectName == "." || projectName == ".." ||
        projectName.find('/') != std::string::npos ||
        projectName.find('\\') != std::string::npos) {
        return fail("项目名称包含非法路径字符");
    }

    std::error_code ec;
    const fs::path parent = AbsoluteNormalizedPath(parentDirectory, ec);
    if (ec || parent.empty()) return fail("项目父目录无效");
    const fs::path projectPath =
        (parent / Utf8Path(projectName)).lexically_normal();
    if (fs::exists(projectPath, ec)) return fail("项目目录已存在");

    try {
        fs::create_directories(projectPath / "scenes");
        fs::create_directories(projectPath / "games");

        if (!WriteFileAtomically(projectPath / "scenes" / "main.json",
                                 "{\n  \"entities\": []\n}\n")) {
            throw std::runtime_error("无法创建默认场景");
        }

        nlohmann::json manifest;
        manifest["formatVersion"] = kCurrentProjectFormatVersion;
        manifest["name"] = projectName;
        manifest["scene"] = "scenes/main.json";
        manifest["game"] = "";
        manifest["resourceRoot"] = ".";
        manifest["codeRoot"] = "games";
        manifest["editorPostProcessChain"] = "";
        manifest["assets"] = nlohmann::json::array({"scenes/main.json"});

        if (!WriteFileAtomically(projectPath / "project.json",
                                 manifest.dump(2) + "\n")) {
            throw std::runtime_error("无法创建 project.json");
        }
    } catch (const std::exception& ex) {
        std::error_code cleanupError;
        fs::remove_all(projectPath, cleanupError);
        return fail(std::string("创建项目失败: ") + ex.what());
    }

    return true;
}
