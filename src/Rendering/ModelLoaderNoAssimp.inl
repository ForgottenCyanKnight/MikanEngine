#include "ModelLoader.h"
#include "Core/Log.h"
// Preserve the public runtime API while excluding the importer and its shared library.
std::unordered_map<std::string, ModelLoadResult> ModelLoader::s_ModelCache;
std::unordered_map<std::string, std::shared_ptr<const AnimationAsset>> ModelLoader::s_AnimationCache;
std::mutex ModelLoader::s_CacheMutex;
std::string ModelLoader::PrepareModelAsset(const std::string& path) { LOGE("Model import disabled (MIKAN_ENABLE_ASSIMP=OFF): %s",path.c_str());return {}; }
MeshData ModelLoader::LoadModel(const std::string& path) { PrepareModelAsset(path);return {}; }
ModelLoadResult ModelLoader::LoadModelWithTextures(const std::string& path) { PrepareModelAsset(path);return {}; }
ModelLoadResult ModelLoader::ReloadModelWithTextures(const std::string& path) { return LoadModelWithTextures(path); }
std::shared_ptr<const AnimationAsset> ModelLoader::LoadAnimationAsset(const std::string& path) { PrepareModelAsset(path);return {}; }
std::shared_ptr<const AnimationPose> ModelLoader::SampleAnimationPose(const std::shared_ptr<const AnimationAsset>&,int,float) { return {}; }
bool ModelLoader::SampleAnimation(const AnimationClip&,float,std::vector<Bone>&) { return false; }
void ModelLoader::ClearCache() {}
size_t ModelLoader::GetCacheSize() { return 0; }
void ModelLoader::ClearAnimationPoseCache() {}
size_t ModelLoader::GetAnimationPoseCacheSize() { return 0; }
