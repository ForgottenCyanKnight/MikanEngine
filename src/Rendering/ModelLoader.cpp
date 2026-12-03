#include "Core/AssetIO.h"
#if defined(MIKAN_ENABLE_ASSIMP) && !MIKAN_ENABLE_ASSIMP
#include "ModelLoaderNoAssimp.inl"
#else
#include "ModelLoader.h"
#include "Core/AssetRegistry.h"
#include "Core/ImageIO.h"
#include <sstream>
#include "AssimpAssetIO.h"
#include "Core/ProjectManager.h"
#include "Core/Utf8Path.h"
#include "Rendering/MmdAssetAdapter.h"
#include "Rendering/JsonLite.h"
#include "Core/Log.h"
#include "Core/LogStream.h"


#include <assimp/Importer.hpp>
#include "Animation/MmdRuntime.h"
#include <assimp/scene.h>
#include <assimp/postprocess.h>
#include <assimp/material.h>
#include <assimp/version.h>
#include <iostream>
#include <iomanip>
#include <fstream>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <functional>
#include <algorithm>
#include <cstdint>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <cstddef>
#include <cstdlib>
#include <cctype>
#include <mutex>
#include <glm/gtc/matrix_transform.hpp>
#include <SDL3/SDL.h>
#include <SDL3/SDL_iostream.h>
#include <vector>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {

// The shipped Windows Assimp DLL is 5.0; newer headers insert mArmature
// and mNode before mWeights. Read only this changed ABI boundary through
// the versioned layout. Android/current Assimp retain the native header path.
struct ImportedBoneData {
    unsigned count;
    const aiVertexWeight* weights;
    aiMatrix4x4 offset;
};
struct ImportedRotationKey { double time; aiQuaternion rotation; };
ImportedRotationKey ReadImportedRotationKey(const aiQuatKey* keys,unsigned index) {
#ifdef _WIN32
    static const bool legacy=aiGetVersionMajor()==5 && aiGetVersionMinor()==0;
    if(legacy){
        // New headers append interpolation metadata, changing the array stride
        // from 24 to 32 bytes. Do not index legacy memory with the new type.
        struct LegacyKey { double time; aiQuaternion rotation; };
        static_assert(sizeof(LegacyKey)==24);
        LegacyKey key;
        std::memcpy(&key,reinterpret_cast<const unsigned char*>(keys)+index*sizeof(LegacyKey),sizeof(key));
        return {key.time,key.rotation};
    }
#endif
    return {keys[index].mTime,keys[index].mValue};
}
ImportedBoneData ReadImportedBone(const aiBone& bone) {
#ifdef _WIN32
    static const bool legacy=aiGetVersionMajor()==5 && aiGetVersionMinor()==0;
    if(legacy){
        struct LegacyBone { aiString name; unsigned count; aiVertexWeight* weights; aiMatrix4x4 offset; };
        LegacyBone source;
        std::memcpy(&source,&bone,sizeof(source));
        return {source.count,source.weights,source.offset};
    }
#endif
    return {bone.mNumWeights,bone.mWeights,bone.mOffsetMatrix};
}

// 引擎侧捆绑资源的文件名索引（<engineRoot>/assets/ 递归扫描，首次调用惰性构建）。
// 用于 FBX 纹理路径解析失败时的最后一层回退：FBX 里常见的 "Textures\xxx.dds"
// 相对路径往往指向引擎资源目录的版本化子目录（如 assets/Bistro_v5_2/Textures/），
// 而不是项目根的 textures/。按小写 basename 索引，大小写不敏感命中。
struct EngineAssetTextureIndex {
    std::mutex mutex;
    std::unordered_map<std::string, std::vector<std::string>> byBasename;
    bool built = false;

    static std::string LowerBasename(const std::string& p) {
        std::string name = Utf8String(std::filesystem::path(Utf8Path(p)).filename());
        std::transform(name.begin(), name.end(), name.begin(),
                       [](unsigned char c){ return static_cast<char>(std::tolower(c)); });
        return name;
    }

    void Build() {
        const std::string root = ProjectManager::GetInstance().GetEngineRoot() + "assets";
        try {
            std::error_code ec;
            for (auto it = std::filesystem::recursive_directory_iterator(root, ec);
                 it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
                if (ec) break;
                if (!it->is_regular_file(ec) || ec) { ec.clear(); continue; }
                const std::string ext = Utf8String(it->path().extension());
                std::string lower = ext;
                std::transform(lower.begin(), lower.end(), lower.begin(),
                               [](unsigned char c){ return static_cast<char>(std::tolower(c)); });
                if (lower != ".dds" && lower != ".ktx2" && lower != ".png" && lower != ".jpg" &&
                    lower != ".jpeg" && lower != ".tga" && lower != ".hdr" && lower != ".exr")
                    continue;
                byBasename[LowerBasename(GenericUtf8String(it->path()))].push_back(GenericUtf8String(it->path()));
            }
        } catch (const std::exception& e) {
            LOGE("[ModelLoader] engine asset texture index scan failed: %s", e.what());
        }
        built = true;
    }

    std::string Find(const std::string& texturePath) {
        std::lock_guard<std::mutex> lock(mutex);
        if (!built) Build();
        const auto key = LowerBasename(texturePath);
        auto it = byBasename.find(key);
        if (it == byBasename.end() || it->second.empty()) return "";
        if (it->second.size() > 1) {
            LOGW("[ModelLoader] texture basename '%s' matches %zu engine assets, using first",
                 key.c_str(), it->second.size());
        }
        return it->second.front();
    }
};

std::string CanonicalModelCacheKey(const std::string& inputPath)
{
#ifdef __ANDROID__
    std::string key = inputPath;
    std::replace(key.begin(), key.end(), '\\', '/');
    return key;
#else
    std::string resolvedPath =
        ProjectManager::GetInstance().ResolveAssetPath(inputPath);
    if (resolvedPath.empty()) resolvedPath = inputPath;

    std::error_code error;
    std::filesystem::path path = Utf8Path(resolvedPath);
    path = std::filesystem::absolute(path, error);
    if (error) {
        error.clear();
        path = Utf8Path(resolvedPath).lexically_normal();
    } else {
        path = path.lexically_normal();
    }

    error.clear();
    if (std::filesystem::exists(path, error) && !error) {
        error.clear();
        const std::filesystem::path canonical =
            std::filesystem::weakly_canonical(path, error);
        if (!error) path = canonical;
    }

    std::string key = GenericUtf8String(path);
    std::replace(key.begin(), key.end(), '\\', '/');
#ifdef _WIN32
    std::transform(key.begin(), key.end(), key.begin(),
        [](unsigned char value) {
            return static_cast<char>(std::tolower(value));
        });
#endif
    return key;
#endif
}

std::uint64_t EstimateModelBytes(const ModelLoadResult& result)
{
    std::uint64_t bytes = 0;
    for (const SubMesh& mesh : result.meshData.subMeshes) {
        bytes += static_cast<std::uint64_t>(mesh.vertices.size()) * sizeof(Vertex);
        bytes += static_cast<std::uint64_t>(mesh.indices.size()) * sizeof(unsigned int);
    }
    for (const MaterialTextureInfo& material : result.materialTextures) {
        bytes += static_cast<std::uint64_t>(material.materialName.size());
        bytes += static_cast<std::uint64_t>(material.diffuseTexturePath.size());
        bytes += static_cast<std::uint64_t>(material.normalTexturePath.size());
        bytes += static_cast<std::uint64_t>(material.roughnessTexturePath.size());
        bytes += static_cast<std::uint64_t>(material.metallicTexturePath.size());
        bytes += static_cast<std::uint64_t>(material.emissiveTexturePath.size());
        bytes += static_cast<std::uint64_t>(material.aoTexturePath.size());
    }
    return bytes;
}

class ModelAssetLoadScope {
public:
    explicit ModelAssetLoadScope(AssetId id)
        : m_Registry(AssetRegistry::GetInstance()), m_Id(id) {}

    ~ModelAssetLoadScope()
    {
        if (!m_Completed) {
            m_Registry.MarkFailed(m_Id, "model decode failed");
        }
    }

    void Fail(const std::string& error)
    {
        if (m_Completed) return;
        m_Registry.MarkFailed(m_Id, error);
        m_Completed = true;
    }

    void Ready(const ModelLoadResult& result)
    {
        if (m_Completed) return;
        if (m_Registry.MarkReady(m_Id, EstimateModelBytes(result))) {
            // One reference represents the decoded object held by
            // ModelLoader's cache. Repeated cache hits do not grow refCount.
            m_Registry.AddRef(m_Id);
        } else {
            m_Registry.MarkFailed(m_Id, "asset registry rejected model ready transition");
        }
        m_Completed = true;
    }

private:
    AssetRegistry& m_Registry;
    AssetId m_Id = 0;
    bool m_Completed = false;
};

struct AnimationPoseCacheKey {
    const AnimationAsset* asset = nullptr;
    int clipIndex = 0;
    uint32_t timeBits = 0;

    bool operator==(const AnimationPoseCacheKey& other) const {
        return asset == other.asset &&
            clipIndex == other.clipIndex &&
            timeBits == other.timeBits;
    }
};

struct AnimationPoseCacheKeyHash {
    size_t operator()(const AnimationPoseCacheKey& key) const noexcept {
        size_t hash = std::hash<const void*>{}(key.asset);
        hash ^= std::hash<int>{}(key.clipIndex) + static_cast<size_t>(0x9e3779b9u) +
            (hash << 6) + (hash >> 2);
        hash ^= std::hash<uint32_t>{}(key.timeBits) + static_cast<size_t>(0x9e3779b9u) +
            (hash << 6) + (hash >> 2);
        return hash;
    }
};

struct AnimationPoseCacheValue {
    std::shared_ptr<const AnimationAsset> asset;
    std::shared_ptr<const AnimationPose> pose;
};

// The scene clears this cache once per animation update.  The bound also
// protects standalone tools that call the loader without a frame boundary.
constexpr size_t kAnimationPoseCacheCapacity = 1024;
std::unordered_map<AnimationPoseCacheKey, AnimationPoseCacheValue,
                   AnimationPoseCacheKeyHash> g_AnimationPoseCache;

uint32_t AnimationTimeBits(float time)
{
    // -0 and +0 describe the same animation pose.  Rejecting non-finite time
    // here keeps NaN from creating an unbounded collection of unusable keys.
    if (!std::isfinite(time)) return 0;
    if (time == 0.0f) time = 0.0f;
    uint32_t bits = 0;
    std::memcpy(&bits, &time, sizeof(bits));
    return bits;
}

} // namespace

std::unordered_map<std::string, ModelLoadResult> ModelLoader::s_ModelCache;
std::unordered_map<std::string, std::shared_ptr<const AnimationAsset>> ModelLoader::s_AnimationCache;
std::mutex ModelLoader::s_CacheMutex;

#ifdef __ANDROID__
AndroidIOStream::AndroidIOStream(const std::string& path) : m_IO(nullptr), m_Size(0) {
    // Preserve logical project folders, including an actual assets/ folder.
    std::string androidPath = path;

    // 统一使用正斜杠
    std::replace(androidPath.begin(), androidPath.end(), '\\', '/');
    
    m_IO = Core::AssetIO::OpenFile(androidPath.c_str(), "rb");
    if (m_IO) {
        m_Size = (size_t)SDL_GetIOSize(m_IO);
    }
}

AndroidIOStream::~AndroidIOStream() {
    if (m_IO) {
        SDL_CloseIO(m_IO);
    }
}

size_t AndroidIOStream::Read(void* pvBuffer, size_t pSize, size_t pCount) {
    // Assimp may issue a zero-sized read while probing a container.  Do not
    // divide by pSize in that case; the old implementation could crash only
    // for assets whose GLB layout exercised that probe path.
    if (!m_IO || !pvBuffer || pSize == 0 || pCount == 0) return 0;
    return SDL_ReadIO(m_IO, pvBuffer, pSize * pCount) / pSize;
}

size_t AndroidIOStream::Write(const void* pvBuffer, size_t pSize, size_t pCount) {
    return 0;
}

aiReturn AndroidIOStream::Seek(size_t pOffset, aiOrigin pOrigin) {
    if (!m_IO) return aiReturn_FAILURE;
    SDL_IOWhence whence = SDL_IO_SEEK_SET;
    switch (pOrigin) {
        case aiOrigin_SET: whence = SDL_IO_SEEK_SET; break;
        case aiOrigin_CUR: whence = SDL_IO_SEEK_CUR; break;
        case aiOrigin_END: whence = SDL_IO_SEEK_END; break;
    }
    Sint64 result = SDL_SeekIO(m_IO, (Sint64)pOffset, whence);
    return result >= 0 ? aiReturn_SUCCESS : aiReturn_FAILURE;
}

size_t AndroidIOStream::Tell() const {
    if (!m_IO) return 0;
    return (size_t)SDL_TellIO(m_IO);
}

