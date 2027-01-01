# Mandrel 与 StrataWeave 的资产交换

生产端只需导出 glTF 2.0，不必链接 SDK。消费端不需要 Mandrel。优先使用 `asset.glb`，也接受带相对资源的 `asset.gltf`。坐标、蒙皮、节点层级和材质遵循 glTF：右手系、Y 向上、米、秒、四元数 XYZW，颜色纹理 RGB 是 sRGB，透明度、法线与 ORM 是线性数据。

`asset.swasset.json` 是**可选**的运行时描述。传 GLB/glTF 路径时只读标准资产；要应用元数据必须显式传 sidecar。`asset.report.json` 是工具生成的报告，不是输入，也不是运行时依赖。

## 导出示例

下例假设 `asset.glb` 有场景 0 和 1，机械臂末端是节点 3。若只有一个场景，移除 `lods`；无附加数据时只需前六个字段。

```json
{
  "schema_version": "strataweave.asset.v1",
  "asset_id": "lab:arm-01",
  "asset_type": "robot",
  "source": "asset.glb",
  "units": {"length": "m", "time": "s"},
  "coordinate_system": {"handedness": "right", "up": "Y", "quaternion": "XYZW"},
  "scene": 0,
  "lods": [{"distance": 20, "scene": 1}],
  "sockets": [{"name": "tool", "node": 3, "translation": [0, 0.15, 0]}],
  "anchors": [{"name": "control", "translation": [0.5, 1, 0]}],
  "colliders": [{"name": "base", "type": "box", "half_extents": [0.3, 0.1, 0.3]}],
  "physics": {"motion": "static", "friction": 0.6, "group": 1, "mask": 3},
  "instances": [{}, {"translation": [2, 0, 0], "rotation": [0, 1, 0, 0]}],
  "required_features": ["lods", "sockets"],
  "optional_features": ["KHR_materials_clearcoat"],
  "budgets": {"max_instances": 100, "max_drawn_triangles": 500000},
  "custom_properties": {"station": 4}
}
```

先用 [Draft 2020-12 Schema](schemas/strataweave.asset.v1.schema.json) 检查结构，再用 `sw-asset validate` 核对源文件、引用、能力及预算。除 `custom_properties` 外不接受未声明字段。UTF-8 sidecar 上限 4 MiB。`source` 用 `/` 分隔，禁止绝对路径、点段和经符号链接越出 sidecar 目录的文件。

- `scene` 缺省用 glTF 默认场景。`lods` 使用同一文件的其他场景，阈值为严格递增的正米数；等于阈值时切换。场景不能重复。各级共享资源，不表示按距离重新读取文件。
- 索引从 0 开始。`instances` 中每个 TRS 都放置整个预制体，省略时使用一个单位矩阵，显式数组不能空。根变换为 `T × R × S`，缩放分量不可为零。节点实例仍按 glTF 原有层级展开。
- Socket、锚点和碰撞体分别按名称唯一。变换为 `实例根 × 节点当前世界矩阵 × 附件局部 TRS`；无 `node` 时附在根上。切 LOD 不重映射节点；多个可视层级可引用同一机械关节。`inspect` 的 `prefab_matrix` 是未乘实例根的列主序矩阵。
- 碰撞体描述局部形状：`box` 给半尺寸，`sphere` 给半径，`capsule` 给半径和沿 Y 的圆柱段长度（不含半球）；`convex_hull`、`triangle_mesh` 引用网格索引。`physics` 为预制体共享的运动类型、密度（kg/m³）、摩擦、恢复系数、碰撞组/掩码及触发属性。导入器不依赖 Physics，不会创建刚体或烘焙凸包。接入物理世界时需把形状与缩放转换为对应后端支持的参数。
- `max_vertices`、`max_triangles`、`max_nodes` 统计整个源文件，重复引用的网格不重复计数。`max_geometry_bytes` 计算顶点、索引、子集、附加通道、蒙皮和形变数组的有效字节；`max_texture_bytes` 按材质实际引用的解码图像对象去重。这些不是峰值内存或显存。`max_instances`、`max_drawn_triangles` 分别限制每级展开后的网格实例和三角形，包括所有预制体根。每级展开最多 100 万个网格实例。

