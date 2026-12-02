#include "Core/AssetIO.h"
#include <SDL3/SDL.h>
#include <array>
#include <cstring>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <vector>

static void Check(bool test,const char* message){if(!test)throw std::runtime_error(message);}
int main(int argc,char** argv) {
    try {
        Check(argc>=4,"Supply archive, virtual root and key file");
        std::array<uint8_t,16> key{};std::ifstream keyFile(argv[3],std::ios::binary);
        Check(bool(keyFile.read(reinterpret_cast<char*>(key.data()),key.size())),"Read private fixture key");
        const bool require=argc<5 || std::string(argv[4])!="plain";
        const bool reject=argc>4 && std::string(argv[4])=="reject";
        if(reject){Check(!Core::AssetIO::Mount(argv[1],argv[2],key,true),"Tampered/wrong-key index accepted");return 0;}
        Check(Core::AssetIO::Mount(argv[1],argv[2],key,require),SDL_GetError());
        const std::string root=std::string(argv[2])+"/";
        if(argc>4 && std::string(argv[4])=="reject-block") {
            size_t size=0;void* data=Core::AssetIO::LoadFile((root+"data.bin").c_str(),&size);
            Check(data==nullptr,"Unauthenticated payload leaked through loader");
            Check(Core::AssetIO::GetStats().authenticationFailures>0,"No authentication failure recorded");return 0;
        }
        SDL_PathInfo info{};
        Check(Core::AssetIO::GetPathInfo((root+"data.bin").c_str(),&info) && info.size==200003,"Virtual file stat");
        Check(Core::AssetIO::GetPathInfo((root+"nested").c_str(),&info) && info.type==SDL_PATHTYPE_DIRECTORY,"Virtual directory stat");
        Check(Core::AssetIO::GetPathInfo((root+"nested/").c_str(),&info) && info.type==SDL_PATHTYPE_DIRECTORY,"Directory trailing separator");
        auto* file=Core::AssetIO::OpenFile((root+"data.bin").c_str(),"rb");Check(file,"Open indexed file");
        for(uint32_t offset:{0u,65520u,131070u,199990u,31u}) {
            Check(SDL_SeekIO(file,offset,SDL_IO_SEEK_SET)==offset,"Seek across encrypted blocks");
            std::array<uint8_t,13> bytes{};Check(SDL_ReadIO(file,bytes.data(),bytes.size())==bytes.size(),"Read indexed range");
            for(size_t i=0;i<bytes.size();++i)Check(bytes[i]==uint8_t((offset+i)*17+3),"Plaintext differs");
        }
        Check(SDL_SeekIO(file,-13,SDL_IO_SEEK_END)==199990,"Seek from end");
        Check(SDL_SeekIO(file,-200004,SDL_IO_SEEK_END)<0,"Negative seek accepted");
        SDL_CloseIO(file);
        size_t count=0;
        std::unique_ptr<void,decltype(&SDL_free)> json(Core::AssetIO::LoadFile((root+"nested/config.json").c_str(),&count),SDL_free);
        Check(json && std::string(static_cast<char*>(json.get()),count)=="{\"value\":42}","JSON logical path");
        std::unique_ptr<void,decltype(&SDL_free)> text(Core::AssetIO::LoadFile((root+"nested/repeated.txt").c_str(),&count),SDL_free);
        Check(text && count==11*16000 && std::memcmp(text.get(),"asset-data-",11)==0,"Authenticated compressed text");
        Check(!Core::AssetIO::OpenFile((root+"unindexed.json").c_str(),"rb"),"Loose replacement bypassed authenticated namespace");
        Check(!Core::AssetIO::OpenFile((root+"data.bin").c_str(),"wb"),"Read-only archive accepted writes");
        const auto stats=Core::AssetIO::GetStats();
        Check(stats.opens>=2 && stats.blocks>=4,"Block reader not exercised");
        if(require)Check(stats.decryptedBytes>0,"Encrypted data was not decrypted");
        Core::AssetIO::Unmount();
        std::cout<<"PASS: indexed reads, cross-block seeks, JSON, stat, authentication and read-only namespace\n";
        return 0;
    }catch(const std::exception& error){std::cerr<<error.what()<<": "<<SDL_GetError()<<'\n';return 1;}
}
