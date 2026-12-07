# 体素沙盒原型

在 MikanEngine 编辑器中打开 [project.json](project.json)，入口为 [体素山谷](scenes/main.json)。场景包含区块流式加载、方块编辑和水体。游戏模式下点击右上角「设置」或按 `F10` 打开图形面板，按 `F3` 切换性能诊断。

| 设置 | 档位 |
| --- | --- |
| 抗锯齿与超分 | 无 AA、FXAA、FSR 2、Arm NSS |
| 渲染比例 | 100%、75%、50%、25%。NSS Balanced 使用 50% 输入 |
| 区块视距 | 12、18、32 区块，默认 12 |
| 锐化 | FSR 2 的 RCAS 独立开关 |
| 性能面板 | CPU/GPU 分段耗时、超分耗时、输入与输出尺寸、区块和绘制统计 |

项目清单启用引擎的图形面板和位图字体路径。[光栅后处理链](postprocess_raster.json) 在水体合成之后、色调映射之前运行所选超分。设备或构建缺少超分能力时，对应按钮会置灰。

## 桌面运行

Windows 使用主仓库的 Release 构建，其中包含 FSR 2。[Windows 构建说明](../../README.md#windows-x64)

Linux 按引擎指南准备依赖和 LFS 素材，然后从仓库根目录执行下列命令。[Linux 构建说明](../../docs/LINUX.md)

```sh
git submodule update --init --depth 1 -- dependencies/FidelityFX-FSR2
cmake --preset linux-runtime \
  -DMIKAN_PROJECT_PATH="$PWD/projects/voxel-sandbox" \
  -DMIKAN_ENABLE_PORTABLE_FSR2=ON
cmake --build --preset linux-runtime
out/build/linux-runtime/MikanEngine \
  --project "$PWD/projects/voxel-sandbox" --no-editor
```

去掉 `--no-editor` 可载入可编辑的场景。Linux 桌面验证 FSR 2 使用 Vulkan 1.1 或更高版本以及支持所需存储图像格式的驱动。实验性的 Linux x86-64 原生 NSS 构建可在拉取 Arm SDK 后增加 `-DMIKAN_ENABLE_ARM_NSS=ON`，驱动还需支持所需的 Arm Vulkan 扩展。

## Android

项目清单选择体素运行配置、精简资源和加密包。普通项目路径入口 `-PmikanProjectPath=../projects/voxel-sandbox` 会启用这些配置，也可使用原来的 `-PmikanVoxelPrototype=true`。先准备 FSR 2 子模块、固定版本 Arm SDK、引擎着色器、资源密钥和签名配置。[Android 环境与 NSS 指南](../../docs/ANDROID.md#体素沙盒-nss) · [签名与完整性](../../docs/ANDROID_INTEGRITY.md)

ARM64 设备缺少 `VK_ARM_tensors` 或 `VK_ARM_data_graph` 时，可随 APK 提供 Arm ML 兼容层。构建兼容层后向 Gradle 传入 `-PmikanNssEmulationDir=../out/arm-nss-emulation/android`。设置页会区分原生、兼容 FP16 和兼容 FP32。此 NSS 配置使用 Android 13 和 Vulkan 1.3 作为最低要求。

HarmonyOS 的场景与 HAP 构建见 [HarmonyOS 工程](../../openharmony/README.md)。
