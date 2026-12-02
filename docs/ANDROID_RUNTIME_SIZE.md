# Android Q90 开屏与空运行时体积（2026-11-30）

ARM64，测量时的标准 Release 构建，minSdk 26，SDL3 / Vulkan / WebP / AssetIO，保留 APK 签名与 16 KiB 对齐。当前默认最低版本已降为 API 24 / Vulkan 1.0，详见 [Android 构建与兼容性](ANDROID.md)；下列空运行时体积保留原测量口径。
本次测量的是当前统一移动运行库的空场景基线，不是经过彻底模块裁剪的理论最小值。

## 开屏替换

原生 Android 遮罩和引擎内 Vulkan 开屏现在都在打包时使用同一份 WebP Q90 编码，各为 51,820 字节（50.6 KiB）。
源 PNG 保持原样；Android APK 的 drawable 仅保留 .webp，PAK 中保留原逻辑路径 ui/mikan_engine_splash.png，但其负载为 WebP。
转换位于资源复制后、通用无损纹理烘焙及 PAK 加密之前；其他玩法图片仍走无损路径。
完整游戏沿用原应用 ID 与签名，版本号提高到 4 / splash-q90-1。

上一个 WebP 游戏 APK 为 21,439,974 字节，本次为 19,486,183 字节，减少 1,953,791 字节（9.11%）。

## 实测结果

| 构建 | APK 字节数 | 大小 |
|---|---:|---:|
| Q90 完整玩法包 | 19,486,183 | 18.583 MiB |
| 空场景／普通资源／Mikan 图标 | 7,514,226 | 7.166 MiB |
| 空场景／加密资源／Mikan 图标 | 7,509,479 | 7.162 MiB |
| 空场景／加密资源／系统图标 | 6,608,270 | 6.302 MiB |

普通与加密空包相差不足 5 KiB。加密包稍小来自 PAK 的组织/文本及着色器压缩、ZIP 条目和策略代码差异，不是 AES 会压缩数据。
标准 Mikan 图标在 APK 中占 903,530 字节；改用系统图标后，连同相关资源表变化，包体减少约 0.86 MiB。
完整游戏的图标保持原样，系统图标仅用于空包诊断。

## 系统图标空包的组成

| 部分 | APK 中实际占用 |
|---|---:|
| 统一原生运行库 | 4.638 MiB |
| SDL | 0.927 MiB |
| C++ 标准库 | 0.420 MiB |
| SDL_image | 0.127 MiB |
| 引擎资源包（含开屏和 UI 着色器） | 0.053 MiB |
| 安卓原生开屏 | 0.049 MiB |
| Java、清单、许可、签名及容器 | 0.087 MiB |

## 基线定义与核验

- 场景为 {"formatVersion":1,"game":"","entities":[]}，manifest 的 game 为空，runtimeFeatures 为空。
- APK 中仅含空场景、启动标记、运行时资源清单、四个 UI 着色器及引擎开屏；没有游戏图集、关卡、字体、音乐或音效。
- 实际原生链接命令没有玩法源码对象，空包导出符号没有 SoulKnight 类，未包含 Assimp SO、内置 TTF 或编辑器语言包。
- ARM64 APK 全部验签并检查 16 KiB 对齐，最终 DEX 保留 hideNativeSplash() 回调。
- 完整游戏的 15 张玩法图片仍逐像素无损；包内开屏经原生解码后与原生 drawable 的 Q90 图像逐字节一致。
- 源 PNG 未变；用于复用构建缓存的临时私有项目设置已恢复。公共复现夹具位于 tests/fixtures/runtime-baseline。
- Linux 的实际空场景运行日志显示 READY=true scene=ready game=none，并完成 60 帧正常退出。
- 当前无连接的 Android 实机；未以 Linux 的运行结果替代 Android 真机启动验收。

当前移动库还保留通用 3D/模型/体素等代码的导出符号（其运行时按能力开关初始化）。因此 6.30 MiB 是当前构建配置的实测底座，进一步编译级分模块、隐藏不需导出的符号及链接裁剪仍有空间。

## 复现构建

首次加密构建先按 docs/ASSET_PACKS.md 准备 out/asset-pack.key。不要覆盖已有密钥。
打包主机需要带 WebP 支持的 Pillow。引擎品牌 PNG 只在构建目录转换，配置与输出不写回源图片。

```sh
gradle -p android :app:assembleRelease \
  -PmikanProjectPath=../tests/fixtures/runtime-baseline \
  -PmikanSigningConfig=/private/game.signing.json \
  -PmikanApplicationIdSuffix=.runtimebaseline \
  -PmikanAppLabel=MikanRuntime \
  -PmikanAppIcon=@android:drawable/sym_def_app_icon
```

fixture 默认启用加密资源包。普通资源对照只将 assetPack.enabled 关闭，其他设置一致。
当前构建还包含启动完整性校验，使用构建前指定的证书；最终产物位于
`android/app/build/outputs/apk/release/`。本页体积数字保留此前测量口径。
这组 APK 使用单独应用 ID com.mikanengine.runtimebaseline，不覆盖测试游戏。空包用于测量、显示空场景，不含玩法。
