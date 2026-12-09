# Android APK 构建

本文以 Linux 主机上的 Bash 为例，命令从引擎仓库根目录执行。Android 工程将选定项目的 C++ 玩法编入 `libmikanengine.so`，通过 SDL3 和 Vulkan 运行。相关文档见[文档入口](README.md)、[Linux 构建](LINUX.md)、[移植说明](PORTING.md)及 [Pixel Hop Twins 模板](../templates/pixel-hop-twins/README.md)。

安卓游戏窗口通过 `SDL_WINDOW_FULLSCREEN` 与 Activity 的沉浸式系统栏保持一致；只在 Java 层临时隐藏系统栏，可能被 SDL 启动时排队的窗口样式请求覆盖。启动主题也声明全屏，返回前台时重新应用系统栏隐藏。用户仍可通过系统手势临时显示导航栏。

Release 启用了 R8 裁剪。由 C++ JNI 按名称调用的 Java 方法必须在
`android/app/proguard-rules.pro` 中保留成员名和签名。尤其是
`MikanEngineActivity.hideNativeSplash(): void`：它仅由原生层调用，误删后游戏
和音乐仍可运行，但原生 Logo 遮罩不会移除。应检查最终 APK 的 DEX 中仍存在
该方法，不能仅凭原生构建和资源解包成功判断安卓启动正常。
`assembleRelease` 会运行 `verifyMikanReleaseJni` 检查实际 R8 映射，若回调被
删除或改名则构建失败；签名和实机启动验证仍须分别进行。

游戏 HUD 应使用安全区布局避开刘海和系统遮挡；死亡等全屏遮罩使用独立的全视口 Canvas，并为遮罩和文字保存伸展/居中锚点。仅让 Canvas 随窗口伸展，不会自动把固定宽度的子矩形变成全屏。

## 工具版本与依赖

Android 项目打包会在构建目录将原生遮罩和引擎内开屏转换为已验收的 WebP Q90，
保留原始 PNG。需要带 WebP 支持的 Pillow：`python3 -m pip install Pillow`。
其他玩法贴图仍由可选的无损纹理烘焙设置控制。

应用图标默认使用原有 Mikan 图标；`-PmikanAppIcon=@android:drawable/sym_def_app_icon`
可在体积测试时使用系统默认图标。[空运行时体积测量](ANDROID_RUNTIME_SIZE.md)
提供不含玩法模块的基线及构建方法。

所有构建必须在构建前指定 `-PmikanSigningConfig=/private/game.signing.json`。
证书指纹与公钥会编入 Java/SO，启动失败会直接退出。配置、封装顺序、
输出位置和验证边界见 [Android 签名与完整性](ANDROID_INTEGRITY.md)。

可选的 [无损 WebP 纹理烘焙](TEXTURE_COMPRESSION.md) 在打包前转换较小的 PNG
负载，保持源文件和资源引用不变。安卓运行库内置静态 WebP 解码器，可直接
读取加密资源包中的烘焙图片；构建主机需要带 WebP 支持的 Pillow。

| 项目 | 当前仓库配置 |
| --- | --- |
| JDK | AGP 最低需要 JDK 17，本云环境使用 JDK 21 |
| Gradle | Wrapper 固定为 8.13 |
| Android Gradle Plugin | 8.9.1 |
| SDK | `compileSdk 36`、`targetSdk 34`、`minSdk 24`（Android 7.0） |
| Build Tools | 本次构建使用 35.0.0，工程未固定 `buildToolsVersion` |
| NDK | r28c，`28.2.13676358` |
| CMake | Android SDK 中的 3.22.1 |
| ABI | `arm64-v8a` |
| Assimp | 当前配套头文件与已验证动态库采用 6.0.4 |

最低图形声明为 Vulkan 1.0.3，不再要求 OpenGL ES。Android 7.0 并不保证
设备具备 Vulkan 驱动；仍需 64 位 ARM 系统和可用的 Vulkan swapchain。
独立 2D 运行时显式使用 Vulkan 1.0，精灵、位图/距离场字体及 HDR 泛光
着色器均编译为 Vulkan 1.0 / SPIR-V 1.0。泛光仍按设备的 HDR 格式能力
选择是否可用。高级光追/可见性功能保留较高版本要求，不能因此认定完整
3D 管线在所有 Vulkan 1.0 设备上都兼容。

