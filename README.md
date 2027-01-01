# StrataWeave Engine

独立 C++23 SDK。`cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release` 默认只要求 Threads 与 GLM；`cmake --build build`、`ctest --test-dir build --output-on-failure`、`cmake --install build --prefix <绝对路径>`。无需模拟、游戏、素材或网络。

- Meridian 需要 `-DSW_BUILD_PHYSICS=ON -DSW_ENABLE_DIFFUSION=ON`。
- 游戏客户端另加 `-DSW_BUILD_GRAPHICS=ON -DSW_BUILD_ANIMATION=ON -DSW_BUILD_IMPORTERS=ON -DSW_BUILD_UI=ON -DOMG_RHI=Vulkan`（Windows 也可选 DX12）。依赖 SDL3、PNG、json-c、Python、glslc、spirv-val、spirv-dis；DX12 另需 spirv-cross 与 dxc。图形测试使用无头设备。
- 消费：`find_package(StrataWeave 0.1.0 EXACT CONFIG REQUIRED COMPONENTS Foundation Physics Diffusion)`。按不同构建类型、ABI、图形后端隔离安装前缀。`SW_BUILD_TESTS` 控制测试。仓库根和 `engine` 都支持源码接入。

锁定发布使用全新检出或 `git archive`，不要从有本地改动的目录发布。`SOURCE.json` 记录迁移来源。仅限本地开发；没有授予新的分发许可。
