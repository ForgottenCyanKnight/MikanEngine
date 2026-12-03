# 3D 角色移动与分层骨骼动画

本文说明可复用的 `Physics::CharacterMotor3D` 和 `ECS::AnimatorComponent` 接口。角色碰撞与动画播放彼此独立：移动器负责脚底位置和接触，玩法决定动作，动画渲染器负责采样、混合与蒙皮。接口适用于桌面编辑器播放和 Android 原生运行时。

## 共用物理世界的角色移动器

头文件为 `Core/CharacterMotor3D.h`。移动器使用现有 `PhysicsManager` 的 Jolt 世界、碰撞层、查询与临时分配器，不创建第二套物理世界。角色使用扫掠胶囊和 `CharacterVirtual::ExtendedUpdate` 处理地形接触、坡面、上下台阶以及角色之间的阻挡。

`Initialize(world, feet, settings)` 要在物理世界完成初始化、场景碰撞体已经创建后调用。每帧先完成该世界的刚体模拟，再调用 `Move`；两者必须在同一个物理更新线程上顺序执行，不能并发。引擎宿主已经推进世界时，玩法不得再次调用 `PhysicsManager::Update`。

```cpp
#include "Core/CharacterMotor3D.h"
#include "Core/PhysicsGlobals.h"
#include "ECS/SceneECS.h"

Physics::CharacterMotor3D motor;

bool SpawnCharacter(glm::vec3 feet) {
    Physics::CharacterMotor3D::Settings settings;
    settings.maxSlopeDegrees = 50.0f;
    settings.stepUp = 0.30f;
    settings.stepDown = 0.50f;
    return motor.Initialize(g_PhysicsManager, feet, settings);
}

// 在宿主本帧的刚体模拟结束后调用；desired 是世界 X/Z 方向的速度。
void UpdateCharacter(ECS::Entity root, glm::vec2 desired, float dt,
                     bool jumpPressed, bool wantsCrouch) {
    if (!motor.IsReady()) return;
    motor.SetCrouched(wantsCrouch);
    motor.Move(desired, dt, jumpPressed);
    ECS::SceneECS::GetInstance().SetPosition(root, motor.GetPosition());
}
```

`Move({vx, vz}, dt, jump)` 接收速度而不是单位方向，速度大小、相机相对方向、奔跑和行动锁由玩法计算。`jump` 是一次性的按下请求，持续按住的重复跳跃、输入缓冲与土狼时间不由移动器自行添加。输入时间步必须有限且大于零，单次最多推进 `0.05` 秒；需要追赶较大时间差时，应由宿主统一进行物理子步，不能依靠一个大时间步补齐。

### 脚底坐标与胶囊尺寸

所有位置接口使用脚底坐标，Y 轴向上。胶囊内部已经上移，调用方无需再次加上胶囊中心偏移。默认 `radius=0.35`、`halfHeight=0.59`；其中 `halfHeight` 是胶囊中间圆柱的半高，站立总高为 `2 × (radius + halfHeight) = 1.88`。`padding=0.02` 为接触留量。

模型原点可以位于脚底、几何中心或导出器的其他位置。推荐将脚底作为角色根实体，在其子实体设置模型自身的平移、朝向和比例。不要将模型中心直接写回移动器，也不要为同一个角色叠加另一套主动移动的胶囊刚体或控制器。

| 接口 / 设置 | 含义 |
| --- | --- |
| `GetPosition()` / `Teleport(feet, clearVelocity)` | 读取脚底位置；瞬移默认清除速度并刷新接触 |
| `GetVelocity()` / `SetVelocity(v)` | 世界空间速度；用于外部冲量或跳板等玩法 |
| `IsGrounded()` | 当前受支撑状态，不等同于脚底高度恰好为零 |
| `GetGroundVelocity()` | 当前支撑物速度，便于移动平台上的玩法判定 |
| `maxSlopeDegrees` | 可行走坡面的角度上限，必须大于 0 且小于 90 |
| `stepUp` / `stepDown` | 上台阶高度与向下贴地范围，均不得为负 |
| `jumpSpeed` / `gravityY` | 跳跃初始竖直速度与竖直重力 |
| `groundAcceleration` / `groundDeceleration` / `airAcceleration` | 平滑水平速度的加速、刹车与空中调整速率 |
| `smoothHorizontal` | 默认启用速度渐变；关闭后直接使用期望水平速度 |