### 体素沙盒 NSS

体素沙盒通过 `nativeDependencies.nss` 选择 Arm Neural Graphics SDK。先运行
`bash tools/fetch_arm_nss.sh`，再通过 `-PmikanProjectPath=../projects/voxel-sandbox`
构建 APK。项目清单的 `android.voxelPrototype` 启用专用体素资源和场景配置，
`-PmikanVoxelPrototype=true` 也可选中此示例。拉取脚本使用官方 v1.1.1，
并核对 Git LFS 二进制的 SHA-256。[体素沙盒项目](../projects/voxel-sandbox/README.md)

该配置要求 Android 13（API 33）、ARM64 和 Vulkan 1.3 或更高版本。原生 NSS 需要驱动暴露
`VK_ARM_tensors`、`VK_ARM_data_graph` 及其依赖。NSS 使用 Balanced 预设，支持
100%、75%、50% 和 33% 渲染比例。现有 FSR 2、FXAA 和无 AA
选项可以独立选择。APK 内的 `META-INF/mikan/arm-nss` 提供 SDK 与模型许可。

可为 ARM64 APK 加入 Arm v0.11.0 的实验性 ML 模拟层。使用 CMake 3.25+、Ninja、
Python 3 和 Android NDK，在仓库根目录运行 `bash tools/build_arm_nss_emulation.sh`，
然后给 Gradle 加上 `-PmikanNssEmulationDir=../out/arm-nss-emulation/android`。
构建脚本固定上游源码版本，打包会将两个层库纳入 APK 的完整性校验。

Vulkan 启动时先检查原生张量和数据图。若缺少其中一项，引擎会按 Graph、Tensor
的顺序加载层，重新检查设备能力。设置中的 `NSS Emulated` 表示在使用兼容路径。
设备同时支持 FP16 算术及两项所需的 16 位缓冲区存储能力时，NSS 使用 FP16，
缺少任一项时自动使用 FP32。设置会显示当前精度。模拟层仍需要 Vulkan 1.3
和 NSS 所用的基础着色器能力。如果模拟层
初始化失败，引擎继续使用原生设备。如果 NSS 上下文创建失败，或兼容路径执行出错，
会尝试 FSR 2，仍不可用时使用 FXAA。

第三方预编译 `.so` 不会因修改 `minSdk` 自动变得兼容。构建后可检查全部
原生库的强符号导入及依赖，尤其是在使用自定义 Assimp 库时：

```sh
python3 tools/check_android_native_api.py --apk path/to/game.apk \
  --ndk "$ANDROID_HOME/ndk/28.2.13676358" --api 24
```

最终 APK 封装自动执行此检查，报告位于
`android/app/build/outputs/apk/<variant>/*.native-api.json`。

该检查不替代 Android 7 真机安装、Java API、可选 `dlsym` 路径及 GPU 驱动验证。
Linux 可设置 `MIKAN_VULKAN_API_VERSION=1.0` 限制引擎的实例版本请求，
在 Lavapipe 上验证同一 2D 渲染路径。现代软件驱动上的 1.0 实例验证不能
替代老款移动 GPU 驱动实测。

本次降级已完成 API 24 ARM64 Release 构建、最终 APK 原生依赖检查、
包内着色器校验，以及屏蔽高版本核心入口和各向异性后的独立 2D/HDR
泛光运行回归。Android 7 真机及完整 3D 管线仍待分别验证。

`compileOptions` 的 Java 8 源码目标与运行 Gradle 所需的 JDK 版本分别配置。依赖下载使用 `google()`、`mavenCentral()` 和 Gradle Plugin Portal。

安装 Android Command-line Tools 后，设置本机路径并安装组件。

主机还需要 Git、Git LFS、CMake、Ninja、glslangValidator；检查 APK 时会使用 unzip 和 ripgrep。Debian/Ubuntu 可安装 `cmake ninja-build git git-lfs glslang-tools unzip ripgrep`，不必为了构建 APK 安装 Linux 桌面的 X11 开发包。

