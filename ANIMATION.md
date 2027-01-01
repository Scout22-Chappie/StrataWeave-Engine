# 动画

开启 `SW_BUILD_ANIMATION=ON`，链接 `StrataWeave::Animation`。通用播放器不读取文件，不要求网格、皮肤、人形骨架或预设动作名。节点索引是绑定依据，支持重名、多棵树、乱序父子及只有门轴等节点的动画。时间用秒，距离用米；通道四元数存 XYZW，`glm::quat` 构造参数为 WXYZ。

## 从内存播放

```cpp
#include <engine/animation/player.hpp>
using namespace omg::animation;

SkeletonDefinition door({{"hinge", -1, {}, {}}});
Clip clips[]{{"open", 1, {{0, Path::rotation, Interpolation::linear,
                          {0, 1}, {{0,0,0,1}, {0,.70710678f,0,.70710678f}}, 0, {}}},
              {{.9f, "latch"}}}};
AnimationStateMachine machine;
machine.states = {{"opening", {{0}}, 1, false}};
AnimationPlayer player(door, clips, machine);
const auto &pose = player.update(.5f);
glm::mat4 world[1];
door.worldMatrices(pose.local, world);
```

`SkeletonDefinition` 持有节点，自动生成父优先顺序并拒绝环。`AnimationPlayer` 和 `RetargetProfile` 借用骨架，播放器还借用片段；这些数据须保持不变并比使用者长寿。可以多个实例共享只读数据，各自独立推进。姿态和事件视图只使用到下次更新或切换。世界矩阵为父矩阵 × 局部 TRS；按皮肤关节表取矩阵，再乘对应逆绑定矩阵，切勿把节点索引当皮肤索引。

## 播放规则

- `states` 第一项是初态。`motion` 是一维 `BlendTree`：叶子为 `{片段索引, 阈值}`，阈值严格递增。`update(dt, 参数)` 混合相邻叶子，越界取端点；以混合时长推进共同相位。`setSpeed` 设非负全局倍率，0 暂停；状态和各层还有独立倍率。非循环片段停在末帧。
- 仅允许 `transitions` 声明的 `{起点, 终点, 秒数}`。调用 `transition(终点)` 从当前混合姿态淡入目标状态，允许打断。各层独立计时，依次覆盖实际写入的属性；`BoneMask::subtree` 选子树，或逐节点设置 0–1 权重。
- 事件按片段时间升序配置。`events()` 给出本步主导叶子及非零权重层的事件名，按主层、附加层顺序排列。区间左开右闭，跨循环不漏发；零秒事件在回绕时触发，不在初始化或暂停时重复触发。
- `rootMotion` 默认 `preserve`。`remove` 与 `extract` 都将指定节点 `root` 的平移、旋转还原为静止值，保留缩放；仅 `extract` 通过 `rootMotion()` 返回上一步根坐标系中的刚体增量。增量来自目标状态的基础混合，不叠加淡入或局部层，跨循环时按刚体变换依次复合。
- `RetargetProfile` 指定 `{源节点, 目标节点, 位移倍率, 轴向四元数}`，在两套局部静止姿态之间传递相对位移、旋转和缩放。源与目标缓冲区不可重叠；未映射目标回到静止姿态。这不是自动骨架识别或 IK。

## 形变与人形配置

`Node::weights` 放置已经解析的节点默认权重（节点覆盖网格，未指定时按目标数补零）。`Path::weights` 通道按关键帧连续存 `weightCount` 个浮点数；三次样条每帧依次写入整组入切线、值和出切线。支持 STEP、LINEAR、CUBICSPLINE。低层接口 `sample(clip, t, local)` 仅求 TRS；要同时求形变，先用 `rig.reset(pose)` 初始化，再调用 `sample(clip, t, pose.local, pose.weights)`。也可用 `sampleWeights(channel, t, output)` 求单个通道。播放器会自动重置未写入的属性。

`SW_BUILD_HUMANOID=ON` 提供 `humanoid.hpp` 中的固定人形动作集与 `MotionGraph`。`MotionBank(target, overrides)` 从内存建立动作库，只有该配置要求完整人形动作集。文件接口 `MotionBank(directory, target)` 和 `loadLibrary(path)` 另需 `SW_BUILD_IMPORTERS=ON`、链接 `StrataWeave::GLTF`；后者声明在 `engine/resources/gltf_character.hpp`。目录模式按 `locomotion.glb`、目标自身片段、其他 GLB 递增优先级合并。

参考 `examples/03_Character` 的骨架与表情混合、`examples/06_Quadruped` 的对角步态和 `tests/sdk/animation.cpp` 的机械臂末端插座、根运动及独立链接用例。
