#include "Core/AssetIO.h"
#include <SDL3/SDL.h>
#include "Core/Utf8Path.h"
#include "MikanAssetKey.h"
#include "json.hpp"
#include "mbedtls/gcm.h"
#include "mbedtls/hkdf.h"
#include "mbedtls/platform_util.h"
#include "zlib.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <limits>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Core::AssetIO {
namespace {
constexpr size_t HeaderSize = 80;
constexpr uint64_t MaxIndex = 16 * 1024 * 1024;
using Clock = std::chrono::steady_clock;
uint64_t Ns(Clock::time_point start) {
    return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now()-start).count());
}
uint64_t LE(const uint8_t* p, size_t bytes) {
    uint64_t value=0; for(size_t i=0;i<bytes;++i) value|=uint64_t(p[i])<<(i*8); return value;
}
void Put32(uint8_t* p, uint32_t value) {
    for(int i=0;i<4;++i) p[i]=uint8_t(value>>(i*8));
}
std::array<uint8_t,12> Nonce(uint32_t counter) {
    std::array<uint8_t,12> nonce{};
    for(int i=0;i<4;++i) nonce[8+i]=uint8_t(counter>>(24-i*8));
    return nonce;
}
std::string Normalize(std::string path) {
    std::replace(path.begin(),path.end(),'\\','/');
    return GenericUtf8String(Utf8Path(path).lexically_normal());
}
struct Entry { std::string path; uint64_t size=0,storedSize=0,offset=0; uint32_t firstBlock=0,id=0; bool compressed=false; };
struct Archive {
    std::string path,root;
    bool encrypted=false;
    uint32_t chunkSize=0;
    std::array<uint8_t,HeaderSize> header{};
    std::array<uint8_t,16> key{};
    std::unordered_map<std::string,Entry> files;
    std::unordered_set<std::string> directories;
    ~Archive(){mbedtls_platform_zeroize(key.data(),key.size());}
};
std::mutex mountMutex;
std::shared_ptr<Archive> mounted;
struct Counters {
    std::atomic<uint64_t> opens{0},blocks{0},bytes{0},decryptNs{0},failures{0},indexNs{0};
} counters;
bool Exact(SDL_IOStream* io, void* data, size_t bytes) {
    return SDL_ReadIO(io,data,bytes)==bytes;
}
uint64_t Number(const nlohmann::json& item,const char* name,uint64_t maximum) {
    const auto& node=item.at(name);
    if(!node.is_number_integer() || (node.is_number_integer() && !node.is_number_unsigned() && node.get<int64_t>()<0))
        throw std::runtime_error("Invalid resource index integer");
    const auto result=node.get<uint64_t>();
    if(result>maximum) throw std::runtime_error("Resource index integer exceeds limit");
    return result;
}
// Return whether a path belongs to the mounted namespace, including absent
// entries. Never fall back to loose replacement files inside a protected root.
bool Lookup(const std::shared_ptr<Archive>& archive,const char* input,std::string& relative) {
    if(!archive || !input) return false;
    auto path=Normalize(input);
    if(archive->root.empty()) {
        if(Utf8Path(path).is_absolute()) return false; // writable user-data files
        relative=path=="."?"":path;
        return true;
    }
    if(!Utf8Path(path).is_absolute()) path=GenericUtf8String(std::filesystem::absolute(Utf8Path(path)).lexically_normal());
    if(path==archive->root) {relative.clear();return true;}
    const auto prefix=archive->root+"/";
    if(path.starts_with(prefix)) {relative=path.substr(prefix.size());return true;}
    return false;
}
std::shared_ptr<Archive> Current() {std::lock_guard lock(mountMutex);return mounted;}