### 蹲伏与游泳

`SetCrouched(true)` 切换为 `crouchedHalfHeight` 对应的胶囊，同时保持脚底坐标。`SetCrouched(false)` 会检查头顶空间，站起会穿入天花板时返回 `false` 并继续蹲伏。动画和实际移动速度应读取 `IsCrouched()`，不能只使用玩家的站起意图。

```cpp
motor.SetCrouched(wantsCrouch);
const bool actuallyCrouched = motor.IsCrouched();
const float speed = actuallyCrouched ? 1.2f : 2.4f;
motor.Move(inputDirection * speed, dt, jumpPressed);

// 玩法查询水域范围后显式设置；移动器不会自动搜索水面实体。
motor.SetSwimming(insideWater, waterSurfaceY);
```

游泳控制保留地形碰撞扫掠，并以水面为目标调整竖直速度。当前控制将脚底稳定在 `surfaceY - 0.95` 附近，竖直速度限制为向下 2、向上 3 个世界单位/秒；水平速度由调用方提供。它是角色游泳控制，不是刚体浮力或任意尺寸角色的水动力模拟。离开水域应显式调用 `SetSwimming(false)`。

### 生命周期和相机查询

切换场景、删除角色或编辑器停止播放时调用 `Shutdown()`；该方法可以重复调用，析构函数也会调用它。`PhysicsManager::Shutdown()` 会先注销其所有移动器，再销毁 Jolt 世界，因此仍存活的移动器对象会变为 `IsReady()==false`。重新初始化世界后，需要重新初始化移动器。角色根实体与移动器的创建、销毁仍由项目管理，移动器本身不是自动序列化的 ECS 组件。

同一物理世界的移动器共用角色碰撞组，可以相互阻挡。第三人称相机可以使用 `PhysicsManager::CastSolidSphere(from, to, radius, ignoreBody)` 扫掠相机体积，返回首次实体碰撞的行程比例 `[0, 1]`；`1` 表示无阻挡。查询会跳过传感器。查询之后如何收近镜头、平滑恢复或处理初始重叠，仍由相机控制逻辑决定。

## Animator 的动作请求与交叉淡化

给模型实体添加 `MeshComponent` 和 `AnimatorComponent` 后，`SceneRenderer` 使用每个实体独立的动画播放状态。动画资产、骨架和相同时间点的基础采样可共享；一个角色切换动作不会修改其他角色的播放时间或已缓存姿态。

| 字段 | 默认值 | 用法 |
| --- | --- | --- |
| `clipIndex` | `0` | 模型导入后的动画索引 |
| `speed` / `loop` / `playing` | `1` / `true` / `true` | 播放倍率、是否循环与播放开关 |
| `time` | `0` | 渲染器运行时回写的播放时间；不是跳转时间命令 |
| `transitionDuration` | `0` | 下一次动作请求的过渡秒数；0 保持立即切换 |
| `requestRevision` | `0` | 请求版本；递增可从头重播同一个 clip |

```cpp
auto& animator = coordinator.GetComponent<ECS::AnimatorComponent>(modelEntity);
animator.clipIndex = walkClip;
animator.loop = true;
animator.transitionDuration = 0.18f;
animator.playing = true;

// 按下攻击时执行一次；不要每帧递增，否则动作将反复从零开始。
animator.clipIndex = attackClip;
animator.loop = false;
animator.transitionDuration = 0.07f;
++animator.requestRevision;
```

切换 clip 或改变 `requestRevision` 都会发起新请求，重新从 clip 的零时刻播放。请求不变时只同步播放设置，避免循环重启。暂停使用 `playing=false`；`speed=0` 冻结基础 clip 时间，但仍允许正在进行的淡化继续推进。

过渡在骨骼的局部平移、旋转、缩放上计算，然后重新组合层级并生成最终蒙皮矩阵。旋转使用最短弧四元数插值，时间权重使用平滑曲线。过渡中切换到第三个动作，会从上一次实际显示的姿态继续，避免退回旧动作起点。不要对最终蒙皮矩阵逐元素插值来代替这一过程。

直接使用 `ModelRenderer` 时也可以调用相同接口：

