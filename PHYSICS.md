# 物理 SDK

开启 `SW_BUILD_PHYSICS=ON` 后，源码接入和 `find_package(StrataWeave CONFIG REQUIRED COMPONENTS Physics)` 均可链接下列已构建的目标（前缀 `StrataWeave::`）。`Physics` 继续汇总所有已开启的模块。仅需刚体时加 `-DSW_BUILD_PHYSICS_STREAMING=OFF`，链接 `PhysicsCore`。无需窗口、图形后端或资产导入器。

| 目标 | 开关（依赖满足时默认开启） | 依赖和职责 |
| --- | --- | --- |
| PhysicsCore | `SW_BUILD_PHYSICS` | Foundation；刚体、动态树、CCD、查询、约束、快照、局部坐标 |
| PhysicsStreaming | `SW_BUILD_PHYSICS_STREAMING` | PhysicsCore；静态三角形、分区覆盖、流送接触 |
| CharacterController | `SW_BUILD_CHARACTER_CONTROLLER` | PhysicsStreaming；角色运动、攀爬和交互 |
| VehiclePhysics | `SW_BUILD_VEHICLE_PHYSICS` | PhysicsStreaming；轮胎、悬架、传动、空气和流体力 |
| VehicleGameplay | `SW_BUILD_VEHICLE_GAMEPLAY` | VehiclePhysics + CharacterController；车队、座椅、上下车、舱内运动和翻车扶正 |

上游关闭时相应下游自动关闭。车辆动力学无需角色控制器；`VehicleSpec` 和 `VehicleSnapshot` 仍保留可共享的座舱数据字段。

## 固定步进和查询

```cpp
#include <engine/physics/rigid_world.hpp>
using namespace omg::physics::rigid;
World world(16, Budget{128, 512, 1536, 128});
world.configure({1. / 120, 2, 8}); // 每 tick 秒数、子步、求解迭代
world.create({1, {{Box{{5, 5, .25f}}}}, {{0, 0, -.25}}, {}, {}, Motion::fixed});
auto ball = world.create({2, {{Ball{.3f}}}, {{0, 0, 2}}});
const Gravity gravity(glm::vec3(0, 0, -9.81f));
const auto checkpoint = world.save();
const auto result = world.step(gravity);
if (result.status == Status::advanced) {
    auto hit = world.raycast({0, 0, 4}, {0, 0, -1}, 10);
    if (hit && hit->handle == ball) world.impulse(ball, {1, 0, 0});
}
world.restore(checkpoint);
```

- 米、秒、千克、弧度；世界位置为双精度，方向、局部几何与求解使用单精度。单个活动组各轴跨度不超过 512 米；大世界可用 `PhysicsBubble` 分组。`Gravity(vec3)` 可取任意方向或零；`Gravity(center, magnitude)` 指向球心（球心处无定义）；`Gravity(LocalGrid, acceleration)` 用于运动参考系。自定义 `Gravity(Field, context)` 返回世界加速度，回调须纯、线程安全，调用方保证上下文有效。
- 用 `FrameClock(world.schedule().fixedDelta)` 将帧时间换算为固定 tick。每次 `step` 只推进一个 tick。预算依次为候选对、接触点、约束行和触发事件数；`insufficientCapacity` 时查看 `result.required` 并调用 `reserve`，`waitingForCoverage` 时补齐几何，`ccdBudgetExhausted` 时调整子步或 TOI 预算。未提交的 tick 不递增 `revision()`，不要把失败当作已消耗的模拟时间。
- `Body` 支持动态、固定及按指定速度移动的运动学刚体。每个 `Part` 可为球、盒、局部 Z 轴胶囊或闭合凸包（最多 32 顶点，面朝外）；多个部分组成复合碰撞体，按密度计算质心。`Pose` 指质心位姿；`setPose` 瞬移并折叠插值，不清除速度。`destroy` 后旧句柄失效。
- `raycast`、`sphereCast`、`shapeCast` 查最近刚体，方向自动归一化，距离按米计，形状仅平移，起始重叠返回零距离。射线从内部出发时返回起点和反向法线。形状扫掠不收敛会抛出异常。`overlap` 按稳定 ID 去重写入调用方缓冲区，返回完整数量。查询仅针对已提交的刚体；静态三角形须另外用 `cast(StaticView, WorldRay/WorldSphereSweep)`，区分 `Hit`、`Miss` 与 `Pending`。
- `setFilter` 设置层及双向位掩码：双方 `group & 对方.mask` 均非零才交互。`QueryFilter` 可指定掩码、忽略一个句柄，默认不查 `Layer::trigger`。触发器不施加冲量，`triggers()` 给出子步重叠。`contacts()` 是最后子步接触；开启 `trackImpacts(true)` 后 `impacts()` 给出每个正法向冲量、世界坐标接触点、子步及是否为连续碰撞。`streamed` 表示 B 是静态块对象 ID。
- `createJoint({id, a, b, anchorA, anchorB, length, bias})` 以质心局部锚点连接两刚体；长度为零是球铰，正值是定长双向约束。`bias` 为每子步纠正的位置误差比例。至少一个端点必须是动态刚体。约束按 ID 顺序串行交替求解，关联岛保持唤醒；`destroyJoint(id)` 或销毁端点解除约束。

## 生命周期与示例

所有编辑和查询都在模拟所有者线程的步间进行。`snapshot()`、`state()` 和事件视图为借用数据，跨线程用 `SnapshotExchange` 租约。`save()` 创建独立内存检查点；`restore()` 回退时钟、姿态、速度、过滤器、接触缓存与事件，要求同一世界、相同成员/形状/关节、兼容预算和相同冲量跟踪开关。它不是磁盘存档，也不回退外部静态表、控制器、输入或回调上下文。

- `examples/02_PhysicsSandbox`：固定时钟、多球落地、碰撞冲量、射线及回退。
- 静态网格用 `cook` 构造带稳定特征 ID 的 `WorldTriangle`，通过 `seal`、`commit` 挂入 `StaticTable`；`view()` 租约期间不能更换块。`vehicle::VehicleDynamics` 独占一个车身并负责单车世界步进；多车及上下车使用 `VehicleSystem`，同一 tick 不要再单独调用 `world.step()`。车辆要求单子步且每 tick 不超过 1/60 秒。
- `examples/04_Vehicle`：需要 VehicleGameplay 和 Importers；程序生成路面、共享轮网格、铰接车门、透明玻璃与发光车灯。`sw_vehicle [输出.png]` 将动力学姿态从 Z 向上转换到 Y 向上，输出 CPU 预览，不代表 GPU 验证。