```sh
export JAVA_HOME="/path/to/jdk-21"
export ANDROID_HOME="$HOME/Android/Sdk"
export ANDROID_SDK_ROOT="$ANDROID_HOME"
export PATH="$JAVA_HOME/bin:$ANDROID_HOME/cmdline-tools/latest/bin:$ANDROID_HOME/platform-tools:$PATH"
sdkmanager --licenses
sdkmanager "platform-tools" "platforms;android-36" "build-tools;35.0.0" "ndk;28.2.13676358" "cmake;3.22.1"
```

也可通过 Android Studio 安装同版本组件，并在 `android/local.properties` 设置 `sdk.dir`。该文件使用本机 SDK 路径。

初始化源依赖和 Android 预制资源。

```sh
git submodule update --init --depth 1 -- \
  dependencies/JoltPhysics dependencies/glm dependencies/box2d \
  dependencies/FastNoiseLite dependencies/SDL3 dependencies/SDL3_image \
  dependencies/vulkan dependencies/meshoptimizer dependencies/zlib
git lfs install
git lfs pull --include='android/app/libs/SDL3_image-3.4.0.aar,android/app/libs/arm64-v8a/libassimp.so,engine/fonts/simhei.ttf,engine/ui/mikan_engine_splash.png,templates/pixel-hop-twins/**' --exclude=''
```

SDL3 原生库与 Java 桥接共同使用 `dependencies/SDL3`。SDL3_image 通过 `android/app/libs/SDL3_image-3.4.0.aar` 提供 Prefab 包。项目和引擎资源清单引用的其他 LFS 文件也需要完整内容，例如字体和玩法素材。

打包前应准备资源清单中的 SPIR-V。Pixel Hop Twins 等独立 2D 项目使用 `engine/runtime_2d_assets.list`；基础 UI 着色器可用主机上的 `glslangValidator` 编译。

该精简清单也包含 `shaders/spv/common/fullscreen.vert.spv`：`PostProcessQuad` 的捕获、
倒影与后处理依赖它，项目自己的片元着色器不能替代这个顶点阶段。验收包内资源时，
应禁止从引擎源码目录补读着色器，避免开发环境正常而 APK 只显示 UI。

```sh
mkdir -p engine/shaders/spv/ui
for shader in ui2d.vert ui2d.frag ui2d_sdf.frag ui2d_mask.frag; do
  glslangValidator -V --target-env vulkan1.0 "engine/shaders/glsl/ui/$shader" -o "engine/shaders/spv/ui/$shader.spv"
done
```

完整运行时还需要相应引擎资源与 `shader-build-plan.txt`，可在 Linux 主机使用共享配方编译全部着色器；Windows 的 PowerShell 入口见[主 README](../README.md)。修改着色器后重新生成，编译成功后再打包。

```sh
cmake -DGLSL_DIR="$PWD/engine/shaders/glsl" \
  -DSPV_DIR="$PWD/engine/shaders/spv" \
  -DGLSLANG_VALIDATOR="$(command -v glslangValidator)" \
  -P cmake/CompileShaders.cmake
```

上面的 LFS 下载范围用于内置 2D 示例。构建 `full` 项目或其他玩法时，还应下载其资源清单需要的文件；也可用 `git lfs pull` 获取仓库当前版本的全部 LFS 内容。

## Assimp 动态库

默认路径是 `android/app/libs/arm64-v8a/libassimp.so`。Gradle 属性 `mikanAssimpLibrary` 可以指定其他同名动态库；设置后，原生链接与 APK 收集均使用该文件。这只在启用模型导入时需要；独立 2D 项目默认不链接、不打包 Assimp，可跳过本小节。

已有兼容库时，可在构建命令中传入绝对路径。

```sh
gradle -p android :app:assembleDebug \
  -PmikanProjectPath="$PWD/templates/pixel-hop-twins" \
  -PmikanSigningConfig=/private/game.signing.json \
  -PmikanAssimpLibrary="/path/to/arm64-v8a/libassimp.so"
```

需要从源码生成时，下面以 arm64、API 24、共享 C++ 运行库及 16 KB 段对齐为目标。在仓库根目录获取官方 Assimp 6.0.4 源码并构建。现有 API 26 构建库的强符号导入也已通过 API 24 检查，但这不替代模型加载的真机验证。

