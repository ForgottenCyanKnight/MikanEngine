# 公共自绘 UI 接口

项目可以只接管控件外观，由引擎复用 ECS 布局、UI 文档、可见性、裁剪、指针命中与捕获。
入口为 `include/UI/CustomWidget.h`、`include/UI/Canvas2D.h` 和 `include/Rendering/Renderer2D.h`。
无需将整个画布设为 `moduleRendering`，也无需维护第二套按钮矩形。

## 文档与编辑器

在普通 UI 节点上添加 `widget`。节点仍通过 sprite、button、text 或 slice9 定义布局尺寸：

```json
{
  "id": "purchase",
  "position": [24, 40],
  "sprite": {"width": 160, "height": 56, "layer": 10},
  "action": "shop.purchase",
  "widget": {
    "painter": "game.purchase",
    "clipSelf": true,
    "clipChildren": false,
    "raycastTarget": true
  }
}
```

`UiWidgetComponent` 会进入场景/UI 文档、RenderWorld 快照和播放状态恢复。
属性面板可编辑自绘类型、裁剪自身、裁剪子级及是否接收指针。控件 ID 可通过
`UI::GetUiDocumentNodeId(entity)` 查询，动作通过 `GetUiDocumentAction(entity)` 查询。
布局、文字和颜色保持可编辑；C++ 绘制实现及新增行为仍需编译。

`painter` 是注册类型名。未注册或注册类型未提供 draw 时，保留原生绘制；只提供 draw
时仍保留原生按钮输入。空 painter 的节点可作为原生/自绘控件共用的裁剪容器。
组件应挂在画布的子节点；UI 文档根画布只保存画布字段。

## 注册绘制与事件

```cpp
UI::CustomWidgetType type;
type.draw = [](const UI::WidgetDrawContext& c) {
    c.renderer.DrawRect({0, 0}, c.size,
        c.pressed ? glm::vec4(.2f,.5f,.3f,1) : glm::vec4(.3f,.7f,.4f,1), 10);
};
type.pointer = [](const UI::WidgetPointerEvent& e) {
    return UI::ButtonPointerBehavior(e); // 按下捕获，内部松开激活动作
};
auto token = UI::RegisterWidgetType("game.purchase", std::move(type));
// 在模块停止时：
// UI::UnregisterWidgetType(token);
```

注册后自动作用于匹配类型的节点，编辑器预览也使用相同回调。`visible(entity)` 控制节点
及子级的动态可见性；`inputEnabled(entity)` 控制节点及子树交互，不修改作者保存的属性。
回调在引擎 UI 调度线程执行，不应从其他线程修改注册表或 ECS。

保存 token，在模块停止时注销；同名注册会替换旧代并取消旧捕获，过期 token 不会注销新代。
引擎卸载项目动态库前统一清除回调，避免调用已卸载代码。

绘制坐标为控件局部目标像素，左上原点、Y 向下。引擎已安装控件原点及叶节点旋转；
`c.size` 为缩放后的像素尺寸。设计尺寸需乘 `referenceScale`。`c.position` 与 `c.clip`
为渲染目标的绝对像素坐标；不能再给局部几何加一次 `c.position`。
可以提交纹理、位图文字、四边形或三角形；它们使用同一 Renderer2D 路径。
`hovered`/`pressed` 可用于反馈，图层仍由绘制命令的 layer 决定。

回调结束或抛异常时，引擎恢复额外压入的变换/裁剪栈深度。回调仍应配对 Push/Pop，
不得弹出引擎建立的外层状态，也不得调用 BeginFrame/Flush。

## 指针与捕获

事件包含稳定的 `device/contact` 标识、目标 EntityHandle、Move/Down/Up/Cancel、
目标像素 position、局部像素 localPosition、size、clip、inside 和 captured。
鼠标与多指触摸共用此接口。命中与显示复用布局及祖先裁剪；被裁掉的部分不能点击。

返回 `WidgetEventResult{handled, capture, activate}`：

- handled：本事件已处理，`UpdatePointer` 返回消费结果。
- capture：在 Down 时捕获该指针，之后移动出控件仍收到 Move/Up。
- activate：发送节点的 UI action 并执行已有原生 onClick，一次事件只触发一次。

`ButtonPointerBehavior(e, true)` 可改为按下激活。拖动控件通常在 Down 返回
`{true,true,false}`，Move 更新状态，Up/Cancel 清理临时状态。
正常松开收到 Up 并释放捕获；取消、控件销毁、隐藏、禁用输入、类型替换/注销会发送 Cancel 并释放捕获。
不同指针可同时捕获不同控件。`Canvas2D::IsPointerCaptured`、`WasPointerConsumed`
可供玩法协调输入；控件内部通常无需再次读取原始 SDL 指针。
自绘 raycastTarget 会遮挡下层命中；装饰节点应设为 false。

## 公共矩形裁剪

```cpp
auto& r = Renderer2D::GetInstance();
r.PushClipRect({100, 80}, {240, 160}); // 渲染目标绝对像素，不随当前变换变化
// 绘制任意数量的精灵、文字、三角形
r.PopClipRect();
```

每次 Push 与当前区域相交；Pop 恢复父区域。空交集不提交几何。每条命令保存自己的
裁剪标识，Flush 排序/合批按区域拆批并设置 Vulkan scissor，裁剪切换同时保留同层的
提交顺序。全帧结束恢复完整目标区域，不依赖绘制回调执行时的即时 GPU 状态。
clipSelf 约束当前节点，clipChildren 约束后代；可与原生控件混用。
运行时设置面板也使用此接口，支持只显示一部分的滚动行。

当前是轴对齐矩形裁剪，旋转控件仍使用布局的轴对齐矩形，不是旋转/圆角模板遮罩。
本接口未补齐键盘焦点、IME、通用滚动容器或自动排版系统。

## 示例与验证

无素材可运行示例：`tests/fixtures/custom-ui/`。粉末项目已经逐控件接入，
不再通过整个画布的 moduleRendering 或私有按钮列表接管输入。

```sh
cmake --build out/build/linux-runtime --target \
  MikanCustomWidgetTests MikanClipStack2DTests MikanCustomUiFixture --parallel 4
out/build/linux-runtime/MikanCustomWidgetTests
out/build/linux-runtime/MikanClipStack2DTests
python3 tests/CustomUiPixelsTests.py /path/to/clips.png
```

像素测试截图需用自绘 fixture 运行宿主获得。测试覆盖嵌套裁剪、三角形、相同纹理跨
裁剪区域合批和回调状态恢复。输入测试覆盖多指捕获、外部松开、隐藏/销毁/注销取消、
动作只触发一次及保存重开。这里只构建内部诊断宿主，不生成 Linux 游戏发行包。