## 无头检查与交付

```sh
sw-asset capabilities --json
sw-asset inspect asset.glb
sw-asset validate asset.gltf
sw-asset validate asset.swasset.json --report asset.report.json
sw-asset inspect asset.swasset.json --distance 20
sw-asset render asset.glb --output preview.png
sw-asset render asset.swasset.json --distance 20 --pass normal --width 640 --height 480 --output normal.png
sw-asset benchmark asset.glb --iterations 10
```

标准输出是 JSON。检查、验证、渲染或基准命令追加 `--report` 时默认写入同名 `*.report.json`，也可显式指定路径。退出码 0 表示成功，1 表示操作失败，2 表示参数错误；失败报告含 `error.code` 和 `error.message`。对照 `counts`、`bounds`、`payload`、`compatibility` 排查差异；`benchmark` 只测重复加载和实例化的 CPU 平均墙钟时间，不测 GPU。预览通道为 `frame`、`depth`、`normal`、`object_id`；摄像机和灯光取自所选场景，不随 sidecar 根复制。

[能力清单](strataweave.capabilities.json) 的 `features`、`extensions` 和 `textures` 是区分大小写的能力名来源。扩展和纹理必须为 `import: supported` 才能满足必需能力。以目标二进制的 `capabilities --json` 判断 JPEG；静态清单只表明它可选。仅保留 JSON 不代表能渲染。必需能力不足会失败，可选能力不足进入兼容性报告；两组不可重复。CPU 预览结果不能证明 Vulkan 或 DirectX 12 路径已验证。

## C++ 消费

链接 `StrataWeave::GLTF` 并包含 `<engine/resources/asset_contract.hpp>`。在 `omg::asset` 中：

```cpp
auto arm = loadPrefab("asset.swasset.json");
auto draws = instantiatePrefab(arm, 20.f);
auto tip = arm.sockets.at(0).world(arm.scene, arm.instances.at(1));
```

播放动画时先 `evaluateScene(arm.scene, clip, seconds)`，再获取当前实例和附件矩阵。`inspectAsset` 可接收已加载的预制体或文件路径；`validateAsset(path)` 返回 `valid`、`error` 和 `inspection`。`tests/sdk/contract.cpp` 用程序生成的机械装配验证层级、镜像放置、边界切换、碰撞体和拒绝路径，不依赖跨仓库素材。

## 0.2.0 实测互操作

Mandrel 0.6.2 的 `examples/universal/scene.json` 包含两个 1 米立方体。以下命令在空输出目录中执行，`$MANDREL_ROOT` 只用于找到生产端输入，不是 SDK 配置项。

```sh
mandrel export "$MANDREL_ROOT/examples/universal/scene.json" -o asset.glb --preset blender
mandrel convert asset.glb -o scene.gltf --verify-after-write
sw-asset inspect asset.glb --report
sw-asset validate scene.gltf --report
sw-asset render asset.glb --output binary.png
sw-asset render scene.gltf --output external.png
```

两份输出均为 2 个节点、2 个实例、2 个网格、2 个材质、48 顶点、24 三角形，世界 AABB 为 `[-0.5,-0.5,-0.5]` 至 `[2.5,0.5,0.5]`。两张 512² CPU 预览 PNG 逐字节一致。对 GLB 手工附加 v1 sidecar，验证两个根产生 4 个实例，节点 1 的插座为 `(2,0.5,0)`，盒碰撞体中心为 `(2,0,0)`。这不是 Mandrel 自动生成 sidecar 的证明。

另用 `mandrel convert` 将程序生成的 8 节点、2 Skin、2 动画、两个四权重影响组、共享三角形的 glTF 转为 GLB，生产端回读验证通过。静止时网格默认 Morph 为 0.25，第一实例覆盖为 0.75；0.5 秒时 Agent 采样得到第一实例 AABB `(0,0,0.5)` 至 `(1,1,0.5)`，第二实例为 `(0,8,0.5)` 至 `(2,10,0.5)`，覆盖逆绑定、STEP 旋转、三次样条缩放与线性 Morph。此结果不覆盖生产端所有材质扩展、压缩编码或 MGB 原生工程。