struct Stream {
    std::shared_ptr<Archive> archive;
    Entry entry;
    SDL_IOStream* file=nullptr;
    uint64_t position=0,cachedBlock=UINT64_MAX;
    std::vector<uint8_t> plain,encoded;
    std::vector<uint8_t> expanded;
    mbedtls_gcm_context cipher{};
    Stream(){mbedtls_gcm_init(&cipher);}
    ~Stream(){if(file)SDL_CloseIO(file);mbedtls_gcm_free(&cipher);}
    bool Block(uint64_t number) {
        if(cachedBlock==number)return true;
        const auto& a=*archive;
        const uint64_t begin=number*a.chunkSize;
        if(begin>=entry.storedSize)return false;
        const size_t count=size_t(std::min<uint64_t>(a.chunkSize,entry.storedSize-begin));
        const uint64_t physical=entry.offset+number*(uint64_t(a.chunkSize)+(a.encrypted?16:0));
        if(SDL_SeekIO(file,Sint64(physical),SDL_IO_SEEK_SET)<0)return false;
        plain.resize(count);
        if(a.encrypted) {
            encoded.resize(count+16);
            if(!Exact(file,encoded.data(),encoded.size()))return false;
            auto nonce=Nonce(uint32_t(uint64_t(entry.firstBlock)+number));
            std::array<uint8_t,HeaderSize+12> aad{};
            std::copy(a.header.begin(),a.header.end(),aad.begin());
            Put32(aad.data()+HeaderSize,entry.id);
            Put32(aad.data()+HeaderSize+4,uint32_t(number));
            Put32(aad.data()+HeaderSize+8,uint32_t(count));
            const auto start=Clock::now();
            const int result=mbedtls_gcm_auth_decrypt(&cipher,count,nonce.data(),nonce.size(),
                aad.data(),aad.size(),encoded.data()+count,16,encoded.data(),plain.data());
            counters.decryptNs.fetch_add(Ns(start),std::memory_order_relaxed);
            if(result!=0) {
                mbedtls_platform_zeroize(plain.data(),plain.size());
                ++counters.failures;
                SDL_SetError("Resource block authentication failed");
                return false;
            }
            counters.bytes.fetch_add(count,std::memory_order_relaxed);
        } else if(!Exact(file,plain.data(),count)) return false;
        ++counters.blocks;
        cachedBlock=number;
        return true;
    }
};
}

bool Mount(const std::string& path,const std::string& virtualRoot,
           const std::array<uint8_t,16>& master,bool requireEncryption) {
    const auto start=Clock::now();
    try {
        auto a=std::make_shared<Archive>();a->path=path;
        if(!virtualRoot.empty()) a->root=GenericUtf8String(std::filesystem::absolute(Utf8Path(virtualRoot)).lexically_normal());
        while(a->root.size()>1 && a->root.back()=='/')a->root.pop_back();
        std::unique_ptr<SDL_IOStream,decltype(&SDL_CloseIO)> file(SDL_IOFromFile(path.c_str(),"rb"),SDL_CloseIO);
        if(!file)throw std::runtime_error("Cannot open resource archive");
        const Sint64 length=SDL_GetIOSize(file.get());
        if(length<Sint64(HeaderSize) || !Exact(file.get(),a->header.data(),HeaderSize))throw std::runtime_error("Truncated resource header");
        const auto* h=a->header.data();
        if(std::memcmp(h,"MIKPAK01",8) || LE(h+8,4)!=1 || LE(h+12,4)>1)throw std::runtime_error("Invalid resource pack header");
        a->encrypted=LE(h+12,4)==1;
        if(requireEncryption && !a->encrypted)throw std::runtime_error("Encrypted resources required; plaintext downgrade rejected");
        a->chunkSize=uint32_t(LE(h+16,4));
        if(a->chunkSize!=65536 && a->chunkSize!=131072 && a->chunkSize!=262144)throw std::runtime_error("Invalid resource block size");
        const auto count=LE(h+20,4), indexOffset=LE(h+24,8), indexSize=LE(h+32,8);
        if(count>100000 || indexSize>MaxIndex || indexOffset<HeaderSize || indexOffset>uint64_t(length) ||
           indexSize+(a->encrypted?16:0)!=uint64_t(length)-indexOffset || LE(h+56,8)!=indexOffset-HeaderSize)
            throw std::runtime_error("Resource pack bounds check failed");
        std::vector<uint8_t> encoded(size_t(indexSize)+(a->encrypted?16:0)), index(size_t(indexSize),0);
        if(SDL_SeekIO(file.get(),Sint64(indexOffset),SDL_IO_SEEK_SET)<0 || !Exact(file.get(),encoded.data(),encoded.size()))
            throw std::runtime_error("Truncated resource index");
        if(a->encrypted) {
            constexpr unsigned char info[]="MikanAssetPack-v1";
            if(mbedtls_hkdf(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256),h+40,16,master.data(),master.size(),
                            info,sizeof(info)-1,a->key.data(),a->key.size()))throw std::runtime_error("Resource key derivation failed");
            mbedtls_gcm_context cipher;mbedtls_gcm_init(&cipher);
            const auto nonce=Nonce(0);
            const int keyResult=mbedtls_gcm_setkey(&cipher,MBEDTLS_CIPHER_ID_AES,a->key.data(),128);
            const int result=keyResult?keyResult:mbedtls_gcm_auth_decrypt(&cipher,size_t(indexSize),nonce.data(),nonce.size(),h,HeaderSize,
                encoded.data()+indexSize,16,encoded.data(),index.data());
            mbedtls_gcm_free(&cipher);
            if(result) {++counters.failures;throw std::runtime_error("Resource index authentication failed");}
        } else index=std::move(encoded);
        const auto list=nlohmann::json::parse(index.begin(),index.end());
        if(!list.is_array() || list.size()!=count)throw std::runtime_error("Invalid resource index");
        uint64_t nextOffset=HeaderSize,nextBlock=1;
        a->directories.insert("");
        for(size_t i=0;i<list.size();++i) {
            const auto& node=list[i];Entry e;
            e.path=node.at("path").get<std::string>();
            if(e.path.empty() || e.path.find('\0')!=std::string::npos || e.path.find('\\')!=std::string::npos ||
               Utf8Path(e.path).is_absolute() || Normalize(e.path)!=e.path || e.path==".." || e.path.starts_with("../"))
                throw std::runtime_error("Invalid resource path");
            e.size=Number(node,"size",uint64_t(1)<<40);e.offset=Number(node,"offset",indexOffset);
            e.firstBlock=uint32_t(Number(node,"firstBlock",UINT32_MAX));e.id=uint32_t(i);
            e.storedSize=Number(node,"storedSize",uint64_t(1)<<40);
            e.compressed=Number(node,"compression",1)==1;
            if((!e.compressed && e.size!=e.storedSize) || (e.compressed && (e.size>64*1024*1024 || e.storedSize>=e.size)))
                throw std::runtime_error("Invalid compressed resource size");
            const uint64_t blocks=(e.storedSize+a->chunkSize-1)/a->chunkSize;
            const uint64_t physical=e.storedSize+(a->encrypted?blocks*16:0);
            if(e.offset!=nextOffset || e.firstBlock!=nextBlock || nextBlock+blocks>UINT32_MAX || physical>indexOffset-e.offset)
                throw std::runtime_error("Invalid resource extent");
            nextOffset+=physical;nextBlock+=blocks;
            if(!a->files.emplace(e.path,e).second)throw std::runtime_error("Duplicate resource entry");
            for(auto separator=e.path.find('/');separator!=std::string::npos;separator=e.path.find('/',separator+1))
                a->directories.insert(e.path.substr(0,separator));
        }
        if(nextOffset!=indexOffset)throw std::runtime_error("Unindexed archive payload");
        {std::lock_guard lock(mountMutex);mounted=std::move(a);}
        counters.indexNs.store(Ns(start));
        return true;
    } catch(const std::exception& error) {
        SDL_SetError("%s",error.what());return false;
    }
}

