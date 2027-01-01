# 本地 Agent API v1

`sw-agent` 是独立的无头进程，使用场景导入器、PhysicsCore 和 CPU 预览器；不需要 GPU、窗口、网络服务或 Python 运行时。引擎不链接 Agent。

```sh
cmake -S . -B build -DSW_BUILD_ANIMATION=ON -DSW_BUILD_IMPORTERS=ON -DSW_BUILD_PHYSICS=ON -DSW_BUILD_AGENT=ON
cmake --build build --target sw-agent --config Release
cmake --install build --prefix sdk --component Agent --config Release
sdk/bin/sw-agent --root workspace
```

先建立工作目录，将可读资产放入其中。动态链接的第三方库须可由系统加载。`--root` 由启动进程的用户指定；只接受相对路径、`/` 分隔、已存在的父目录，不允许上溯、盘符、链接或命令执行。仅写入 `.swscene.json` 和 `.png`，**同名文件会覆盖**。请使用独占、受信任的目录；路径检查不能防御另一个本地进程并发替换目录项，不是操作系统沙箱。

## 传输和错误

每行一个 UTF-8 JSON 对象（请求不超过 64 KiB），按序同步执行，stdout 每次返回一行，EOF 退出。`id` 为客户端提供的无符号 32 位整数；`params` 必填，禁止未知键、空值、NUL 和非有限数值。名称和路径为 1–1024 字节。完整 JSON Schema：[agent.v1.schema.json](schemas/agent.v1.schema.json)，安装后与本文同目录。`$defs/request` 和 `$defs/success` 按 `method` 定义每个输入和成功输出，`$defs/error` 为所有方法的失败输出，`$defs/scene` 描述存档。

```json
{"id":1,"method":"create_scene","params":{"gravity":[0,0,0]}}
{"id":1,"method":"create_scene","ok":true,"result":{"schema_version":"strataweave.agent.scene.v1","ticks":0,"paused":false,"next_id":1,"gravity":[0,0,0],"entities":[]}}
{"id":2,"method":"destroy_entity","params":{"entity":7}}
{"id":2,"ok":false,"error":{"code":"not_found","message":"unknown entity"}}
```

无法读取请求编号时 `id` 为 `null`。按 `error.code` 分支，不依赖消息文本：

- `invalid_json` 解析失败；`invalid_params` 类型、字段、范围或数值不合法；`unknown_method` 非白名单操作。
- `no_scene` 尚无场景；`not_found` 实体、资产或片段缺失；`conflict` 前置状态不满足；`limit` 超出容量。
- `path_denied` 路径或扩展名不允许；`io_error` 文件访问失败；`asset_error` 资产导入失败；`invalid_scene` 存档或组合场景无效。
- `simulation_error` 固定步未提交（此前成功的步保留，查询 `ticks`）；`capture_error` 预览失败；`engine_error` 其他引擎异常。

## 坐标、时间和状态

右手系，+Y 向上，米、秒、弧度；`position` 是世界坐标，四元数 `rotation` 为单位 XYZW，`scale` 为无量纲非零 XYZ。实体默认原点、单位旋转和单位缩放。预制体内部沿用 glTF 节点层级，世界矩阵为实体变换 × 预制体根变换 × 动画节点矩阵。刚体位姿是质心世界位姿，碰撞尺寸为物理米，不随视觉缩放改变。重力 m/s²，线速度 m/s，角速度 rad/s，密度 kg/m³。材质颜色为线性 RGBA，光色为线性 RGB，均在 [0,1]；相机和灯沿局部 −Z 朝向，+Y 为上方。

每进程一个活动场景。实体编号从 1 递增，销毁不复用；新建或载入场景后应重新查询编号。资产按传入的相对路径缓存，跨场景保留，退出释放。每个实体对应一个预制体根或空对象，可附加组件。没有后台时钟；只在 `step_simulation` 中按 1/60 秒推进刚体和动画。暂停时拒绝步进，仍可编辑和截图。相同输入和步数可用于重放；存档保留位姿、速度和动画时间，不保存接触缓存或嵌入几何，不能替代求解器内部检查点。

## 操作与示例

下表中间列是可直接填入请求的 `params`，右列给出前置条件和 `result` 类型。除标明「任意」的操作外均须已有场景。示例假定 `slide.glb` 有三角网格和第 0 个动画，依次执行时可用 `id` 自增。运行 `python tests/agent.py <sw-agent 路径>` 可在临时目录生成相应 GLB 并执行整条流程。

