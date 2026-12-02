#pragma once
// Assimp receives logical project paths, not ZIP entry names. SDL/AssetIO owns
// APK-root and resource-pack mapping, so an initial assets/ is real path data.
#include "Core/AssetIO.h"
#include "Core/Utf8Path.h"
#include <assimp/IOSystem.hpp>
#include <assimp/IOStream.hpp>
#include <SDL3/SDL.h>
#include <algorithm>
#include <limits>
#include <string>
namespace AssimpAssetIO {
inline std::string Path(const char* path){std::string p=path?path:"";std::replace(p.begin(),p.end(),'\\','/');return GenericUtf8String(Utf8Path(p).lexically_normal());}
inline std::string ReadText(const std::string& path){const auto normalized=Path(path.c_str());size_t size=0;void* bytes=Core::AssetIO::LoadFile(normalized.c_str(),&size);if(!bytes)return {};std::string text(static_cast<const char*>(bytes),size);SDL_free(bytes);return text;}
class Stream final : public Assimp::IOStream {
 SDL_IOStream* io=nullptr;size_t size=0;
public:
 explicit Stream(const char* path){auto p=Path(path);io=Core::AssetIO::OpenFile(p.c_str(),"rb");if(io){auto n=SDL_GetIOSize(io);if(n>=0)size=size_t(n);}}
 ~Stream()override{if(io)SDL_CloseIO(io);}
 bool IsOpen()const{return io!=nullptr;}
 size_t Read(void* out,size_t item,size_t count)override{return !io||!out||!item||count>std::numeric_limits<size_t>::max()/item?0:SDL_ReadIO(io,out,item*count)/item;}
 size_t Write(const void*,size_t,size_t)override{return 0;}
 aiReturn Seek(size_t offset,aiOrigin origin)override{if(!io)return aiReturn_FAILURE;auto whence=origin==aiOrigin_SET?SDL_IO_SEEK_SET:origin==aiOrigin_CUR?SDL_IO_SEEK_CUR:SDL_IO_SEEK_END;return SDL_SeekIO(io,Sint64(offset),whence)>=0?aiReturn_SUCCESS:aiReturn_FAILURE;}
 size_t Tell()const override{return io?size_t(SDL_TellIO(io)):0;}
 size_t FileSize()const override{return size;}
 void Flush()override{}
};
class System : public Assimp::IOSystem {
public:
 bool Exists(const char* path)const override{auto p=Path(path);auto* io=Core::AssetIO::OpenFile(p.c_str(),"rb");if(!io)return false;SDL_CloseIO(io);return true;}
 char getOsSeparator()const override{return '/';}
 Assimp::IOStream* Open(const char* path,const char* mode="rb")override{if(!mode||std::string(mode).find_first_of("wa+")!=std::string::npos)return nullptr;auto* stream=new Stream(path);if(stream->IsOpen())return stream;delete stream;return nullptr;}
 void Close(Assimp::IOStream* stream)override{delete stream;}
};
}