bool MountDefault(const std::string& root) {
    const auto path=root.empty()?"resources.pak":GenericUtf8String(Utf8Path(root)/"resources.pak");
    SDL_PathInfo info{};
    if(!SDL_GetPathInfo(path.c_str(),&info) || info.type!=SDL_PATHTYPE_FILE) {
        if(MikanAssetPolicy::required) return SDL_SetError("Required resources.pak is missing");
        Unmount();return true;
    }
    return Mount(path,root,MikanAssetPolicy::key,MikanAssetPolicy::encrypted);
}
void Unmount(){std::lock_guard lock(mountMutex);mounted.reset();}
bool IsPacked(const std::string& path) {
    const auto a=Current();std::string relative;
    return Lookup(a,path.c_str(),relative) && a->files.contains(relative);
}
SDL_IOStream* OpenFile(const char* path,const char* mode) {
    const auto a=Current();std::string relative;
    if(!Lookup(a,path,relative))return SDL_IOFromFile(path,mode);
    if(!mode || std::strcmp(mode,"rb")) {SDL_SetError("Packed resources are read-only");return nullptr;}
    const auto found=a->files.find(relative);
    if(found==a->files.end()) {SDL_SetError("Resource is absent from authenticated index: %s",relative.c_str());return nullptr;}
    auto stream=std::make_unique<Stream>();stream->archive=a;stream->entry=found->second;
    stream->file=SDL_IOFromFile(a->path.c_str(),"rb");
    if(!stream->file)return nullptr;
    if(a->encrypted && mbedtls_gcm_setkey(&stream->cipher,MBEDTLS_CIPHER_ID_AES,a->key.data(),128))return nullptr;
    if(stream->entry.compressed) {
        // Small text/shader assets are compressed before encryption. Verify all
        // their stored blocks before inflation; audio/images keep random access.
        std::vector<uint8_t> stored;
        stored.reserve(size_t(stream->entry.storedSize));
        const auto blocks=(stream->entry.storedSize+a->chunkSize-1)/a->chunkSize;
        for(uint64_t i=0;i<blocks;++i) {
            if(!stream->Block(i))return nullptr;
            stored.insert(stored.end(),stream->plain.begin(),stream->plain.end());
        }
        stream->expanded.resize(size_t(stream->entry.size));
        uLongf count=uLongf(stream->entry.size);
        if(uncompress(stream->expanded.data(),&count,stored.data(),uLong(stored.size()))!=Z_OK || count!=stream->entry.size) {
            SDL_SetError("Compressed resource failed validation");return nullptr;
        }
        SDL_CloseIO(stream->file);stream->file=nullptr;
        std::vector<uint8_t>().swap(stream->plain);std::vector<uint8_t>().swap(stream->encoded);
    }
    SDL_IOStreamInterface api;SDL_INIT_INTERFACE(&api);
    api.size=[](void* user)->Sint64 {return Sint64(static_cast<Stream*>(user)->entry.size);};
    api.seek=[](void* user,Sint64 offset,SDL_IOWhence whence)->Sint64 {
        auto& s=*static_cast<Stream*>(user);
        const Sint64 base=whence==SDL_IO_SEEK_SET?0:whence==SDL_IO_SEEK_CUR?Sint64(s.position):whence==SDL_IO_SEEK_END?Sint64(s.entry.size):-1;
        if(base<0 || (offset<0 && offset< -base) || (offset>=0 && base>INT64_MAX-offset))return -1;
        s.position=uint64_t(base+offset);return Sint64(s.position);
    };
    api.read=[](void* user,void* target,size_t length,SDL_IOStatus* status)->size_t {
        auto& s=*static_cast<Stream*>(user);size_t read=0;
        if(s.entry.compressed) {
            const size_t count=s.position>=s.entry.size?0:size_t(std::min<uint64_t>(length,s.entry.size-s.position));
            if(count)std::memcpy(target,s.expanded.data()+s.position,count);
            s.position+=count;*status=count<length?SDL_IO_STATUS_EOF:SDL_IO_STATUS_READY;return count;
        }
        while(read<length && s.position<s.entry.size) {
            const auto block=s.position/s.archive->chunkSize;
            if(!s.Block(block)) {*status=SDL_IO_STATUS_ERROR;return read;}
            const size_t offset=size_t(s.position%s.archive->chunkSize);
            const size_t count=std::min(length-read,s.plain.size()-offset);
            std::memcpy(static_cast<uint8_t*>(target)+read,s.plain.data()+offset,count);
            s.position+=count;read+=count;
        }
        *status=read<length?SDL_IO_STATUS_EOF:SDL_IO_STATUS_READY;
        return read;
    };
    api.close=[](void* user)->bool {delete static_cast<Stream*>(user);return true;};
    auto* result=SDL_OpenIO(&api,stream.get());
    if(result){stream.release();++counters.opens;}
    return result;
}
void* LoadFile(const char* path,size_t* size) {
    if(size)*size=0;
    std::unique_ptr<SDL_IOStream,decltype(&SDL_CloseIO)> io(OpenFile(path,"rb"),SDL_CloseIO);
    if(!io)return nullptr;
    const Sint64 length=SDL_GetIOSize(io.get());
    if(length<0 || uint64_t(length)>=SIZE_MAX){SDL_SetError("Invalid asset length");return nullptr;}
    void* output=SDL_malloc(size_t(length)+1);
    if(!output)return nullptr;
    if(length>0 && (SDL_ReadIO(io.get(),output,size_t(length))!=size_t(length) || SDL_GetIOStatus(io.get())==SDL_IO_STATUS_ERROR)) {
        SDL_free(output);return nullptr;
    }
    static_cast<uint8_t*>(output)[length]=0;
    if(size)*size=size_t(length);
    return output;
}
bool GetPathInfo(const char* path,SDL_PathInfo* info) {
    const auto a=Current();std::string relative;
    if(!Lookup(a,path,relative))return SDL_GetPathInfo(path,info);
    while(!relative.empty() && relative.back()=='/')relative.pop_back();
    if(!info)return false;
    *info={};
    if(const auto found=a->files.find(relative);found!=a->files.end()) {
        info->type=SDL_PATHTYPE_FILE;info->size=found->second.size;return true;
    }
    if(a->directories.contains(relative)){info->type=SDL_PATHTYPE_DIRECTORY;return true;}
    return SDL_SetError("Packed resource path not found");
}
Stats GetStats(){return {counters.opens.load(),counters.blocks.load(),counters.bytes.load(),
    counters.decryptNs.load(),counters.failures.load(),counters.indexNs.load()};}
}
