#include "../src/Rendering/AssimpAssetIO.h"
#include <assimp/Importer.hpp>
#include <assimp/scene.h>
#include <assimp/postprocess.h>
#include "json.hpp"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
namespace fs=std::filesystem;
void Check(bool v,const char* message){if(!v)throw std::runtime_error(message);}
struct Temp {
 fs::path previous=fs::current_path(),path=fs::temp_directory_path()/("mikan-asset-io-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
 Temp(){fs::create_directories(path/"assets/models");fs::create_directories(path/"models");fs::current_path(path);}
 ~Temp(){fs::current_path(previous);fs::remove_all(path);}
};
struct LegacyPrefixIO:AssimpAssetIO::System{
 Assimp::IOStream* Open(const char* path,const char* mode)override{std::string p=path;if(p.rfind("assets/",0)==0)p.erase(0,7);return System::Open(p.c_str(),mode);}
};
int main(int argc,char** argv)try{
 if(argc==2){
  struct DirectoryGuard{fs::path old=fs::current_path();~DirectoryGuard(){fs::current_path(old);}} guard;
  fs::current_path(fs::absolute(argv[1]));size_t count=0;
  for(const auto& f:fs::recursive_directory_iterator("assets/models")){
   if(f.path().extension()!=".gltf")continue;
   const auto path=f.path().generic_string();Assimp::Importer importer;importer.SetIOHandler(new AssimpAssetIO::System());
   const auto* scene=importer.ReadFile(path,aiProcess_Triangulate);if(!scene)throw std::runtime_error(path+": "+importer.GetErrorString());Check(scene->mNumMeshes>0,"packaged model contains no mesh");
   nlohmann::json doc=nlohmann::json::parse(AssimpAssetIO::ReadText(path));AssimpAssetIO::System io;
   for(const char* field:{"buffers","images"})if(doc.contains(field))for(const auto& item:doc[field]){auto uri=item.value("uri",std::string{});if(!uri.empty()&&uri.rfind("data:",0)!=0){auto resolved=AssimpAssetIO::Path((f.path().parent_path()/uri).generic_string().c_str());Check(io.Exists(resolved.c_str()),"packaged model dependency absent");}}
   std::cout<<"IMPORTED "<<path<<" meshes="<<scene->mNumMeshes<<'\n';++count;
  }
  Check(count>0,"no packaged glTF models found");std::cout<<"PASS: "<<count<<" actual packaged models and dependencies loaded through logical SDL/VFS paths\n";return 0;
 }

 nlohmann::json j;std::ifstream(MIKAN_GLTF_SKIN_FIXTURE)>>j;
 auto uri=j["buffers"][0]["uri"].get<std::string>();uri=uri.substr(uri.find(',')+1);std::string binary;unsigned value=0;int bits=0;const std::string alphabet="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
 for(char c:uri){auto v=alphabet.find(c);if(v==std::string::npos)break;value=(value<<6)|unsigned(v);bits+=6;if(bits>=8){bits-=8;binary+=char(value>>bits);}}
 Check(binary.size()==344,"synthetic buffer decode");j["buffers"][0]["uri"]="asset.bin";
 Temp temp;std::ofstream("assets/models/asset.gltf")<<j.dump();std::ofstream("assets/models/asset.bin",std::ios::binary).write(binary.data(),binary.size());std::ofstream("models/asset.gltf")<<"{}";
 Check(AssimpAssetIO::ReadText("assets/models/asset.gltf")==j.dump(),"VFS material JSON read changed logical path");
 AssimpAssetIO::System io;Check(io.Exists("assets/models/asset.gltf"),"Exists lost project assets folder");auto* stream=io.Open("assets\\models\\asset.bin","rb");Check(stream&&stream->FileSize()==344,"Open lost project assets folder");Check(stream->Read(nullptr,0,10)==0,"zero-sized probe");char byte=0;Check(stream->Read(&byte,1,1)==1,"read failed");io.Close(stream);
 fs::create_directories("assets/textures");std::ofstream("assets/textures/material.bin",std::ios::binary)<<"texture";auto* texture=io.Open("assets/models/../textures/material.bin","rb");Check(texture&&texture->FileSize()==7,"relative texture reference lost assets folder");io.Close(texture);
 Assimp::Importer legacy;legacy.SetIOHandler(new LegacyPrefixIO());Check(!legacy.ReadFile("assets/models/asset.gltf",aiProcess_Triangulate),"legacy path stripping must reproduce failed import");
 Assimp::Importer fixed;fixed.SetIOHandler(new AssimpAssetIO::System());const auto* scene=fixed.ReadFile("assets/models/asset.gltf",aiProcess_Triangulate);if(!scene)throw std::runtime_error(fixed.GetErrorString());Check(scene->mNumMeshes==1&&scene->mMeshes[0]->mNumVertices==3,"model or external buffer failed");
 fs::copy_file("assets/models/asset.gltf","models/legacy.gltf");fs::copy_file("assets/models/asset.bin","models/asset.bin");Assimp::Importer other;other.SetIOHandler(new AssimpAssetIO::System());Check(other.ReadFile("models/legacy.gltf",aiProcess_Triangulate),"legacy root layout regressed");
 std::cout<<"PASS: reproduced legacy prefix failure; logical assets/ paths, external buffers and existing models/ layout import through identical SDL/VFS IO\n";
}catch(const std::exception& e){std::cerr<<"FAIL: "<<e.what()<<'\n';return 1;}
