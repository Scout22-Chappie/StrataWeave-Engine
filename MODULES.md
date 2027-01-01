# 模块和目标

安装组件用 `find_package(StrataWeave 0.2.0 EXACT CONFIG REQUIRED COMPONENTS ...)` 选择。下表目标均省略 `StrataWeave::` 前缀。未选组件不会要求对应开发包。静态库私有依赖仍需在最终链接时可解析，安装配置会查找这些包。

| 组件 | 链接目标 | 接口与直接依赖 |
|---|---|---|
| Foundation | Foundation | GLM、Threads；数学、几何、ECS、场景、任务、资源、输入、事件、原子文件和大世界坐标 |
| Animation | Animation | Foundation；运行时骨架、片段、播放器、可选 Humanoid；不读取文件 |
| Importers | GLTF | Animation、json-c，私有 PNG、ZLIB 和可选 JPEG；含字符适配器、场景、契约、CPU 预览 |
| Physics | Physics | 接口目标，聚合实际构建的物理库；也可直接指定下列子组件 |
| PhysicsCore | PhysicsCore | Foundation；刚体、CCD、关节、查询、检查点 |
| PhysicsStreaming | PhysicsStreaming | PhysicsCore；静态网格、区域、流送接触 |
| CharacterController | CharacterController | PhysicsStreaming；角色和交互 |
| VehiclePhysics | VehiclePhysics | PhysicsStreaming；独立车辆动力学 |
| VehicleGameplay | VehicleGameplay | VehiclePhysics、CharacterController；乘员、车舱及控制 |
| Graphics | Platform、RHI | Foundation、SDL3；Vulkan 1.3 或 Windows DX12 + PNG；着色器为运行时文件 |
| UI | UI | Foundation；来源、消息、表面传递，不链接浏览器或窗口库 |
| Diffusion | Diffusion | Foundation；CPU 推理，不包含模型权重 |

`Agent` 是可安装的工具组件，不是库目标。`sw-asset` 随 Importers 安装，可用 `SW_BUILD_ASSET_TOOL=OFF` 禁用。`SW_BUILD_EXAMPLES` 只为已满足依赖的示例建立目标；`SW_BUILD_BENCHMARKS` 需要 Physics 和 Importers。构建选项与包前缀见 [BUILD.md](BUILD.md)。

## 接入规则

- 引入源码时从目标取得 `engine/...` 暂存头，不把仓库根目录加入父工程 include path。安装时保留同样的头路径。更改选项会清理先前暂存但不再发布的头；安装前缀仍须按配置隔离。
- 保留 `omg` 命名空间和现有 `StrataWeave::GLTF`、`StrataWeave::Physics` 名称。`SOURCE.json` 为历史来源，不参与依赖解析。引擎不读取原游戏目录，也不自动启动或查找 Mandrel。
- 不要依赖某个后端的内部头、着色器构建工具或实现目标。发布接口以 `sw_headers` 和 `sw_publish` 为准；新增独立组件时同步维护安装配置、消费者测试和依赖图。
