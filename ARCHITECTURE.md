# StrataWeave 0.2.0 架构

## 依赖方向

下图箭头从消费者指向依赖。每条跨库边都应能从目标链接接口或程序的私有依赖查到；头文件目录不等于二进制组件。

```mermaid
flowchart TD
  Agent[sw-agent] --> GLTF
  Agent --> Core[PhysicsCore]
  CLI[sw-asset] --> GLTF
  GLTF --> Animation
  GLTF --> Codecs[json-c / libpng / zlib / 可选 JPEG]
  Animation --> Foundation
  Gameplay[VehicleGameplay] --> VehiclePhysics
  Gameplay --> CharacterController
  VehiclePhysics --> PhysicsStreaming
  CharacterController --> PhysicsStreaming
  PhysicsStreaming --> Core
  Core --> Foundation
  UI --> Foundation
  Diffusion --> Foundation
  RHI --> Foundation
  Platform --> Foundation
  Platform --> SDL3
  RHI --> SDL3
  RHI --> Backend[Vulkan 或 DX12]
  Foundation --> Libs[Threads / GLM]
```

## 为什么调整边界

- 旧版把 `MotionBank` 文件构造和内存求值放在同一静态库对象，调用了另一库中的 `loadLibrary`。即使只需要内存数据，链接器也可能需要导入器符号。现在文件构造在 GLTF，动画只消费值和借用视图。`SW_BUILD_HUMANOID=OFF` 不编译固定骨架与运动图。
- 原导入入口要求单 BIN、共享角色绑定空间，无法表示独立变换的共享网格。通用路径按文件索引存资源，场景只持引用和世界矩阵；角色适配器保留其烘焙约束、焊接、服装分组及关节形变。两条路径共用类型检查、稀疏修补、变换、动画和 PNG 解码。
- 旧物理库将刚体、区域、角色和乘员一起编译。现在流送适配器依赖刚体核心；角色和车辆动力学可分别选择，玩法依赖两者。通用世界不为创建一个球而链接驾驶舱。
- 通用 PBR 不再借顶点金属度推断游戏标签。旧标签仍由兼容路径解释。精简着色器集不接受世界特效输入，不伪装成完整版。
- 过去 SDK 测试只读一段含 `meshes` 的 JSON。现在跨 `add_subdirectory` 和移动安装前缀编译真实消费者；逐头构建不依靠预编译头。`tests/sdk/boundaries.py` 检测从引擎回指业务层的 include 和 CMake 依赖。

## 数据与线程

- `Scene`、注册表、`ResourceManager` 的目录和物理 `World` 在所有者线程修改。每步结果以已提交状态为准；预算或覆盖失败不是一次成功推进。跨线程读取使用不可变快照或租约。
- 工人线程读取、解码和生成资源；资源视图不借用 json-c 根或文件映射。解码器限制输入、展开数组和外部文件路径。热重载成功后发布新快照，旧句柄持有的快照不被就地改写。
- `SceneAsset` 拥有文件中的网格、材质、层级和动画。`evaluateScene` 修改传入姿态；`instantiateScene` 只返回索引、变换和包围盒。不要在读取同一姿态的同时写入。渲染提交的网格和纹理由共享引用保持到帧结束。
- glTF 与 Agent 使用右手、Y 向上、米、秒、XYZW。通用物理接受任意重力；车辆控制使用局部 Z 向上，示例在显示边界转换。普通场景无需区域 ID。大世界以双精度定位，在渲染原点附近转成浮点。

## 独立运行

`sw-agent` 和 `sw-asset` 是进程入口，不是 Foundation 的服务。Agent 的 JSON 存档包含可重建的实体、资产路径和时钟，不是物理内部检查点，也不是 Foundation 二进制场景。CPU 预览与 GPU RHI 分开验证，二者材质能力见 [导入矩阵](GLTF_SUPPORT.md) 和 [渲染](RENDERING.md)。
