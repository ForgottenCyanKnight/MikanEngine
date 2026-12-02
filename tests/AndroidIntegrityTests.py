#!/usr/bin/env python3
"""Exercise production Java/native integrity gates on the actual final APK.

Uses a small JVM Android-context adapter, not an Android device. Does not build
or package the Linux engine. Android framework/device validation is separate.
"""
import argparse
import importlib.util
import json
import os
from pathlib import Path
import shutil
import subprocess
import zipfile

ROOT = Path(__file__).resolve().parent.parent
STUBS = {
'android/os/Build.java': 'package android.os; public class Build { public static class VERSION { public static int SDK_INT; } }',
'android/os/Process.java': 'package android.os; public class Process { public static int myPid(){return 1;} public static void killProcess(int pid){throw new Terminated();} public static class Terminated extends RuntimeException {} }',
'android/util/Log.java': 'package android.util; public class Log { public static int i(String a,String b){return 0;} public static int e(String a,String b){System.err.println(a+": "+b);return 0;} }',
'android/util/Base64.java': 'package android.util; public class Base64 { public static final int DEFAULT=0; public static byte[] decode(String s,int flags){return java.util.Base64.getDecoder().decode(s);} }',
'android/content/pm/Signature.java': 'package android.content.pm; public class Signature { private byte[] data; public Signature(byte[] b){data=b;} public byte[] toByteArray(){return data;} }',
'android/content/pm/SigningInfo.java': 'package android.content.pm; public class SigningInfo { public Signature[] signers; public Signature[] getApkContentsSigners(){return signers;} }',
'android/content/pm/PackageInfo.java': 'package android.content.pm; public class PackageInfo { public Signature[] signatures; public SigningInfo signingInfo; public int versionCode; public long getLongVersionCode(){return versionCode;} }',
'android/content/pm/ApplicationInfo.java': 'package android.content.pm; public class ApplicationInfo { public String sourceDir,nativeLibraryDir; public String[] splitSourceDirs; }',
'android/content/pm/PackageManager.java': 'package android.content.pm; public class PackageManager { public static final int GET_SIGNATURES=64,GET_SIGNING_CERTIFICATES=0x08000000; public PackageInfo info; public PackageInfo getPackageInfo(String p,int flags){return info;} }',
'android/content/Context.java': 'package android.content; import android.content.pm.*; public class Context { public PackageManager manager; public ApplicationInfo application; public String packageName; public PackageManager getPackageManager(){return manager;} public ApplicationInfo getApplicationInfo(){return application;} public String getPackageName(){return packageName;} }',
'android/app/Application.java': 'package android.app; public class Application extends android.content.Context { protected void attachBaseContext(android.content.Context base){} }',
'com/mikanengine/IntegrityHarness.java': r'''package com.mikanengine;
import java.io.File;
import com.android.apksig.ApkVerifier;
import android.content.*;
import android.content.pm.*;
public class IntegrityHarness {
 public static native String nativeVerify(Context context);
 public static native void nativeRequire(Context context);
 public static void main(String[] args) throws Exception {
  File apk=new File(args[0]); ApkVerifier.Result signature=new ApkVerifier.Builder(apk).setMinCheckedPlatformVersion(24).build().verify();
  if(!signature.isVerified()||signature.getSignerCertificates().size()!=1)throw new IllegalStateException("Invalid test APK signature");
  android.os.Build.VERSION.SDK_INT=Integer.parseInt(args[3]);
  Context context=new Context();context.packageName=MikanIntegrityPolicy.PACKAGE;
  context.application=new ApplicationInfo();context.application.sourceDir=apk.getAbsolutePath();context.application.nativeLibraryDir=new File(args[1]).getAbsolutePath();
  context.manager=new PackageManager();context.manager.info=new PackageInfo();context.manager.info.versionCode=Integer.parseInt(MikanIntegrityPolicy.VERSION);
  context.manager.info.signatures=new android.content.pm.Signature[]{new android.content.pm.Signature(signature.getSignerCertificates().get(0).getEncoded())};
  context.manager.info.signingInfo=new SigningInfo();context.manager.info.signingInfo.signers=context.manager.info.signatures;
  if(args[2].equals("java")){
   try {new MikanApplication().attachBaseContext(context);System.out.println("VERIFIED");}
   catch(android.os.Process.Terminated failure){System.out.println("PROCESS_TERMINATED");System.exit(78);}
  }else{
   System.load(args[4]);
   if(args[2].equals("require")){nativeRequire(context);System.out.println("VERIFIED");}
   else {String result=nativeVerify(context);System.out.println(result);if(!result.equals("VERIFIED"))System.exit(78);}
  }
 }
}'''
}