```sh
mkdir -p out/deps
git clone --depth 1 --branch v6.0.4 https://github.com/assimp/assimp.git out/deps/assimp-6.0.4
export ANDROID_NDK_ROOT="$ANDROID_HOME/ndk/28.2.13676358"
cmake -S out/deps/assimp-6.0.4 -B out/build/assimp-android \
  -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_ROOT/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-24 -DANDROID_STL=c++_shared \
  -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=ON \
  -DASSIMP_BUILD_TESTS=OFF -DASSIMP_BUILD_ASSIMP_TOOLS=OFF \
  -DASSIMP_BUILD_SAMPLES=OFF -DASSIMP_BUILD_DOCS=OFF -DASSIMP_NO_EXPORT=ON \
  -DASSIMP_BUILD_ZLIB=ON -DASSIMP_BUILD_M3D_IMPORTER=OFF -DASSIMP_BUILD_M3D_EXPORTER=OFF \
  -DCMAKE_SHARED_LINKER_FLAGS="-Wl,-z,max-page-size=16384"
cmake --build out/build/assimp-android --target assimp --parallel 2
```

生成库位于 `out/build/assimp-android/bin/libassimp.so`，将这个绝对路径传给 `mikanAssimpLibrary`。动态库需与仓库头文件的接口及所选 ABI 兼容。[Assimp 6.0.4 源码](https://github.com/assimp/assimp/releases/tag/v6.0.4)

## 构建与版本

安装 Gradle 8.13 后可直接使用 `gradle -p android`。仓库也提供 Wrapper，下例的 `gradle` 可替换为 `bash android/gradlew`；Windows 使用 `android\gradlew.bat`。

```sh
gradle -p android :app:assembleDebug \
  -PmikanProjectPath="$PWD/templates/pixel-hop-twins" \
  -PmikanAssimpLibrary="$PWD/out/build/assimp-android/bin/libassimp.so" \
  -PmikanSigningConfig=/private/game.signing.json \
  -PmikanVersionCode=1 -PmikanVersionName=1.0 \
  --max-workers=2 --console=plain
```

将项目路径换成自己创建的项目目录即可。相对 Gradle 属性路径以 `android/` 工程根为基准，绝对路径便于复现。`mikanVersionCode` 默认 `1`，`mikanVersionName` 默认 `1.0`；更新安装时递增版本号并沿用原签名。

`assembleDebug` 最终 APK 位于 `android/app/build/outputs/apk/debug/app-debug.apk`，使用明确指定的签名配置。当前 Gradle 明确传递 `CMAKE_BUILD_TYPE=Release`，因此 Debug APK 的 C++ 部分使用 Release 配置和 `-O2 -DNDEBUG`。判断 native 配置时查看 `android/app/.cxx/Release/` 下的缓存。

`assembleRelease` 启用资源压缩且设置 `debuggable=false`，最终交付包位于
`android/app/build/outputs/apk/release/app-release.apk`，已经封装完整性
清单并签名。不要交付 AGP 的原始中间包或在封装后另换证书重签。

可在依赖齐备后追加 `--offline`。离线构建要求 Gradle 8.13 分发包、AGP 与 Maven 依赖、SDK、NDK、CMake、AAR、Assimp、子模块和资源均已缓存或安装。首次联网构建完成后保留对应 `GRADLE_USER_HOME`。

改变项目绝对路径可能改变 Android CMake 配置并触发较多原生代码重新编译。日常修改保留项目路径、Gradle 与 `.cxx` 缓存，优先增量构建；缓存目录不属于运行资源。

## 资源与许可随包收集

Android 将 `projectRoot/resourceRoot` 作为 `scene` 和 `assets` 的收集根，并将文件放入 APK 的 `assets/`。桌面端的 `ResolveAssetPath` 按项目根解析；跨平台项目沿用模板的 `"resourceRoot": "."` 可以保持两端路径一致。

`project.json` 中的 `codeRoot` 保存 C++ 源码，`assets` 声明运行文件。Gradle 会跟踪场景的 UI、贴图及 TMX、glTF 等已支持的引用。玩法代码自行读取的关卡、音频描述、PCM 和 `fonts.masks` 等文件应显式加入 `assets`。许可目录同样加入清单；模板已包含完整 MIT、CC0、Skia 和字体声明。

`"runtimeProfile": "2d"` 选择独立 2D 启动和所需的引擎资源集合。使用引擎 Box2D 或音频管理器的项目可声明 `"runtimeFeatures": ["physics2d", "audio"]`。Pixel Hop Twins 的音效直接使用 SDL 音频接口，构建 SDL 时需要 `SDL_AUDIO=ON`；当前 Android SDL 配置启用音频。构建结果仍包含共享运行时代码与所链接的动态库。

Gradle 的 `syncMikanProjectAssets` 任务将文件同步到 `android/app/build/generated/mikan-project-assets`，生成启动场景与运行配置标记。它会检查文件缺失、LFS 指针、越界路径和保留文件名。资源失败时先修复日志中的首个错误，再处理后续配置报错。

## 检查 APK 与设备运行

下列工具来自已安装的 Build Tools 和 Platform Tools。

```sh
apk="$PWD/android/app/build/outputs/apk/debug/app-debug.apk"
build_tools="$ANDROID_HOME/build-tools/35.0.0"
"$build_tools/apksigner" verify --print-certs "$apk"
"$build_tools/aapt" dump badging "$apk"
unzip -Z1 "$apk" | rg '^(assets/|lib/)'
```

核对实际包名、版本、最低系统版本和 `arm64-v8a`，检查玩法素材和 `assets/licenses/` 是否齐全，再用 `unzip -l` 查找体积较大的条目。模板的默认包名为 `com.mikanengine.pixelhoptwins`；其他项目的后缀由项目目录名移除非字母数字字符后生成，可用 `aapt` 确认。

```sh
adb devices -l
adb install -r "$apk"
adb shell am start -n com.mikanengine.pixelhoptwins/com.mikanengine.MikanEngineActivity
adb logcat -v threadtime | rg 'mikan|Mikan|SDL|Vulkan|AndroidRuntime|FATAL'
```

设备需要支持 APK 的 ABI 和 Manifest 声明的 Vulkan 版本。日志用于定位初始化、资源与驱动问题。构建和完整性测试完成后，触控、音频、前后台切换及具体设备驱动仍需在真机验证。

## 16 KB 页对齐

项目的链接配置使用 `-Wl,-z,max-page-size=16384`。运行 ZIP 对齐检查后，再逐个检查 APK 内的 ELF 动态库；每个 `LOAD` 段的 `Align` 应至少为 `0x4000`。下面的 NDK 工具路径适用于 Linux 主机。

```sh
"$build_tools/zipalign" -c -P 16 -v 4 "$apk"
inspection_dir=$(mktemp -d)
unzip -q -j "$apk" 'lib/arm64-v8a/*.so' -d "$inspection_dir"
for library in "$inspection_dir"/*.so; do
  printf '\n%s\n' "$library"
  "$ANDROID_HOME/ndk/28.2.13676358/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-readelf" -lW "$library" | rg 'LOAD'
done
```

当前 `useLegacyPackaging=true` 使原生库按传统方式打包并在安装时解压，ELF 装载段仍需兼容设备页大小。逐一检查 Assimp、SDL3_image、SDL3 和 C++ 运行库的实际文件。预编译库出现 4 KB 段时，应使用 16 KB 对齐重新生成对应库，并再次打包检查。

## 常见问题

- `Unsupported class file` 或 Gradle 启动失败时，核对 `JAVA_HOME` 与 `gradle --version`，使用 JDK 17 或已验证的 JDK 21。
- `SDL3_image` Prefab 找不到时，检查 AAR 完整性、LFS 下载和 SDK CMake 版本。SDL3 的 Java 桥接与 native 源码共同来自同一子模块版本。
- `libassimp.so` 缺失、ABI 不符或符号找不到时，核对 `mikanAssimpLibrary` 指向的文件、NDK ABI、头文件版本和库的依赖。
- `Required Android asset is missing` 时，核对 `project.json`、大小写、`resourceRoot` 和代码直接读取的文件。修改源码目录后检查 `codeRoot` 与 `game` 对应的 `games/<game>/*.cpp`。
- 更新安装报签名或版本冲突时，使用原签名并递增 `mikanVersionCode`。音效无声时检查 SDL 音频构建开关、静音状态和设备音频日志。

## 本云环境示例

本任务已准备了专用工具目录，可使用下列环境文件和 Assimp 路径。它们属于当前云工作区，在其他机器上采用前文的本机安装路径。

```sh
source /workspace/.mikan-android/env.sh
gradle -p android :app:assembleDebug \
  -PmikanProjectPath="$PWD/templates/pixel-hop-twins" \
  -PmikanSigningConfig=/private/game.signing.json \
  -PmikanAssimpLibrary=/workspace/.mikan-android/build-assimp-android/bin/libassimp.so \
  --offline --max-workers=2
```

该环境文件配置 JDK 21、Gradle 8.13、SDK 36、NDK r28c 及缓存目录。文档命令覆盖构建与检查流程，真机结果以对应设备的运行记录为准。

### Optional runtime data and model import

Standalone 2D packages no longer include `engine/fonts/simhei.ttf` or the editor's
`i18n/en-US.json` by default. Project bitmap fonts are independent. Default debug
text uses installed platform fonts (DirectWrite on Windows, Noto/Roboto on Android,
Noto/DejaVu on Linux). An explicitly requested font can still be selected through
`project.json` assets, e.g. `engine/fonts/simhei.ttf`, and loaded by its asset path.
The same applies to an explicitly needed engine language pack.

Assimp defaults to OFF for `runtimeProfile: "2d"` and ON for full/editor builds.
Declare `"nativeDependencies": {"assimp": true}` in the project to opt in, or
`false` to exclude model import in a full runtime. CMake overrides are
`-DMIKAN_ENABLE_ASSIMP=AUTO|ON|OFF`; Android Gradle overrides are
`-PmikanAssimp=true|false`. Disabling removes both importer linkage and the shared
library, including stale copies in `jniLibs`; model import calls then report an
unsupported-feature error rather than pretending to load. This switch disables
ModelLoader's mesh/animation import API, including its PMX import route. Retain
Assimp for projects using that API. It does not strip unrelated 3D engine code.

## 音频压缩

项目可配置 `audioCompression`，在资源进入 APK 前压缩长音乐和音效，详见
[音频压缩与打包](AUDIO_COMPRESSION.md)。启用后构建机需提供 Python 和
FFmpeg，游戏端复用内置解码器。


### 按显式资源清单裁剪可选 3D 引擎素材

对于已在 project.json 中列出全部游戏依赖的 full/3D 项目，可传入
`-PmikanIncludeOptional3DEngineAssets=false`，不再自动加入体积云、完整天空素材目录、
原型地形、MMD贴图和基础人物模型。固定启动依赖、着色器及项目显式引用仍正常收集。
缺省值为 true，保留旧项目行为；2D精简运行时原本就不包含这些额外目录。
这只裁剪资源收集，不禁用3D后端或改变运行时功能初始化。使用相应功能时仍应在 assets
中声明所需 engine/ 资源，并检查最终APK。

## 后台恢复与自定义 3D 特效

Android 返回前台可能更换原生 Surface，但 Vulkan device 和离屏图片通常仍然有效。
在 GPU 空闲后先释放引用旧交换链视图的 framebuffer，再替换 Surface/交换链。
内部渲染尺寸和阴影配置未变时保留模型、离屏目标和后处理链；尺寸改变时仍执行完整重建。
项目不要把返回前台当成重新载入场景，也不要重置玩法状态或重复创建音频。

自定义透明特效采样主场景深度时，descriptor 必须使用实际的
`VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL`，不能按普通颜色纹理声明布局。
上传缓冲和临时 framebuffer 按等待过 fence 的交换链帧槽复用；完整重建时清除 GPU
句柄和帧槽标记，CPU 特效数据保留到下一帧重新提交。

桌面诊断可设 `MIKAN_TEST_RECREATE_SURFACE=1`，在下一次窗口尺寸/交换链重建时
销毁并重新创建 Surface；`MIKAN_TEST_FULL_SWAPCHAIN_REBUILD=1` 则禁用保留离屏目标的
快捷路径。两者都只在显式设置环境变量时用于回归复现。主机回放不能替代真机的
Home 返回、锁屏解锁和连续切后台验收。
