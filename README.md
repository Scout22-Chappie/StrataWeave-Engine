# StrataWeave Engine 0.2.0

面向实时三维应用与无头自动化的 C++23 SDK。默认只构建 Foundation 与测试，依赖 CMake 3.25+、GLM 和 Threads。无需原游戏、原素材、Mandrel 或网络服务。

```sh
cmake --preset foundation
cmake --build --preset foundation
ctest --preset foundation
cmake --install build/foundation --prefix build/sdk
```

按需启用物理、动画、场景导入、Vulkan 或 DirectX 12、UI 与 CPU 扩散推理。源码可接入仓库根或 `engine/`；安装包用 `find_package(StrataWeave 0.2.0 EXACT CONFIG REQUIRED COMPONENTS Foundation)`。按构建类型、ABI 和图形后端隔离前缀。

## 使用路径

- [构建与 CI](BUILD.md) · [安装和源码接入](SDK_USAGE.md) · [模块](MODULES.md) · [架构](ARCHITECTURE.md)
- [导入和实例化](ASSET_PIPELINE.md) · [glTF 与贴图矩阵](GLTF_SUPPORT.md) · [Mandrel 契约与 sw-asset](MANDREL_INTEGRATION.md) · [机器可读能力](strataweave.capabilities.json)
- [场景和资源](SCENE.md) · [动画](ANIMATION.md) · [物理](PHYSICS.md) · [GPU 渲染](RENDERING.md) · [CPU 预览](PREVIEW.md)
- [本地 Agent](AGENT_API.md) · [基准](PERFORMANCE.md) · [变更记录](CHANGELOG.md) · [0.2.0 验收报告](ACCEPTANCE.md)

启用 `SW_BUILD_EXAMPLES=ON` 构建已启用模块对应的 [示例](examples/)。`01_MinimalScene` 需要 Graphics；`02_PhysicsSandbox` 需要 PhysicsCore；`03_Character` 和 `06_Quadruped` 需要 Animation；`04_Vehicle` 需要 VehicleGameplay 和 Importers；`05_Architecture` 只需 Foundation。机械装配、Socket、LOD 和夹具见 `tests/sdk/contract.cpp` 与 `tests/sdk/importers.cpp`，测试数据均在运行时构造。

锁定发布请使用无本地改动的检出或 `git archive`。`SOURCE.json` 记录迁移来源。仅限本地开发；没有授予新的分发许可。