def run(command, **kw):
    return subprocess.run([str(x) for x in command], check=True, **kw)


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--apk',type=Path,required=True);p.add_argument('--policy-java',type=Path,required=True)
    p.add_argument('--policy-native',type=Path,required=True);p.add_argument('--signing-config',type=Path,required=True)
    p.add_argument('--build-tools',type=Path,required=True);p.add_argument('--output',type=Path,required=True)
    a=p.parse_args();a.output.mkdir(parents=True,exist_ok=True);jdk=Path(os.environ['JAVA_HOME']);java=jdk/'bin/java'
    spec=importlib.util.spec_from_file_location('integrity_builder',ROOT/'tools/android_integrity.py');builder=importlib.util.module_from_spec(spec);spec.loader.exec_module(builder)
    config=builder.configuration(a.signing_config)
    sources=[]
    for name,text in STUBS.items():
        file=a.output/'src'/name;file.parent.mkdir(parents=True,exist_ok=True);file.write_text(text);sources.append(file)
    classes=a.output/'classes';classes.mkdir(exist_ok=True);signer_jar=a.build_tools/'lib/apksigner.jar'
    run([jdk/'bin/javac','-cp',signer_jar,'-d',classes,*sources,
         ROOT/'android/app/src/main/java/com/mikanengine/IntegrityCore.java',
         ROOT/'android/app/src/main/java/com/mikanengine/MikanApplication.java',a.policy_java])
    native=a.output/'native-verifier.so';objects=[]
    for name in ('sha256','platform_util'):
        target=a.output/(name+'.o');objects.append(target)
        run(['gcc','-fPIC','-I'+str(ROOT/'dependencies/mbedtls/include'),'-I'+str(ROOT/'cmake'),
             '-DMBEDTLS_CONFIG_FILE="mikan_mbedtls_config.h"','-c',ROOT/f'dependencies/mbedtls/library/{name}.c','-o',target])
    run(['g++','-std=c++20','-shared','-fPIC','-DMIKAN_INTEGRITY_JVM_TEST',
         '-I'+str(jdk/'include'),'-I'+str(jdk/'include/linux'),'-I'+str(a.policy_native.parent),
         '-I'+str(ROOT/'dependencies/mbedtls/include'),'-I'+str(ROOT/'cmake'),
         ROOT/'android/app/src/main/cpp/AndroidIntegrity.cpp',*objects,'-o',native])
    libraries=a.output/'libraries';libraries.mkdir(exist_ok=True)
    with zipfile.ZipFile(a.apk) as z:
        for entry in z.namelist():
            if entry.startswith('lib/arm64-v8a/') and entry.endswith('.so'):(libraries/Path(entry).name).write_bytes(z.read(entry))
    test_store=a.output/'adversary.p12';os.environ['MIKAN_TAMPER_PASSWORD']='test-only-tamper-password'
    if not test_store.exists():
        run([jdk/'bin/keytool','-genkeypair','-keystore',test_store,'-storetype','PKCS12','-alias','adversary',
             '-storepass:env','MIKAN_TAMPER_PASSWORD','-keypass:env','MIKAN_TAMPER_PASSWORD',
             '-keyalg','RSA','-keysize','2048','-validity','1','-dname','CN=Integrity negative test'],capture_output=True)
    adversary={'storeFile':str(test_store),'keyAlias':'adversary','storePasswordEnv':'MIKAN_TAMPER_PASSWORD','keyPasswordEnv':'MIKAN_TAMPER_PASSWORD'}
    cases=[('genuine',a.apk,libraries,True)]
    def sign(source,output,key=config):
        run([a.build_tools/'apksigner','sign','--ks',key['storeFile'],'--ks-key-alias',key['keyAlias'],
             '--ks-pass','env:'+key['storePasswordEnv'],'--key-pass','env:'+key['keyPasswordEnv'],
             '--out',output,source],capture_output=True)
    resigned=a.output/'resigned.apk';sign(a.apk,resigned,adversary);cases.append(('resigned',resigned,libraries,False))
    def mutated(label,target=None,extra=False,remove=False):
        unsigned=a.output/(label+'-unsigned.apk');output=a.output/(label+'.apk')
        with zipfile.ZipFile(a.apk) as source,zipfile.ZipFile(unsigned,'w') as dest:
            for item in source.infolist():
                if remove and item.filename in (builder.MANIFEST,builder.SIGNATURE):continue
                data=source.read(item)
                if item.filename==target:
                    data=bytearray(data);data[len(data)//2]^=1
                dest.writestr(item,data)
            if extra:dest.writestr('classes2.dex',source.read('classes.dex'))
        sign(unsigned,output);unsigned.unlink();cases.append((label,output,libraries,False))
    mutated('dex_modified','classes.dex')
    mutated('engine_modified','lib/arm64-v8a/libmikanengine.so')
    mutated('resources_modified','assets/resources.pak')
    mutated('manifest_modified',builder.MANIFEST)
    mutated('extra_payload',extra=True)
    mutated('missing_integrity',remove=True)
    bad_libraries=a.output/'modified-libraries';shutil.copytree(libraries,bad_libraries,dirs_exist_ok=True)
    file=bad_libraries/'libmikanengine.so';data=bytearray(file.read_bytes());data[-1]^=1;file.write_bytes(data)
    cases.append(('installed_library_modified',a.apk,bad_libraries,False))
    extra_libraries=a.output/'extra-libraries';shutil.copytree(libraries,extra_libraries,dirs_exist_ok=True)
    shutil.copy2(libraries/'libSDL3.so',extra_libraries/'libadvertising.so')
    cases.append(('installed_library_injected',a.apk,extra_libraries,False))
    results=[];classpath=str(classes)+os.pathsep+str(signer_jar)
    for name,apk,libs,valid in cases:
        for api in (24,35):
            for mode in ('java','native','require'):
                result=subprocess.run([str(java),'-Xcheck:jni','-cp',classpath,'com.mikanengine.IntegrityHarness',
                                       str(apk),str(libs),mode,str(api),str(native)],capture_output=True,text=True)
                expected=0 if valid else 78
                row={'case':name,'api':api,'gate':mode,'exit':result.returncode,'expectedExit':expected,
                     'output':result.stdout.strip(),'error':result.stderr.strip()}
                results.append(row)
                if result.returncode!=expected or 'WARNING in native method' in result.stdout+result.stderr:
                    (a.output/'results.json').write_text(json.dumps(results,indent=2)+'\n');raise AssertionError(row)
    (a.output/'results.json').write_text(json.dumps(results,indent=2)+'\n')
    print(json.dumps({'cases':len(cases),'checks':len(results),'passed':True,'androidDeviceTested':False,'report':str(a.output/'results.json')},indent=2))


if __name__=='__main__':main()
