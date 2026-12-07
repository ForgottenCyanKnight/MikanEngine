# OHOS 3D 原型示例

[示例源码](../projects/ohos-3d-prototype/README.md) · [Android 环境](ANDROID.md) · [签名与完整性](ANDROID_INTEGRITY.md) · [资源包](ASSET_PACKS.md) · [Linux 编辑器环境](LINUX.md)

`projects/ohos-3d-prototype` 将同作者 [MikanEngine-ohos](https://github.com/ForgottenCyanKnight/MikanEngine-ohos) 的原型接入主引擎。参考提交为 `26b899c040728b3ef3fc5af492f3d0b8d270b707`。示例包含七个转换场景、原版坐标公式与中文 SDF UI、液态玻璃、角色与武器动画、竞技场战斗、跑酷机关、商店、背包和多存档。

主玩法和 UI 使用 C++ / Vulkan；原设置中的 HTML 实验入口单独调用 Android 系统 WebView。示例不要求安装 OHOS SDK，也不会再嵌入一套上游平台循环。构建与交付默认仅生成 Android APK；Linux 编辑器可作为开发工具使用，无需先生成 Linux 游戏发行目录或压缩包。

## 1. 准备源码与依赖

以下命令从 MikanEngine 仓库根目录执行，采用 Bash。先按 [Android 环境](ANDROID.md) 准备 JDK 17+、Android SDK 36、NDK `28.2.13676358`、CMake `3.22.1`、Git LFS、主机 CMake 和 `glslangValidator`。使用其他平台时设置各自的本机工具路径，不引用云端工作区中的 SDK 或私钥。

```sh
git lfs install --local
git lfs pull
git submodule update --init --depth 1 -- \
  dependencies/JoltPhysics dependencies/glm dependencies/box2d \
  dependencies/FastNoiseLite dependencies/SDL3 dependencies/SDL3_image \
  dependencies/vulkan dependencies/meshoptimizer dependencies/zlib

python3 -m venv out/ohos-build-venv
. out/ohos-build-venv/bin/activate
python3 -m pip install Pillow cryptography
```

Git LFS 下载必须得到实际文件，不能保留 `version https://git-lfs.github.com/spec/v1` 文本指针。本示例需要 Assimp：可使用仓库的 `android/app/libs/arm64-v8a/libassimp.so`，也可按 [Assimp 构建说明](ANDROID.md#assimp-动态库) 自行编译兼容 ARM64/API 24 的 6.0.4 动态库，并通过 `-PmikanAssimpLibrary=/absolute/path/libassimp.so` 指定。

项目目录已经包含转换后的模型、IBL、场景、UI、来源和 shader 源码。普通构建不需要再次运行 `tools/import_reference.py`；需要重新生成时，使用项目 README 的固定上游提交导入命令。Python NumPy 只在重新烘焙 IBL／导入参考资源时需要。

## 2. 编译引擎与项目 shader

SPIR-V 是生成物，不作为源资源提交。先生成主引擎 shader 清单和二进制，再编译项目的片元 shader；项目的 `.glsl` 文件是 include，不能当独立入口编译。

```sh
cmake -DGLSL_DIR="$PWD/engine/shaders/glsl" \
  -DSPV_DIR="$PWD/engine/shaders/spv" \
  -DGLSLANG_VALIDATOR="$(command -v glslangValidator)" \
  -P cmake/CompileShaders.cmake

ohos_project="$PWD/projects/ohos-3d-prototype"
mkdir -p "$ohos_project/shaders/spv"
for shader in "$ohos_project"/shaders/glsl/*.frag; do
  glslangValidator -V --target-env vulkan1.0 \
    -I"$ohos_project/shaders/glsl" "$shader" \
    -o "$ohos_project/shaders/spv/$(basename "$shader").spv"
done
```

项目 shader 目标为 Vulkan 1.0 / SPIR-V 1.0。引擎共享配方同时生成其他可选后端的 shader；它们的存在不表示本原型开启光追或要求 Vulkan 1.2。Android 最低声明为 Vulkan 1.0.3，实际设备还必须支持本原型使用的颜色附件／深度采样与交换链，不能只依据 Android 系统版本判断可运行。

## 3. 本地注入签名与加密配置

示例的 `project.json` 启用 `assetPack.enabled=true` 和 `encrypted=true`。每位构建者使用自己的资源密钥与签名身份；仓库不提供发布私钥、密码或已有 APK 的资源密钥。

首次构建生成密钥；后续增量构建保留同一文件，避免无必要地更换原生密钥策略：

```sh
python3 tools/asset_pack.py keygen --key-file out/asset-pack.key
```

`out/` 被 Git 忽略。资源写入器和原生编译读取同一 16 字节密钥，原生库嵌入读取策略。生成密钥本身不会构建任何安装包。更多格式说明见 [ASSET_PACKS](ASSET_PACKS.md)。

在源码和项目资源之外建立签名目录，例如 `$HOME/.config/mikan-ohos-example`，用 `keytool` 交互创建自己的 PKCS12 证书：

```sh
ohos_signing_dir="$HOME/.config/mikan-ohos-example"
mkdir -p "$ohos_signing_dir"
keytool -genkeypair -storetype PKCS12 \
  -keystore "$ohos_signing_dir/ohos-release.p12" \
  -alias ohos-example -keyalg RSA -keysize 2048 -validity 3650
```

在这个签名目录新建 `ohos.signing.json`。`storeFile` 相对于配置文件解析：

```json
{
  "storeFile": "ohos-release.p12",
  "keyAlias": "ohos-example",
  "storePasswordEnv": "MIKAN_SIGN_STORE_PASSWORD",
  "keyPasswordEnv": "MIKAN_SIGN_KEY_PASSWORD"
}
```

通过交互或 CI 密钥存储提供密码。以下 Bash 方式不会将密码写进命令历史：

```sh
read -r -s -p 'Keystore password: ' MIKAN_SIGN_STORE_PASSWORD
printf '\n'
read -r -s -p 'Key password: ' MIKAN_SIGN_KEY_PASSWORD
printf '\n'
export MIKAN_SIGN_STORE_PASSWORD MIKAN_SIGN_KEY_PASSWORD
```

PKCS12 常使用相同的库／私钥密码。配置文件、密钥和密码均不加入项目 `assets`、源码或 Release 附件。构建会先编入信任身份，再封装与签名最终 APK；不能在封装后换证书重签。自己重新构建的包通常不能覆盖安装已有不同证书的示例包；如需同时安装，可另设 `mikanApplicationIdSuffix`。具体行为与限制见 [ANDROID_INTEGRITY](ANDROID_INTEGRITY.md)。

## 4. 构建 Android APK

完成以上准备后，从仓库根目录执行：

```sh
bash android/gradlew -p android :app:assembleRelease \
  -PmikanProjectPath="$PWD/projects/ohos-3d-prototype" \
  -PmikanIncludeOptional3DEngineAssets=false \
  -PmikanSigningConfig="$ohos_signing_dir/ohos.signing.json" \
  -PmikanVersionName=0.1.1 -PmikanVersionCode=2 \
  --max-workers=2 --console=plain
```

安装包位于 `android/app/build/outputs/apk/release/app-release.apk`。该最终 artifact 已经过资源封装、完整性清单生成、zipalign 和签名，勿使用 `intermediates/` 中间包代替。

当前配置只构建 `arm64-v8a`，`minSdk=24`（Android 7.0），`targetSdk=34`。选定项目由 `mikanProjectPath` 决定，Gradle 将其 C++ 玩法编入 `libmikanengine.so`；运行资源按项目清单收集，编译缓存和 `games/` 源码不会作为松散玩法文件塞入 APK。`mikanIncludeOptional3DEngineAssets=false` 省去本示例不使用的引擎可选 3D 美术资源，保留基础 shader、UI 和项目自身资源。许可证和来源目录也在资源清单中。

首次构建允许联网下载 Wrapper 和 Maven 依赖，缓存完整后可追加 `--offline`。更新安装应保留签名证书并增加 `mikanVersionCode`；不同构建身份、加密随机盐、工具链和构建时间会影响 APK 字节与 SHA-256，不要求自行构建包与已发布 APK 的哈希完全相同。

原型的 FSR 2 由 `project.json` 中的 `nativeDependencies.fsr2` 启用。首次构建需执行 `git submodule update --init dependencies/FidelityFX-FSR2`，Android 构建使用 NDK 的 `glslc` 编译 Vulkan 着色器。Linux 开发宿主可配置 `-DMIKAN_ENABLE_PORTABLE_FSR2=ON` 验证该路径。APK 仍支持满足引擎基础要求的 Vulkan 1.0 设备，设备上的 FSR 2 开关会显示为不可用。

可检查最终 artifact 并安装：

```sh
ohos_apk="$PWD/android/app/build/outputs/apk/release/app-release.apk"
"$ANDROID_HOME/build-tools/35.0.0/apksigner" verify --print-certs "$ohos_apk"
"$ANDROID_HOME/build-tools/35.0.0/aapt" dump badging "$ohos_apk"
python3 tools/check_android_native_api.py --apk "$ohos_apk" \
  --ndk "$ANDROID_HOME/ndk/28.2.13676358" --api 24
adb install -r "$ohos_apk"
```

### GitHub Actions 手动构建

仓库提供 [OHOS 3D example Android APK](../.github/workflows/ohos-3d-android.yml) 工作流。在 GitHub 的 **Actions → OHOS 3D example Android APK → Run workflow** 中选择分支、版本名和递增版本号即可构建；完成后在该次运行的 Artifacts 下载 ARM64 APK、SHA256 和许可证。需要同时发布到 GitHub Release 时，勾选 `publish_release`；独立发布任务仅在此选项开启时取得发布权限，上传并核对附件后才公开草稿，已有公开版本不会被覆盖。

工作流只构建 Android，自动生成引擎与项目 shader，并检查所有资源不是 LFS 指针。每次运行使用临时签名证书和资源密钥，完整性校验仍然开启；私钥不会上传。不同运行的包不能互相覆盖安装，需要保留更新链时应按上述本地步骤使用自己的稳定签名。首个公开 Android 示例 APK 见 [v0.1.0 Release](https://github.com/ForgottenCyanKnight/MikanEngine/releases/tag/ohos-3d-prototype-v0.1.0)。

## 5. 在编辑器中打开

### Linux

按 [Linux 环境](LINUX.md) 准备依赖。`MIKAN_PROJECT_PATH` 选择液态玻璃示例。构建 `MikanEngine` 时会一并构建编辑器、玩法模块、引擎着色器和项目着色器。

```sh
cmake --preset linux-runtime \
  -DMIKAN_PROJECT_PATH="$PWD/projects/ohos-3d-prototype" \
  -DMIKAN_AUTHORING_ASSETS=ON -DSDL_AUDIO=ON
cmake --build --preset linux-runtime --parallel 2
out/build/linux-runtime/MikanEngine \
  --project "$PWD/projects/ohos-3d-prototype"
```

在同一构建目录运行 HUD 布局检查。

```sh
cmake --build --preset linux-runtime --target MikanOhosHudLayoutSnapshotTests
ctest --test-dir out/build/linux-runtime -R '^ohos_hud_layout_snapshot$' --output-on-failure
```

### Windows

按 [Windows 构建说明](../README.md#windows-x64) 构建引擎和编辑器，然后在仓库根目录编译项目着色器及玩法模块。

```powershell
$project = Join-Path $PWD 'projects/ohos-3d-prototype'
cmake "-DGLSL_DIR=$project/shaders/glsl" "-DSPV_DIR=$project/shaders/spv" `
  "-DGLSLANG_VALIDATOR=$PWD/tools/glslang/bin/glslangValidator.exe" `
  -P cmake/CompileShaders.cmake
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\compile_games.ps1 -ProjectPath $project
.\out\build\x64-Release\MikanEngine.exe --project $project
```

`MIKAN_AUTHORING_ASSETS=ON` 让桌面开发宿主读取可编辑资源。编辑器中播放运行玩法，停止后回到编辑状态。`scenes/` 保存主引擎场景，`ui/hud.ui.json` 包含独立 CustomWidget 节点，玩法模块实现 `IEditorGameModule`。

UI 的位置由源布局函数按 drawable 宽高同步，图形和命中共享同一几何；要持久调整某个控件，应修改 `games/ohos-3d-prototype/ui_source/` 对应函数，而不是只拖动会被运行时覆盖的初始矩形。液态玻璃读取当前视图的真实背景。接口和限制分别见 [LIQUID_GLASS](LIQUID_GLASS.md)、[MODEL_VISUAL_EFFECTS](MODEL_VISUAL_EFFECTS.md) 与项目 README。

## 6. 真机性能诊断

进入玩法后，在设置中开启“调试面板”，返回同一相机位置静置约 5 秒，再分别记录 100% 和 25% 渲染比例的画面。此开关启用公共 `Core/RuntimeDiagnostics.h` 快照；关闭后停止采样，不持续写入日志或 CSV。桌面内部验证可用 `MIKAN_OHOS_DIAGNOSTICS=1` 临时开启，不需要生成 Linux 发行包。

- `CPU UPDATE`、`RENDER WALL`、`PRESENT` 是主线程阶段的墙钟耗时；`FENCE`、`ACQ` 单列同步等待。渲染墙钟时间包含等待，不能直接当作 CPU 计算量。逻辑、物理、世界更新、渲染快照和动画另列子项。
- `GPU FRAME`、几何、阴影、天空、引擎基础光照、项目光照、场景合成、泛光、最终调色、FXAA 及 UI 使用 GPU 时间戳。交互面板每 30 帧采样一次并保留最近结果，`AGE` 表示 CPU 收到该样本至今的时间，另有异步提交延迟；显式 `MIKAN_GPU_PROFILE` / CSV 仍逐帧采样。读回不等待 GPU；驱动未提供可用样本时显示 `--` 或 `PENDING / UNAVAILABLE`，不以 0 代替。
- `SIZE G / POST` 显示实际 G-buffer 与后处理工作尺寸。从 0.1.3 起，本示例的移动端中间后处理跟随渲染比例，最后输出与 UI 保持窗口尺寸。0.1.2 及之前后处理仍按窗口尺寸运行，降低几何分辨率无法缩小这部分负担。
- `UI DRAWS / VERTS / VISIT` 是上一帧 UI 提交／遍历统计；`REBUILD/S`、`IDLE/S` 和累计值区分稳定运行与反复重建；`IO OPEN/S / DECRYPT KB/S` 检查是否持续打开、解密资源。切换设置或场景后应等这些瞬态操作结束再记录。

这些测量存在父子嵌套和 CPU/GPU 异步关系，不应将全部行直接相加。诊断本身增加少量计时与文字绘制开销；应先用它定位，再关闭诊断复测优化结果。云端软件 Vulkan 只能验证采样与显示路径，不能代表 Android 真机性能。

### 项目延迟光照与分辨率声明

后处理 JSON 可显式设置 `nativeLighting:false`，表示项目的 shader 从 G-buffer 完整计算光照，省去随后会被覆盖的引擎基础光照 draw。几何、阴影、HDR 附件清理及布局转换仍保留；默认值为 `true`，不影响其他项目。该选项要求项目自己提供完整照明，不能用于仍依赖 `composite` 中原生光照或粒子颜色的链。

`workingResolution:"render"` 让移动端中间附件使用 GameRT 的尺寸和各 pass 的 `scale`，最终 pass 仍输出窗口尺寸。默认维持旧工作尺寸，现有项目需明确选择。本示例将 AgX / bloom 合成缓存为一次 LDR 输出，再由独立 FXAA 采样，避免每个邻域采样重做调色；游戏区域 shader 只携带该区域常量，编辑器动态区域选择使用按字段分支，避免大型局部常量数组。

## 7. 已记录的验收与边界

2026-12-03 云端构建基线 APK 为 **74,921,618 字节（71.45 MiB）**，SHA-256 为：

```text
8a6945f3ca4cff42d6ae67a7f559227c6018f48a1993e663efc404569370dbdd
```

该包 ARM64/API 24 原生依赖检查、APK v2/v3 签名、完整性签名与 18 项载荷哈希通过；329 个资源索引、1269 个 AES-GCM 块认证通过。包内包含原型所需玻璃与 AO 路径、源资源和 14 个离线 HTML 文件。GitHub Actions 使用独立构建身份和随机资源盐，Release／CI 包的大小及哈希以该次产物的 `SHA256SUMS` 为准。

宿主端的 59 项运行检查全部通过，21 次真实 Canvas 点击、2 次滚动拖动、无 fallback；覆盖菜单／新建存档、装备、成长页、单次射击、原点位存档、设置应用、暂停、竞技场传送／首波敌人、跑酷掉落复位。六项基础 CTest、三种画幅的 UI 探针以及 IBL／BRDF GPU 读回通过。真实编辑器宿主已载入并渲染 14 帧后正常退出。

这些结果不代表四波战斗全通关、完整七检查点路线、全部编辑器保存重开操作或所有 Android 设备均已验收。Android 真机的画面、触摸、WebView 返回、后台恢复、热与性能仍需分别安装验证。源 CSM／玻璃的管线边界与主引擎存在已说明的区别，不宣称跨后端 100% 像素或逐帧一致。具体来源行为及当前宿主映射见 [SOURCE_PARITY_AUDIT](../projects/ohos-3d-prototype/games/ohos-3d-prototype/gameplay/SOURCE_PARITY_AUDIT.md)。

## 8. 素材与许可证

项目的 [REFERENCE_ASSETS](../projects/ohos-3d-prototype/licenses/REFERENCE_ASSETS.md) 与 `licenses/` 保留源代码、模型、纹理和音效的实际来源与许可证副本。固定参考提交和导入哈希保存在 `assets/import-report.json`；转换后的源场景快照使用 `.source` 扩展名，以免构建依赖扫描器将快照内的旧路径当成运行资源。

Pistol／Sword 的 CC0、EZ-Tree 的许可证与纹理来源、Chest 的 Theo Kain / CC-BY-4.0 署名分别保留。不能把参考仓库的 SDL/Zlib 根许可证视作全部媒体素材的统一授权。已有中文 SDF 位图随 UI 使用，示例不包含或要求打包 `simhei.ttf`。复制示例时应保留这些来源文件；引擎代码许可证不替代第三方素材的实际条款。
