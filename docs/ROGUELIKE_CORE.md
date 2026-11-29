# 肉鸽基础模块

入口为 `Gameplay2D/Roguelike.h`，命名空间为 `Gameplay2D::Roguelike`。
模块只依赖标准 C++，不加载素材，不依赖 JSON、SDL、Vulkan、ECS、Box2D 或游戏项目。

| API | 职责 |
| --- | --- |
| `RandomStream` / `MixSeed` / `NextStageSeed` | 可复现随机流，分别控制地图、敌人和掉落 |
| `GenerateRoomGraph` / `ValidateGraph` | 可配置网格、主路径、奖励分支和额外分支；检查图连通性 |
| `PlanEncounter` | 按权重、费用和占位容量规划敌人及多波次 |
| `PlanWaveStep` / `CanCompleteEncounter` | 决定开始、等待、下一波或清房，保留出生和首领完成条件 |
| `PlanStageTransition` / `IsOffered` | 跨层、结束和指定层选择，排除已拥有项并去重 |
| `PreparationQueue<Request>` | 按数量分帧准备，通过代次拒绝旧场景请求 |
| `WantsResidency` | 使用不同的进入与退出边距，减少视野边缘反复加载 |

```cpp
#include "Gameplay2D/Roguelike.h"
using namespace Gameplay2D::Roguelike;

GraphOptions options;
options.seed = 42;
options.width = 9;
options.height = 7;
options.mainPathSteps = 5;
options.sideRoomChances = {80, 50, 20};
const auto graph = GenerateRoomGraph(options);
```

宿主负责把房间标签映射到自己的场景和资产，执行碰撞可达性检查，并在出生预警结束后
激活已准备实体。`PlanWaveStep` 只规划状态转移，不能替代实际敌人生成、死亡和首领事件。
跨层保存、奖励幂等、对象所有权和实体销毁也由宿主实现。

准备队列不创建线程；回调在调用线程执行。新提交任务延后到下一次 `Pump`，递归调用会报错。
任务数量预算不是时间预算，重任务仍需拆分或预热。`Reset` 拒绝过时代次请求，不销毁已准备对象。

驻留策略只控制表现资源，不应清空离屏房间的战斗、宝箱和掉落状态。
种子复现依赖算法版本和配置，存档应同时记录二者，不能把种子当成跨代码版本的地图格式。

可在不安装游戏项目、图形或音频资源的情况下运行引擎单元测试：

```sh
cmake -S . -B out/build/roguelike-cpu -DMIKAN_CPU_ONLY=ON
cmake --build out/build/roguelike-cpu --target MikanRoguelikeTests
ctest --test-dir out/build/roguelike-cpu -R '^MikanRoguelikeTests$' --output-on-failure
```
