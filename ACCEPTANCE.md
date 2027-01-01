# 0.2.0 验收报告

## 1. 原有问题与根因

动画库的对象文件引用导入器中的函数，使纯内存消费者也可能遇到未解析符号。旧 GLB 入口只接受角色共享绑定空间和单 BIN，无法表达普通实例层级；旧测试只检查 JSON 数组长度。物理的单一归档强制编译角色和车辆玩法。图形路径把顶点字段解释成特定世界标记，且一次构建整个着色器集合。源码头暂存未随组件关闭而清理，安装后也缺乏逐头和迁移覆盖。参见 [架构](ARCHITECTURE.md)。

## 2. 模块依赖变化

Animation 只依赖 Foundation，文件入口归 GLTF；Humanoid 可禁用。Physics 为聚合接口，拆为刚体核心、静态流送、角色、车辆动力学、车辆玩法五个可选择的库。GPU 不依赖 Importers；CPU 预览无需 SDL。Agent 是链接 GLTF 和 PhysicsCore 的可选进程。各组件的源和安装目标见 [模块表](MODULES.md)。

## 3. 修改及新增文件

- 根目录：`CMakeLists.txt`、`strataweave.capabilities.json`、`README.md`、`CHANGELOG.md`、`ARCHITECTURE.md`、`MODULES.md`、`BUILD.md`、`SDK_USAGE.md`、`ASSET_PIPELINE.md`、`GLTF_SUPPORT.md`、`MANDREL_INTEGRATION.md`、`ANIMATION.md`、`PHYSICS.md`、`RENDERING.md`、`AGENT_API.md`、`PERFORMANCE.md`、`SCENE.md`、`PREVIEW.md`、`ACCEPTANCE.md`
- `.github/workflows/`：`sdk.yml`
- `benchmarks/`：`CMakeLists.txt`、`assets.cpp`、`grid.cpp`、`grid.hpp`、`main.cpp`、`stats.hpp`
- `engine/`：`CMakeLists.txt`、`foundation.cmake`
- `engine/animation/`：`clip.cpp`、`clip.hpp`、`humanoid.cpp`、`humanoid.hpp`、`player.cpp`、`player.hpp`
- `engine/cmake/`：`Export.cmake`、`Graphics.cmake`、`Options.cmake`、`Physics.cmake`、`StrataWeaveConfig.cmake.in`
- `engine/ecs/`：`registry.hpp`
- `engine/physics/`：`rigid_checkpoint.cpp`、`rigid_internal.hpp`、`rigid_islands.cpp`、`rigid_joint.cpp`、`rigid_query.cpp`、`rigid_world.cpp`、`rigid_world.hpp`、`stream_contacts.cpp`、`vehicle_cabin.cpp`、`vehicle_cabin.hpp`、`vehicle_controller.cpp`、`vehicle_controller.hpp`、`vehicle_dynamics.cpp`、`vehicle_dynamics.hpp`、`vehicle_medium.cpp`、`vehicle_occupant.cpp`、`vehicle_occupant.hpp`、`vehicle_righting.hpp`、`vehicle_spec.cpp`、`vehicle_spec.hpp`、`vehicle_tire.cpp`、`vehicle_tire.hpp`、`world_toi.cpp`
- `engine/renderer/`：`frame.hpp`、`material.hpp`、`render_graph.hpp`、`render_world.hpp`、`texture.hpp`
- `engine/resources/`：`asset_capabilities.in.hpp`、`asset_contract.cpp`、`asset_contract.hpp`、`glb_reader.hpp`、`gltf_character.cpp`、`gltf_character.hpp`、`gltf_data.cpp`、`gltf_data.hpp`、`gltf_scene.cpp`、`gltf_scene.hpp`、`motion_import.cpp`、`preview.cpp`、`preview.hpp`、`resource_manager.hpp`、`texture_decode.cpp`
- `engine/rhi/`：`CMakeLists.txt`、`draw_list.hpp`、`scene_data.hpp`
- `engine/rhi/dx12/`：`backend.hpp`、`device.cpp`、`pipeline.cpp`、`resources.hpp`、`scene.cpp`
- `engine/rhi/vulkan/`：`scene_gpu.cpp`、`scene_pipeline.hpp`、`scene_textures.hpp`、`transient_images.hpp`
- `engine/scene/`：`persistence.cpp`、`scene.cpp`、`scene.hpp`
- `engine/threading/`：`task_system.cpp`、`task_system.hpp`
- `examples/01_MinimalScene/`：`CMakeLists.txt`、`main.cpp`
- `examples/02_PhysicsSandbox/`：`CMakeLists.txt`、`main.cpp`
- `examples/03_Character/`：`main.cpp`
- `examples/04_Vehicle/`：`CMakeLists.txt`、`main.cpp`
- `examples/05_Architecture/`：`CMakeLists.txt`、`main.cpp`
- `examples/06_Quadruped/`：`main.cpp`
- `examples/`：`CMakeLists.txt`
- `schemas/`：`agent.v1.schema.json`、`strataweave.asset.v1.schema.json`
- `shaders/common/`：`cutout.glsl`、`draw.glsl`、`scatter.glsl`
- `shaders/lighting/`：`brdf.glsl`
- `shaders/material/`：`mesh.vert`、`pbr.frag`
- `shaders/postprocess/`：`bloom.frag`、`shafts.glsl`、`tone.frag`
- `shaders/shadow/`：`filter.glsl`、`shadow.vert`
- `tests/`：`agent.py`、`asset_cli.py`
- `tests/sdk/`：`CMakeLists.txt`、`animation.cpp`、`contract.cpp`、`diffusion.cpp`、`foundation.cpp`、`graphics.cpp`、`header_checks.cmake`、`header_parent.cpp`、`importers.cpp`、`physics.cpp`、`preview.cpp`、`relocate.py`、`scene_asset.cpp`、`ui.cpp`
- `tools/agent/`：`CMakeLists.txt`、`composition.hpp`、`main.cpp`、`protocol.hpp`、`scene.hpp`
- `tools/`：`dx12_shaders.py`、`shader_build.py`、`sw_asset.cpp`

