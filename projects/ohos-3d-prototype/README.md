# OHOS 3D Prototype 液态玻璃场景原型

参考同作者仓库 [MikanEngine-ohos](https://github.com/ForgottenCyanKnight/MikanEngine-ohos)，固定导入版本为 `26b899c040728b3ef3fc5af492f3d0b8d270b707`。项目使用 MikanEngine 的场景、模型、骨骼动画、Jolt 物理和自绘 UI 接口；参考仓库的 SDL/OHOS 平台层、SDK 和原生渲染器没有二次嵌入。原设置页的 HTML 实验入口已接到公共 `Platform::OpenBundledWebPage`，`assets/html/` 的 14 份页面、脚本及依赖作为项目资源打包，在 Android 中由系统 WebView 打开。主 3D 玩法、画面和 UI 继续使用 C++ / 原生 Vulkan。

在编辑器中打开本目录的 [项目清单](project.json)，入口为 `scenes/main.json`。播放场景即可进入液态玻璃主菜单和玩法。源码检出后的着色器、玩法模块和编辑器构建命令见 [在编辑器中打开](../../docs/OHOS_3D_PROTOTYPE.md#5-在编辑器中打开)。Android APK 构建与签名配置见 [示例构建说明](../../docs/OHOS_3D_PROTOTYPE.md)。

## 0.1.1：动态 UI 定位修复

修复窗口／画幅变化或菜单切换后玻璃背景与图标仍停在旧位置的问题。布局更新现在通过 `SceneECS::SetPosition` 通知增量 RenderWorld 刷新，文字、图形与命中布局保持一致，原始位置公式和玻璃效果不变。

项目的 `MikanOhosHudLayoutSnapshotTests` 使用真实 HUD 和连续复用的渲染快照，覆盖 1280×720、1280×856、2412×1084、菜单转玩法及稳定帧；在已选择本项目的桌面开发构建中构建此目标，再执行 `ctest --test-dir out/build/linux-runtime -R '^ohos_hud_layout_snapshot$' --output-on-failure`。旧实现能复现错位，新实现通过。这个检查不生成 Linux 游戏发行包。

## 场景与数据

布局来自参考仓库 `ohos-project/entry/src/main/resources/rawfile/scenes/`，入口是这里的 `main.json`，不是旧的 `application/scene/default_main.json`。转换保留原模型、世界位置、旋转、比例、地形高度图与玩法扩展数据。

| 场景 | 参考内容 | 原实体 / 转换实体 |
| --- | --- | --- |
| `main` | 中转大厅、五个可推动方块、三个传送入口 | 25 / 42 |
| `arena` | 四波战斗区域、四个敌人出生门 | 27 / 47 |
| `parkour` | 跑酷路线及检查点数据 | 92 / 107 |
| `physics_parkour` | 跑酷、移动平台、推箱压板、门、升降台及有界水面 | 95 / 125 |
| `workshop` | 独立物理机关测试区域 | 35 / 48 |
| `forest_test` | 高度图地形、树木、岩石、草和花 | 240 / 248 |
| `terrain_demo` | 独立地形组件样例 | 1 / 1 |

`scenes/` 是主引擎可编辑场景；`assets/source-scenes/*.source` 是逐字节保留的原 JSON 场景（使用 `.source` 扩展名，避免构建器将快照中的原始路径当成运行时依赖），游戏模块从中读取传送、检查点、战斗和机关参数。`assets/scene-index.json` 记录原实体 ID 与转换后名称。名称采用 `原名 [原ID]`，避免参考场景中的同名装饰物造成查找歧义。转换场景通过 `uiDocuments` 挂载 `ui/hud.ui.json`。

表中额外实体主要是独立的静态碰撞体，并非扩充后的关卡内容。七个区域的数据导入已经完成；这份说明不把数据转换通过等同于七个区域全部玩法、画面和 Android 真机行为均已验收。运行模块、构建及真机验证结果应以本次实际交付记录为准。

`PrototypeGeneratedScene` 补上参考 Vulkan 后端在 JSON 之外生成的内容：大厅四个旋转头盔，以及启用 `demoPropsEnabled` 时的旧地面和三盏固定彩色点光。模型使用原 glTF 与同一归一化矩阵，位置、颜色、强度和范围来自源定义。头盔前三项分别使用公共材质诊断模式 ALBEDO / WORLD NORMAL / MRA，第四项保留完整 PBR；`overrideSurface=false` 确保诊断模式沿用 glTF 原材质贴图。

## 模型坐标与碰撞约定

参考模型加载器会将模型包围盒重新居中，并按最大边长缩放到 2。主引擎保留 glTF 原始尺寸，因此导入器把这一步精确合并到渲染实体的 TRS，元数据保存在 `assets/model-normalization.json`。不补偿会让森林树木尺寸和地面高度明显错误。

角色的参考 `playerSpawn` 表示归一化后的**渲染中心**，角色脚底为 `playerSpawn.y - 0.96`。源胶囊半径 0.35、圆柱半高 0.59，总高 1.88。角色原始 GLB 的归一化比例为 `1.0285662717493873`，在脚底原点下的原始模型位移为 `[0, 0.019047303283409, -0.021234896326857]`；转换的完整矩阵、46 个动画片段、53 个关节及右手节点保存在 `assets/actor.json`。

源渲染器保留 `M_Joints` 关节间隙外壳，并将其紫色调试材质重映射为 `M_Main`。运行时 GLB 执行同一材质索引重映射，保留全部 primitive、节点、skin、动画采样和 BIN 数据。原始文件留在参考仓库，不在 APK 中再复制一份。

静态源碰撞按参考 `BuildStaticBoxColliders` 的规则另建无渲染实体，名称为 `原名 collision [原ID]`。原本的 AABB 先按旋转扩展后保持世界轴对齐；原本的 OBB 保留旋转。这样模型归一化或重新居中不会改变碰撞位置。可推动方块和运动机关仍由原根实体承载刚体，移动装饰的 `motionParent` 关系留给游戏模块同步。地形保持源 16 位高度图与坐标采样方向。

## 原版 UI 与交互

`ui/hud.ui.json` 保留 713 个独立的公共 CustomWidget 节点：512 个形状槽、128 个文字槽、4 个动作图标槽及 69 个交互节点（包括背景指针层）。它们按当前界面复用，不会同时显示 713 个控件。节点可由编辑器解析和查看；`PrototypeHud::SyncLayout` 按原生成器同步实际 drawable 的 `w`、`h` 与 `min(w,h)`，不加安全区偏移或参考分辨率缩放。只修改 JSON 中的初始坐标不会覆盖运行时的源布局公式；长期调整需同时修改对应生成器。

| 原界面 | 已接入的内容 |
| --- | --- |
| 主菜单 | 原标题、副标题、开始与设置；开始进入存档选择 |
| 存档管理 | 每页三项、日期标题、分页、新建、删除模式、不可恢复删除确认和取消；重试读取当前活动存档 |
| 游戏 HUD | 原浮动摇杆、攻击／跳跃／冲刺／蹲伏图标与轨道位置、近战／手枪／药水快捷栏、瞄准／射击／换弹、血条、敌人头顶血条、命中反馈和临时消息 |
| 设置 | 主菜单与局内两种返回路径，滚动面板，调试、灵敏度、泛光、渲染比例、透明度、阴影质量、液态玻璃、FXAA、线框及 HTML 实验入口；设置应用到实际输入／渲染状态 |
| 背包与成长 | 四个装备位、十五个物品格、装备／卸下、力量／防御／敏捷加点；药水通过原快捷栏使用 |
| 商店 | 原五类商品、价格、金币判断、购买与背包容量反馈规则 |
| 区域反馈 | 地形高度缓存与物体足迹小地图、传送门提示、跑酷检查点／计时／摔落、竞技场波次、机关指引、保存／宝箱上下文按钮 |
| 死亡与加载 | 原死亡重试／菜单；Vulkan 源加载标签在 `.44h`、进度条在 `.56h`，进度限制在 `[0,1]`，沿用先前场景与 UI 设置 |

`ui_source/` 中的 settings、inventory、shop 绘制模板保留原函数体；菜单、存档、成长及小地图将源成员变量改为显式参数。可见形状和命中区域使用同一份源坐标函数，按源顺序绘制 overlay、图标和文字。原 SDF 图集和动作图标保留；中文文字使用源 64 px em 指标、45 px 居中高度及固定 2 px 阴影，不依赖 TTF。具体接口见 [UI 几何说明](games/ohos-3d-prototype/ui_source/README.md)。

液态玻璃使用公共 [DrawGlassRect 与玻璃 SDF 标题](../../docs/LIQUID_GLASS.md)，读取本视图实际的 3D 背景；保留源折射率、RGB 色散、磨砂和高光公式，开关及默认 80% 透明度与原设置相连。背景捕获位于主引擎最终 LDR 边界，源 Vulkan 与 GLES 的处理边界本来不同；相同布局和光学公式不构成跨后端逐像素一致的证明。角色溶解、实例标记和头盔材质诊断复用 [公共模型视觉效果](../../docs/MODEL_VISUAL_EFFECTS.md)。

## 源渲染通道

`postprocess/<area>.json` 选择项目专有的源渲染通道，`postprocess.json` 为大厅链入口。`source_lighting.frag` 直接读取原生 G-buffer、真实 CSM 深度数组与级联矩阵，以源 Lambert / GGX / Smith / Schlick、原 irradiance、GGX prefilter 和 BRDF LUT 计算光照；不从已有画面颜色反推阴影。转换的太阳参数采用源实际 shader 的方向 `normalize(.45,1,.55)`、暖色 `(1,.97,.92)` 和亮度 3，原 JSON 快照仍保留旧序列化值。源 `scene_water.frag` 的世界射线重建、水下吸收、菲涅尔、传送门波纹、蓝色存档幕、固定发光球及七颗枪口粒子保留原公式。每个区域的传送门与检查点常量由原场景生成；编辑器和游戏视图用同一场景选择参数。

`WaterNormalMip.bin` 的九级 RGBA8 梯度逐字节写入无损图集，项目 shader 重现 Repeat、双线性和三线性采样，避免运行时重新生成非周期 mip。第四个 MRT 附件存放 `RG16F` 运动向量。源照明用基础色与材质附件的标量自发光合成，沿用倍率 3，诊断材质与消融边缘保留其原生标签。

设置中的「FSR 2」可按渲染比例重建线性 HDR 场景，随后进行泛光和色调映射，UI 仍按输出分辨率绘制。开启时由 FSR 2 提供时域抗锯齿，关闭后恢复 FXAA 设置。FSR 2 默认关闭，设备满足 Vulkan 1.1 和所需存储图像能力时可开启。

HDR 后处理保留源阈值 1 / 软膝 .5、六级 downsample、五级 upsample，最终使用源 AgX（曝光 1.3、bloom 强度 .1）、抖动与 FXAA。AgX / bloom 合成只执行一次，独立 FXAA 读取缓存的 LDR 结果；两者遵从运行时独立开关。项目显式替代引擎基础光照，移动端中间后处理跟随渲染比例，最终输出与 UI 保持屏幕尺寸。

`assets/skybox/ibl/source-ibl.json` 索引离线烘焙的线性 RGBA16F irradiance 和 GGX prefilter：32² 六面 irradiance 使用源 .05 步长的 4032 个样本；128² 六级 prefilter 使用源 64 个 Hammersley 样本，roughness 为 level/5。原六面 JPEG、原 BRDF LUT 及源 CPU 后备的立方体双线性采样约定保持可追溯；SH9 从已卷积 irradiance 直接投影，避免重复 Lambert 卷积。原生 CSM 的级联划分、边界混合与原独立单阴影图仍存在滤波差异；离线 IBL 使用源 GPU 样本及源 CPU 后备的立方体采样约定，未据此宣称与不同 GPU 浮点运算逐位相同。

## 重新导入

通常构建不需要重新导入。需要更新参考数据时，准备 Python 3、NumPy 和 Pillow，在主引擎仓库根目录按固定提交重新导入：

```sh
git clone https://github.com/ForgottenCyanKnight/MikanEngine-ohos.git out/references/mikanengine-ohos
git -C out/references/mikanengine-ohos checkout 26b899c040728b3ef3fc5af492f3d0b8d270b707
python3 projects/ohos-3d-prototype/tools/import_reference.py \
  --reference "$PWD/out/references/mikanengine-ohos" \
  --shader-compiler "$(command -v glslangValidator)"
```

导入器只选取七个场景实际引用的模型、外部 glTF 依赖、地形、音效、天空盒和 UI 资源；普通复制文件逐一核对 SHA-256。`assets/import-report.json` 记录参考提交、资源大小、源/运行时哈希与场景实体索引。它生成项目的源后处理链与区域 shader 常量，不覆盖游戏模块、项目清单或 UI 文档。PATH 中有 `glslangValidator` / `glslang` 时自动编译 Vulkan 1.0 SPIR-V，也可通过 `--shader-compiler` 显式指定。

默认交付 Android APK；Linux 宿主用于内部诊断与编辑器验证，不默认生成 Linux 发行包。

## 真机性能诊断

玩法中的“设置 → 调试面板”可显示 CPU 阶段、同步等待、异步 GPU 时间戳、实际渲染尺寸、UI 提交、资源打开／解密和交换链重建统计。返回同一相机位置静置约 5 秒后记录，再切换渲染比例对比；`RENDER WALL` 包含等待，不能当作纯 CPU 计算量。交互 GPU 采样为每 30 帧一次，保留最近结果并显示读回年龄，避免逐帧计时标记持续扰动移动端执行。完整字段说明与测量限制见[真机性能诊断](../../docs/OHOS_3D_PROTOTYPE.md#6-真机性能诊断)。关闭调试面板后停止采样；桌面开发可用 `MIKAN_OHOS_DIAGNOSTICS=1` 临时开启。

## 验证范围与当前边界

2026-12-02 的宿主检查包括六项原生基础 CTest（角色 motor、姿态交叉淡化、模型视觉参数、模型动画淡化、glTF skin 导入和移动 shader 合约）；独立的 UI 探针在 1280×720、2412×1084、720×1280 下核对源主菜单位置与命中，覆盖多指移动／视角／动作、取消、设置滚动、背包／成长／商店／存档入口，以及加载进度边界。IBL 六面／各级 mip 和原 BRDF 行序已通过 Vulkan GPU 读回逐字节检查，相关 shader 通过 Vulkan 1.0 SPIR-V 校验。

最终原生场景脚本 `original-prototype-end-to-end` 的 59 项检查全部通过，使用真实 Canvas 完成 21 次点击和 2 次滚动拖动，fallback 为 0，进程正常退出（code 0）。检查覆盖新建存档、背包／装备、成长页导航、单次开枪、在原保存点覆盖活动存档、真实设置开关、暂停恢复、竞技场倒计时／首波角色，以及物理跑酷掉落复位；不把这些检查扩展解释为四波全部通关或完整七检查点路线验收。本次云端记录为 `/workspace/ohos-validation/result-final.json`。

另一次 `editor=on` 的真实编辑器宿主 smoke 已加载项目和 `libEditor.so`，渲染 14 帧后正常退出，并在第 12 帧生成 1920×1040 截图；截图元数据为 `scene-and-game-ready`。记录见 `/workspace/ohos-editor-final.log`。这一检查确认项目能由编辑器宿主载入和绘制，未扩展为属性编辑、保存重开或所有编辑器交互的完整验收。

云端基线 APK 为 **74,921,618 字节（71.45 MiB）**，SHA-256 为 `8a6945f3ca4cff42d6ae67a7f559227c6018f48a1993e663efc404569370dbdd`。Release／CI 重新构建的校验值见其 `SHA256SUMS`，不要求与此基线逐字节相同。构建与静态包体检查不等同于 Android 真机验证；当前尚未完成 Android 真机验收，也不宣称 100% 像素或逐帧行为相同。源行为与当前宿主映射详见 [SOURCE_PARITY_AUDIT](games/ohos-3d-prototype/gameplay/SOURCE_PARITY_AUDIT.md)。

## 资源来源

详见 [licenses/REFERENCE_ASSETS.md](licenses/REFERENCE_ASSETS.md)。Pistol / Sword 保留原 CC0 通知和来源 JSON；EZ-Tree 保留代码与纹理来源通知；Chest 保留 Theo Kain 的 CC-BY-4.0 来源与署名。角色、DamagedHelmet、天空盒、音效及 UI 等按参考文件保留来源和哈希，参考树中未附单独许可的素材不被擅自统一标记为 SDL、CC0 或开放字体。这里只使用已有 SDF 位图，不包含 `simhei.ttf`。

示例的玩法、转换和渲染集成代码与资源来源分别保留说明；引擎源码的许可证不替代各份美术、字体或音频的实际许可。复制示例或再次分发时应一并保留 `licenses/`、来源元数据及素材内嵌的署名。
