# 自绘 UI 的液态玻璃材质

`Renderer2D::DrawGlassRect` 为 Canvas 自绘控件提供真实场景背景折射、RGB 色散、中心磨砂与边缘高光。光学算法改编自同作者 [MikanEngine-ohos 的 scene_overlay.frag](https://github.com/ForgottenCyanKnight/mikanengine-ohos/blob/main/ohos-project/entry/src/main/cpp/application/shaders/scene_overlay.frag)，保留其折射率 `1.42 / 1.52 / 1.66`、SDF 曲面法线、7 次背景采样和高光参数。

```cpp
#include "UI/LiquidGlass.h"

// 项目加载时显式开启；其他游戏不会默认捕获背景。
Renderer2D::GetInstance().SetBackdropEnabled(true);

// 自绘控件回调中，位置和尺寸使用当前控件的局部像素坐标。
UI::LiquidGlassStyle glass;
glass.radius = 12.0f;
glass.tint = {.12f, .22f, .32f, .80f};
UI::DrawLiquidGlass(context.renderer, {0, 0}, context.size, glass, 100);
// 等价于 context.renderer.DrawGlassRect({0,0},context.size,12,tint,100)。

// 项目退出时停用；在途 GPU 资源由渲染器统一安全清理。
Renderer2D::GetInstance().SetBackdropEnabled(false);
```

矩形支持现有 DrawState 的位移、旋转、缩放、透明度与裁剪。圆角半径跟随尺寸缩放，光学计算使用投影后的实际目标像素。文字、图标与背景的整体透明度由项目控制；可以使用公共 `PushTransform(..., opacity)` 让一组控件统一淡入淡出。玻璃关闭时仍绘制普通圆角着色面。与源实现一致，半径小于 3 像素、半尺寸小于 16 像素的细条不进行透镜折射。

`SHADER_MODE_GLASS_SDF` 支持相同来源的玻璃标题效果。将已有字形 `Quad2D` 的 `shaderMode` 设为该模式，并使用负的 `screenPxRange`；字体纹理和 UV 与普通 SDF/MSDF 字形一致。梯度决定字形曲面法线，折射厚度为 11 像素。背景不可用时自动使用正常字体着色，其他文字可继续使用 `SHADER_MODE_SDF`。

`UIBackdrop2D` 在本视图最终 3D 后处理完成、Canvas 和 UI 绘制开始前复制颜色。外框、内板和上面的按钮始终折射同一张无 UI 的背景，避免把前一个控件当作场景折射。当前接口读取已经 tonemap 的最终 LDR，等价于原工程 GLES 的背景边界；不会再次叠加泛光或再次执行 AgX。原 Vulkan 的 HDR scene / bloom 合成由项目现有的 3D 后处理链完成。

捕获按交换链安全帧槽和视图区分，编辑器 SceneView、GameView 以及独立运行的 swapchain 使用各自的当前帧图像。尺寸变化仅替换已经退休的当前帧资源。关闭功能不会立即销毁可能仍在被 GPU 使用的纹理；`Renderer2D::Cleanup()` 在设备安全的清理点统一释放。

默认关闭时没有背景图像分配和复制，也不会创建玻璃着色管线。开启后，每个实际使用视图最多保留 3 张背景图，每张占用该视图尺寸对应的一份颜色图；例如 1280×720 RGBA8 的 3 帧约为 10.5 MiB，未计驱动对齐。玻璃 shader 按需创建，单面板使用 7 次颜色采样。普通精灵顶点格式保持不变。

所有新增 shader 编译为 Vulkan 1.0 / SPIR-V 1.0，推送常量共 112 字节，小于 Vulkan 最低保证的 128 字节。swapchain 捕获要求 surface 支持 `TRANSFER_SRC`；引擎创建交换链时已按能力申请，运行时再次检查，不支持时保留普通控件。纯 2D 清屏 UI 路径不会把未生成的 3D 帧当背景；当前捕获针对最终 3D 场景。

源文件为 `UIBackdrop2D.cpp`、`Renderer2D.cpp`、`ui2d_glass.frag` 和 `ui2d_glass_sdf.frag`。桌面与 Android 使用相同实现；着色器通过现有递归构建规则自动编译。接口可在编辑器自绘控件中使用，不需要把控件绘制逻辑放入纯游戏宿主。
