#include "Rendering/ModelLoader.h"
#include "Core/ImageIO.h"
#include <SDL3/SDL.h>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <stdexcept>
static void Check(bool b,const char* message){if(!b)throw std::runtime_error(message);}
int main()try{
 auto mesh=ModelLoader::LoadModel(MIKAN_GLTF_SKIN_FIXTURE);
 Check(mesh.subMeshes.size()==1,"missing glTF mesh");Check(!mesh.bones.empty(),"skin hierarchy missing");Check(mesh.animations.size()==1,"clip missing");
 size_t vertices=0;for(const auto& sub:mesh.subMeshes)for(const auto& v:sub.vertices){++vertices;int sum=0;for(int i=0;i<4;++i){sum+=v.BoneWeights[i];if(v.BoneWeights[i])Check(v.BoneIDs[i]<mesh.bones.size(),"bone index invalid");}Check(sum>=254&&sum<=256,"glTF influences lost or invalid (check Assimp header/library layout)");}
 Check(vertices==3,"wrong vertex count");auto asset=ModelLoader::LoadAnimationAsset(MIKAN_GLTF_SKIN_FIXTURE);auto a=ModelLoader::SampleAnimationPose(asset,0,0.f),b=ModelLoader::SampleAnimationPose(asset,0,.5f);
 Check(a&&b&&a->boneMatrices.size()==b->boneMatrices.size(),"animation sample failed");float change=0;
 for(size_t i=0;i<a->boneMatrices.size();++i)for(int c=0;c<4;++c)for(int r=0;r<4;++r){Check(std::isfinite(b->boneMatrices[i][c][r]),"nonfinite pose");change=std::max(change,std::abs(a->boneMatrices[i][c][r]-b->boneMatrices[i][c][r]));}
 Check(change>.1f,"animation does not move weighted bones");
 auto root=mesh.subMeshes[0].vertices[0].BoneIDs[0];
 Check(std::abs(b->boneMatrices[root][0][0]-.70710678f)<.005f && std::abs(b->boneMatrices[root][0][1]-.70710678f)<.005f,"rotation key stride/timeline corrupted");auto invalid=ModelLoader::LoadModel((std::filesystem::path(MIKAN_GLTF_SKIN_FIXTURE).parent_path()/"duplicate-ancestors.gltf").string());
 Check(invalid.subMeshes.empty(),"ambiguous cyclic name hierarchy must fail without hanging");
 auto material=ModelLoader::LoadModelWithTextures((std::filesystem::path(MIKAN_GLTF_SKIN_FIXTURE).parent_path().parent_path()/"material-effects/lightmapped.gltf").string());
 Check(material.meshData.subMeshes.size()==1,"authored material fixture missing");
 const auto& v=material.meshData.subMeshes[0].vertices[0];auto uv=UnpackHalf2(v.LightmapUV);
 Check(std::abs(uv.x-.125f)<.001f && std::isfinite(uv.y),"second UV lost");
 bool effect=false;for(const auto& m:material.materialTextures)if(m.authoredSurface[1].w==-3){effect=true;Check(std::abs(m.authoredSurface[0].x-.2f)<.00001f,"material parameters changed");}
 Check(effect,"authored lightmap effect lost during import");
 auto occluded=ModelLoader::LoadModelWithTextures((std::filesystem::path(MIKAN_GLTF_SKIN_FIXTURE).parent_path().parent_path()/"material-effects/occlusion-embedded.gltf").string());
 bool foundAO=false;for(const auto& m:occluded.materialTextures)if(m.hasAOTexture){
  foundAO=true;Check(!m.aoTexturePath.empty()&&std::abs(m.aoStrength-.6f)<.00001f,"AO path or strength missing");
  Check(m.metallicTexturePath.empty(),"occlusion was incorrectly imported as metallic");
  Check(!std::filesystem::exists(m.aoTexturePath),"embedded AO leaked to a loose project file");
  auto* decoded=Core::ImageIO::Load(m.aoTexturePath.c_str());Check(decoded&&decoded->w==1&&decoded->h==1,"embedded AO did not decode from memory");
  auto* rgba=SDL_ConvertSurface(decoded,SDL_PIXELFORMAT_RGBA32);SDL_DestroySurface(decoded);Check(rgba!=nullptr,"AO pixel conversion failed");
  Check(static_cast<const unsigned char*>(rgba->pixels)[0]==64,"AO image bytes changed");SDL_DestroySurface(rgba);
 }
 Check(foundAO,"glTF occlusion texture missing");
 std::cout<<"PASS: glTF skin weights, bone indices and animated pose survive native import\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL: "<<e.what()<<'\n';return 1;}
