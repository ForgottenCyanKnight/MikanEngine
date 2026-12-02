# 轻量水面与贴图焦散

完整 3D 项目可以在自定义后处理链中组合 `postprocess/projected_caustics.frag.spv`、深度雾、`postprocess/water_surface_simple.frag.spv` 和 tonemap。两种新 shader 使用 Vulkan 1.0 和 128 字节 push block，不启动 SSR、体积云或物理焦散烘焙。

## 焦散

输入槽 0 是线性 HDR 场景色，1 是深度（Nearest），2 是 gbuffer1 世界八面体法线（Nearest），3 是项目自己的焦散贴图（Linear / Repeat）。焦散叠加应放在水下雾之前、tonemap 之前。

前三个参数 vec4 分别为：

- `[surfaceY, clipScaleX, clipScaleY, scrollSpeed]`：纹理投影使用未除以 w 的 clip.xy。
- `[red, green, blue, intensity]`：HDR 光照颜色和强度。
- `[timeSeconds, fadeDepth, 0, 0]`：时间与水深衰减范围。

只有位于水面以下、法线朝上的不透明几何会接收投影。这是可控的贴图效果，不是光线追踪计算的物理焦散；各模型需要不同参数时应选择材质级着色路径。公共引擎不携带第三方游戏的焦散素材。

## 水面

场景使用序列化 `water` / ECS `WaterComponent` 定义真实水平面。输入槽 0 是已完成水下雾的 HDR 颜色，1 是不透明深度，2 是 `watertarget`，3 是 `ibl` cubemap。水面目标保存覆盖掩码、相机视距和世界法线；位于水面前方的不透明物体不被覆盖。此 pass 提供轻量波纹法线、折射、菲涅耳反射及近岸高光。

参数 0 为 `[timeSeconds, underwaterFogDensity, surfaceY, 0]`，参数 1 为 `[waterTintR, waterTintG, waterTintB, 0]`。水下远处表面反射按视距衰减，避免合成阶段重新点亮已经雾化的远景。水面只修改显示，不自动改变自定义物理世界的浮力和出水行为。

## 动态参数

`PostProcessChain::SetPassParameter(passName, index, value)` 更新索引 0–2 的 vec4，下一次 Execute 直接使用，不重新构建目标或管线。索引 3–10 的静态 UBO 参数仍由 JSON 和 Build 管理。项目同时支持编辑器 Scene/Game 和独立运行时，应更新相应的链。

## 导入碰撞体和缓存

`PhysicsManager::RigidBodyInfo::shapeOffset` 和 `shapeOrientation` 定义形状相对刚体原点的局部变换；`position` / `rotation` 定义刚体世界姿态。默认局部变换为零/单位四元数，保持现有调用行为。胶囊的标准轴为 Y，导入其他轴的碰撞体应通过局部朝向转换，避免用世界旋转冒充局部轴向。

模型 TLAS 缓存加载后会检查完整叶子集合、当前子网格 AABB 和树结构；同一路径下重新导出模型后，过期缓存会自动重建。`MikanModelTlasValidationTests` 覆盖新增子网格、移动包围盒、重复叶子和循环子节点，防止场景扩充后错误剔除新几何。
