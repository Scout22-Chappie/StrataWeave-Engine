# 变更记录

## 0.2.0 — General Purpose Real-time Engine SDK

- 新增通用 glTF 2.0 场景、共享实例、蒙皮与 Morph、材质绑定、侧车契约、CPU 预览、`sw-asset` 和可选本地 `sw-agent`。基础包仍不引入图形或资产编解码依赖。
- Animation 可直接从内存运行；可关闭 Humanoid。文件构造与 `loadLibrary` 的声明职责转至 Importers。调用文件入口时包含 `engine/resources/gltf_character.hpp` 并链接 `StrataWeave::GLTF`，仅链接 `Animation` 不提供文件 I/O。
- 新增 `PhysicsCore`、流送、角色、车辆动力学及玩法目标；原 `Physics` 目标仍可用。增加刚体查询、关节、检查点和自定义重力。
- Foundation 提供层级场景持久化、预制体覆盖及异步资源依赖管理。显式写死旧 Registry 模板类型的消费者改用 `SceneRegistry` 或 `auto&`。
- GPU 增加不借用旧顶点标签的 PBR 路径、透明实例排序和独立纹理寻址，允许不编译世界效果。旧材质路径需保留世界效果开关。
- 提供独立示例、真实资产与离屏像素检查、跨平台 CI、移动安装消费和可复现实测。0.1.0 的精确包请求须更新到 0.2.0；公开结构和静态库布局已变，调用方需要重新编译，不能混用二进制。

## 0.1.0

从原项目抽取独立 SDK，提供 Foundation 与可选物理、动画、角色导入、图形、UI 和扩散组件。来源见 `SOURCE.json`。
