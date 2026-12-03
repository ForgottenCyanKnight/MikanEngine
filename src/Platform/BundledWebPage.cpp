#include "Platform/BundledWebPage.h"
#include "Core/AssetIO.h"
#include "Core/ProjectManager.h"
#include "Core/Utf8Path.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <filesystem>
#include <mutex>
#include <vector>
#ifdef __ANDROID__
#include <jni.h>
#endif

namespace {
bool SafeRelative(const std::string& path){
    if(path.empty()||path.front()=='/'||path.back()=='/')return false;
    for(unsigned char c:path)if(c<32||c==127||c=='\\'||c==':'||c=='%'||c=='?'||c=='#')return false;
    size_t begin=0;
    while(begin<path.size()){
        const auto end=path.find('/',begin);const auto part=path.substr(begin,end==std::string::npos?end:end-begin);
        if(part.empty()||part=="."||part=="..")return false;
        if(end==std::string::npos)break;begin=end+1;
    }
    return true;
}
#ifdef __ANDROID__
std::mutex pageMutex;
std::string pageRoot;
jlong pageSession=0;
bool pageActive=false;
std::string JavaString(JNIEnv* env,jstring value){
    if(!value)return {};
    const char* utf=env->GetStringUTFChars(value,nullptr);if(!utf)return {};
    std::string result(utf);env->ReleaseStringUTFChars(value,utf);return result;
}
#endif
}

namespace Platform {
bool OpenBundledWebPage(const std::string& entry){
    if(!SafeRelative(entry)||!(entry.ends_with(".html")||entry.ends_with(".htm")))
        return SDL_SetError("Bundled web page requires a safe project-relative HTML path");
    const auto resolved=ProjectManager::GetInstance().ResolveAssetPath(entry);
    if(resolved.empty())return SDL_SetError("Bundled web page has no active project path");
    SDL_IOStream* check=Core::AssetIO::OpenFile(resolved.c_str(),"rb");
    if(!check)return false;SDL_CloseIO(check);
#ifdef __ANDROID__
    auto* env=static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    auto activity=static_cast<jobject>(SDL_GetAndroidActivity());
    if(!env||!activity)return SDL_SetError("Bundled web page has no Android Activity");
    auto type=env->GetObjectClass(activity);
    const auto open=type?env->GetMethodID(type,"openBundledWebPage","(Ljava/lang/String;J)V"):nullptr;
    if(!open){if(env->ExceptionCheck())env->ExceptionClear();if(type)env->DeleteLocalRef(type);env->DeleteLocalRef(activity);
        return SDL_SetError("Bundled WebView Activity callback is missing");}
    jlong session;
    {std::lock_guard lock(pageMutex);pageRoot=resolved.substr(0,resolved.find_last_of('/')+1);session=++pageSession;pageActive=true;}
    const auto filename=entry.substr(entry.find_last_of('/')==std::string::npos?0:entry.find_last_of('/')+1);
    auto path=env->NewStringUTF(filename.c_str());
    if(path)env->CallVoidMethod(activity,open,path,session);
    const bool failed=!path||env->ExceptionCheck();if(env->ExceptionCheck())env->ExceptionClear();
    if(path)env->DeleteLocalRef(path);env->DeleteLocalRef(type);env->DeleteLocalRef(activity);
    if(failed){std::lock_guard lock(pageMutex);if(session==pageSession)pageActive=false;return SDL_SetError("Bundled WebView opening failed");}return true;
#else
    std::error_code error;
    const auto file=std::filesystem::absolute(Utf8Path(resolved),error);
    if(error||!std::filesystem::is_regular_file(file,error))
        return SDL_SetError("Desktop bundled pages require a loose HTML file");
    const auto absolute=GenericUtf8String(file);std::string url="file://";
    if(absolute.empty()||absolute.front()!='/')url+='/';
    constexpr char hex[]="0123456789ABCDEF";
    for(unsigned char c:absolute){
        if((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='/'||c==':'||c=='-'||c=='_'||c=='.'||c=='~')url+=char(c);
        else {url+='%';url+=hex[c>>4];url+=hex[c&15];}
    }
    return SDL_OpenURL(url.c_str());
#endif
}
}

#ifdef __ANDROID__
extern "C" JNIEXPORT jbyteArray JNICALL Java_com_mikanengine_BundledWebPage_nativeReadAsset(
    JNIEnv* env,jclass,jstring requested,jlong session){
    const auto relative=JavaString(env,requested);if(!SafeRelative(relative))return nullptr;
    std::string root;
    {std::lock_guard lock(pageMutex);if(session!=pageSession||!pageActive)return nullptr;root=pageRoot;}
    SDL_IOStream* file=Core::AssetIO::OpenFile((root+relative).c_str(),"rb");if(!file)return nullptr;
    const auto size=SDL_GetIOSize(file);
    if(size<0||size>32*1024*1024){SDL_CloseIO(file);return nullptr;}
    std::vector<jbyte> bytes(static_cast<size_t>(size));
    const bool read=SDL_ReadIO(file,bytes.data(),bytes.size())==bytes.size();SDL_CloseIO(file);
    if(!read)return nullptr;
    auto result=env->NewByteArray(static_cast<jsize>(bytes.size()));
    if(result&&!bytes.empty())env->SetByteArrayRegion(result,0,static_cast<jsize>(bytes.size()),bytes.data());
    return result;
}
extern "C" JNIEXPORT void JNICALL Java_com_mikanengine_BundledWebPage_nativeCloseSession(
    JNIEnv*,jclass,jlong session){
    std::lock_guard lock(pageMutex);if(session==pageSession){pageRoot.clear();pageActive=false;++pageSession;}
}
#endif
