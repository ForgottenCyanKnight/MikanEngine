# 资源包加密与性能对照

资源构建后可以封装为 `resources.pak`。明文包和加密包使用同一套索引、
逻辑路径、压缩和 64 KiB 随机读取流程，方便分离容器与加密的性能影响。

## 构建设置

构建机需要 Python 3.8+；加密包的写入器另外需要 Python `cryptography`。
运行游戏不依赖 Python、FFmpeg 或 OpenSSL。引擎使用保留许可证的 Mbed TLS
3.6.4 AES-GCM/HKDF/SHA256 子集，以及已有 zlib 的解压实现。

```sh
python3 -m pip install cryptography
python3 tools/asset_pack.py keygen --key-file out/asset-pack.key
```

密钥是随机生成的 16 字节文件。不要提交 `out/asset-pack.key`，也不要放进
资源包或安装目录；CI 应从受控密钥存储提供同一文件。写入器与原生构建必须
使用同一个密钥。CMake 将它嵌入运行库，包本身只包含公开随机盐。

在选定项目的 `project.json` 配置：

```json
{
  "assetPack": {
    "enabled": true,
    "encrypted": true
  }
}
```

`encrypted: false` 生成性能对照用的明文包。未配置 `assetPack` 时继续使用
普通资源文件。音频先经过 [音频压缩](AUDIO_COMPRESSION.md)，JSON、文本、
SPIR-V 在有体积收益时先做 zlib 压缩，再加密；音频和图像保留现有编码。

只为 Android 启用时，可将同一配置放在 `android.assetPack`。Gradle 打包和
Android 原生构建均优先读这个配置，桌面仍使用顶层 `assetPack`。体素沙盒使用
`-PmikanVoxelPrototype=true` 选择精简资源清单，生成的场景和启动标记一并封入包。

开启后，Linux 的 `MikanProject` 安装组件、Android 资源同步和 Windows
项目发布会自动创建包，并移除打包目录中的对应资源副本。源项目不被删除。
Linux 包覆盖 `engine/` 和发布项目目录；Android 包覆盖所选 APK 资源。
许可证和依赖来源说明另行保留。报告不含密钥。

原生构建会根据所选项目嵌入“必须有包”和“必须加密”的策略。受保护构建应
从安装/发布目录运行，不能直接从没有包的源码目录启动。开发编辑器可配置关闭
`assetPack`，也可在独立桌面开发构建目录传入 `-DMIKAN_AUTHORING_ASSETS=ON`，
让编辑器读取散文件而不改动项目的发布清单。该选项默认关闭，移动端构建拒绝开启；
受保护发布使用独立构建目录。切换策略需要重新配置并链接运行库，运行时无法切换。

Android 对 `.pak` 禁用 ZIP 二次压缩。启用资源包时，最终 APK 重新生成后
再由 AGP 正常签名，避免增量 ZIP 的空洞里残留上一轮明文资源。检查包内容时，
既要检查 ZIP 中央目录，也要留意无索引的旧数据区域。

手机对照测试可给 Gradle 传入 `-PmikanApplicationIdSuffix=.benchplain` 与
`-PmikanAppLabel=MikanPlain`，加密版改用 `.benchaes` / `MikanAES`。
两版可同时安装，使用各自存档，也不会覆盖正式游戏。默认应用 ID 不变。

## 格式与认证

- AES-128-GCM，完整 128 位认证标签。
- 每个包使用新的 128 位随机盐，通过 HKDF-SHA256 派生包密钥。
- 索引用 nonce 0；资源块使用从 1 开始的不同 96 位 nonce。单包块数有限制，
  重建包不会复用同一派生密钥/nonce 组合。
- 包头、文件编号、块编号和长度参与认证，文件名和索引在加密包中也被加密。
- 先校验索引，再发布资源路径；每块先验证标签，成功后才交出明文。
- 拒绝错误密钥、认证失败、损坏边界、重复/越界路径及明文降级。
- 受保护根目录中的散文件不能覆盖索引中的资源，也不能补充未登记资源。

一个流通常只缓存一个解密块；没有一次性解密整个包。JSON 等小型压缩资源
在打开时解密、解压，随后照常解析；音乐保持可寻址的流式读取。解压文本有
大小上限，不能通过篡改未加密索引任意申请内存。

这是客户端资源保护：嵌入的密钥仍可能被逆向，运行中的资源也会成为明文。
可写存档和用户显示设置不属于这个资源包的完整性保护范围。

## 读取接口

```cpp
#include "Core/AssetIO.h"

size_t size = 0;
void* bytes = Core::AssetIO::LoadFile(logicalPath.c_str(), &size);
// 检查 bytes，使用数据，最后 SDL_free(bytes)。

SDL_IOStream* stream = Core::AssetIO::OpenFile(logicalPath.c_str(), "rb");
// SDL_ReadIO / SDL_SeekIO / SDL_GetIOSize / SDL_CloseIO。
```

统一读取层保留源资源的逻辑路径。场景、预制体、UI、PNG、着色器和音频的
相关读取入口已接入；对照项目的自定义 JSON 加载也已迁移。
自定义 `std::ifstream`、`fopen` 或第三方“按文件名加载”接口不会自动认识包内
文件，需要改用 `AssetIO`、SDL IO 或第三方的内存/回调读取接口。

## 验证与测量

`asset_pack` CPU 测试检查跨块读取、随机寻址、JSON/压缩文本、只读命名空间、
错误密钥、截断、索引/密文篡改及明文降级。Python AESGCM/HKDF 写入器与
原生 Mbed TLS 解码器互相验证，测试不包含游戏素材。

```sh
ctest --test-dir out/build/linux-cpu -R 'asset_pack|audio_compression' --output-on-failure
```

准备两个 Linux 安装目录后：

```sh
python3 tools/benchmark_asset_packs.py \
  --plain /path/to/plain-bundle --encrypted /path/to/encrypted-bundle \
  --output /path/to/results --runs 5 --frames 600 --warmup 60
```

脚本需要 Xvfb、Vulkan 和 Linux 的 CPU affinity/wait4 支持。可以用 `--env`
传入项目的固定种子和自动开始选项；`{run}`、`{mode}`、`{index}` 可用来创建
独立测试存档/输出。记录结果包括：

- 新进程启动到首次实际提交画面的耗时；单独预热两版的文件和着色器缓存。
- 交替运行，每轮跳过前 60 帧，记录实际帧耗时、P95/P99、更新耗时和 FPS。
- 每进程峰值 RSS、解密字节数、解密累计耗时与认证失败计数。
- 同帧截图，检查两版输出是否一致。

运行测量时应先完成所有构建，不同时运行编译器。软件 Vulkan 的结果只代表
该云端环境；不能据此宣称安卓实机具有相同启动时间或帧率。