## 4. 已完成并有运行证据

- 独立构建、源码接入、移动 SDK 后编译与运行，Windows 全量目录的源码和安装头清单同为 83 个，逐头单独编译。Animation-only 消费者从内存构建 MotionBank 并求值，无 GLTF、PNG、json-c 链接要求。
- 通用场景、角色兼容入口、构建时可选的 JPEG、资产契约、CLI、CPU 四通道预览、动画分层与过渡、物理查询和检查点、场景持久化、资源依赖及重载。六个示例均运行，另有程序生成的机械关节、插座和碰撞体测试。
- 27 个本地 stdio 操作。对黑盒测试实际成功请求和响应及失败响应运行 Draft 2020-12 校验；覆盖加载、添加物理、调材质、播放动画、固定步进、截图、查询、保存恢复和拒绝越界路径。
- 显式 PBR 材质、逐轴寻址、透明实例排序、效果关闭后的资源回收。按变体生成 Shader 依赖；Ninja 对 PBR 片段记录 7 个依赖项，未修改重建无需编译。DX12 调试三角形不再提前分配整个场景的目标。

## 5. 部分完成

图形世界效果开关按兼容组合裁剪，不是每个特效单独的库。GPU PBR 的贴图和顶点输入是导入模型的子集。Sidecar 将碰撞体解析为描述，不自动创建物理对象。Agent 组件有明确白名单，使用独立 JSON 场景，不是 Foundation 全部组件的远程反射。LOD 在同一个文件的多个场景间选择，不是异步分级下载。

## 6. 未完成或未验证

不提供 Draco、Meshopt、BasisU 转码、压缩块直接上传、完整 EXR/KTX2 规范、扩展材质的渲染效果、任意 glTF 到双后端的自动提交或所有可选效果的独立编译。未运行 GitHub 托管矩阵的全部排列；没有实测进程总显存峰值、跨厂商 GPU 一致性或 Linux 物理 GPU，均为 `not_verified`。未改变原有授权或创建发布标签。

## 7. 实际构建组合