| method | params 示例 | 前提、效果与返回 |
|---|---|---|
| `list_capabilities` | `{}` | 任意；协议、方法表、步长、上限和预览后端 |
| `load_asset` | `{"path":"slide.glb"}` | 任意；`.glb`、`.gltf` 或显式 `.swasset.json`；返回路径句柄 `asset`、节点/网格数、按索引排列的 `clips` 和兼容性 `report` |
| `create_scene` | `{"gravity":[0,-1,0]}` | 任意；替换当前场景，默认重力 `[0,-9.81,0]`；返回场景 |
| `instantiate_prefab` | `{"asset":"slide.glb","name":"moving"}` | 路径已加载；按距离 0 选择场景，展开 sidecar 根实例，返回新实体。碰撞体须显式添加 |
| `create_entity` | `{"name":"floor"}` | 新建空实体并返回。所有创建方法均可指定 `name`、`transform` |
| `set_transform` | `{"entity":2,"transform":{"position":[0,-2,0]}}` | 实体存在；只更新给定字段，同步刚体，返回实体 |
| `add_component` | `{"entity":1,"component":"rigid_body","data":{"radius":0.5}}` | 实体无此组件；返回实体 |
| `update_component` | `{"entity":1,"component":"rigid_body","data":{"radius":0.4,"density":10}}` | 已有该组件；按完整定义替换，不能切换刚体运动类型，返回实体 |
| `set_material` | `{"entity":1,"material":{"base_color":[1,0,0,1],"metallic":0,"roughness":0.5}}` | 网格实体；新增或替换该实体全部图元的 PBR 因子，保留纹理和透明模式；返回实体 |
| `create_light` | `{"light":{"type":"directional","color":[1,1,1],"intensity":2}}` | 创建并返回光源实体；方向光 lux，点光和聚光 cd |
| `set_camera` | `{"position":[0,0,3],"rotation":[0,0,0,1],"yfov":1,"near":0.1,"far":10}` | 设置并返回活动透视相机；默认垂直视角 1，近远面 0.01、1000，要求 `0 < near < far`。未设置时用首个导入相机或自动取景 |
| `play_animation` | `{"entity":1,"clip":0,"time":0,"loop":true}` | 预制体含该片段，起点在片段内；默认从 0 播放到末帧保持，返回实体 |
| `step_simulation` | `{"steps":30}` | 未暂停；1–600 步，默认 1，返回 `ticks`、`paused` |
| `pause_simulation` | `{"paused":true}` | `false` 恢复；返回 `ticks`、`paused` |
| `raycast` | `{"origin":[0,0,3],"direction":[0,0,-1],"max_distance":10}` | 世界空间非零方向，最近刚体命中返回 `hit:true`、实体、点、法线和距离；未命中仅 `hit:false` |
| `inspect_physics` | `{}` | 返回 `bodies` 实体列表、接触数、重力、固定步长和时钟 |
| `validate_scene` | `{}` | 对当前姿态求值并实例化；成功返回 `valid:true`、每实例实体编号、对象 ID、世界原点及 AABB，失败按错误协议返回 |
| `capture_frame` | `{"path":"frame.png","width":640,"height":480}` | 有网格；CPU 预览，sRGB RGB8 |
| `capture_depth` | `{"path":"depth.png"}` | 有网格；Gray16，背景 0，有穷远面值 `1+round(65534*(far-z)/(far-near))`，无限远面用 `near/z`，z 为正视深 |
| `capture_normal` | `{"path":"normal.png"}` | 有网格；世界空间法线 [-1,1] 映射到 RGB8 |
| `capture_object_id` | `{"path":"id.png"}` | 有网格；背景 0，`R+256*G+65536*B` 对应同一场景状态 `validate_scene` 的 `object_id`，非实体编号 |
| `query_performance` | `{}` | 任意；进程累计资产数、模拟步数、截图数及对应的墙钟耗时 `load_ms`、`step_ms`、`capture_ms`，不表示 GPU 时间 |
| `list_entities` | `{}` | 按实体编号返回带组件的实体数组 |
| `inspect_scene` | `{}` | 返回完整场景、时钟、相机和实体 |
| `save_scene` | `{"path":"run.swscene.json"}` | 写入不超过 4 MiB 的 JSON 存档，返回路径 |
| `destroy_entity` | `{"entity":2}` | 实体存在；连同刚体移除，返回 `entity` 编号 |
| `load_scene` | `{"path":"run.swscene.json"}` | 任意；恢复存档并按需加载引用资产，成功后替换活动场景并返回场景 |

`component` 仅接受 `light`、`material`、`rigid_body`。前两种 `data` 分别与 `create_light.light`、`set_material.material` 相同，材质须绑定网格；默认白光强度 1，默认金属度 0、粗糙度 0.5。刚体在正数 `radius` 和三轴正数 `half_extents` 中二选一，可设 `motion`（默认 `dynamic`，另有 `kinematic`、`fixed`）、`density`（默认 1）、`velocity`、`spin`（默认零，固定体必须为零）。

每场景最多 4096 个实体、64 个刚体，预览组合最多 65536 个节点。四个截图方法均接受 `path` 和可选的 `width`、`height`（各 1–4096，默认 512 像素），返回路径、实际宽高和 `pass`。非彩色通道记录最近可见表面；同一 glTF 节点的 GPU 实例共享对象 ID。材质、变换或层级变动后重新查询映射。预览不表示 Vulkan 或 DX12 的验收结果。
