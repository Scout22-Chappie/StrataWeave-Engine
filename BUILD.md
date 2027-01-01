# 构建 StrataWeave 0.2.0

需要 CMake 3.25+、支持 C++23 的编译器和标准库、Threads、提供 CMake 配置的 GLM。示例使用 Ninja 单配置生成器；Windows 在 x64 开发者终端运行。Git 检出需 Git；无需原游戏、素材或 Mandrel。

```sh
cmake --preset foundation -DSW_CHECK_HEADERS=ON
cmake --build --preset foundation
ctest --preset foundation
cmake --install build/foundation --prefix build/sdk-foundation
```

仓库根默认构建 Foundation 与 API 测试；嵌入父工程默认不构建测试。`SW_BUILD_TESTS` 控制测试，`SW_CHECK_HEADERS=ON` 额外把每个公开 C/C++ 头作为独立翻译单元编译。不同模块组合、架构、运行库、Debug/Release 和后端请用独立构建目录及安装前缀。

## 选项与依赖

以下主开关默认关闭；按需在配置命令中追加 `-D开关=ON`。依赖库须与编译器和运行库兼容。

| 配置 | 开关和前提 |
|---|---|
| Physics | `SW_BUILD_PHYSICS`；只需核心时关闭 `SW_BUILD_PHYSICS_STREAMING`、`SW_BUILD_CHARACTER_CONTROLLER`、`SW_BUILD_VEHICLE_PHYSICS` 和 `SW_BUILD_VEHICLE_GAMEPLAY` |
| Animation | `SW_BUILD_ANIMATION`；默认带人形配置，`SW_BUILD_HUMANOID=OFF` 仅去掉人形部分，不需文件导入器 |
| Importers | 同时启用 `SW_BUILD_ANIMATION` 和 `SW_BUILD_IMPORTERS`；需要 PNG 1.6+、ZLIB、json-c；`SW_WITH_JPEG=ON` 另需 JPEG；`SW_BUILD_ASSET_TOOL` 默认开启，工具测试需要 Python |
| UI | `SW_BUILD_UI`，不要求图形后端 |
| Diffusion | `SW_ENABLE_DIFFUSION`，CPU 路径，不要启用快速数学 |
| Graphics | `SW_BUILD_GRAPHICS`；SDL3 3.2+、Python 3、`glslc`、`spirv-val`、`spirv-dis`；`SW_GRAPHICS_WORLD_EFFECTS=OFF` 选精简着色器组合 |
| Vulkan | Graphics 默认 `OMG_RHI=Vulkan`，需 Vulkan 1.3 SDK 和支持 Vulkan 的 SDL3 |
| DirectX 12 | 仅 Windows，Graphics 加 `OMG_RHI=DX12`；另需 Windows SDK、PNG 1.6+、`spirv-cross`、`dxc` |
| Headless Runtime | `SW_BUILD_AGENT` 需要 Physics、Animation、Importers；不需要窗口、SDL 或 GPU |

无头构建示例：

```sh
cmake -S . -B build/headless -G Ninja -DCMAKE_BUILD_TYPE=Release -DSW_BUILD_PHYSICS=ON -DSW_BUILD_ANIMATION=ON -DSW_BUILD_IMPORTERS=ON -DSW_BUILD_AGENT=ON
cmake --build build/headless
ctest --test-dir build/headless --output-on-failure
cmake --install build/headless --prefix build/sdk-headless
```

在 Ubuntu 24.04 可安装 `g++-14 ninja-build libglm-dev libjson-c-dev libpng-dev`，配置前设置 `CXX=g++-14`；测试脚本使用 Python 3.9+。Windows 可通过 vcpkg 安装 `glm json-c libpng`，并在首次配置时传入 vcpkg 的 `CMAKE_TOOLCHAIN_FILE`。运行环境需提供第三方动态库；Windows 上请把对应配置的 DLL 目录加入 `PATH`。图形依赖的安装示例见 [CI](.github/workflows/sdk.yml)。

## 验证范围

[独立消费测试](SDK_USAGE.md) 在 Windows/MSVC 和 Linux/GCC 分 Debug、Release 配置：

- `core`：Foundation、Physics、Animation、UI、Diffusion 各自独立。
- `headless`：无 Humanoid 的 Animation、PhysicsCore、Animation + Importers、Headless Runtime。Linux 的导入组合开启 JPEG，Windows 覆盖关闭路径。
- `Vulkan` 和 Windows `DX12`：精简 Graphics 与 Full SDK 各自构建。Full 在无头组合上加 Graphics、UI、Diffusion，保留世界效果。

这些是工作流配置，不是本次运行的通过声明。Linux Vulkan 使用 Mesa Lavapipe 和验证层做离屏测试；托管 Windows 编译、链接图形程序并运行 CPU 测试，图形运行时为 `not_verified`。软件结果不能代表物理 GPU；硬件结果须在具备 Vulkan 1.3 和 `VK_LAYER_KHRONOS_validation`，或支持 Shader Model 6.0 且安装 Windows Graphics Tools 的设备上单独记录：

```sh
ctest --test-dir build/graphics -L gpu -V --no-tests=error
```

检查日志中的实际适配器。加载器、设备或验证层不可用不能记为通过。发布前请用干净检出或 `git archive`，保留现有授权与分发限制。
