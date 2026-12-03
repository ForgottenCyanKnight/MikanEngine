# 构建与游戏移植文档

从内置 Pixel Hop Twins 示例开始验证本机环境，再使用相同流程构建自己的项目。下列指南中的命令默认在引擎仓库根目录执行；项目路径、工具链与输出目录应按实际环境替换。

## 推荐阅读顺序

| 文档 | 内容 |
| --- | --- |
| [Linux 构建、运行与打包](LINUX.md) | 依赖安装、桌面编辑器与独立游戏、Linux 分发目录、截图与玩法测试、CPU 验证及排错 |
| [Android 构建与 APK 打包](ANDROID.md) | SDK/NDK/JDK/Gradle、原生依赖、项目选择、资源收集、APK 生成、安装与包体检查 |
| [Android 签名与启动完整性](ANDROID_INTEGRITY.md) | 构建时固定签名、签署最终文件清单、Java/native 强制启动校验与测试 |
| [音频压缩与打包](AUDIO_COMPRESSION.md) | Vorbis/FLAC/ADPCM、逐资源与平台设置、编码缓存、流式播放及体积报告 |
| [资源包加密与性能对照](ASSET_PACKS.md) | AES-GCM 分块读取、索引认证、发布设置、篡改测试和启动/帧耗时对照 |
| [游戏移植指南](PORTING.md) | 来源与许可、项目结构、跨平台 C++、输入和时间步、2D 画面与 UI、按需加载、行为对照及验收 |
| [Pixel Hop Twins 示例说明](../templates/pixel-hop-twins/README.md) | 可直接构建的内置模板、操作方式、素材与许可证目录 |
| [OHOS 3D 原型示例构建](OHOS_3D_PROTOTYPE.md) | 原版液态玻璃 UI、七个场景、编辑器打开、Android 加密 APK 与手动 CI 构建 |
| [Angry Aliens 原生移植记录](ANGRY_ALIENS_PORT.md) | C++/Vulkan/Box2D 结构、Linux 与 Android 构建、资源优化、来源及分项验证状态 |
| [HD-2D Forest 移植记录](HD2D_PORT.md) | 团结/Unity 工程转换、透视精灵和深度绘制、Jolt、原始 UI、Linux/Android 首版及剩余差异 |
| [公共自绘 UI 接口](CUSTOM_UI.md) | 逐控件绘制、指针捕获、矩形裁剪、文档与生命周期 |
| [自绘 UI 液态玻璃](LIQUID_GLASS.md) | 实际场景背景捕获、折射／色散／磨砂、玻璃 SDF 标题、按需资源与平台边界 |
| [模型实例视觉效果](MODEL_VISUAL_EFFECTS.md) | 实例标记、世界溶解、材质诊断及移动端四附件内的 RGB 自发光 |
| [按需 2D 精灵照明](2D_LIGHTING.md) | 局部光场、受光精灵细分、加法捕获与反射输入 |
| [编辑器项目工作流](EDITOR_AUTHORING.md) | UI文档与属性编辑、预览/播放/停止、保存与重开、粉末项目接入范围 |
| [GPU 粉末沙盒](GPU_POWDER.md) | Vulkan 计算模拟、GPU 常驻格点粒子、触摸画笔、计时、Android 构建与验证边界 |

Linux 的 `MIKAN_PROJECT_PATH` 和 Android 的 `mikanProjectPath` 都要指向含 `project.json` 的项目目录。构建玩法、选择运行资源和安装分发包是不同步骤，具体命令见对应平台指南。

`project.json` 的 `runtimeProfile` 选择运行档，`assets[]` 声明项目资源与许可。Linux 与 Android 当前的项目资源收集方式有差异，不能仅凭编辑器运行成功判断打包完整。两端都应从独立产物检查画面、输入、声音、资源和许可文件。

## 现有渲染与资源专项记录

下列文档记录特定配置下的实现或验证，不代表所有平台和 GPU 都支持同样的功能。

| 主题 | 文档 |
| --- | --- |
| CPU Vulkan 渲染、Ray Query 与 NRD | [SOFTWARE_VULKAN](SOFTWARE_VULKAN.md)、[SOFTWARE_RAY_QUERY](SOFTWARE_RAY_QUERY.md)、[SOFTWARE_NRD](SOFTWARE_NRD.md) |
| 场景渲染与天空 | [KNIGHT_540P](KNIGHT_540P.md)、[SKY_RAY_QUERY](SKY_RAY_QUERY.md)、[SKY_DECODE_AUDIT](SKY_DECODE_AUDIT.md) |
| 体素导入、测试与规划 | [CXW_IMPORT](CXW_IMPORT.md)、[VOX_TESTING](VOX_TESTING.md)、[VOX_LOD](VOX_LOD.md)、[VOX_DAG_RT_PLAN](VOX_DAG_RT_PLAN.md) |
| 软件 DDA 与降噪掩码 | [SOFTWARE_DDA](SOFTWARE_DDA.md)、[NRD_SPECULAR_MASK](NRD_SPECULAR_MASK.md) |

需要核对当前实现时，以 [CMake presets](../CMakePresets.json)、[Linux 项目打包规则](../cmake/LinuxProject.cmake)、[Android 构建入口](../android/app/build.gradle) 和 [Android 资源收集器](../android/mikan_project_assets.gradle) 为准。

- [Angry Aliens 动画移植与验收](ANGRY_ALIENS_ANIMATIONS.md)

- [Angry Aliens 0.3.1-dev 修复记录](ANGRY_ALIENS_FIXES_0_3_1.md)

- [肉鸽基础模块](ROGUELIKE_CORE.md)：房间图、编组/波次、跨层选择、分帧准备和驻留策略。

- [无损 WebP 纹理烘焙](TEXTURE_COMPRESSION.md)：平台构建、统一图片读取、像素校验与加密资源包。

- [Android 空运行时体积](ANDROID_RUNTIME_SIZE.md)：Q90 开屏、标准空包和系统图标基线。

- [HDR 深度颜色雾](DEPTH_COLOR_FOG.md)：通用水下深度色阶、浸水射线距离与无泛光终端变体。

- [移动端 3D 管线兼容](MOBILE_3D_COMPATIBILITY.md)：模型参数缓冲、实例数据、最低设备限制和 SPIR-V 接口验证。

- [3D 角色控制与动画](3d_character_animation.md)：共享物理世界中的胶囊角色、台阶与相机碰撞，以及动画交叉淡化和骨骼子树叠加。

- [轻量水面、贴图焦散和碰撞体局部变换](PROJECTED_WATER.md)

- [作者材质、第二套 UV 与世界特效](AUTHORED_MATERIALS.md)
