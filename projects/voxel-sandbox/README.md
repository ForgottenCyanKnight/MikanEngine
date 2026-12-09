# 体素沙盒原型

在 MikanEngine 编辑器中打开 [project.json](project.json)，入口为 [体素山谷](scenes/main.json)。场景包含区块流式加载、方块编辑和水体。游戏模式下点击右上角「设置」或按 `F10` 打开图形面板，按 `F3` 切换性能诊断。

| 设置 | 档位 |
| --- | --- |
| 抗锯齿与超分 | 无 AA、FXAA、FSR 2、Arm NSS |
| 渲染比例 | 100%、75%、50%、33%。NSS 使用 Balanced 预设，33% 档先用 NSS 做 2 倍重建，再缩放到显示尺寸 |
| 区块视距 | 12、18、32 区块，默认 12 |
| 简约水面 | 默认关闭。开启后按菲涅尔权重混合基础水色和水底颜色，省去屏幕空间反射、折射偏移、焦散和水雾 |
| 物理模拟 | 游戏相机与实体方块碰撞，沿墙滑动 |
| 重力 | 开启时同时启用碰撞。WASD 水平移动，空格或触屏跳跃键起跳 |
| 性能面板 | CPU/GPU 分段耗时、超分耗时、输入与输出尺寸、区块和绘制统计 |

项目清单启用引擎的图形面板和位图字体路径。[光栅后处理链](postprocess_raster.json) 在水体合成之后、色调映射之前运行所选超分。设备或构建缺少超分能力时，对应按钮会置灰。

物理模拟和重力默认关闭。只启用物理模拟时仍可飞行，空格上升，Shift 下降。关闭物理模拟会同时关闭重力。

## 桌面运行

Windows 使用主仓库的 Release 构建，其中包含 FSR 2。更新源码后关闭运行中的编辑器，重编 `MikanEngine`，再用新生成的可执行文件打开此项目。[Windows 构建说明](../../README.md#windows-x64)

Linux 按引擎指南准备依赖和 LFS 素材，然后从仓库根目录执行下列命令。[Linux 构建说明](../../docs/LINUX.md)

```sh
git submodule update --init --depth 1 -- dependencies/FidelityFX-FSR2
cmake --preset linux-voxel
cmake --build --preset linux-voxel
out/build/linux-voxel/MikanEngine \
  --project "$PWD/projects/voxel-sandbox" --no-editor
```

去掉 `--no-editor` 可载入可编辑的场景。`linux-voxel` 会启用 FSR 2，通用的 `linux-runtime` 构建可通过 `-DMIKAN_ENABLE_PORTABLE_FSR2=ON` 启用。FSR 2 需要 Vulkan 1.1 和对应存储图像格式，设置页会显示检测结果。比较超分时选 50% 渲染比例，性能面板的 `FSR2` 行可确认实际执行。

### 桌面 Arm NSS 兼容层

Windows x64 和 Linux x86-64 可选用 Arm 官方 Vulkan 兼容层。先拉取固定的 NSS SDK，配置时加入 `-DMIKAN_ENABLE_ARM_NSS=ON`。本项目使用 Arm ML Emulation Layer v0.11.0。[官方兼容层下载](https://github.com/arm/ai-ml-emulation-layer-for-vulkan/releases/tag/release/v0.11.0)

Windows 在 Git Bash 运行 `bash tools/fetch_arm_nss.sh --windows`。解压官方 Windows x64 兼容层，在 Visual Studio Developer PowerShell 中将 `$layers` 指向解压后的 `bin` 目录，再配置并构建 `x64-release`。构建会把兼容层复制到可执行文件旁，直接启动时引擎会在缺少 Arm 原生扩展的设备上按 Graph、Tensor 顺序启用它们。

```powershell
$layers = (Resolve-Path 'path/to/Windows_AMD64/bin').Path
cmake --preset x64-release -DMIKAN_ENABLE_ARM_NSS=ON "-DMIKAN_ARM_NSS_LAYER_DIR=$layers"
cmake --build --preset x64-release --target MikanEngine
.\out\build\x64-Release\MikanEngine.exe --project "$PWD/projects/voxel-sandbox" --no-editor
```

Linux 运行 `bash tools/fetch_arm_nss.sh`，再执行 `cmake --preset linux-voxel -DMIKAN_ENABLE_ARM_NSS=ON` 和 `cmake --build --preset linux-voxel`。启动前将 `VK_ADD_LAYER_PATH` 指向兼容层的 `share/vulkan/explicit_layer.d`，将兼容层的 `lib` 加入 `LD_LIBRARY_PATH`。旧 Vulkan Loader 可用 `VK_LAYER_PATH` 指向同一清单目录。设置页显示 `NSS Emulated FP16` 或 `NSS Emulated FP32` 时，兼容路径已启用。该路径仍需要 Vulkan 1.3、相应的存储和着色器能力。

## Android

项目清单选择体素运行配置、精简资源和加密包。普通项目路径入口 `-PmikanProjectPath=../projects/voxel-sandbox` 会启用这些配置，也可使用原来的 `-PmikanVoxelPrototype=true`。先准备 FSR 2 子模块、固定版本 Arm SDK、引擎着色器、资源密钥和签名配置。[Android 环境与 NSS 指南](../../docs/ANDROID.md#体素沙盒-nss) · [签名与完整性](../../docs/ANDROID_INTEGRITY.md)

ARM64 设备缺少 `VK_ARM_tensors` 或 `VK_ARM_data_graph` 时，可随 APK 提供 Arm ML 兼容层。构建兼容层后向 Gradle 传入 `-PmikanNssEmulationDir=../out/arm-nss-emulation/android`。设置页会区分原生、兼容 FP16 和兼容 FP32。此 NSS 配置使用 Android 13 和 Vulkan 1.3 作为最低要求。

HarmonyOS 的场景与 HAP 构建见 [HarmonyOS 工程](../../openharmony/README.md)。