size_t AndroidIOStream::FileSize() const {
    return m_Size;
}

void AndroidIOStream::Flush() {
}

bool AndroidIOSystem::Exists(const char* pFile) const {
    const auto normalized = AssimpAssetIO::Path(pFile);
    SDL_IOStream* io = Core::AssetIO::OpenFile(normalized.c_str(), "rb");
    if (io) {
        SDL_CloseIO(io);
        return true;
    }
    return false;
}

char AndroidIOSystem::getOsSeparator() const {
    return '/';
}

Assimp::IOStream* AndroidIOSystem::Open(const char* pFile, const char* pMode) {
    AndroidIOStream* stream = new AndroidIOStream(pFile);
    if (stream->FileSize() > 0) {
        return stream;
    }
    delete stream;
    return nullptr;
}

void AndroidIOSystem::Close(Assimp::IOStream* pFile) {
    delete pFile;
}
#endif

void ModelLoader::ClearCache()
{
    Core::ImageIO::ClearMemoryImages();
    std::vector<std::string> cachedKeys;
    {
        std::lock_guard<std::mutex> lock(s_CacheMutex);
        cachedKeys.reserve(s_ModelCache.size());
        for (const auto& [key, result] : s_ModelCache) {
            (void)result;
            cachedKeys.push_back(key);
        }
        s_ModelCache.clear();
        s_AnimationCache.clear();
        g_AnimationPoseCache.clear();
    }

    auto& registry = AssetRegistry::GetInstance();
    for (const std::string& key : cachedKeys) {
        const auto record = registry.Find(key, AssetType::Model);
        if (record.has_value()) registry.Release(record->id);
    }
}

size_t ModelLoader::GetCacheSize()
{
    std::lock_guard<std::mutex> lock(s_CacheMutex);
    return s_ModelCache.size();
}

MeshData ModelLoader::LoadModel(const std::string& path) {
    return LoadModelWithTextures(path).meshData;
}

std::shared_ptr<const AnimationAsset> ModelLoader::LoadAnimationAsset(const std::string& path)
{
    const std::string cacheKey = CanonicalModelCacheKey(path);

    // Prefer the dedicated cache. This hot path never copies meshes or
    // material payloads for animation-only entity renderers.
    {
        std::lock_guard<std::mutex> lock(s_CacheMutex);
        const auto animationIt = s_AnimationCache.find(cacheKey);
        if (animationIt != s_AnimationCache.end()) {
            return animationIt->second;
        }

        // A full model load already decoded the skeleton and clips. Build the
        // shared immutable view once from that cache entry instead of
        // returning/copying the complete ModelLoadResult for every entity.
        const auto modelIt = s_ModelCache.find(cacheKey);
        if (modelIt != s_ModelCache.end() &&
            (!modelIt->second.meshData.bones.empty() ||
             !modelIt->second.meshData.animations.empty())) {
            auto asset = std::make_shared<AnimationAsset>();
            asset->bindBones = modelIt->second.meshData.bones;
            asset->clips = modelIt->second.meshData.animations;
            const auto [it, inserted] = s_AnimationCache.emplace(cacheKey, asset);
            return inserted ? asset : it->second;
        }
    }

    // If no full model is cached yet, do one normal decode. The returned
    // value is used only once to seed this shared payload; subsequent entity
    // requests use the cache path above.
    const ModelLoadResult result = LoadModelWithTextures(path);
    if (result.meshData.bones.empty() && result.meshData.animations.empty()) {
        return nullptr;
    }

    auto asset = std::make_shared<AnimationAsset>();
    asset->bindBones = result.meshData.bones;
    asset->clips = result.meshData.animations;
    std::lock_guard<std::mutex> lock(s_CacheMutex);
    const auto [it, inserted] = s_AnimationCache.emplace(cacheKey, asset);
    return inserted ? asset : it->second;
}

std::shared_ptr<const AnimationPose> ModelLoader::SampleAnimationPose(
    const std::shared_ptr<const AnimationAsset>& asset, int clipIndex, float time)
{
    if (!asset || asset->bindBones.empty() || asset->clips.empty() ||
        clipIndex < 0 || clipIndex >= static_cast<int>(asset->clips.size()) ||
        !std::isfinite(time)) {
        return nullptr;
    }

    const AnimationPoseCacheKey key{asset.get(), clipIndex, AnimationTimeBits(time)};
    {
        std::lock_guard<std::mutex> lock(s_CacheMutex);
        const auto it = g_AnimationPoseCache.find(key);
        if (it != g_AnimationPoseCache.end()) {
            return it->second.pose;
        }
    }

    // Sampling mutates Bone locals/globals, so it happens in a private
    // scratch vector. Retain immutable locals for entity-specific transitions
    // alongside the shared final model-space palette.
    std::vector<Bone> bones = asset->bindBones;
    if (!SampleAnimation(asset->clips[static_cast<size_t>(clipIndex)], time, bones)) {
        return nullptr;
    }

    auto pose = std::make_shared<AnimationPose>();
    pose->localTransforms.reserve(bones.size());
    for(const auto& bone:bones)pose->localTransforms.push_back(bone.localTransform);
    pose->boneMatrices.assign(MAX_BONES, glm::mat4(1.0f));
    for (size_t i = 0; i < bones.size() && i < MAX_BONES; ++i) {
        pose->boneMatrices[i] = bones[i].globalTransform * bones[i].offsetMatrix;
    }

    std::lock_guard<std::mutex> lock(s_CacheMutex);
    const auto existing = g_AnimationPoseCache.find(key);
    if (existing != g_AnimationPoseCache.end()) {
        return existing->second.pose;
    }
    if (g_AnimationPoseCache.size() >= kAnimationPoseCacheCapacity) {
        g_AnimationPoseCache.clear();
    }
    g_AnimationPoseCache.emplace(
        key, AnimationPoseCacheValue{asset, pose});
    return pose;
}

void ModelLoader::ClearAnimationPoseCache()
{
    std::lock_guard<std::mutex> lock(s_CacheMutex);
    g_AnimationPoseCache.clear();
}

size_t ModelLoader::GetAnimationPoseCacheSize()
{
    std::lock_guard<std::mutex> lock(s_CacheMutex);
    return g_AnimationPoseCache.size();
}

ModelLoadResult ModelLoader::ReloadModelWithTextures(const std::string& path)
{
    const std::string cacheKey = CanonicalModelCacheKey(path);
    std::vector<std::string> removedKeys;
    {
        std::lock_guard<std::mutex> lock(s_CacheMutex);
        const auto it = s_ModelCache.find(cacheKey);
        if (it != s_ModelCache.end()) {
            s_ModelCache.erase(it);
            removedKeys.push_back(cacheKey);
        }
        s_AnimationCache.erase(cacheKey);
        g_AnimationPoseCache.clear();
    }

    auto& registry = AssetRegistry::GetInstance();
    for (const std::string& key : removedKeys) {
        const auto record = registry.Find(key, AssetType::Model);
        if (record.has_value()) registry.Release(record->id);
    }
    return LoadModelWithTextures(path);
}

std::string ModelLoader::PrepareModelAsset(const std::string& path) {
    auto source = Utf8Path(ProjectManager::GetInstance().ResolveAssetPath(path));
    auto ext = Utf8String(source.extension());
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    if (ext != ".blend") return path;
#ifdef _WIN32
    try {
        const auto script = Utf8Path(ProjectManager::GetInstance().GetEngineRoot()) / "tools/import_blend.ps1";
        if (!std::filesystem::is_regular_file(script)) throw std::runtime_error("Blender import script is missing");
        // No shell evaluation: paths are passed as quoted arguments to -File.
        auto quote = [](const std::filesystem::path& p) { return L"\"" + p.wstring() + L"\""; };
        wchar_t systemDir[MAX_PATH]{};
        if (!GetSystemDirectoryW(systemDir, MAX_PATH)) throw std::runtime_error("Cannot locate PowerShell");
        const auto powershell = std::filesystem::path(systemDir) / "WindowsPowerShell/v1.0/powershell.exe";
        const auto result = source.parent_path() / ".meta" / source.filename() / "runtime.txt";
        std::wstring command = quote(powershell) + L" -NoProfile -ExecutionPolicy Bypass -File " + quote(script)
            + L" -InputPath " + quote(source) + L" -ResultPath " + quote(result);
        STARTUPINFOW startup{}; startup.cb = sizeof(startup);
        PROCESS_INFORMATION process{};
        LOGI("[BlendImport] importing %s (requires Blender)", path.c_str());
        if (!CreateProcessW(powershell.c_str(), command.data(), nullptr, nullptr, FALSE,
                            CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process))
            throw std::runtime_error("Cannot start Blender import");
        const DWORD wait = WaitForSingleObject(process.hProcess, INFINITE);
        DWORD code = 1;
        GetExitCodeProcess(process.hProcess, &code);
        CloseHandle(process.hThread); CloseHandle(process.hProcess);
        if (wait != WAIT_OBJECT_0 || code != 0) throw std::runtime_error("Blender import failed; see .meta/<file>.blend/import.log");
        std::ifstream input(result, std::ios::binary);
        std::string compiled; std::getline(input, compiled);
        if (compiled.empty() || !std::filesystem::is_regular_file(Utf8Path(compiled)))
            throw std::runtime_error("Blender import produced no runtime GLB");
        if (!ProjectManager::GetInstance().GetProjectRoot().empty() &&
            !ProjectManager::GetInstance().RegisterProjectAsset(compiled))
            throw std::runtime_error("Cannot register GLB; import the Blender source into the project first");
        return compiled;
    } catch (const std::exception& error) {
        LOGE("[BlendImport] %s: %s", path.c_str(), error.what());
        return {};
    }
#else
    LOGE("[BlendImport] Import .blend on Windows first and use the generated GLB: %s", path.c_str());
    return {};
#endif
}