```cpp
const int walk = renderer.FindAnimationClip("Walk");
if (walk >= 0) {
    renderer.RequestAnimation(walk, true, 0.18f, actionRevision);
    // 或一次性切换：renderer.CrossFadeAnimation(walk, true, 0.18f);
}
```

`FindAnimationClip` 进行精确名称匹配，未找到时返回 `-1`；`GetAnimationDuration(index)` 返回秒数。保留的 `PlayAnimation(index, loop)` 仍是立即切换接口。由 `SceneRenderer` 管理的实体应通过 Animator 提交请求，避免直接修改渲染器后又被下一帧组件同步覆盖。

## 按骨骼子树叠加动作

武器瞄准、装填等上半身动作可以使用独立采样层，让基础 clip 继续控制腿部。该层是局部姿态覆盖混合，不是加法动画；使用骨架中真实存在的骨骼名称作为掩码根。

| 字段 | 默认值 | 含义 |
| --- | --- | --- |
| `overlayClipIndex` | `-1` | 叠加 clip；-1 关闭叠加层 |
| `overlayTime` | `0` | 由玩法显式提供的采样秒数 |
| `overlayWeight` | `1` | `[0, 1]` 的覆盖权重 |
| `overlayRootBone` | 空字符串 | 根骨骼及其全部后代；空字符串表示全身 |

```cpp
animator.overlayClipIndex = reloadClip;
animator.overlayRootBone = "Spine";
animator.overlayWeight = 1.0f;
animator.overlayTime = std::min(reloadAge, reloadDuration);

// 循环层需要调用方取模；接口不会自动推进或循环 overlayTime。
animator.overlayClipIndex = upperBodyIdleClip;
animator.overlayTime = idleDuration > 0.0f
    ? std::fmod(idleAge, idleDuration) : 0.0f;

// 收枪后关闭。
animator.overlayClipIndex = -1;
```

直接接口为 `SetAnimationOverlay(clipIndex, time, weight, rootBone)`。无效 clip 或不存在的根骨骼返回 `false`；不存在的根骨骼不会退化为全身覆盖。根骨骼的后代掩码被缓存，基础 clip 与叠加 clip 都使用同一个模型的骨架。`overlayTime` 过长会停留在最后关键帧，循环层必须像示例一样取模。改变叠加层字段也可以使基础动画暂停的角色重新采样；需要整体暂停时，玩法也应停止推进叠加层时钟。

## 按需开销、构建与验证

未初始化移动器时，不创建角色对象或额外物理世界。`transitionDuration=0` 且 `overlayClipIndex=-1` 时不执行过渡混合、掩码采样或实体私有混合调色板生成；普通基础采样仍走共享缓存。为了支持之后的姿态过渡，共享 `AnimationPose` 除最终矩阵外现在也保留局部矩阵，因此动画缓存占用会相应增加。启用过渡或叠加时才需要额外的局部姿态运算和实体私有结果。

新增 `src/Core/CharacterMotor3D.cpp` 已注册到根 `CMakeLists.txt` 的共享 Game 构建和 `cmake/MikanMobileRuntimeSources.cmake` 的移动运行时源列表。骨骼接口使用现有 `ModelRendererAnimation.cpp`、`ModelRendererLoading.cpp` 与 `ModelLoader.cpp`，桌面编辑器和 Android 使用相同实现。加入新的引擎源文件时仍需检查两份源列表，不能只让桌面插件编译成功。

Animator 新字段已加入组件元数据、场景序列化、RenderWorld 提取和变更哈希。项目若同时实现 `IEditorGameModule`，应在编辑器播放时更新移动器，在暂停时停止物理和玩法时钟，在停止播放时释放角色；无需为编辑器另写一套角色碰撞或动画采样器。

相关回归测试：`MikanPoseCrossFadeTests` 检查局部旋转、缩放、过渡中断和状态独立性；`MikanModelAnimationCrossFadeTests` 检查生产采样器、共享缓存、暂停、重复动作请求及子树掩码；`MikanCharacterMotor3DTests` 检查脚底落地、跳跃惯性、台阶、低顶蹲伏、角色阻挡、相机扫掠和世界销毁后重建。它们可作为宿主侧检查，不要求生成 Linux 游戏发行包。具体平台构建入口见 [Linux 构建](LINUX.md) 和 [Android 构建](ANDROID.md)。