| 组合 | 本机证据 |
|---|---|
| Foundation Only | Windows Release，裁剪源码及移动安装 |
| Foundation + Physics | Linux Release，完整物理及单独 PhysicsCore，源码及移动安装 |
| Foundation + Animation | Windows Release，带/不带 Humanoid 的源码与移动安装；Windows Debug 独立链接 |
| Foundation + Animation + Importers | Linux Release，JPEG 开启，源码及移动安装；Windows 全量测试覆盖 JPEG 关闭 |
| Foundation + Graphics | Windows Release DX12 完整与精简；Linux Release Vulkan 精简 |
| Foundation + UI | Windows Release，源码及移动安装 |
| Foundation + Diffusion | Windows Release，源码及移动安装 |
| Full SDK | Windows Release Vulkan，完整与精简 Shader，完整配置另做安装迁移消费 |
| Headless Runtime | Linux Release 源码及移动安装；Linux Debug 另启 UI、Diffusion、示例与 JPEG，无窗口 |

Windows 为 MSVC 19.52、GTX 1050 Ti 物理 GPU；Linux 为 WSL2 内隔离 Arch 根、GCC 16.2，Vulkan 用 Mesa llvmpipe（软件）。Windows 两后端与 Linux Vulkan 均开启验证。测试依赖采用独立第三方包；运行时无原游戏代码或素材路径。导入缺少动画、Agent/基准缺少上游的配置均按预期拒绝。

## 8. 测试统计

| 验收批次 | 通过 | 失败 |
|---|---:|---:|
| Windows Vulkan 全量与全部示例、工具、微基准 | 20 | 0 |
| Windows Vulkan 精简 GPU 子集 | 2 | 0 |
| Windows DX12 完整、精简各 5 | 10 | 0 |
| Windows Debug Animation | 3 | 0 |
| Linux Debug 无头 | 17 | 0 |
| Linux Release 软件 Vulkan | 5 | 0 |
| Windows 全量迁移后外部消费者 | 10 | 0 |
| Windows 五种独立组合，源码和迁移两轮 | 18 | 0 |
| Linux 四种独立组合，源码和迁移两轮 | 34 | 0 |
| 合计 | 119 | 0 |

统计为各验收配置的最终 CTest 执行次数，同名用例跨配置重复，不将调试重跑、额外 CLI 调用、Schema 检查或独立性能进程累加。GPU 测试检查离屏像素和验证层错误，不以创建窗口作为成功条件。

## 9. 资产兼容矩阵

[完整矩阵](GLTF_SUPPORT.md) 分离解析、保留和实际渲染。实测包含 GLB、外部 BIN 和图片、多缓冲、交错和稀疏、镜像、共享网格、实例、多个 Skin 与影响组、Morph、逆绑定、插值及姿态、PNG 8/16、JPEG、RGBE、EXR 扫描线、KTX2 RGBA8 与 BC1/3/5 子集。仅保留材质扩展 JSON 不计作渲染通过。

## 10. 性能前后对比

[测量口径与全表](PERFORMANCE.md)：同一基准驱动，普通 10,000 实体帧 p50 从 1.2108 增至 1.4869 ms；256 刚体一步从 0.2690 降至 0.2579 ms。216,000 步和 500 次加载释放校验通过。100 万三角形导入 p50 124.8163 ms；旧版没有同等入口，不填虚假基线。

## 11. Mandrel 联调

使用 Mandrel 0.6.2 的实际 `export` 和 `convert`。两材质静态装配的 GLB、glTF+BIN 数量、世界包围盒一致，CPU 预览 PNG 字节相同。多 Skin 机械夹具经 Mandrel 导出后，比较 0.5 秒姿态、形变权重、逆绑定与边界。v1 sidecar 为消费端手工配套，非生产端自动生成。见 [实测与命令](MANDREL_INTEGRATION.md)。

## 12. 限制与建议

优先分析普通场景实体遍历回退；针对目标 GPU 用实际材质集建立自动提交及逐像素差异检查。把依赖扩展的生产资产列为必需能力，避免可选回退掩盖美术差异。发布前在托管平台执行完整矩阵，按配置和 ABI 隔离安装前缀。
