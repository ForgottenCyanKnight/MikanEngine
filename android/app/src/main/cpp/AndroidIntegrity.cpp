#include "MikanIntegrityPolicy.h"
#include <jni.h>
#define MBEDTLS_CONFIG_FILE "mikan_mbedtls_config.h"
#include <mbedtls/sha256.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>
#if defined(__ANDROID__) || defined(MIKAN_INTEGRITY_JVM_TEST)
#include <dirent.h>
#endif
#ifdef __ANDROID__
#include <SDL3/SDL_system.h>
#include <android/log.h>
#endif

namespace {
using Bytes = std::vector<uint8_t>;
constexpr const char* Manifest = "assets/mikan-integrity.manifest";
constexpr const char* Signature = "assets/mikan-integrity.sig";
void Need(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
void Check(JNIEnv* e) { if (e->ExceptionCheck()) { e->ExceptionClear(); throw std::runtime_error("PLATFORM_VERIFICATION_ERROR"); } }
jclass Class(JNIEnv* e, const char* name) { auto c=e->FindClass(name); Check(e); Need(c,"MISSING_PLATFORM_CLASS"); return c; }
jmethodID Method(JNIEnv* e,jobject object,const char* name,const char* type) {
    auto c=e->GetObjectClass(object);auto id=e->GetMethodID(c,name,type);e->DeleteLocalRef(c);Check(e);Need(id,"MISSING_PLATFORM_METHOD");return id;
}
std::string Text(JNIEnv* e,jstring value) {
    Need(value,"MISSING_STRING");const auto* chars=e->GetStringChars(value,nullptr);Check(e);std::string out;
    for(jsize i=0,n=e->GetStringLength(value);i<n;++i){uint32_t c=chars[i];
        if(c>=0xd800&&c<=0xdbff&&i+1<n){uint32_t low=chars[++i];Need(low>=0xdc00&&low<=0xdfff,"INVALID_UTF16");c=0x10000+((c-0xd800)<<10)+(low-0xdc00);}
        if(c<0x80)out+=char(c);
        else if(c<0x800){out+=char(0xc0|(c>>6));out+=char(0x80|(c&63));}
        else if(c<0x10000){out+=char(0xe0|(c>>12));out+=char(0x80|((c>>6)&63));out+=char(0x80|(c&63));}
        else{out+=char(0xf0|(c>>18));out+=char(0x80|((c>>12)&63));out+=char(0x80|((c>>6)&63));out+=char(0x80|(c&63));}
    }
    e->ReleaseStringChars(value,chars);return out;
}
Bytes Array(JNIEnv* e,jbyteArray array){Need(array,"MISSING_BYTES");Bytes out(e->GetArrayLength(array));e->GetByteArrayRegion(array,0,jsize(out.size()),reinterpret_cast<jbyte*>(out.data()));Check(e);return out;}
jbyteArray Array(JNIEnv* e,const uint8_t* data,size_t size){auto out=e->NewByteArray(jsize(size));Check(e);e->SetByteArrayRegion(out,0,jsize(size),reinterpret_cast<const jbyte*>(data));Check(e);return out;}
std::string Hex(const uint8_t* data,size_t size){constexpr char digits[]="0123456789abcdef";std::string out;for(size_t i=0;i<size;++i){out+=digits[data[i]>>4];out+=digits[data[i]&15];}return out;}
struct Hash {
    mbedtls_sha256_context context;
    Hash(){mbedtls_sha256_init(&context);Need(mbedtls_sha256_starts(&context,0)==0,"SHA256_ERROR");}
    ~Hash(){mbedtls_sha256_free(&context);}
    void Add(const void* data,size_t size){Need(mbedtls_sha256_update(&context,static_cast<const uint8_t*>(data),size)==0,"SHA256_ERROR");}
    std::string Finish(){uint8_t result[32];Need(mbedtls_sha256_finish(&context,result)==0,"SHA256_ERROR");return Hex(result,32);}
};
std::string Digest(const Bytes& data){Hash hash;hash.Add(data.data(),data.size());return hash.Finish();}
struct Expected { uint64_t size; std::string hash; };
void VerifyFile(const std::string& path,const Expected& expected){
    std::ifstream file(path,std::ios::binary);Need(bool(file),"MISSING_NATIVE_LIBRARY");std::array<char,65536> buffer;Hash hash;uint64_t size=0;
    while(file){file.read(buffer.data(),buffer.size());auto n=file.gcount();size+=uint64_t(n);Need(size<=expected.size,"NATIVE_SIZE_MISMATCH");hash.Add(buffer.data(),size_t(n));}
    Need(file.eof()&&size==expected.size&&hash.Finish()==expected.hash,"NATIVE_HASH_MISMATCH");
}
bool Excluded(const std::string& name){
    if(name==Manifest||name==Signature||name=="META-INF/MANIFEST.MF")return true;
    if(name.rfind("META-INF/",0)!=0||name.find('/',9)!=std::string::npos)return false;
    for(const char* suffix:{".SF",".RSA",".DSA",".EC"})if(name.size()>=std::char_traits<char>::length(suffix)&&name.compare(name.size()-std::char_traits<char>::length(suffix),std::string::npos,suffix)==0)return true;
    return false;
}
bool SafePath(const std::string& name){
    if(name.empty()||name.front()=='/'||name.find_first_of("\\\t\r\n")!=std::string::npos||name.find('\0')!=std::string::npos)return false;
    std::istringstream stream(name);std::string part;
    while(std::getline(stream,part,'/'))if(part.empty()||part=="."||part=="..")return false;
    return name.back()!='/';
}
struct Zip {
    JNIEnv* e;jobject object;
    explicit Zip(JNIEnv* env,const std::string& path):e(env){auto c=Class(e,"java/util/zip/ZipFile");auto constructor=e->GetMethodID(c,"<init>","(Ljava/lang/String;)V");auto p=e->NewStringUTF(path.c_str());object=e->NewObject(c,constructor,p);Check(e);e->DeleteLocalRef(p);Need(object,"APK_OPEN_FAILED");}
    jobject Entry(jstring name){auto result=e->CallObjectMethod(object,Method(e,object,"getEntry","(Ljava/lang/String;)Ljava/util/zip/ZipEntry;"),name);Check(e);return result;}
    jobject Input(jobject entry){Need(entry,"MISSING_APK_ENTRY");auto result=e->CallObjectMethod(object,Method(e,object,"getInputStream","(Ljava/util/zip/ZipEntry;)Ljava/io/InputStream;"),entry);Check(e);Need(result,"APK_READ_FAILED");return result;}
    template<class F> void Stream(jobject entry,F consume){
        auto input=Input(entry);auto read=Method(e,input,"read","([B)I");auto array=e->NewByteArray(65536);std::array<uint8_t,65536> buffer;
        for(;;){int n=e->CallIntMethod(input,read,array);Check(e);if(n==-1)break;Need(n>0&&n<=65536,"INVALID_STREAM_READ");e->GetByteArrayRegion(array,0,n,reinterpret_cast<jbyte*>(buffer.data()));Check(e);consume(buffer.data(),size_t(n));}
        e->CallVoidMethod(input,Method(e,input,"close","()V"));Check(e);e->DeleteLocalRef(input);e->DeleteLocalRef(array);
    }
    Bytes Read(const char* path,size_t limit){auto name=e->NewStringUTF(path);auto entry=Entry(name);Bytes result;Stream(entry,[&](const uint8_t* data,size_t size){Need(result.size()+size<=limit,"INTEGRITY_DATA_TOO_LARGE");result.insert(result.end(),data,data+size);});e->DeleteLocalRef(entry);e->DeleteLocalRef(name);return result;}
    void Close(){e->CallVoidMethod(object,Method(e,object,"close","()V"));Check(e);}
};
void VerifySignature(JNIEnv* e,const Bytes& payload,const Bytes& signature){
    auto factoryClass=Class(e,"java/security/KeyFactory");auto getFactory=e->GetStaticMethodID(factoryClass,"getInstance","(Ljava/lang/String;)Ljava/security/KeyFactory;");
    auto keyAlgorithm=e->NewStringUTF(MikanIntegrityPolicy::KEY_ALGORITHM);auto factory=e->CallStaticObjectMethod(factoryClass,getFactory,keyAlgorithm);Check(e);
    auto specClass=Class(e,"java/security/spec/X509EncodedKeySpec");auto keyBytes=Array(e,MikanIntegrityPolicy::PUBLIC_KEY,sizeof(MikanIntegrityPolicy::PUBLIC_KEY));
    auto spec=e->NewObject(specClass,e->GetMethodID(specClass,"<init>","([B)V"),keyBytes);Check(e);
    auto key=e->CallObjectMethod(factory,Method(e,factory,"generatePublic","(Ljava/security/spec/KeySpec;)Ljava/security/PublicKey;"),spec);Check(e);
    auto sigClass=Class(e,"java/security/Signature");auto sigAlgorithm=e->NewStringUTF(MikanIntegrityPolicy::SIGNATURE_ALGORITHM);
    auto verifier=e->CallStaticObjectMethod(sigClass,e->GetStaticMethodID(sigClass,"getInstance","(Ljava/lang/String;)Ljava/security/Signature;"),sigAlgorithm);Check(e);
    e->CallVoidMethod(verifier,Method(e,verifier,"initVerify","(Ljava/security/PublicKey;)V"),key);Check(e);
    auto bytes=Array(e,payload.data(),payload.size());e->CallVoidMethod(verifier,Method(e,verifier,"update","([B)V"),bytes);Check(e);
    auto sig=Array(e,signature.data(),signature.size());auto valid=e->CallBooleanMethod(verifier,Method(e,verifier,"verify","([B)Z"),sig);Check(e);Need(valid,"MANIFEST_SIGNATURE_MISMATCH");
}
void Verify(JNIEnv* e,jobject context){
    using namespace MikanIntegrityPolicy;
    auto packageString=static_cast<jstring>(e->CallObjectMethod(context,Method(e,context,"getPackageName","()Ljava/lang/String;")));Check(e);Need(Text(e,packageString)==PACKAGE,"PACKAGE_IDENTITY_MISMATCH");
    auto versionClass=Class(e,"android/os/Build$VERSION");int api=e->GetStaticIntField(versionClass,e->GetStaticFieldID(versionClass,"SDK_INT","I"));Check(e);
    auto manager=e->CallObjectMethod(context,Method(e,context,"getPackageManager","()Landroid/content/pm/PackageManager;"));Check(e);
    auto info=e->CallObjectMethod(manager,Method(e,manager,"getPackageInfo","(Ljava/lang/String;I)Landroid/content/pm/PackageInfo;"),packageString,api>=28?0x08000000:0x40);Check(e);Need(info,"NO_PACKAGE_INFO");
    auto infoClass=e->GetObjectClass(info);jobjectArray signers;
    if(api>=28){auto signing=e->GetObjectField(info,e->GetFieldID(infoClass,"signingInfo","Landroid/content/pm/SigningInfo;"));Check(e);Need(signing,"NO_SIGNING_INFO");signers=static_cast<jobjectArray>(e->CallObjectMethod(signing,Method(e,signing,"getApkContentsSigners","()[Landroid/content/pm/Signature;")));}
    else signers=static_cast<jobjectArray>(e->GetObjectField(info,e->GetFieldID(infoClass,"signatures","[Landroid/content/pm/Signature;")));
    Check(e);Need(signers&&e->GetArrayLength(signers)==1,"INVALID_SIGNER_COUNT");
    auto signer=e->GetObjectArrayElement(signers,0);auto certificate=static_cast<jbyteArray>(e->CallObjectMethod(signer,Method(e,signer,"toByteArray","()[B")));Check(e);Need(Digest(Array(e,certificate))==SIGNER,"SIGNER_MISMATCH");
    uint64_t version=api>=28?uint64_t(e->CallLongMethod(info,Method(e,info,"getLongVersionCode","()J"))):uint32_t(e->GetIntField(info,e->GetFieldID(infoClass,"versionCode","I")));Check(e);Need(std::to_string(version)==VERSION,"VERSION_MISMATCH");
    auto app=e->CallObjectMethod(context,Method(e,context,"getApplicationInfo","()Landroid/content/pm/ApplicationInfo;"));Check(e);auto appClass=e->GetObjectClass(app);
    auto splits=static_cast<jobjectArray>(e->GetObjectField(app,e->GetFieldID(appClass,"splitSourceDirs","[Ljava/lang/String;")));Check(e);Need(!splits||e->GetArrayLength(splits)==0,"SPLIT_APKS_NOT_SUPPORTED");
    auto source=static_cast<jstring>(e->GetObjectField(app,e->GetFieldID(appClass,"sourceDir","Ljava/lang/String;")));auto native=static_cast<jstring>(e->GetObjectField(app,e->GetFieldID(appClass,"nativeLibraryDir","Ljava/lang/String;")));Check(e);
    std::string nativeDir=Text(e,native);Zip zip(e,Text(e,source));auto payload=zip.Read(Manifest,16*1024*1024);auto signature=zip.Read(Signature,8192);VerifySignature(e,payload,signature);
    std::istringstream lines(std::string(payload.begin(),payload.end()));std::string line;
    for(const std::string expected:{std::string("MIKAN-INTEGRITY-1"),std::string("package\t")+PACKAGE,std::string("version\t")+VERSION,std::string("signer\t")+SIGNER}){Need(bool(std::getline(lines,line))&&line==expected,"MANIFEST_IDENTITY_MISMATCH");}
    std::map<std::string,Expected> entries;
    while(std::getline(lines,line)){
        auto a=line.find('\t'),b=a==std::string::npos?a:line.find('\t',a+1);Need(a==64&&b!=std::string::npos,"INVALID_MANIFEST_ENTRY");auto hash=line.substr(0,a),sizeText=line.substr(a+1,b-a-1),path=line.substr(b+1);
        Need(std::all_of(hash.begin(),hash.end(),[](char c){return (c>='0'&&c<='9')||(c>='a'&&c<='f');})&&!sizeText.empty()&&std::all_of(sizeText.begin(),sizeText.end(),[](char c){return c>='0'&&c<='9';})&&SafePath(path)&&!Excluded(path),"INVALID_MANIFEST_ENTRY");
        Need(entries.emplace(path,Expected{std::stoull(sizeText),hash}).second,"DUPLICATE_MANIFEST_ENTRY");
    }
    std::string prefix=std::string("lib/")+ABI+"/";Need(entries.count("classes.dex")&&entries.count("AndroidManifest.xml")&&entries.count(prefix+"libmikanengine.so"),"MISSING_REQUIRED_FILE");
    auto enumeration=e->CallObjectMethod(zip.object,Method(e,zip.object,"entries","()Ljava/util/Enumeration;"));Check(e);auto more=Method(e,enumeration,"hasMoreElements","()Z"),next=Method(e,enumeration,"nextElement","()Ljava/lang/Object;");std::set<std::string> seen,nativeNames;
    while(e->CallBooleanMethod(enumeration,more)){
        Check(e);Need(e->PushLocalFrame(16)==0,"JNI_LOCAL_FRAME_FAILED");auto entry=e->CallObjectMethod(enumeration,next);Check(e);auto nameString=static_cast<jstring>(e->CallObjectMethod(entry,Method(e,entry,"getName","()Ljava/lang/String;")));Check(e);auto name=Text(e,nameString);Need(seen.insert(name).second,"DUPLICATE_ZIP_ENTRY");
        auto directory=e->CallBooleanMethod(entry,Method(e,entry,"isDirectory","()Z"));Check(e);
        if(!directory&&!Excluded(name)){
            auto found=entries.find(name);Need(found!=entries.end(),"UNLISTED_APK_FILE");auto expected=found->second;Hash hash;uint64_t size=0;
            zip.Stream(entry,[&](const uint8_t* data,size_t count){size+=count;Need(size<=expected.size,"FILE_SIZE_MISMATCH");hash.Add(data,count);});Need(size==expected.size&&hash.Finish()==expected.hash,"FILE_HASH_MISMATCH");
            if(name.rfind(prefix,0)==0&&name.size()>3&&name.compare(name.size()-3,3,".so")==0){auto basename=name.substr(prefix.size());Need(SafePath(basename)&&basename.find('/')==std::string::npos,"INVALID_NATIVE_NAME");VerifyFile(nativeDir+"/"+basename,expected);nativeNames.insert(basename);}
            entries.erase(found);
        }
        e->PopLocalFrame(nullptr);
    }
    Check(e);Need(entries.empty(),"MISSING_APK_FILE");zip.Close();
#if defined(__ANDROID__) || defined(MIKAN_INTEGRITY_JVM_TEST)
    DIR* directory=opendir(nativeDir.c_str());Need(directory,"MISSING_NATIVE_DIRECTORY");bool extra=false;
    while(auto* item=readdir(directory)){std::string name=item->d_name;if(name.size()>3&&name.compare(name.size()-3,3,".so")==0&&!nativeNames.count(name))extra=true;}
    closedir(directory);Need(!extra,"UNLISTED_NATIVE_LIBRARY");
#endif
}
bool VerifySafely(JNIEnv* e,jobject context,std::string& error){
    if(!e||!context){error="MISSING_ANDROID_CONTEXT";return false;}
    if(e->PushLocalFrame(128)!=0){e->ExceptionClear();error="JNI_LOCAL_FRAME_FAILED";return false;}
    try{Verify(e,context);e->PopLocalFrame(nullptr);return true;}
    catch(const std::exception& failure){error=failure.what();if(e->ExceptionCheck())e->ExceptionClear();e->PopLocalFrame(nullptr);return false;}
}
void StopOnFailure(bool valid,const std::string& error){
    if(valid)return;
#ifdef __ANDROID__
    __android_log_print(ANDROID_LOG_ERROR,"MikanIntegrity","NATIVE_INTEGRITY_FAILURE: %s",error.c_str());
#else
    std::fprintf(stderr,"NATIVE_INTEGRITY_FAILURE: %s\n",error.c_str());
#endif
    std::_Exit(78);
}
}

#ifdef __ANDROID__
void RequireAndroidIntegrity(){
    auto* env=static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());auto activity=static_cast<jobject>(SDL_GetAndroidActivity());std::string error;
    bool valid=VerifySafely(env,activity,error);if(env&&activity)env->DeleteLocalRef(activity);
    StopOnFailure(valid,error);
    __android_log_print(ANDROID_LOG_INFO,"MikanIntegrity","NATIVE_VERIFIED");
}
#elif defined(MIKAN_INTEGRITY_JVM_TEST)
extern "C" JNIEXPORT jstring JNICALL Java_com_mikanengine_IntegrityHarness_nativeVerify(JNIEnv* env,jclass,jobject context){
    std::string error;bool valid=VerifySafely(env,context,error);return env->NewStringUTF(valid?"VERIFIED":error.c_str());
}
extern "C" JNIEXPORT void JNICALL Java_com_mikanengine_IntegrityHarness_nativeRequire(JNIEnv* env,jclass,jobject context){
    std::string error;bool valid=VerifySafely(env,context,error);StopOnFailure(valid,error);
}
#endif
