# 无损 WebP 纹理烘焙

构建时可以将 PNG 编码为无损 WebP，仅在节省达到阈值且逐像素 RGBA 校验
一致时采用。源 PNG、场景引用和图集坐标保持不变。

```json
{
  "textureCompression": {
    "enabled": true,
    "format": "webp-lossless",
    "method": 4,
    "minSavingsBytes": 32
  }
}
```

`method` 是 0–6 的编码努力程度，不是画质；输出均为无损。可用
`platforms.android`、`platforms.linux`、`platforms.windows` 对上述字段分别覆盖。
例如 `"platforms": {"windows": {"enabled": false}}` 关闭 Windows 烘焙。
默认不启用，动画 PNG 保留原文件，不会转换成单帧。
16 位通道 PNG 也保留原文件，避免转换到 WebP 的 8 位通道后丢失精度。

构建主机需要带 WebP 支持的 Pillow：`python3 -m pip install Pillow`。
运行包静态链接 libwebp 1.6.0 的解码器，不包含 Python、编码器或独立 WebP
共享库。Android 保留现有 SDL_image，其 PNG/JPEG 等加载能力继续使用。

Linux 的 `MikanProject` 安装组件、Android 资源同步、Windows `publish.ps1`
在资源复制后、PAK 加密前运行 `tools/cook_textures.py`。缓存目录位于构建输出，
报告记录每张图片的源大小、结果大小、像素校验及是否采用；缓存命中也重新
核验像素。切换设置后应重新安装/同步资源，让复制步骤恢复原始 PNG。

为了让项目代码与加密索引中的逻辑路径保持一致，发布文件可能仍名为
`atlas.png`，其烘焙负载是标准 WebP。不是简单改扩展名：引擎统一通过
`Core::ImageIO::Load` 检查文件签名并选择实际解码器。自定义第三方代码应使用
此接口，不能假设 `.png` 路径必然包含 PNG 字节。

```cpp
#include "Core/ImageIO.h"
SDL_Surface* image = Core::ImageIO::Load(logicalPath.c_str());
// 检查 image，使用完成后 SDL_DestroySurface(image)。
```

读取先通过 AssetIO，包括加密 PAK 的认证检查。WebP 直接解码到最终 SDL
surface，保留透明像素的 RGB；错误、截断、动画 WebP 和超过 512 MiB 限制的
输入/展开图像会被拒绝。其他格式继续走 SDL_image。

这是文件体积压缩，解码后仍使用原来的 GPU 纹理格式。它不会自动降低显存
占用，也不保证比 PNG 解码更快。最终收益应按 APK/发布包实测，并计入新增
解码器代码；ASTC/ETC2 属于另一种 GPU 纹理压缩能力。

CPU 检查包含真实编码器与引擎解码器互操作、透明像素、PNG 回退、损坏输入、
动画拒绝、缓存、平台关闭、源目录保护，以及加密包中的烘焙图片读取：

```sh
cmake --build out/build/linux-cpu --target MikanImageIOTests
ctest --test-dir out/build/linux-cpu -R '^texture_compression$' --output-on-failure
```
