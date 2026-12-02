# 音频压缩与打包

Mikan 在构建时将原始音频转换为运行时资源，原始素材保持不变。Android
资源同步、Linux 项目安装打包以及 Windows 的 `tools/publish.ps1` 共用
[cook_audio.py](../tools/cook_audio.py)。现有项目默认关闭，按项目开启。

## 选择编码

| 设置 | 适用情况 | 取舍 |
| --- | --- | --- |
| `auto` | 推荐默认 | 至少 5 秒的音频用 Vorbis，短音效用 FLAC；已有 Ogg/MP3 避免再次有损编码 |
| `vorbis` | 长 BGM、环境音、对白 | 与 Unity 的 Vorbis 压缩采用相同编码算法；音质参数不与 Unity 的滑动条数值等价 |
| `flac` | 短音效、需要无损的整数 PCM | 无损压缩，压缩率取决于内容 |
| `adpcm` | 大量频繁触发的音效 | IMA ADPCM，解码简单，16 位 PCM 通常可缩到约四分之一；有损且可能存在块尾补齐 |
| `copy` | 精确循环素材、已压缩资源或保留原文件 | 原样打包 |

Vorbis、FLAC 和 IMA ADPCM/WAV 均由现有 miniaudio/stb_vorbis 解码，不新增
音频运行库。Opus 尚未接入；本功能不需要为编码而增加移动端解码依赖。

`auto` 不会为了压缩而降低采样率或合并声道。浮点或 32 位整数 PCM 的短
音效默认保留，避免转换到 FLAC 时发生量化。显式选择编码、采样率或声道
属于项目的音质选择。编码后文件没有更小则保留原文件。

## 项目配置

在 `project.json` 加入：

```json
{
  "audioCompression": {
    "enabled": true,
    "codec": "auto",
    "quality": 4,
    "musicThresholdSeconds": 5,
    "shortCodec": "flac",
    "sampleRate": 0,
    "channels": 0,
    "platforms": {
      "android": { "quality": 3 }
    },
    "overrides": [
      { "pattern": "assets/audio/important-loop.wav", "codec": "copy" },
      { "pattern": "assets/audio/impact*.wav", "codec": "adpcm" },
      { "pattern": "assets/voice/*", "codec": "vorbis", "channels": 1 }
    ]
  }
}
```

- `quality` 是 libvorbis 的 `-1..10` 音质，默认 `4`，采用可变码率。
- `sampleRate: 0` 保留原采样率；可显式指定 `8000..192000`。
- `channels: 0` 保留声道；`1` 单声道，`2` 立体声。
- `overrides` 的路径相对打包资源根，使用 `/`，后匹配的规则优先。
- `platforms` 支持 `android`、`linux`、`windows`；先应用平台设置，再应用文件规则。
- `copy` 不处理采样率、声道和音质；需要转换已有 Ogg/MP3 时请显式选 `vorbis`。

源素材的路径、场景 JSON 和玩法代码不用改名。打包资源以
`<原路径>.mkaudio` 保存标准编码数据，另附很小的 `.mkaudio.json` 时长元数据。
`AudioManager::LoadAudio/LoadMusic` 优先读取该资源。Vorbis 通过 VFS 流式
解码时无法直接报告总长度，元数据使 `GetPlaybackState` 仍能提供音乐时长。
这不是加密格式。

## 构建依赖

仅开启本功能的构建机器需要 Python 3.8+ 和带 `libvorbis` 编码器的 FFmpeg，
同时提供 `ffmpeg`、`ffprobe`。两者不会加入游戏安装包。

Linux 可安装 `python3 ffmpeg`；Windows 安装 Python 和 FFmpeg 并加入 PATH。
工具不在 PATH 时，可设置 `MIKAN_FFMPEG`、`MIKAN_FFPROBE` 为可执行文件路径。
Android/Windows 打包还支持 `MIKAN_PYTHON`；Android 也支持
`-PmikanPython=/path/to/python`。Linux 使用 CMake 找到的 Python。

开启压缩却缺少工具、配置错误或编码失败，会使打包失败，不会悄悄退回大体积
资源。所有待转换文件编码并检查通过后，才移除打包副本中的对应原文件。

## 平台入口与报告

| 平台 | 正常构建入口 | 压缩报告 |
| --- | --- | --- |
| Android | Gradle `assembleRelease`，资源同步阶段自动执行 | `android/app/build/reports/mikan-audio.json` |
| Linux | 配置 `MIKAN_PROJECT_PATH` 后 `cmake --install ... --component MikanProject` | 安装目录的 `audio-compression-report.json` |
| Windows | `tools/publish.ps1 -ProjectPath ...` | 发布目录的 `audio-compression-report.json` |

Android 对 `.mkaudio` 禁用 ZIP 二次压缩，便于音乐随机寻址和流式读取。
编码缓存位于构建目录，不进入安装包；缓存键包含源内容、压缩设置、编码器版本。
报告包含每个音频的编码、输入输出大小、时长、采样率、声道和缓存命中情况。

为自定义构建流程执行同一工具：

```sh
python3 tools/cook_audio.py \
  --manifest /path/to/source-project/project.json \
  --root /path/to/disposable-package-assets \
  --platform linux \
  --cache-dir /path/to/build/audio-cache \
  --report /path/to/build/audio-report.json
```

先将资源复制到独立打包目录。工具拒绝直接处理源项目及其父子目录。缓存也
必须在源项目和打包资源目录之外。反复执行自定义流程时，先清空打包目录再同步
原始资源。内置平台入口会清理上一轮生成的音频，关闭压缩后也能恢复原始资源。

压缩解决磁盘/包体占用，播放方式另外选择：长音乐用 `LoadMusic` 单声部流式
解码；短音效用 `LoadAudio` 的共享解码缓存及实例池。把长音乐通过
`LoadAudio` 全量解码仍可能占用很多 PCM 内存。

## 验证

安装 FFmpeg 后，CPU 验证会启用 `audio_compression` 测试：使用生成的音频
检查 Vorbis、FLAC、ADPCM、缓存及失败保护，再通过真实 AudioManager
验证桌面文件路径和 Android 式虚拟资源路径的流式循环与音效解码。

```sh
cmake --preset linux-cpu
cmake --build --preset linux-cpu --parallel 2
ctest --test-dir out/build/linux-cpu -R 'audio_compression|MikanAudio' --output-on-failure
```
