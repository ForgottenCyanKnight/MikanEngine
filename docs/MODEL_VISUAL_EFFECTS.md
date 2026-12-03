# 模型实例视觉效果

`ECS::MaterialComponent` 提供逐实体的标记色、世界坐标溶解和材质调试视图。同一个模型的多个角色可以使用不同参数，模型资产与原始材质不被修改，正常实例化、共享骨骼调色板和间接绘制仍可使用。

```cpp
ECS::MaterialComponent presentation;
presentation.overrideSurface = false; // 保留模型导入的纹理、PBR 因子与采样。
presentation.instanceMarker = {1, 0, 0, 1}; // RGB 红色，A 为替换强度。
presentation.dissolve = 0.0f;
coordinator.AddComponent(modelEntity, presentation);

// 游戏更新：进度由玩法管理；引擎不强制死亡时间或销毁实体。
auto& material = coordinator.GetComponent<ECS::MaterialComponent>(modelEntity);
material.dissolve = std::clamp(deathDissolveAge / dissolveDuration, 0.0f, 1.0f);
```

| 字段 | 默认值 | 含义 |
| --- | --- | --- |
| `overrideSurface` | `true` | 保持原有材质组件的覆盖行为；设为 false 可只添加实例效果并继承导入材质 |
| `instanceMarker` | `(0,0,0,0)` | RGB 标记色，A 为 `[0,1]` 的替换强度；在表面颜色进入光照前混合 |
| `dissolve` | `0` | `[0,1]` 的溶解进度；0 关闭，1 完全消失 |
| `debugView` | `0` | 0=PBR，1=基础颜色，2=世界法线，3=金属度／粗糙度／AO |

`overrideSurface=false` 不会将材质组件默认的粗糙度等数值覆盖到导入模型。已有材质组件只需修改视觉字段；将 `overrideSurface` 保留为 true 时，纹理与 PBR 参数仍按之前的规则工作。

溶解使用世界位置的平滑三维噪声，不跟随相机抖动。几何、深度预通道、点光源阴影与方向光 CSM 使用相同坐标、噪声和阈值，避免可见身体已经消失而深度或阴影仍保留完整轮廓。即使对象和相机不移动，进度变化也会更新缓存的 CSM。

火星边缘在延迟光照之后以线性 HDR 加法合成，颜色与强度独立于受光方向和材质自身的自发光。噪声、阈值与边缘参数改编自同作者 MikanEngine-ohos 的 `scene_model.frag`、`scene_shadow.frag`。8 位 G-buffer 使用预留颜色 alpha 区间传递边缘强度，约有 51 个强度级；不新增渲染附件，也不占用已有材质自发光通道。几何剔除仍使用完整 32 位进度。正常材质、薄片透射与既有自绘材质的标记区间保持独立。

材质诊断在法线贴图和 PBR 参数采样之后得到真实数据，并绕过光照；后续 tonemap 继续按项目配置处理。基础颜色诊断不包含自发光贴图。参数已接入场景序列化、RenderWorld 提取、内容哈希与属性面板。

实现复用 `ModelInstanceData::skinData.zw` 两个预留字，实例仍为 192 字节，间接绘制源记录仍为 224 字节。RGB 标记色以 8 位量化，强度为 6 位；0 和 1 等端点完全保留。间接实例数据以整数纹理视图读取，避免浮点纹理对特殊位模式的规范化破坏诊断状态。默认参数跳过噪声与火星计算。

该接口接入标准光栅模型的全部深度／阴影通道。专用 PMX 材质管线、项目自定义 shader 和硬件光线追踪材质需要使用相应后端的材质接口。受击闪屏等覆盖全屏的反馈仍属于 UI，不能用逐模型着色代替。

## 四附件内的 RGB 自发光配置

需要保留彩色 HDR 自发光、并使用 FXAA 等非时序抗锯齿的项目，可以显式设置 `GameGraphicsOverrides::rgbEmissionBuffer=true`。引擎在安全帧边界把第 4 个 G-buffer 附件从 RG16F 运动矢量切换为 RGBA16F 自发光，仍只使用移动 Vulkan 最低保证的 4 个颜色附件。默认 false 保持原有格式、运动向量与材质行为。

```cpp
GameGraphicsOverrides graphics;
graphics.rgbEmissionBuffer = true;
graphics.fxaa = true;
SetGameGraphicsOverrides(graphics);
```

项目延迟光照 pass 可以在配置的输入槽声明 `"source":"emission"`。模型在此附件输出 `vec4(linearRgbEmission,1)`，其他几何输出 A=0。光照 shader 读取 `sample.rgb * sample.a`，将其在光照后以线性 HDR 相加；曝光或额外的发光增益由光照管线决定。glTF 自发光纹理按原有模型的 gamma 编码进行解码，再乘导入的 RGB 因子和 `KHR_materials_emissive_strength`；不会预先折叠到基础颜色，也不会压成灰度标量。需要原工程 3 倍发光时，在项目光照 pass 中乘 3。

此配置会禁用 TAA 及显式读取 `gbuffer_motion` 的后处理 pass，因为该附件已经改作自发光用途；`emission` 和 `gbuffer_motion` 不能同时使用。`IsRgbEmissionBufferActive()` 返回实际附件格式状态，区别于尚在等待重建的请求值。配置增加该附件每像素 4 字节，不增加实例数据、模型绘制次数或着色器材质附件数。关闭时恢复默认运动向量配置。