ModelLoadResult ModelLoader::LoadModelWithTextures(const std::string& path) {
    const std::string prepared = PrepareModelAsset(path);
    if (prepared.empty()) return {};
    if (prepared != path) return LoadModelWithTextures(prepared);
    const std::string cacheKey = CanonicalModelCacheKey(path);
    auto& assetRegistry = AssetRegistry::GetInstance();
    const AssetId assetId = assetRegistry.Register(cacheKey, AssetType::Model);
    if (assetId == 0) {
        LOGSTREAM(Error) << "[ModelLoader] Cannot register model asset: " << path << std::endl;
        return {};
    }

    // 首先检查缓存（加锁）
    {
        std::lock_guard<std::mutex> lock(s_CacheMutex);
        auto it = s_ModelCache.find(cacheKey);
        if (it != s_ModelCache.end()) {
            LOGSTREAM(Info) << "[ModelLoader] Loading from cache: " << path << std::endl;
            return it->second;
        }
    }

    // A concurrent load keeps the second caller from decoding the same model
    // twice. A Ready record without a cache entry means the cache was evicted;
    // reload it explicitly instead of treating it as a fresh registration.
    if (!assetRegistry.BeginLoad(assetId)) {
        const auto record = assetRegistry.Find(assetId);
        if (!record.has_value() || !assetRegistry.BeginReload(assetId)) {
            LOGSTREAM(Warn) << "[ModelLoader] Model load already in progress or unavailable: "
                      << path << std::endl;
            return {};
        }
    }
    ModelAssetLoadScope loadScope(assetId);

    ModelLoadResult result;

    auto pmxPath = ProjectManager::GetInstance().ResolveAssetPath(path);
    auto extension = Utf8String(Utf8Path(pmxPath).extension());
    std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (extension == ".pmx") {
        if (!Animation::LoadPmxMesh(pmxPath, result)) { loadScope.Fail("PMX decode failed"); return {}; }
        { std::lock_guard<std::mutex> lock(s_CacheMutex); s_ModelCache[cacheKey] = result; }
        loadScope.Ready(result);
        return result;
    }
    Assimp::Importer importer;

    // One VFS path on every platform: exercise the same importer IO on the
    // diagnostic host and Android, including external glTF buffers.
    importer.SetIOHandler(new AssimpAssetIO::System());

    const aiScene* scene = nullptr;
    std::string loadedPath = path;   // 实际加载成功的路径（用于计算 modelDir）

    // 桌面端只接受 ProjectManager 解析后的项目路径；不再根据进程工作目录
    // 猜测 ../../、../../../ 或仓库根 assets/，避免项目资源串用。
    std::vector<std::string> pathsToTry;
    const std::string resolvedPath =
        ProjectManager::GetInstance().ResolveAssetPath(path);
    if (!resolvedPath.empty()) {
        pathsToTry.push_back(resolvedPath);
    }
    
    for (const auto& tryPath : pathsToTry) {
        scene = importer.ReadFile(
            tryPath,
            aiProcess_Triangulate |
            aiProcess_GenNormals |
            aiProcess_FlipUVs |
            aiProcess_CalcTangentSpace |
            aiProcess_LimitBoneWeights
        );
        
        if (scene && !(scene->mFlags & AI_SCENE_FLAGS_INCOMPLETE) && scene->mRootNode) {
            LOGSTREAM(Info) << "[ModelLoader] Successfully loaded model from: " << tryPath << std::endl;
            loadedPath = tryPath;
            break;
        }
    }

    if (!scene || scene->mFlags & AI_SCENE_FLAGS_INCOMPLETE || !scene->mRootNode) {
        LOGSTREAM(Error) << "Assimp error: " << importer.GetErrorString() << std::endl;
        loadScope.Fail(importer.GetErrorString());
        return result;
    }

    MeshData& data = result.meshData;

    std::map<std::string, std::string> boneParentMap;
    std::map<std::string, aiMatrix4x4> nodeTransforms;
    std::unordered_map<std::string, int> boneNameToIndex;

    std::function<void(aiNode*, const std::string&)> buildBoneHierarchy;
    buildBoneHierarchy = [&](aiNode* node, const std::string& parentName) {
        std::string nodeName = node->mName.C_Str();
        boneParentMap[nodeName] = parentName;
        nodeTransforms[nodeName] = node->mTransformation;

        for (unsigned int i = 0; i < node->mNumChildren; i++) {
            buildBoneHierarchy(node->mChildren[i], nodeName);
        }
    };

    buildBoneHierarchy(scene->mRootNode, "");

    auto toGlm = [](const aiMatrix4x4& m) -> glm::mat4 {
        return glm::mat4(m.a1, m.b1, m.c1, m.d1,
                         m.a2, m.b2, m.c2, m.d2,
                         m.a3, m.b3, m.c3, m.d3,
                         m.a4, m.b4, m.c4, m.d4);
    };

    // 根因：assimp 的 aiMesh 顶点是 node 局部空间；多 node glTF（2CylinderEngine/Avocado 等）
    // 每个 mesh 挂在带 translation/rotation/scale 的 node 下，此前直接当模型空间使用 →
    // 所有 subMesh 画在实例原点互相重叠错位。单 node 模型（Helmet/Sponza）不受影响——
    // 与"一些模型会错位"的现象吻合。
    // 参考 glTF-Sample-Viewer：node 世界矩阵 = 父链连乘（gltf/scene.js applyTransformHierarchy）。
    // 引擎无 node 动画 → 静态 mesh 在加载时烘焙进顶点（法线用逆转置、镜像修正 tangent 手性）；
    // 蒙皮 mesh 顶点必须保持局部空间（骨骼 globalTransform*offsetMatrix 已含 node 树），不烘焙。
    // node 下的 mesh 此前不烘焙 → 顶点留在 node 局部空间，画在实例原点附近/陷入地面）。
    // obj 无 node 树（单 node identity）不受影响；蒙皮 mesh 顶点保持局部空间（骨骼链路已含 node 树）。
    std::string bakeExt = std::filesystem::path(loadedPath).extension().string();
    for (auto& ch : bakeExt) ch = (char)std::tolower((unsigned char)ch);
    const bool bakeNodeTransforms = (bakeExt == ".gltf" || bakeExt == ".glb" || bakeExt == ".fbx");
    // mesh -> 引用它的 node 实例列表（world 矩阵 + node 名）。一个 mesh 可被多个 node 引用
    // （CesiumMilkTruck 的 Wheels 轮子对：2 个 node 各带 rotation 引用同一 wheel mesh）——
    // 每个实例必须生成独立 subMesh 副本，否则只有一个实例的位置正确。
    using NodeInstance = std::pair<glm::mat4, std::string>;
    std::vector<std::vector<NodeInstance>> meshWorldTransforms(scene->mNumMeshes);
    std::function<void(aiNode*, const glm::mat4&)> computeMeshWorld;
    computeMeshWorld = [&](aiNode* node, const glm::mat4& parentWorld) {
        glm::mat4 world = parentWorld * toGlm(node->mTransformation);
        for (unsigned int i = 0; i < node->mNumMeshes; i++) {
            unsigned int idx = node->mMeshes[i];
            if (idx < scene->mNumMeshes) {
                meshWorldTransforms[idx].emplace_back(world, node->mName.C_Str());
            }
        }
        for (unsigned int i = 0; i < node->mNumChildren; i++) {
            computeMeshWorld(node->mChildren[i], world);
        }
    };
    computeMeshWorld(scene->mRootNode, glm::mat4(1.0f));

    // ---- glTF 材质索引预解析（必须在 subMesh 循环前）----    // assimp 5.0 加载 gltf 时会重排材质（aiMesh::mMaterialIndex ≠ gltf materials 下标），
    // 必须用 gltf primitive->material 索引对齐（mesh/primitive 顺序与 assimp mesh 顺序一致）。
    std::vector<int> gltfMeshMaterial;   // mesh 顺序 -> gltf material index（-1 无）
    std::map<int, int> assimpToGltfMat;  // assimp material index -> gltf material index
    std::vector<float> gltfMatMetallic, gltfMatRoughness;
    std::vector<float> gltfMatDiffuseTransmission;
    std::vector<int> gltfMatAlphaMode;
    std::vector<float> gltfMatAlphaCutoff;
    std::vector<bool> gltfMatDoubleSided;
    std::map<std::string, int> gltfMeshNameToMat;
    {
        std::filesystem::path earlyPath = Utf8Path(ProjectManager::GetInstance().ResolveAssetPath(path));
        std::string earlyExt = earlyPath.extension().string();
        for (auto& ch : earlyExt) ch = (char)std::tolower((unsigned char)ch);
        if (earlyExt == ".gltf") {
            const auto text = AssimpAssetIO::ReadText(GenericUtf8String(earlyPath));
            if (!text.empty()) {
                JsonLite::Value root;
                if (JsonLite::Parse(text, root)) {
                    // 字符串 id 引用，引擎材质链路（primitive->material 下标、pbrMetallicRoughness、
                    // alphaMode）全按 2.0 语义；assimp 5.0 对 1.0 勉强映射，加载后 GPU 驱动层崩溃
                    // （nvoglv64.dll 0xC0000005，BarramundiFish 复现）。拒绝加载并提示转 2.0。
                    if (const JsonLite::Value* asset = root.Get("asset")) {
                        if (const JsonLite::Value* ver = asset->Get("version")) {
                            float v = 0.0f;
                            if (ver->type == JsonLite::Value::Type::Number) v = (float)ver->num;
                            else if (ver->type == JsonLite::Value::Type::String && !ver->str.empty())
                                v = (float)atof(ver->str.c_str());
                            if (v > 0.0f && v < 2.0f) {
                                LOGSTREAM(Error) << "[ModelLoader] glTF " << ver->str
                                          << " is deprecated (glTF 1.0) and unsupported - convert to glTF 2.0: "
                                          << path << std::endl;
                                loadScope.Fail("glTF 1.0 is unsupported");
                                return result;   // 空 result = 加载失败，调用方按失败处理（不崩）
                            }
                        }
                    }
                    if (const JsonLite::Value* meshes = root.Get("meshes")) {
                        for (size_t k = 0; k < meshes->Size(); ++k) {
                            const JsonLite::Value* msh = meshes->At(k);
                            const JsonLite::Value* prims = msh ? msh->Get("primitives") : nullptr;
                            if (!prims) continue;
                            for (size_t p = 0; p < prims->Size(); ++p) {
                                int mat = -1;
                                const JsonLite::Value* mm = prims->At(p)->Get("material");
                                if (mm && mm->type == JsonLite::Value::Type::Number) mat = (int)mm->num;
                                gltfMeshMaterial.push_back(mat);
                            }
                            // 实测顺序打乱，仅靠顺序对齐会错位；gltf mesh name 与 aiMesh.mName 一致（唯一名）
                            // 时用名字直查；重名 assimp 会加 -N 后缀 → 名字失败回退顺序兜底）
                            if (msh) {
                                if (const JsonLite::Value* nm = msh->Get("name")) {
                                    if (nm->type == JsonLite::Value::Type::String && !nm->str.empty()) {
                                        int firstMat = -1;
                                        if (prims->Size() > 0) {
                                            const JsonLite::Value* mm = prims->At(0)->Get("material");
                                            if (mm && mm->type == JsonLite::Value::Type::Number) firstMat = (int)mm->num;
                                        }
                                        gltfMeshNameToMat[nm->str] = firstMat;
                                    }
                                }
                            }
                        }
                    }
                }
            }
            // gltf primitive->material 已解析到 gltfMeshMaterial（按 gltf mesh 顺序）+ gltfMeshNameToMat（按名字）
        }
    }

    for (unsigned int m = 0; m < scene->mNumMeshes; m++) {
        aiMesh* mesh = scene->mMeshes[m];
        if (!mesh) {
            LOGSTREAM(Error) << "[ModelLoader] Skipping null aiMesh at index " << m << std::endl;
            continue;
        }
        const bool meshHasBones = mesh->HasBones();

        // 多 node 引用同一静态 mesh（如 CesiumMilkTruck 轮子对：2 node 引用同一 wheel mesh）：
        // 每个引用 node 生成一个 subMesh 副本并各自烘焙 node 变换；蒙皮 mesh 顶点必须保持
        // 局部空间（骨骼 globalTransform*offsetMatrix 已含 node 树），不复制。
        const auto& instList = meshWorldTransforms[m];
        const size_t instanceCount =
            (bakeNodeTransforms && !meshHasBones && !instList.empty()) ? instList.size() : 1;

        for (size_t inst = 0; inst < instanceCount; inst++) {
        SubMesh subMesh;

        const char* meshName = mesh->mName.C_Str();
        subMesh.name = (meshName && meshName[0] != '\0') ? meshName : ("SubMesh_" + std::to_string(m));
        // 多实例副本：名称加 node 名区分（材质面板 per-subMesh 选择）
        if (instanceCount > 1) subMesh.name += "#" + instList[inst].second;


        aiMaterial* material = nullptr;
        if (mesh->mMaterialIndex < scene->mNumMaterials) {
            material = scene->mMaterials[mesh->mMaterialIndex];
        }
        if (!material) {
            LOGSTREAM(Warn) << "[ModelLoader] Skipping mesh '" << subMesh.name
                      << "' with invalid material index " << mesh->mMaterialIndex << std::endl;
            continue;
        }
        aiString materialName;
        subMesh.materialIndex = (int)mesh->mMaterialIndex;
        subMesh.srcMesh = (int)m;
        // gltf 材质索引对齐：assimp 5.0 会重排 gltf 材质（mMaterialIndex ≠ gltf materials 下标），
        // 必须用 gltf primitive->material 索引命名，才能与 materialTextures（按 gltf 索引注入）匹配。
        // 名字失败（重名带 -N 后缀/无名字）回退顺序兜底（gltfMeshMaterial 按 gltf mesh 顺序）
        const char* meshNameC = mesh->mName.C_Str();
        int gltfMatIdx = -1;
        if (meshNameC && meshNameC[0] != '\0') {
            auto nameIt = gltfMeshNameToMat.find(meshNameC);
            if (nameIt != gltfMeshNameToMat.end()) gltfMatIdx = nameIt->second;
        }
        if (gltfMatIdx < 0 && m < gltfMeshMaterial.size()) gltfMatIdx = gltfMeshMaterial[m];
        if (gltfMatIdx >= 0) {
            subMesh.materialName = "Material_" + std::to_string(gltfMatIdx);
            subMesh.gltfMatIndex = gltfMatIdx;
            if (gltfMatIdx < (int)gltfMatMetallic.size()) subMesh.metallic = gltfMatMetallic[gltfMatIdx];
            if (gltfMatIdx < (int)gltfMatRoughness.size()) subMesh.roughness = gltfMatRoughness[gltfMatIdx];
            // ⚠️ 注意：materials 数组解析在 subMesh 循环之后（:800+），此处数组恒为空——
            // 实际生效通道 = MaterialTextureInfo 注入（:1050）+ CreateModelBuffers 匹配兜底；
            // 此注入保留供解析顺序调整后自然生效。
            if (gltfMatIdx < (int)gltfMatAlphaMode.size()) subMesh.alphaMode = gltfMatAlphaMode[gltfMatIdx];
            if (gltfMatIdx < (int)gltfMatAlphaCutoff.size()) subMesh.alphaCutoff = gltfMatAlphaCutoff[gltfMatIdx];
            if (gltfMatIdx < (int)gltfMatDoubleSided.size()) subMesh.doubleSided = gltfMatDoubleSided[gltfMatIdx];
            LOGSTREAM(Info) << "[ModelLoader] subMesh '" << subMesh.name << "' gltfMat=" << gltfMatIdx
                      << " metallic=" << subMesh.metallic << " roughness=" << subMesh.roughness
                      << " alphaMode=" << subMesh.alphaMode << " cutoff=" << subMesh.alphaCutoff
                      << " doubleSided=" << (subMesh.doubleSided ? 1 : 0) << std::endl;
            if (assimpToGltfMat.find(mesh->mMaterialIndex) == assimpToGltfMat.end()) {
                assimpToGltfMat[mesh->mMaterialIndex] = gltfMatIdx;
            }
        } else if (material->Get(AI_MATKEY_NAME, materialName) == AI_SUCCESS) {
            subMesh.materialName = materialName.C_Str();
        } else {
            // 无名称材质（gltfpack 生成的 gltf 材质常无 name）：用材质索引命名，与 materialTextures 的 fallback 一致
            subMesh.materialName = "Material_" + std::to_string(mesh->mMaterialIndex);
        }
        // [diag 已删] mesh 材质索引对齐诊断

        // glTF node 变换烘焙（仅静态 mesh）：位置 = world * 局部空间；
        // 法线/切线用逆转置（非等比缩放正确），镜像（det<0）翻转 tangent 手性。
        // 多实例：每个实例用自己的 nodeWorld（identity 变换也生成副本，仅顶点不变）。
        const glm::mat4 nodeWorld = (instanceCount > 1) ? instList[inst].first
                                    : (!instList.empty() ? instList[0].first : glm::mat4(1.0f));
        const bool bakeNode = bakeNodeTransforms && !meshHasBones && nodeWorld != glm::mat4(1.0f);
        glm::mat3 nodeNormalMat(1.0f);
        float nodeHandSign = 1.0f;
        if (bakeNode) {
            nodeNormalMat = glm::transpose(glm::inverse(glm::mat3(nodeWorld)));
            nodeHandSign = (glm::determinant(glm::mat3(nodeWorld)) < 0.0f) ? -1.0f : 1.0f;
        }

        for (unsigned int i = 0; i < mesh->mNumVertices; i++) {
            Vertex vertex;

            glm::vec3 pos = glm::vec3(
                mesh->mVertices[i].x,
                mesh->mVertices[i].y,
                mesh->mVertices[i].z
            );
            if (bakeNode) pos = glm::vec3(nodeWorld * glm::vec4(pos, 1.0f));
            vertex.Position = pos;

            glm::vec3 normal(0.0f, 1.0f, 0.0f);
            if (mesh->HasNormals()) {
                normal = glm::vec3(
                    mesh->mNormals[i].x,
                    mesh->mNormals[i].y,
                    mesh->mNormals[i].z
                );
                if (bakeNode) normal = glm::normalize(nodeNormalMat * normal);
            }
            vertex.Normal = PackSnorm3(normal);

            if (mesh->HasTextureCoords(0)) {
                vertex.TexCoords = PackHalf2(glm::vec2(
                    mesh->mTextureCoords[0][i].x,
                    // TexturePool uploads images with vertically reversed rows.
                    // Keep V paired with that convention, including glTF/GLB.
                    1.0f - mesh->mTextureCoords[0][i].y
                ));
            } else {
                vertex.TexCoords = glm::u16vec2(0, 0);
            }

            if(mesh->HasTextureCoords(1))vertex.LightmapUV=PackHalf2({mesh->mTextureCoords[1][i].x,1.0f-mesh->mTextureCoords[1][i].y});
            if (mesh->HasTangentsAndBitangents()) {
                glm::vec3 tangent(
                    mesh->mTangents[i].x,
                    mesh->mTangents[i].y,
                    mesh->mTangents[i].z
                );
                if (bakeNode) tangent = glm::normalize(nodeNormalMat * tangent);
                glm::vec3 bitangent(
                    mesh->mBitangents[i].x,
                    mesh->mBitangents[i].y,
                    mesh->mBitangents[i].z
                );
                // 手性：bitangent 方向 = cross(normal, tangent) × ±1（shader 用 tangent.w 重建）
                float hand = glm::dot(glm::cross(normal, tangent), bitangent) >= 0.0f ? 1.0f : -1.0f;
                if (bakeNode) hand *= nodeHandSign;
                vertex.Tangent = PackSnorm3(tangent, hand);
            } else {
                vertex.Tangent = PackSnorm3(glm::vec3(1.0f, 0.0f, 0.0f), 1.0f);
            }

            // 骨骼字段始终初始化（蒙皮布局；静态布局无此字段）
            for (unsigned int j = 0; j < 4; j++) {
                vertex.BoneIDs[j] = 0xFF;
                vertex.BoneWeights[j] = 0;
            }

            if (meshHasBones) {
                subMesh.vertices.push_back(vertex);
            } else {
                // （统一布局：无骨骼也走蒙皮布局，weight 全 0 shader 直通；静态路径已清理）
                subMesh.vertices.push_back(vertex);
            }
        }

        for (unsigned int i = 0; i < mesh->mNumFaces; i++) {
            aiFace face = mesh->mFaces[i];
            for (unsigned int j = 0; j < face.mNumIndices; j++) {
                subMesh.indices.push_back(face.mIndices[j]);
            }
        }

        if (mesh->HasBones() && mesh->mBones) {
            for (unsigned int i = 0; i < mesh->mNumBones; i++) {
                aiBone* bone = mesh->mBones[i];
                // Some Assimp/glTF combinations can leave an empty slot in
                // the bone array (the Quaternius animation library exposes
                // this on Android).  Treat it as an absent influence instead
                // of dereferencing it during import.
                if (!bone) {
                    LOGSTREAM(Error) << "[ModelLoader] Skipping null bone " << i
                              << " in mesh '" << subMesh.name << "'" << std::endl;
                    continue;
                }
                const auto importedBone=ReadImportedBone(*bone);
                if (importedBone.count > 0 && !importedBone.weights) {
                    LOGSTREAM(Error) << "[ModelLoader] Skipping bone '" << bone->mName.C_Str()
                              << "' with missing weights" << std::endl;
                    continue;
                }
                std::string boneName = bone->mName.C_Str();

                int boneIndex = -1;
                for (size_t j = 0; j < data.bones.size(); j++) {
                    if (data.bones[j].name == boneName) {
                        boneIndex = static_cast<int>(j);
                        break;
                    }
                }

                if (boneIndex == -1) {
                    Bone newBone;
                    newBone.name = boneName;
                    newBone.parentIndex = -1;

                    auto it = boneParentMap.find(boneName);
                    if (it != boneParentMap.end() && !it->second.empty()) {
                        for (size_t j = 0; j < data.bones.size(); j++) {
                            if (data.bones[j].name == it->second) {
                                newBone.parentIndex = static_cast<int>(j);
                                break;
                            }
                        }
                    }

                    aiMatrix4x4 offsetMatrix = importedBone.offset;
                    newBone.offsetMatrix = glm::mat4(
                        offsetMatrix.a1, offsetMatrix.b1, offsetMatrix.c1, offsetMatrix.d1,
                        offsetMatrix.a2, offsetMatrix.b2, offsetMatrix.c2, offsetMatrix.d2,
                        offsetMatrix.a3, offsetMatrix.b3, offsetMatrix.c3, offsetMatrix.d3,
                        offsetMatrix.a4, offsetMatrix.b4, offsetMatrix.c4, offsetMatrix.d4
                    );

                    boneIndex = static_cast<int>(data.bones.size());
                    data.bones.push_back(newBone);
                    boneNameToIndex[boneName] = boneIndex;
                }

                for (unsigned int j = 0; j < importedBone.count; j++) {
                    unsigned int vertexID = importedBone.weights[j].mVertexId;
                    float weight = importedBone.weights[j].mWeight;

                    if (vertexID < subMesh.vertices.size()) {
                        Vertex& vertex = subMesh.vertices[vertexID];

                        for (int k = 0; k < 4; k++) {
                            if (vertex.BoneWeights[k] == 0) {
                                vertex.BoneIDs[k] = (uint8_t)glm::clamp(boneIndex, 0, MAX_BONES - 1);
                                vertex.BoneWeights[k] = (uint8_t)(glm::clamp(weight, 0.0f, 1.0f) * 255.0f);
                                break;
                            }
                        }
                    }
                }
            }
        }

        data.subMeshes.push_back(subMesh);
        } // for inst（多 node 实例副本）
    }

    // Resolve parent indices after every mesh has contributed its bones. Assimp
    // may expose a child mesh before the mesh containing its parent bone.
    for (size_t i = 0; i < data.bones.size(); ++i) {
        auto parentIt = boneParentMap.find(data.bones[i].name);
        if (parentIt == boneParentMap.end() || parentIt->second.empty()) {
            data.bones[i].parentIndex = -1;
            continue;
        }

        auto parentIndexIt = boneNameToIndex.find(parentIt->second);
        if (parentIndexIt == boneNameToIndex.end() ||
            parentIndexIt->second == static_cast<int>(i)) {
            data.bones[i].parentIndex = -1;
        } else {
            data.bones[i].parentIndex = parentIndexIt->second;
        }
    }

    // 用场景节点树变换计算骨骼绑定姿势（含根节点 Z_UP/Armature 等轴修正，glTF/FBX 坐标正确）。
    // 不能从 offsetMatrix 反推——那会丢失场景根节点（如 glTF 的 Z_UP）的轴变换，导致模型朝向错误。
    for (auto& bone : data.bones) {
        bone.localTransform = glm::inverse(bone.offsetMatrix); // 兜底（骨骼节点不在节点树时）
        auto it = nodeTransforms.find(bone.name);
        if (it != nodeTransforms.end()) {
            bone.localTransform = toGlm(it->second); // 场景节点局部变换（含根节点 TRS）
        }
        bone.bindLocalTransform = bone.localTransform; // 缓存绑定姿势（动画采样重置用）

        // 非骨骼祖先累计（Z_UP/Armature 等场景根轴修正；骨骼父由 parentIndex 链处理）
        glm::mat4 acc(1.0f);
        std::string cur = bone.name;
        std::unordered_set<std::string> ancestors;
        while (!cur.empty()) {
            if (!ancestors.insert(cur).second) {
                std::cerr << "[ModelLoader] Ambiguous or cyclic node ancestry at " << cur << " in " << path << std::endl;
                return ModelLoadResult{};
            }
            auto pit = boneParentMap.find(cur);
            if (pit == boneParentMap.end() || pit->second.empty()) break;
            const std::string& pname = pit->second;
            bool pIsBone = false;
            for (const auto& b : data.bones) {
                if (b.name == pname) { pIsBone = true; break; }
            }
            if (pIsBone) break; // 骨骼父交给 parentIndex 链
            auto nt = nodeTransforms.find(pname);
            if (nt != nodeTransforms.end()) acc = toGlm(nt->second) * acc;
            cur = pname;
        }
        bone.ancestorTransform = acc;
    }

    std::vector<bool> computed(data.bones.size(), false);
    bool progress = true;
    while (progress) {
        progress = false;
        for (size_t index = 0; index < data.bones.size(); index++) {
            if (computed[index]) continue;

            Bone& bone = data.bones[index];
            if (bone.parentIndex == -1 || computed[bone.parentIndex]) {
                if (bone.parentIndex == -1) {
                    bone.globalTransform = bone.ancestorTransform * bone.localTransform;
                } else {
                    bone.globalTransform = data.bones[bone.parentIndex].globalTransform * bone.localTransform;
                }

                bone.position = glm::vec3(bone.globalTransform[3]);
                bone.rotation = glm::quat_cast(bone.globalTransform);

                computed[index] = true;
                progress = true;
            }
        }
    }

    if (std::find(computed.begin(), computed.end(), false) != computed.end()) {
        std::cerr << "[ModelLoader] Cyclic bone hierarchy in " << path << std::endl;
        return ModelLoadResult{};
    }

    // ===== 骨骼动画解析（aiAnimation -> AnimationClip；assimp 归一化，glTF/FBX 通用）=====
    if (scene->mNumAnimations > 0 && !data.bones.empty()) {
        for (unsigned int a = 0; a < scene->mNumAnimations; a++) {
            const aiAnimation* aiAnim = scene->mAnimations[a];
            AnimationClip clip;
            clip.name = aiAnim->mName.C_Str();
            if (clip.name.empty()) clip.name = "anim_" + std::to_string(a);

            const double ticksPerSec = aiAnim->mTicksPerSecond > 0 ? aiAnim->mTicksPerSecond : 25.0;
            // glTF 动画时间轴修正：assimp 把 glTF 的秒（如 CesiumMan 0-2s）放大 1000 存成"毫秒"tick。
            double tickToSec = 1.0 / ticksPerSec;
            const double rawDurationSec = aiAnim->mDuration * tickToSec;
            if (rawDurationSec > 10.0) {
                tickToSec = 1.0 / 1000.0;
                LOGI("[ModelLoader] animation '%s': assimp tick mis-scaled (%fs) -> ms->s fix",
                    clip.name.c_str(), rawDurationSec);
            }
            clip.duration = (float)(aiAnim->mDuration * tickToSec);

            for (unsigned int c = 0; c < aiAnim->mNumChannels; c++) {
                const aiNodeAnim* channel = aiAnim->mChannels[c];
                auto nameIt = boneNameToIndex.find(channel->mNodeName.C_Str());
                if (nameIt == boneNameToIndex.end()) continue; // 非骨骼节点（相机等）跳过

                BoneChannel boneChannel;
                boneChannel.boneIndex = nameIt->second;

                // TRS tracks have independent key times. Assimp may add one
                // constant rotation key to a translation-only clip; indexing
                // tracks together would collapse its entire timeline to t=0.
                std::vector<double> times;
                for(unsigned k=0;k<channel->mNumPositionKeys;++k)times.push_back(channel->mPositionKeys[k].mTime);
                for(unsigned k=0;k<channel->mNumRotationKeys;++k)times.push_back(ReadImportedRotationKey(channel->mRotationKeys,k).time);
                for(unsigned k=0;k<channel->mNumScalingKeys;++k)times.push_back(channel->mScalingKeys[k].mTime);
                std::sort(times.begin(),times.end());times.erase(std::unique(times.begin(),times.end()),times.end());
                aiVector3D bindScale(1,1,1),bindPosition(0,0,0);aiQuaternion bindRotation;
                if(auto bind=nodeTransforms.find(channel->mNodeName.C_Str());bind!=nodeTransforms.end())
                    bind->second.Decompose(bindScale,bindRotation,bindPosition);
                auto sampleVector=[](const aiVectorKey* keys,unsigned count,double t,const aiVector3D& fallback){
                    if(!count)return glm::vec3(fallback.x,fallback.y,fallback.z);
                    unsigned hi=0;while(hi<count&&keys[hi].mTime<t)++hi;
                    if(hi==0)return glm::vec3(keys[0].mValue.x,keys[0].mValue.y,keys[0].mValue.z);
                    if(hi==count)return glm::vec3(keys[count-1].mValue.x,keys[count-1].mValue.y,keys[count-1].mValue.z);
                    const auto& right=keys[hi];const auto& left=keys[hi-1];
                    const float f=right.mTime>left.mTime?float(std::clamp((t-left.mTime)/(right.mTime-left.mTime),0.0,1.0)):1.f;
                    return glm::mix(glm::vec3(left.mValue.x,left.mValue.y,left.mValue.z),glm::vec3(right.mValue.x,right.mValue.y,right.mValue.z),f);
                };
                auto sampleRotation=[&](double t){
                    if(!channel->mNumRotationKeys)return glm::quat(bindRotation.w,bindRotation.x,bindRotation.y,bindRotation.z);
                    unsigned hi=0;while(hi<channel->mNumRotationKeys&&ReadImportedRotationKey(channel->mRotationKeys,hi).time<t)++hi;
                    if(hi==0){auto q=ReadImportedRotationKey(channel->mRotationKeys,0).rotation;return glm::quat(q.w,q.x,q.y,q.z);}
                    if(hi==channel->mNumRotationKeys){auto q=ReadImportedRotationKey(channel->mRotationKeys,hi-1).rotation;return glm::quat(q.w,q.x,q.y,q.z);}
                    const auto right=ReadImportedRotationKey(channel->mRotationKeys,hi),left=ReadImportedRotationKey(channel->mRotationKeys,hi-1);
                    const float f=right.time>left.time?float(std::clamp((t-left.time)/(right.time-left.time),0.0,1.0)):1.f;
                    return glm::normalize(glm::slerp(glm::quat(left.rotation.w,left.rotation.x,left.rotation.y,left.rotation.z),glm::quat(right.rotation.w,right.rotation.x,right.rotation.y,right.rotation.z),f));
                };
                for(double t:times){
                    BoneKeyframe kf;kf.time=float(t*tickToSec);
                    kf.position=sampleVector(channel->mPositionKeys,channel->mNumPositionKeys,t,bindPosition);
                    kf.rotation=sampleRotation(t);
                    kf.scale=sampleVector(channel->mScalingKeys,channel->mNumScalingKeys,t,bindScale);
                    boneChannel.keyframes.push_back(kf);
                }
                clip.channels.push_back(boneChannel);
            }
            data.animations.push_back(clip);
        }
        // 原来由三次 cout 拼成一行（前缀 + 逐个 clip + 换行）。
        // LogSink 累积到析构时一次性输出，语义与原来的一行完全一致。
        // 必须用全限定名：LOGSTREAM 宏展开成 ::Core::LogSink，这里手写就省不得。
        ::Core::LogSink clipLine(::Core::LogLevel::Info);
        clipLine << "[ModelLoader] Loaded " << data.animations.size() << " animation clip(s):";
        for (const auto& anim : data.animations) {
            clipLine << " '" << anim.name << "' (" << anim.duration << "s, " << anim.channels.size() << " channels)";
        }
    }



    // 基于实际加载成功的路径并绝对化（ProjectManager 按引擎根解析），
    // 避免场景序列化出的相对路径导致 modelDir/纹理解析依赖进程工作目录而失败（表现为模型变白）
    std::filesystem::path modelFilePath=Utf8Path(ProjectManager::GetInstance().ResolveAssetPath(loadedPath));
    std::string modelDir = GenericUtf8String(modelFilePath.parent_path());
    if (!modelDir.empty() && modelDir.back() != '/' && modelDir.back() != '\\') {
        modelDir += "/";
    }

#ifdef __ANDROID__
    LOGI("[ModelLoader] modelDir = '%s'", modelDir.c_str());
#endif

    auto resolveTexturePath = [&](const std::string& texturePath) -> std::string {
        auto exists=[](const std::string& path){SDL_PathInfo info{};return Core::AssetIO::GetPathInfo(path.c_str(),&info)&&info.type==SDL_PATHTYPE_FILE;};
        std::string resolvedPath;
        if (texturePath.find("textures/") == 0 || texturePath.find("textures\\") == 0) {
            resolvedPath = modelDir + texturePath;
        } else if (texturePath.find("/") == 0 || texturePath.find("\\") == 0 || 
                  (texturePath.length() > 1 && texturePath[1] == ':')) {
            resolvedPath = texturePath;
        } else {
            resolvedPath = modelDir + texturePath;
#ifndef __ANDROID__
            std::filesystem::path checkPath(resolvedPath);
            if (!exists(GenericUtf8String(checkPath))) {
                resolvedPath = modelDir + "textures/" + texturePath;
            }
            if (!exists(resolvedPath)) {
                const std::string projTextures = ProjectManager::GetInstance().GetAssetsDir() + "textures/" + texturePath;
                if (exists(projTextures)) {
                    resolvedPath = projTextures;
                }
            }
#endif
        }
        
        // 统一使用正斜杠
        resolvedPath = AssimpAssetIO::Path(resolvedPath.c_str());
        
#ifdef __ANDROID__
        // assets/ is a project directory, not a removable APK namespace.
        LOGI("[ModelLoader] Resolved texture path: '%s' (raw: '%s')", resolvedPath.c_str(), texturePath.c_str());
        return resolvedPath;
#else
        std::filesystem::path finalPath(resolvedPath);
        if (!exists(GenericUtf8String(finalPath))) {
            // 最后一层回退：在引擎资源目录（<engineRoot>/assets/）里按文件名找。
            // 覆盖 FBX 相对路径指向引擎捆绑模型纹理目录（如 assets/Bistro_v5_2/Textures/）的情况。
            static EngineAssetTextureIndex engineAssetIndex;
            const std::string engineHit = engineAssetIndex.Find(texturePath);
            if (!engineHit.empty()) {
                LOGSTREAM(Info) << "[ModelLoader] Texture found in engine assets: " << texturePath
                                << " -> " << engineHit << std::endl;
                return engineHit;
            }
            LOGSTREAM(Error) << "[ModelLoader] Texture not found: " << resolvedPath << " (raw: " << texturePath << ")" << std::endl;
            return "";
        }
        LOGSTREAM(Info) << "[ModelLoader] Resolved texture: " << texturePath << " -> " << resolvedPath << std::endl;
        return resolvedPath;
#endif
    };

    // glTF/glb 内嵌纹理（assimp: 材质纹理路径为 "*N"，数据在 scene->mTextures[N]）：
    // 注册成内存图像的逻辑路径；不向项目目录或加密包旁写出明文文件。
    auto resolveEmbeddedTexture = [&](const std::string& rawPath) -> std::string {
        if (rawPath.empty() || rawPath[0] != '*') {
            return resolveTexturePath(rawPath);
        }
        const int idx = atoi(rawPath.c_str() + 1);
        if (idx < 0 || idx >= (int)scene->mNumTextures) {
            LOGSTREAM(Warn) << "[ModelLoader] Embedded texture index out of range: " << rawPath << std::endl;
            return "";
        }
        const aiTexture* tex = scene->mTextures[idx];
        if (!tex || !tex->pcData) return "";

        // mHeight == 0: 压缩数据（mWidth 字节，achFormatHint 为扩展名）；mHeight > 0: 原始 RGBA
        const std::string ext = (tex->mHeight == 0) ? std::string(tex->achFormatHint) : "tga";
        const std::string outPath=modelDir+".embedded/"+GenericUtf8String(modelFilePath.filename())+"/"+std::to_string(idx)+"."+ext;
        std::vector<uint8_t> encoded;
        if(tex->mHeight==0){const auto* first=reinterpret_cast<const uint8_t*>(tex->pcData);encoded.assign(first,first+tex->mWidth);}
        else {
            encoded.resize(18+size_t(tex->mWidth)*tex->mHeight*4);
            encoded[2]=2;encoded[12]=uint8_t(tex->mWidth);encoded[13]=uint8_t(tex->mWidth>>8);
            encoded[14]=uint8_t(tex->mHeight);encoded[15]=uint8_t(tex->mHeight>>8);encoded[16]=32;encoded[17]=0x28;
            std::memcpy(encoded.data()+18,tex->pcData,encoded.size()-18);
        }
        Core::ImageIO::RegisterMemoryImage(outPath,std::move(encoded));
        return outPath;
    };

    // ---- glTF 手动纹理解析（assimp 不认 KHR_texture_basisu / .ktx2 引用）----
    // 解析 gltf json 的 images/textures/materials，按材质索引注入纹理路径（覆盖 assimp 的 png 引用），
    // 使 .ktx2 压缩纹理无需同目录 png 即可被引擎加载（真机同样适用）。
    bool isGltf = false;
    std::vector<glm::mat4> gltfSurfaceParameters;
    std::vector<int> gltfSurfaceTexture;
    std::vector<std::string> gltfImageUris;      // image index -> resolved uri / "@bufferView"（glb 内嵌按 bufferView 直读）
    std::vector<std::string> gltfImageMime;      // image index -> mimeType（glb 内嵌提取扩展名用，可空）
    std::vector<std::pair<size_t, size_t>> glbBufferViews;   // bufferView index -> (byteOffset, byteLength)，相对 BIN chunk 数据起点
    std::vector<int> gltfTexSource;              // texture index -> image index（-1 无）

    // 顺序 ≠ gltf images 顺序，DamagedHelmet 实测 normal/emissive 互换）。
    auto extractGlbBufferView = [&](int bvIdx, const std::string& mime) -> std::string {
        if (bvIdx < 0 || bvIdx >= (int)glbBufferViews.size()) {
            LOGSTREAM(Warn) << "[ModelLoader] glb bufferView out of range: " << bvIdx << std::endl;
            return "";
        }
        std::istringstream gfs(AssimpAssetIO::ReadText(GenericUtf8String(modelFilePath)), std::ios::in|std::ios::binary);
        if (!gfs) return "";
        char header[12]; gfs.read(header, 12);
        size_t binOff = 0, binLen = 0;
        while (gfs) {
            uint32_t clen = 0; char ctype[4] = {};
            gfs.read((char*)&clen, 4); gfs.read(ctype, 4);
            if (!gfs) break;
            if (memcmp(ctype, "BIN", 4) == 0) { binOff = (size_t)gfs.tellg(); binLen = clen; break; }
            gfs.seekg((std::streamoff)clen, std::ios::cur);
        }
        if (binLen == 0) {
            LOGSTREAM(Error) << "[ModelLoader] glb BIN chunk not found: " << modelFilePath << std::endl;
            return "";
        }
        const size_t off = binOff + glbBufferViews[bvIdx].first;
        const size_t len = glbBufferViews[bvIdx].second;
        if (off + len > binOff + binLen) {
            LOGSTREAM(Warn) << "[ModelLoader] glb bufferView " << bvIdx << " out of BIN range" << std::endl;
            return "";
        }
        gfs.seekg((std::streamoff)off);
        std::string data(len, '\0');
        if (!gfs.read(&data[0], (std::streamsize)len)) return "";
        // 扩展名：mimeType 优先，其次魔数嗅探
        std::string ext;
        if (mime.find("png") != std::string::npos) ext = "png";
        else if (mime.find("jpeg") != std::string::npos) ext = "jpg";
        if (ext.empty()) {
            if (len > 8 && (unsigned char)data[0] == 0x89 && data[1] == 'P' && data[2] == 'N' && data[3] == 'G') ext = "png";
            else if (len > 3 && (unsigned char)data[0] == 0xFF && (unsigned char)data[1] == 0xD8 && (unsigned char)data[2] == 0xFF) ext = "jpg";
            else ext = "bin";
        }
        const std::string outPath=modelDir+".embedded/"+GenericUtf8String(modelFilePath.filename())+"/bufferView_"+std::to_string(bvIdx)+"."+ext;
        Core::ImageIO::RegisterMemoryImage(outPath,std::vector<uint8_t>(data.begin(),data.end()));
        return outPath;
    };
    std::vector<int> gltfTexWrap;                // texture index -> wrapMode（VkSamplerAddressMode；默认 REPEAT）
    std::vector<glm::vec3> gltfMatEmissiveFactor; std::vector<int> gltfMatEmissive; std::vector<float> gltfMatAOStrength;std::vector<int> gltfMatAO;std::vector<int> gltfMatBaseColor, gltfMatNormal, gltfMatMR;  // material index -> texture index（-1 无）
    {
        std::string modelFileExt = modelFilePath.extension().string();
        for (auto& ch : modelFileExt) ch = (char)std::tolower((unsigned char)ch);
        std::string gltfJsonText;
        if (modelFileExt == ".gltf") {
            isGltf = true;
            gltfJsonText=AssimpAssetIO::ReadText(GenericUtf8String(modelFilePath));
        } else if (modelFileExt == ".glb") {
            isGltf = true;
            std::istringstream gfs(AssimpAssetIO::ReadText(GenericUtf8String(modelFilePath)), std::ios::in|std::ios::binary);
            if (gfs) {
                char header[12]; gfs.read(header, 12);
                uint32_t chunkLen = 0; char chunkType[4] = {};
                gfs.read((char*)&chunkLen, 4); gfs.read(chunkType, 4);
                if (memcmp(chunkType, "JSON", 4) == 0 && chunkLen > 0 && chunkLen < (1u << 26)) {
                    gltfJsonText.resize(chunkLen);
                    gfs.read(&gltfJsonText[0], chunkLen);
                }
            }
        }
        if (isGltf && !gltfJsonText.empty()) {
            JsonLite::Value root;
            if (JsonLite::Parse(gltfJsonText, root)) {
                    // glb 内嵌纹理直读需要的 bufferViews 表（byteOffset 相对 buffer 即 BIN chunk 起点）
                    if (modelFileExt == ".glb") {
                        if (const JsonLite::Value* bvs = root.Get("bufferViews")) {
                            for (size_t k = 0; k < bvs->Size(); ++k) {
                                size_t boff = 0, blen = 0;
                                const JsonLite::Value* bv = bvs->At(k);
                                if (const JsonLite::Value* o = bv ? bv->Get("byteOffset") : nullptr)
                                    if (o->type == JsonLite::Value::Type::Number && o->num > 0) boff = (size_t)o->num;
                                if (const JsonLite::Value* l = bv ? bv->Get("byteLength") : nullptr)
                                    if (l->type == JsonLite::Value::Type::Number && l->num > 0) blen = (size_t)l->num;
                                glbBufferViews.emplace_back(boff, blen);
                            }
                        }
                    }
                    // （253 行 if earlyExt==".gltf"）。.glb 未填充 → doubleSided/alphaMode 回填断/串位。
                    // 此处统一补：mesh 名→首 primitive 材质索引（gltfMeshNameToMat，subMesh 循环按名查→不串位）
                    // + 扁平 primitive 顺序（gltfMeshMaterial，仅兜底——assimp mesh 顺序 ≠ gltf 顺序会串位）。
                    if (gltfMeshMaterial.empty()) {
                        if (const JsonLite::Value* meshesA = root.Get("meshes")) {
                            for (size_t k = 0; k < meshesA->Size(); ++k) {
                                const JsonLite::Value* mshA = meshesA->At(k);
                                const JsonLite::Value* prims = mshA ? mshA->Get("primitives") : nullptr;
                                if (!prims) continue;
                                int firstMat = -1;
                                if (prims->Size() > 0)
                                    if (const JsonLite::Value* mm0 = prims->At(0)->Get("material"))
                                        if (mm0->type == JsonLite::Value::Type::Number) firstMat = (int)mm0->num;
                                if (mshA)
                                    if (const JsonLite::Value* nm2 = mshA->Get("name"))
                                        if (nm2->type == JsonLite::Value::Type::String && !nm2->str.empty())
                                            gltfMeshNameToMat[nm2->str] = firstMat;   // 名字映射（subMesh 循环 mesh->mName 查）
                                for (size_t p = 0; p < prims->Size(); ++p) {
                                    int mat = -1;
                                    if (const JsonLite::Value* mm = prims->At(p)->Get("material")) {
                                        if (mm->type == JsonLite::Value::Type::Number) mat = (int)mm->num;
                                    }
                                    gltfMeshMaterial.push_back(mat);
                                }
                            }
                        }
                        LOGSTREAM(Info) << "[ModelLoader] glb meshes->materials: " << gltfMeshMaterial.size()
                                  << " entries, nameMap=" << gltfMeshNameToMat.size() << std::endl;
                    }
                    if (const JsonLite::Value* images = root.Get("images")) {
                        for (size_t k = 0; k < images->Size(); ++k) {
                            const JsonLite::Value* img = images->At(k);
                            const JsonLite::Value* uri = img ? img->Get("uri") : nullptr;
                            std::string mime;
                            if (const JsonLite::Value* mt = img ? img->Get("mimeType") : nullptr) {
                                if (mt->type == JsonLite::Value::Type::String) mime = mt->str;
                            }
                            gltfImageMime.push_back(mime);
                            if (uri && uri->type == JsonLite::Value::Type::String) {
                                if(uri->str.starts_with("data:")){
                                    const auto comma=uri->str.find(',');std::vector<uint8_t> encoded;bool valid=comma!=std::string::npos&&uri->str.substr(0,comma).find(";base64")!=std::string::npos;
                                    uint32_t value=0;int bits=0;const std::string alphabet="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
                                    if(valid)for(size_t c=comma+1;c<uri->str.size();++c){
                                        const auto ch=uri->str[c];if(ch=='=')break;if(std::isspace(static_cast<unsigned char>(ch)))continue;
                                        const auto digit=alphabet.find(ch);if(digit==std::string::npos){valid=false;break;}
                                        value=(value<<6)|uint32_t(digit);bits+=6;if(bits>=8){bits-=8;encoded.push_back(uint8_t(value>>bits));}
                                        if(encoded.size()>32u*1024u*1024u){valid=false;break;}
                                    }
                                    const std::string ext=uri->str.find("image/jpeg")==5?"jpg":uri->str.find("image/webp")==5?"webp":"png";
                                    const auto key=modelDir+".embedded/"+GenericUtf8String(modelFilePath.filename())+"/image_"+std::to_string(k)+"."+ext;
                                    if(valid&&!encoded.empty()){Core::ImageIO::RegisterMemoryImage(key,std::move(encoded));gltfImageUris.push_back(key);}
                                    else gltfImageUris.emplace_back();
                                }else gltfImageUris.push_back(resolveTexturePath(uri->str));
                            } else if (img && img->Get("bufferView")) {
                                // assimp 顺序 ≠ images 顺序（DamagedHelmet 实测 normal/emissive 互换）。
                                // 记录 bufferView 索引，提取时从 glb 的 BIN chunk 按 bufferViews 直读。
                                const JsonLite::Value* bv = img->Get("bufferView");
                                if (bv && bv->type == JsonLite::Value::Type::Number && bv->num >= 0)
                                    gltfImageUris.push_back("@" + std::to_string((int)bv->num));
                                else
                                    gltfImageUris.push_back(std::string());
                            } else {
                                gltfImageUris.push_back(std::string());
                            }
                        }
                    }
                    // glTF samplers: wrapS/wrapT（10497=REPEAT, 33071=CLAMP_TO_EDGE, 33648=MIRRORED_REPEAT）
                    std::vector<int> gltfSamplerWrap;   // sampler index -> wrapMode（取 wrapS，默认 REPEAT）
                    if (const JsonLite::Value* samplers = root.Get("samplers")) {
                        for (size_t k = 0; k < samplers->Size(); ++k) {
                            int wrap = 10497;   // REPEAT
                            if (const JsonLite::Value* s = samplers->At(k)->Get("wrapS")) {
                                if (s->type == JsonLite::Value::Type::Number) wrap = (int)s->num;
                            }
                            gltfSamplerWrap.push_back(wrap);
                        }
                    }
                    if (const JsonLite::Value* textures = root.Get("textures")) {
                        for (size_t k = 0; k < textures->Size(); ++k) {
                            int src = -1;
                            int wrap = 10497;   // REPEAT
                            const JsonLite::Value* tex = textures->At(k);
                            if (tex) {
                                if (const JsonLite::Value* s = tex->Get("source")) {
                                    if (s->type == JsonLite::Value::Type::Number) src = (int)s->num;
                                }
                                // 纹理自身的 sampler（wrapS/wrapT → 环绕方式）
                                if (const JsonLite::Value* sm = tex->Get("sampler")) {
                                    if (sm->type == JsonLite::Value::Type::Number) {
                                        const int si = (int)sm->num;
                                        if (si >= 0 && si < (int)gltfSamplerWrap.size()) wrap = gltfSamplerWrap[si];
                                    }
                                }
                                // KHR_texture_basisu 扩展（.ktx2 纹理引用）
                                if (src < 0) {
                                    if (const JsonLite::Value* ext = tex->Get("extensions")) {
                                        if (const JsonLite::Value* basisu = ext->Get("KHR_texture_basisu")) {
                                            if (const JsonLite::Value* s = basisu->Get("source")) {
                                                if (s->type == JsonLite::Value::Type::Number) src = (int)s->num;
                                            }
                                        }
                                    }
                                }
                            }
                            gltfTexSource.push_back(src);
                            gltfTexWrap.push_back(wrap);
                        }
                    }
                    auto readTexIndex = [](const JsonLite::Value* mat, const char* slot) -> int {
                        if (!mat) return -1;
                        if (const JsonLite::Value* s = mat->Get(slot)) {
                            if (const JsonLite::Value* idx = s->Get("index")) {
                                if (idx->type == JsonLite::Value::Type::Number) return (int)idx->num;
                            }
                        }
                        return -1;
                    };
                    auto readFactor = [](const JsonLite::Value* pbr, const char* key) -> float {
                        if (!pbr) return -1.0f;
                        if (const JsonLite::Value* f = pbr->Get(key)) {
                            if (f->type == JsonLite::Value::Type::Number) return (float)f->num;
                        }
                        return 1.0f;   // 有 pbr 块但无 factor 字段 → glTF 规范默认 1
                    };
                    auto readDiffuseTransmissionFactor = [](const JsonLite::Value* mat) -> float {
                        // alpha-mask + doubleSided 只是薄片几何的常见组合，不能隐式开启透射。
                        // 只有材质明确声明 KHR_materials_diffuse_transmission 才读取该系数。
                        const JsonLite::Value* extensions = mat ? mat->Get("extensions") : nullptr;
                        const JsonLite::Value* transmission = extensions
                            ? extensions->Get("KHR_materials_diffuse_transmission") : nullptr;
                        if (!transmission) return 0.0f;
                        if (const JsonLite::Value* f = transmission->Get("diffuseTransmissionFactor")) {
                            if (f->type == JsonLite::Value::Type::Number)
                                return std::clamp((float)f->num, 0.0f, 1.0f);
                        }
                        return 0.0f;   // 扩展存在但未设 factor：glTF 扩展默认值为 0
                    };
                    if (const JsonLite::Value* materials = root.Get("materials")) {
                        for (size_t k = 0; k < materials->Size(); ++k) {
                            const JsonLite::Value* mat = materials->At(k);
                            const JsonLite::Value* pbr = mat ? mat->Get("pbrMetallicRoughness") : nullptr;
                            gltfMatBaseColor.push_back(readTexIndex(pbr, "baseColorTexture"));
                            gltfMatMR.push_back(readTexIndex(pbr, "metallicRoughnessTexture"));
                            gltfMatNormal.push_back(readTexIndex(mat, "normalTexture"));
                            gltfMatAO.push_back(readTexIndex(mat,"occlusionTexture"));
                            float aoStrength=1.0f;
                            if(const auto* ao=mat?mat->Get("occlusionTexture"):nullptr)
                                if(const auto* strength=ao->Get("strength");strength&&strength->type==JsonLite::Value::Type::Number)aoStrength=std::clamp(float(strength->num),0.f,1.f);
                            gltfMatAOStrength.push_back(aoStrength);
                            glm::mat4 authored(0.0f);int surfaceTexture=-1;
                            if(const auto* extensions=mat?mat->Get("extensions"):nullptr)if(const auto* surface=extensions->Get("MIKAN_materials_rim_projection")){
                                if(const auto* params=surface->Get("parameters"))for(size_t row=0;row<4;++row)if(const auto* values=params->At(row))for(size_t col=0;col<4;++col)if(const auto* v=values->At(col);v&&v->type==JsonLite::Value::Type::Number)authored[row][col]=float(v->num);
                                surfaceTexture=readTexIndex(surface,"projectionTexture");
                            }
                            gltfSurfaceParameters.push_back(authored);gltfSurfaceTexture.push_back(surfaceTexture);

                            gltfMatEmissive.push_back(readTexIndex(mat, "emissiveTexture"));
                            glm::vec3 emission(0.0f);
                            if(const auto* factor=mat?mat->Get("emissiveFactor"):nullptr){
                                for(size_t c=0;c<3;++c)if(const auto* v=factor->At(c);v&&v->type==JsonLite::Value::Type::Number)emission[c]=std::max(0.0f,float(v->num));
                            }
                            float strength=1.0f;
                            if(const auto* extensions=mat?mat->Get("extensions"):nullptr)
                                if(const auto* ext=extensions->Get("KHR_materials_emissive_strength"))
                                    if(const auto* v=ext->Get("emissiveStrength");v&&v->type==JsonLite::Value::Type::Number)strength=std::max(0.0f,float(v->num));
                            gltfMatEmissiveFactor.push_back(emission*strength);
                            gltfMatMetallic.push_back(readFactor(pbr, "metallicFactor"));
                            gltfMatRoughness.push_back(readFactor(pbr, "roughnessFactor"));
                            gltfMatDiffuseTransmission.push_back(readDiffuseTransmissionFactor(mat));
                            int alphaMode = 0;       // 默认 OPAQUE
                            if (const JsonLite::Value* am = mat ? mat->Get("alphaMode") : nullptr) {
                                if (am->type == JsonLite::Value::Type::String) {
                                    if (am->str == "MASK") alphaMode = 1;
                                    else if (am->str == "BLEND") alphaMode = 2;
                                }
                            }
                            gltfMatAlphaMode.push_back(alphaMode);
                            float alphaCutoff = 0.5f;
                            if (const JsonLite::Value* ac = mat ? mat->Get("alphaCutoff") : nullptr) {
                                if (ac->type == JsonLite::Value::Type::Number) alphaCutoff = (float)ac->num;
                            }
                            gltfMatAlphaCutoff.push_back(alphaCutoff);
                            bool doubleSided = false;
                            if (const JsonLite::Value* ds = mat ? mat->Get("doubleSided") : nullptr) {
                                if (ds->type == JsonLite::Value::Type::Bool) doubleSided = ds->b;
                            }
                            gltfMatDoubleSided.push_back(doubleSided);
                        }
                    }
                }
            LOGSTREAM(Info) << "[ModelLoader] glTF textures: " << gltfImageUris.size() << " images, "
                      << gltfTexSource.size() << " textures, " << gltfMatBaseColor.size() << " materials" << std::endl;
            if (gltfMatBaseColor.size() != scene->mNumMaterials) {
                LOGI("[ModelLoader][diag] assimp materials=%u vs gltf materials=%zu（已用 gltf primitive->material 索引对齐）",
                       scene->mNumMaterials, gltfMatBaseColor.size());
            }
        }
    }
    // gltf 纹理按材质索引覆盖（assimp 的 png 引用不再需要；材质索引与 gltf materials 顺序对齐）
    auto applyGltfTex = [&](int matIdx, const std::vector<int>& matSlot, std::string& outPath, bool& outHas, int* outWrap = nullptr) {
        if (!isGltf || matIdx < 0 || matIdx >= (int)matSlot.size() || matSlot[matIdx] < 0) return;
        const int ti = matSlot[matIdx];
        if (ti < 0 || ti >= (int)gltfTexSource.size() || gltfTexSource[ti] < 0) return;
        const int ii = gltfTexSource[ti];
        if (ii >= 0 && ii < (int)gltfImageUris.size() && !gltfImageUris[ii].empty()) {
            const std::string& imgRef = gltfImageUris[ii];
            if (imgRef[0] == '@') {
                outPath = extractGlbBufferView(atoi(imgRef.c_str() + 1), ii < (int)gltfImageMime.size() ? gltfImageMime[ii] : std::string());
            } else if (imgRef[0] == '*') {
                outPath = resolveEmbeddedTexture(imgRef);
            } else {
                outPath = imgRef;
            }
            std::replace(outPath.begin(), outPath.end(), '\\', '/');
            outHas = true;
            if (outWrap && ti < (int)gltfTexWrap.size()) *outWrap = gltfTexWrap[ti];   // 纹理自身环绕（gltf sampler，per-texture）
        }
    };

    // ORCA FBX packs may expose ORM through Specular. Require a declaration,
    // rather than guessing from a filename or converting genuine specular data.
    std::unordered_map<std::string, bool> packedSpecularConventions;
    auto isDeclaredPackedSpecular = [&](const std::string& texturePath) {
        const auto directory = std::filesystem::path(texturePath).parent_path();
        const auto key = directory.generic_string();
        if (auto it = packedSpecularConventions.find(key); it != packedSpecularConventions.end())
            return it->second;
        bool declared = false;
        for (const auto& folder : {directory, directory.parent_path()}) {
            std::ifstream readme(folder / "README.txt", std::ios::binary);
            if (!readme) continue;
            std::string description(65536, '\0');
            readme.read(description.data(), static_cast<std::streamsize>(description.size()));
            description.resize(static_cast<size_t>(readme.gcount()));
            std::transform(description.begin(), description.end(), description.begin(),
                [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            declared = description.find("- specular") != std::string::npos &&
                description.find("red channel: occlusion") != std::string::npos &&
                description.find("green channel: roughness") != std::string::npos &&
                description.find("blue channel: metalness") != std::string::npos;
            if (declared) break;
        }
        packedSpecularConventions.emplace(key, declared);
        return declared;
    };
    unsigned int packedSpecularMaterialCount = 0;
    for (unsigned int i = 0; i < scene->mNumMaterials; i++) {
        aiMaterial* material = scene->mMaterials[i];
        MaterialTextureInfo info;

        aiString materialName;
        auto a2gIt = assimpToGltfMat.find(i);
        if (a2gIt != assimpToGltfMat.end()) {
            // 用 gltf 材质索引命名（与 subMesh.materialName 对齐，assimp 材质索引已重排）
            info.materialName = "Material_" + std::to_string(a2gIt->second);
        } else if (material->Get(AI_MATKEY_NAME, materialName) == AI_SUCCESS) {
            info.materialName = materialName.C_Str();
        } else {
            info.materialName = "Material_" + std::to_string(i);   // 无名称材质：材质索引命名
        }

        aiString texturePath;
        if (material->GetTexture(aiTextureType_DIFFUSE, 0, &texturePath) == AI_SUCCESS) {
            std::string fullPath = texturePath.C_Str();
            LOGSTREAM(Info) << "[ModelLoader] Material " << i << " diffuse texture (raw): " << fullPath << std::endl;
            info.diffuseTexturePath = resolveEmbeddedTexture(fullPath);
            std::replace(info.diffuseTexturePath.begin(), info.diffuseTexturePath.end(), '\\', '/');
            info.hasTexture = !info.diffuseTexturePath.empty();
            applyGltfTex(a2gIt != assimpToGltfMat.end() ? a2gIt->second : i, gltfMatBaseColor, info.diffuseTexturePath, info.hasTexture, &info.wrapMode);
#ifdef __ANDROID__
            LOGI("[ModelLoader] Material %d '%s': diffuse texture path = '%s' (raw: '%s')", 
                   i, info.materialName.c_str(), info.diffuseTexturePath.c_str(), fullPath.c_str());
#endif
        } else {
            LOGSTREAM(Info) << "[ModelLoader] Material " << i << " has no diffuse texture" << std::endl;
            info.hasTexture = false;
        }

        aiString normalTexturePath;
        bool foundNormalTexture = false;
        if (material->GetTexture(aiTextureType_NORMALS, 0, &normalTexturePath) == AI_SUCCESS) {
            std::string fullPath = normalTexturePath.C_Str();
            info.normalTexturePath = resolveEmbeddedTexture(fullPath);
            std::replace(info.normalTexturePath.begin(), info.normalTexturePath.end(), '\\', '/');
            info.hasNormalTexture = true;
            foundNormalTexture = true;
        }
        
        if (!foundNormalTexture && material->GetTexture(aiTextureType_HEIGHT, 0, &normalTexturePath) == AI_SUCCESS) {
            std::string fullPath = normalTexturePath.C_Str();
            info.normalTexturePath = resolveEmbeddedTexture(fullPath);
            std::replace(info.normalTexturePath.begin(), info.normalTexturePath.end(), '\\', '/');
            info.hasNormalTexture = true;
            foundNormalTexture = true;
        }
        
        // Sponza等模型使用map_Disp作为法线纹理
        if (!foundNormalTexture && material->GetTexture(aiTextureType_DISPLACEMENT, 0, &normalTexturePath) == AI_SUCCESS) {
            std::string fullPath = normalTexturePath.C_Str();
            info.normalTexturePath = resolveEmbeddedTexture(fullPath);
            std::replace(info.normalTexturePath.begin(), info.normalTexturePath.end(), '\\', '/');
            info.hasNormalTexture = true;
            foundNormalTexture = true;
        }
        
        if (!foundNormalTexture) {
            info.hasNormalTexture = false;
            info.normalTexturePath = "";
        }
        applyGltfTex(a2gIt != assimpToGltfMat.end() ? a2gIt->second : i, gltfMatNormal, info.normalTexturePath, info.hasNormalTexture);

        aiString specularTexturePath;
        bool foundSpecularTexture = false;
        if (material->GetTexture(aiTextureType_SPECULAR, 0, &specularTexturePath) == AI_SUCCESS) {
            std::string fullPath = specularTexturePath.C_Str();
            info.specularTexturePath = resolveEmbeddedTexture(fullPath);
            std::replace(info.specularTexturePath.begin(), info.specularTexturePath.end(), '\\', '/');
            info.hasSpecularTexture = true;
            foundSpecularTexture = true;
        }
        
        if (!foundSpecularTexture) {
            info.hasSpecularTexture = false;
            info.specularTexturePath = "";
        }
        
        // 加载粗糙度纹理
        aiString roughnessTexturePath;
        bool foundRoughnessTexture = false;
        if (material->GetTexture(aiTextureType_DIFFUSE_ROUGHNESS, 0, &roughnessTexturePath) == AI_SUCCESS) {
            std::string fullPath = roughnessTexturePath.C_Str();
            info.roughnessTexturePath = resolveEmbeddedTexture(fullPath);
            std::replace(info.roughnessTexturePath.begin(), info.roughnessTexturePath.end(), '\\', '/');
            info.hasRoughnessTexture = true;
            foundRoughnessTexture = true;
        }
        
        // 某些模型使用 SHININESS 作为粗糙度纹理
        if (!foundRoughnessTexture && material->GetTexture(aiTextureType_SHININESS, 0, &roughnessTexturePath) == AI_SUCCESS) {
            std::string fullPath = roughnessTexturePath.C_Str();
            info.roughnessTexturePath = resolveEmbeddedTexture(fullPath);
            std::replace(info.roughnessTexturePath.begin(), info.roughnessTexturePath.end(), '\\', '/');
            info.hasRoughnessTexture = true;
            foundRoughnessTexture = true;
        }
        
        if (!foundRoughnessTexture) {
            info.hasRoughnessTexture = false;
            info.roughnessTexturePath = "";
        }
        applyGltfTex(a2gIt != assimpToGltfMat.end() ? a2gIt->second : i, gltfMatMR, info.roughnessTexturePath, info.hasRoughnessTexture);
        
        // 加载金属度纹理
        aiString metallicTexturePath;
        bool foundMetallicTexture = false;
        if (material->GetTexture(aiTextureType_METALNESS, 0, &metallicTexturePath) == AI_SUCCESS) {
            std::string fullPath = metallicTexturePath.C_Str();
            info.metallicTexturePath = resolveEmbeddedTexture(fullPath);
            std::replace(info.metallicTexturePath.begin(), info.metallicTexturePath.end(), '\\', '/');
            info.hasMetallicTexture = true;
            foundMetallicTexture = true;
        }
        
        if (!foundMetallicTexture) {
            info.hasMetallicTexture = false;
            info.metallicTexturePath = "";
        }
        applyGltfTex(a2gIt != assimpToGltfMat.end() ? a2gIt->second : i, gltfMatMR, info.metallicTexturePath, info.hasMetallicTexture);

        // Occlusion is independent of metallic/roughness; glTF uses the R
        // channel even when all three happen to share one ORM image.
        aiString occlusionPath;
        if(material->GetTexture(aiTextureType_AMBIENT_OCCLUSION,0,&occlusionPath)==AI_SUCCESS||
           (isGltf&&material->GetTexture(aiTextureType_LIGHTMAP,0,&occlusionPath)==AI_SUCCESS)){
            info.aoTexturePath=resolveEmbeddedTexture(occlusionPath.C_Str());info.hasAOTexture=!info.aoTexturePath.empty();
        }
        const int aoMaterial=a2gIt!=assimpToGltfMat.end()?a2gIt->second:int(i);
        applyGltfTex(aoMaterial,gltfMatAO,info.aoTexturePath,info.hasAOTexture);
        if(isGltf&&aoMaterial>=0&&aoMaterial<int(gltfMatAOStrength.size()))info.aoStrength=gltfMatAOStrength[aoMaterial];

        if (info.roughnessTexturePath.empty() && info.metallicTexturePath.empty() &&
            info.hasSpecularTexture && isDeclaredPackedSpecular(info.specularTexturePath)) {
            info.roughnessTexturePath = info.specularTexturePath;
            info.metallicTexturePath = info.specularTexturePath;
            info.hasRoughnessTexture = true;
            info.hasMetallicTexture = true;
            info.aoTexturePath=info.specularTexturePath;info.hasAOTexture=true;
            ++packedSpecularMaterialCount;
        }

        // 加载自发光纹理（Bistro 发光体材质：BaseColor 黑 + *_Emissive.dds 提供发光色）
        aiString emissiveTexPath;
        bool foundEmissiveTexture = false;
        if (material->GetTexture(aiTextureType_EMISSIVE, 0, &emissiveTexPath) == AI_SUCCESS) {
            std::string fullPath = emissiveTexPath.C_Str();
            info.emissiveTexturePath = resolveEmbeddedTexture(fullPath);
            std::replace(info.emissiveTexturePath.begin(), info.emissiveTexturePath.end(), '\\', '/');
            info.hasEmissiveTexture = true;
            foundEmissiveTexture = true;
        }
        if (!foundEmissiveTexture) {
            info.hasEmissiveTexture = false;
            info.emissiveTexturePath = "";
        };

        const int emissiveMaterial=a2gIt!=assimpToGltfMat.end()?a2gIt->second:int(i);
        applyGltfTex(emissiveMaterial,gltfMatEmissive,info.emissiveTexturePath,info.hasEmissiveTexture);
        aiColor3D importedEmission(0,0,0);
        if(material->Get(AI_MATKEY_COLOR_EMISSIVE,importedEmission)==AI_SUCCESS)
            info.emissiveFactor=glm::vec3(importedEmission.r,importedEmission.g,importedEmission.b);
        if(isGltf&&emissiveMaterial>=0&&emissiveMaterial<int(gltfMatEmissiveFactor.size()))
            info.emissiveFactor=gltfMatEmissiveFactor[emissiveMaterial];
        aiColor4D diffuse;
        if (material->Get(AI_MATKEY_COLOR_DIFFUSE, diffuse) == AI_SUCCESS) {
            info.diffuse = glm::vec4(diffuse.r, diffuse.g, diffuse.b, diffuse.a);
        } else {
            info.diffuse = glm::vec4(1.0f);
        }

        aiColor4D specular;
        if (material->Get(AI_MATKEY_COLOR_SPECULAR, specular) == AI_SUCCESS) {
            info.specular = glm::vec3(specular.r, specular.g, specular.b);
        } else {
            info.specular = glm::vec3(1.0f);
        }

        float shininess;
        if (material->Get(AI_MATKEY_SHININESS, shininess) == AI_SUCCESS) {
            info.specularPower = shininess;
        } else {
            info.specularPower = 32.0f;
        }

        aiColor4D ambient;
        if (material->Get(AI_MATKEY_COLOR_AMBIENT, ambient) == AI_SUCCESS) {
            info.ambient = glm::vec3(ambient.r, ambient.g, ambient.b);
        } else {
            info.ambient = glm::vec3(0.1f);
        }

        int twoSided = 0;
        if (material->Get(AI_MATKEY_TWOSIDED, twoSided) == AI_SUCCESS) {
            info.doubleSided = twoSided != 0;
        }

        // 必须走 assimpToGltfMat 映射；FBX/obj 无 gltf 元数据 → 保持 -1 未知（shader 回退旧 alpha 行为））
        int a2g = (a2gIt != assimpToGltfMat.end()) ? a2gIt->second : -1;
        if (a2g >= 0 && a2g < (int)gltfMatAlphaMode.size()) {
            info.alphaMode = gltfMatAlphaMode[a2g];
            info.alphaCutoff = gltfMatAlphaCutoff[a2g];
            info.doubleSided = gltfMatDoubleSided[a2g];
        }
        // 注入恒为空——实际走 materialTextures 匹配通道，见 CreateModelBuffers）
        if (a2g >= 0 && a2g < (int)gltfMatMetallic.size()) {
            info.metallic = gltfMatMetallic[a2g];
            info.roughness = gltfMatRoughness[a2g];
        }
        if (a2g >= 0 && a2g < (int)gltfMatDiffuseTransmission.size()) {
            info.diffuseTransmissionFactor = gltfMatDiffuseTransmission[a2g];
        }
        // FBX/Phong 玻璃：opacity < 1 映射为介电透射（RT 折射路径消费）。
        // glTF 材质不受影响（其透明由 alphaMode/transmission 表达）。
        if (a2g < 0) {
            float opacity = 1.0f;
            if (material->Get(AI_MATKEY_OPACITY, opacity) == AI_SUCCESS && opacity < 0.999f) {
                info.diffuseTransmissionFactor = glm::clamp(1.0f - opacity, 0.05f, 1.0f);
                LOGSTREAM(Info) << "[ModelLoader] Material " << i << " Phong opacity " << opacity
                                << " -> transmission " << info.diffuseTransmissionFactor << std::endl;
            }
        }


        const int surfaceIndex=a2gIt!=assimpToGltfMat.end()?a2gIt->second:int(i);
        if(isGltf&&surfaceIndex>=0&&surfaceIndex<int(gltfSurfaceParameters.size())&&gltfSurfaceParameters[surfaceIndex][1].w<-.5f){
            info.authoredSurface=gltfSurfaceParameters[surfaceIndex];
            applyGltfTex(surfaceIndex,gltfSurfaceTexture,info.normalTexturePath,info.hasNormalTexture);
        }
        result.materialTextures.push_back(info);
        result.meshData.materialTextures.push_back(info);
    }
    if (packedSpecularMaterialCount != 0) {
        LOGSTREAM(Info) << "[ModelLoader] Declared Specular ORM -> metallic/roughness: "
                        << packedSpecularMaterialCount << " materials" << std::endl;
    }

    // 字符串匹配：MetalRoughSpheres 等多材质共享纹理/名字重排时名字匹配会错，导致有 MR 纹理的材质
    // 被误判成"无"全部回退成普通材质）。materialTextures 与 scene->mMaterials 1:1（同一索引空间）。
    std::vector<int> assimpHasMR(scene->mNumMaterials, 0);
    for (unsigned int mi = 0; mi < scene->mNumMaterials && mi < (unsigned int)result.materialTextures.size(); mi++) {
        const auto& mt = result.materialTextures[mi];
        if (!mt.roughnessTexturePath.empty() || !mt.metallicTexturePath.empty()) assimpHasMR[mi] = 1;
    }
    for (auto& sm : data.subMeshes) {
        sm.hasMRTexture = (sm.materialIndex >= 0 && sm.materialIndex < (int)assimpHasMR.size())
                              ? assimpHasMR[sm.materialIndex] : 0;
    }
    // ModelRenderer 652 的通道依赖名字匹配且被 alphaMode>=0 闸住，会漏）
    std::vector<int> assimpDS(scene->mNumMaterials, 0);
    for (unsigned mi = 0; mi < scene->mNumMaterials && mi < (unsigned int)result.materialTextures.size(); mi++)
        if (result.materialTextures[mi].doubleSided) assimpDS[mi] = 1;
    // → gltfMeshNameToMat（名字→gltf 材质索引，已在 .gltf/.glb 双路径解析）→ gltfMatDoubleSided/AlphaMode/...
    // （assimp mesh 顺序 ≠ gltf 顺序，用顺序索引会串位——必须按名）
    for (auto& sm : data.subMeshes) {
        auto git = gltfMeshNameToMat.find(sm.name);
        if (git != gltfMeshNameToMat.end()) {
            int gi = git->second;
            if (gi >= 0 && gi < (int)gltfMatDoubleSided.size()) {
                sm.gltfMatIndex = gi;
                sm.doubleSided = gltfMatDoubleSided[gi];
                sm.alphaMode = gltfMatAlphaMode[gi];
                sm.alphaCutoff = gltfMatAlphaCutoff[gi];
                if (sm.metallic < 0) sm.metallic = gltfMatMetallic[gi];
                if (sm.roughness < 0) sm.roughness = gltfMatRoughness[gi];
                if (gi < (int)gltfMatDiffuseTransmission.size())
                    sm.diffuseTransmissionFactor = gltfMatDiffuseTransmission[gi];
                continue;
            }
        }
        if (sm.materialIndex >= 0 && sm.materialIndex < (int)assimpDS.size())
            sm.doubleSided = assimpDS[sm.materialIndex] != 0;   // 兜底（非 gltf 或名字未命中）
    }

    if (MmdAssetAdapter::IsMmdPath(loadedPath)) {
        MmdAssetAdapter::ApplyCompatibility(data, result.materialTextures);
    }

    for (auto& sm : data.subMeshes)
        LOGI("[LoadDS] subMesh '%s' matIdx=%d doubleSided=%d", sm.name.c_str(), sm.materialIndex, (int)sm.doubleSided);
    for (unsigned mi = 0; mi < /*scene->mNumMaterials*/ (unsigned int)result.materialTextures.size(); mi++)
        LOGI("[LoadDS] mtl[%u] name='%s' doubleSided=%d", mi, result.materialTextures[mi].materialName.c_str(), (int)result.materialTextures[mi].doubleSided);

    // 添加到缓存（加锁）
    {
        std::lock_guard<std::mutex> lock(s_CacheMutex);
        s_ModelCache[cacheKey] = result;
    }
    LOGSTREAM(Info) << "[ModelLoader] Cached model: " << path << std::endl;
    loadScope.Ready(result);

    return result;
}

// ===== 骨骼动画采样 =====
bool ModelLoader::SampleAnimation(const AnimationClip& clip, float time, std::vector<Bone>& bones) {
    if (bones.empty()) return false;

    // 每帧重置为绑定姿势（未在通道中的骨骼保持 bind pose；换 clip 不残留）
    for (auto& bone : bones) {
        bone.localTransform = bone.bindLocalTransform;
    }

    for (const auto& ch : clip.channels) {
        if (ch.boneIndex < 0 || ch.boneIndex >= (int)bones.size()) continue;
        const auto& kfs = ch.keyframes;
        if (kfs.empty()) continue;

        Bone& bone = bones[ch.boneIndex];

        // 定位插值段（关键帧按时间升序）
        size_t i = 0;
        while (i + 1 < kfs.size() && kfs[i + 1].time <= time) i++;

        glm::vec3 pos;
        glm::quat rot;
        glm::vec3 scl;
        if (i + 1 < kfs.size() && kfs[i + 1].time > kfs[i].time) {
            const BoneKeyframe& a = kfs[i];
            const BoneKeyframe& b = kfs[i + 1];
            const float span = b.time - a.time;
            const float f = (span > 0.0001f) ? glm::clamp((time - a.time) / span, 0.0f, 1.0f) : 1.0f;
            pos = glm::mix(a.position, b.position, f);
            rot = glm::slerp(a.rotation, b.rotation, f);
            scl = glm::mix(a.scale, b.scale, f);
        } else {
            pos = kfs.back().position;
            rot = kfs.back().rotation;
            scl = kfs.back().scale;
        }
        bone.localTransform = glm::translate(glm::mat4(1.0f), pos) * glm::mat4_cast(rot) * glm::scale(glm::mat4(1.0f), scl);
        bone.position = pos;
        bone.rotation = rot;
    }

    // 层级重算 globalTransform（含非骨骼祖先变换；依赖父先算）
    std::vector<bool> computed(bones.size(), false);
    for (int pass = 0; pass < (int)bones.size(); pass++) {
        bool any = false;
        for (size_t i = 0; i < bones.size(); i++) {
            if (computed[i]) continue;
            Bone& b = bones[i];
            if (b.parentIndex == -1 || computed[b.parentIndex]) {
                b.globalTransform = (b.parentIndex == -1)
                    ? b.ancestorTransform * b.localTransform
                    : bones[b.parentIndex].globalTransform * b.localTransform;
                computed[i] = true;
                any = true;
            }
        }
        if (!any) break;
    }
    return true;
}

#endif // MIKAN_ENABLE_ASSIMP
