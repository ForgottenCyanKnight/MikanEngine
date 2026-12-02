# 作者材质、第二套 UV 与世界特效

完整 3D 光栅路径支持显式选择的旧式 unlit 材质适配，以及项目自己的透明世界几何着色器。常规 PBR 材质保持原行为；新增接口不为其他游戏自动加载纹理或创建特效。

## 第二套 UV

模型顶点保留 `LightmapUV`，glTF `TEXCOORD_1` 经过与主 UV 一致的垂直坐标转换。压缩 Vertex 从 32B 扩展为 36B，前32字节字段偏移不变；直接绘制新增 location6，仍低于 Vulkan1.0 保证的16属性。CPU/GPU蒙皮、间接绘制和硬件光追顶点步长同步更新，第二UV不会被骨骼数据覆盖。导出器应将光照图的每实例ST烘焙到UV1，并共享重复的位置、法线及索引访问器。

## glTF 材质适配

可选扩展 `MIKAN_materials_rim_projection` 定义 `projectionTexture: {index: ...}` 和四个 vec4 `parameters`。材质信息由正常的 SDL/VFS 导入路径读取；参数进入既有64字节材质push，不扩大GPU最低要求。binding1在此材质档中承载第二纹理，而不是法线贴图。

这是明确选择的兼容档，不是通用材质图系统，也不自动适配任意Unity shader。现有档包括：

- Rim + 投影贴图：保留顶点计算的rim权重、水深衰减、逐材质光色、滚动坐标和反向接收面。参数行分别为 `[scaleX,scaleY,speed,time]`、`[lightRGB,mode]`、`[rimRGB,rimSize]`、`[tintRGB,rimIntensity]`；mode=-1/-5为普通/反向接收面。
- 烘焙光照 + 世界X正弦调制：mode=-3/-4，UV1采样第二纹理、按2×RGB解码，并使用顶点世界位置与时间调制。该档保留兼容公式，不能用于声称物理光学焦散。

`SetMaterialEffectTime(seconds)`由模拟更新一次，支持暂停和多视口；材质自身的原始clip投影可以保留。若项目明确要求世界锚定，可选择`SetProjectedMaterialWorldAnchored(true)`，不应把这个视觉变更描述成原shader的逐像素移植。间接与直接绘制的批次键都包含完整材质参数。

unlit档用G-buffer颜色alpha=0.25标记，由合成器跳过PBR灯光和IBL；后续颜色管理仍由项目后处理链控制。该兼容档目前用于光栅路径，未承诺硬件光追材质等价。

## 项目世界几何

`WorldEffectRenderer::Submit(owner, batches)`提交项目拥有的三角形快照。每包包含世界/局部顶点、UV、颜色、附加坐标、模型矩阵、四个vec4参数、两张纹理和顶点/片元SPIR-V路径，支持普通透明与预乘/加法混合。`project:`路径显式解析到项目资源，不会猜测引擎内置shader名称。

适合水面网格、光柱、贴图粒子等。资源在首次实际绘制时创建；帧和视口使用独立的上传空间和descriptor，不在同一命令缓冲中覆盖前一相机的数据。项目停止调用`Remove(owner)`；交换链GPU清理由引擎负责。

`PostProcessChain::SetPassOverlayHook`提供当前相机、深度、目标视图和尺寸，可在指定中间pass之后绘制。`RenderToTexture`要求RGBA16F中间目标，用LOAD保留现有HDR颜色，采样不透明深度裁剪，返回SHADER_READ布局。这样NoFog特效可在雾之后、tonemap之前合成；否则深度雾可能把没有不透明背景的特效像素覆盖成天空/雾色。常规HDR透明绘制也可调用`Render`使用原生深度附件。

公共引擎不包含第三方游戏的水面、光柱和粒子纹理，具体shader与发射器数据由项目持有。
