# 项目在编辑器内解析和运行

编辑器和独立游戏宿主加载同一个 project.json、场景、UI 文档和 C++ 游戏模块。
运行包能启动不等于编辑器工作流已验收；每个项目需要验证预览、播放、暂停、停止、保存和重开。

## GPU Powder Lab

入口为 `projects/gpu-powder-lab/project.json`，编辑器内保持“编辑器”模式，使用工具栏播放。
场景不再为空：

- `Powder Simulation` 实体挂载 `PowderSettings` 脚本，属性面板可修改初始场景（1空白/2山丘/3压力/4水池/5反应）、精度、画笔大小、模拟速度、微风及性能数据显示。
- `粉末工坊 · UI` 引用 `ui/powder.ui.json`，包含侧栏、模拟画布和四类面板，共72个UI实体（含根）。
- UI 节点的变换、尺寸、锚点、颜色、文字、字号、可见性与动作标识由编辑器管理。
- 绘制与触摸命中读取同一份实时 ECS 布局；并没有另存一套不可见的按钮坐标。
- 选中面板及其子节点时，编辑态自动预览相应面板；播放时由正常游戏状态控制。
- Ctrl+S/工具栏保存会同时保存关联 UI 文档与场景。播放中禁止用该入口保存运行态内容。
- F7 播放/暂停/继续，F8 停止；工具栏播放会聚焦游戏视图。
- 停止时恢复播放前内存快照，保留未保存的编辑，撤回运行时修改；兼容的GPU预览资源可复用。

可在游戏视图中使用现有 UI 位移/缩放手柄，或直接在属性面板输入位置和尺寸。
程序化图标、圆角绘制、模拟算法和按钮行为仍由 C++ 实现；此迁移不等于所有游戏逻辑已变为可视化节点。
新增带全新行为的控件仍需模块实现相应动作。公共绘制上下文提供叶节点旋转和局部坐标；复杂排版及新增行为仍由项目实现。

动态文案保存在UI节点中，例如 `{count} 颗粒`、`{speed}x` 和 `气流显示：{state}`；
模块只替换花括号中的运行态值。修改文案时保留需要动态变化的占位符。
项目使用离线位图字体；新增未烘焙的汉字后，需要运行项目 `tools/bake_font.py`，
构建机需安装 Noto Sans CJK。Android 包不因此携带 TTF/TTC。

## 公共设施

`Game::IEditorGameModule` 是可选能力接口，未改变 IGameModule 的既有虚表：

- `OnEditorUpdate(dt, playing, paused)`：显式区分编辑、播放和暂停，避免旧 OnAlwaysUpdate 在编辑态推进玩法。
- `RecordEditorPreview`：允许自定义 GPU 世界在场景视图预览；多视口每物理帧只推进一次模拟。
- `OnEditorStop`：工具栏停止前通知，供模块复用兼容的预览资源。项目切换和关闭仍走正常清理。

粉末项目使用 [公共自绘 UI 接口](CUSTOM_UI.md)：每个节点通过 UiWidgetComponent 注册绘制类型，
Canvas2D 统一调度布局、命中、多指捕获、祖先矩形裁剪及取消。面板可见性使用运行态谓词，
不覆盖作者保存的 visible 属性。私有按钮命中列表和整画布 OnRenderUI 已移除。

`Canvas2DComponent.moduleRendering` 保留为旧项目兼容入口，开启时绘制和命中由模块负责；
粉末项目现在设为 false，不再需要整画布接管。

明确声明 `runtimeProfile: "2d"` 的项目在编辑器视口中直接输出2D画面，
不执行默认的3D阴影、天空和云雾后处理。完整编辑器的启动资源尚未全部按需初始化，
不能将此优化描述成编辑器启动时完全不准备3D设施。

本次更新应将引擎与玩法插件一起重新编译，不能只替换引擎库后继续使用未经验证的旧插件二进制。
旧模块没有自动迁移到此接口，也没有逐一完成编辑器验收；需要逐个接入并验证各自的数据与生命周期。

## 构建与检查

编辑器验证只编译宿主和模块，不生成 Linux 游戏发行目录或压缩包：

```sh
cmake --build out/build/linux-runtime --target MikanEngine MikanUiDocumentAuthoringTests --parallel 4
out/build/linux-runtime/MikanEngine --project "$PWD/projects/gpu-powder-lab"
```

此构建目录须已通过 CMake 配置 `MIKAN_PROJECT_PATH` 为上述项目。更换模块需重新配置该值。
Linux 编辑器目前不支持 F5 自动编译/热重载游戏模块；修改 C++ 后需要通过 CMake 编译并重启。
布局、文案和参数的常规编辑无需修改 C++。

数据契约检查 `MikanUiDocumentAuthoringTests` 使用真实UI/场景代码验证嵌套布局、属性编辑、动作、
材质模式保存、重开、播放快照恢复和自定义画布输入归属，不初始化GPU。
粉末模块另有一个显式开启的端到端夹具：在临时项目副本上设置
`MIKAN_POWDER_EDITOR_SMOKE_REPORT=/absolute/path/report.json`，运行 `--headless-editor --frames 55`。
它会修改布局、发送Ctrl+S和F7/F8、检查暂停冻结和停止恢复。严禁对正式项目启用此写入夹具。
可复现的安全入口会自动创建临时副本：

```sh
python projects/gpu-powder-lab/tools/test_editor.py \
  --engine out/build/linux-runtime/MikanEngine --output /tmp/powder-editor-test
```

主机诊断使用软件Vulkan，不能据其帧率宣称Android真机性能。
