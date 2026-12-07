# 鸿蒙玩法原型

在 Windows 项目列表打开「鸿蒙玩法原型」，点击编辑器工具栏的播放按钮，在游戏视图中选择「开始游戏 → 新游戏」。也可从 MikanEngine 根目录独立启动。

```powershell
.\out\build\x64-Release\MikanEngine.exe --project .\projects\ohos-physics-parkour --no-editor
```

WASD 移动，空格跳跃，左 Ctrl 冲刺，按住鼠标右键转动视角，滚轮缩放。可以使用 HUD 上的动作按钮，也可按鼠标左键攻击。Esc 打开设置，B 打开背包，Tab 打开商店。存档点附近站稳后使用屏幕提示保存。旧鸿蒙导出的 `saves0.dat` 和 `saves1.dat` 可放入本项目的 `data/ohos/saves`，首次成功导入时会读取最新的有效存档。

## 场景和玩法

中央广场的门洞连接森林、物理跑酷和四波竞技场。另有独立跑酷、工坊和地形演示场景，可在编辑器中检查。场景和玩法数据由 `tools/import_ohos_prototype.py` 从旧鸿蒙工程转换。生成的场景在 `scenes/ohos`，玩法模块读取同名的原始数据副本 `data/ohos`。用以下命令重新导入并编译。

```powershell
python .\tools\import_ohos_prototype.py
powershell -ExecutionPolicy Bypass -File .\tools\compile_games.ps1 -ProjectPath .\projects\ohos-physics-parkour
```

当前列表项使用 `ohos_prototype` 模块。早期的单赛道试作可通过 `scenes/main.json` 和 `parkour` 模块查看。

## 编辑菜单布局

在编辑器资源面板中打开 `scenes/ohos/ui_title_preview.json` 或 `scenes/ohos/ui_saves_preview.json`。两个预览场景分别加载主菜单和存档界面。在层级面板选择控件后可调整位置和属性，再在属性面板点击「保存 UI 文档」。各预览直接写回 `ui/ohos_title.ui.json` 或 `ui/ohos_saves.ui.json`。回到玩法场景播放后，游戏会读取更新的布局。

存档预览里的大括号字段由游戏填入实际存档编号、场景、日期和页码。删除确认控件默认隐藏，可在编辑器中切换可见性预览。真实运行时可见性随当前存档、分页和确认流程变化。

## 资源来源

原型使用 [MikanEngine-ohos](https://github.com/ForgottenCyanKnight/MikanEngine-ohos) 的场景和媒体资源。共用资源的来源与署名见 [OHOS 3D 示例的资源说明](../ohos-3d-prototype/licenses/REFERENCE_ASSETS.md)。本项目的手枪、剑和 three.js 分别附带各自的许可证说明。
