# 消费 StrataWeave SDK 0.2.0

接入时只链接所需目标，不要把仓库根目录加进公共包含路径。下例从内存采样一个机械节点的平移，不读取外部文件，不需要 Importers。

`CMakeLists.txt`：

```cmake
cmake_minimum_required(VERSION 3.25)
project(Probe LANGUAGES CXX)
if(SW_SOURCE)
  set(SW_BUILD_ANIMATION ON)
  add_subdirectory("${SW_SOURCE}" strataweave EXCLUDE_FROM_ALL)
else()
  find_package(StrataWeave 0.2.0 EXACT CONFIG REQUIRED COMPONENTS Animation)
endif()
add_executable(probe main.cpp)
target_link_libraries(probe PRIVATE StrataWeave::Animation)
```

`main.cpp`：

```cpp
#include <engine/animation/clip.hpp>

int main() {
    using namespace omg::animation;
    Channel slide{0, Path::translation, Interpolation::linear,
                  {0, 1}, {{0, 0, 0, 0}, {2, 0, 0, 0}}};
    Clip clip{"slide", 1, {slide}};
    Transform pose[1];
    sample(clip, 0.5f, pose);
    return pose[0].translation.x == 1.0f ? 0 : 1;
}
```

源码模式：将 `SW_SOURCE` 指向仓库根或其 `engine` 目录。安装模式：先构建带 Animation 的 SDK，把**整个安装前缀**移到新位置，再将新前缀加入 `CMAKE_PREFIX_PATH`。以下命令在 SDK 根执行，假设应用放在相邻的 `probe` 目录：

```sh
cmake -S ../probe -B build/probe-src -G Ninja -DCMAKE_BUILD_TYPE=Release "-DSW_SOURCE:PATH=$PWD"
cmake --build build/probe-src
cmake -S . -B build/anim -G Ninja -DCMAKE_BUILD_TYPE=Release -DSW_BUILD_ANIMATION=ON -DSW_BUILD_TESTS=OFF
cmake --build build/anim
cmake --install build/anim --prefix build/prefix-a
cmake -E rename build/prefix-a build/prefix-b
cmake -S ../probe -B build/probe-pkg -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_PREFIX_PATH:PATH=$PWD/build/prefix-b"
cmake --build build/probe-pkg
```

## 组件与运行时文件

- `Foundation`、`Animation`、`Physics`、`UI`、`Diffusion` 分别链接同名 `StrataWeave::` 目标。Foundation 自动可用。目标传递 C++23 需求，不必修改父工程的全局标准或复制 SDK 编译参数。
- `COMPONENTS Importers` 导入 `StrataWeave::GLTF` 和依赖的 Animation。普通 glTF/GLB 可用 `<engine/resources/gltf_scene.hpp>` 中的 `omg::asset::loadGltfScene`；附带契约使用 `<engine/resources/asset_contract.hpp>` 中的 `loadPrefab`。
- `COMPONENTS Graphics` 提供 `StrataWeave::Platform` 和 `StrataWeave::RHI`。安装包的 `StrataWeave_SHADER_DIR` 指向该后端的着色器及清单。将整个目录复制到可执行文件旁的 `shaders/` 或把该路径作为 `omg::Device` 的 `shaderRoot` 传入。源码模式的复制示例见 [消费测试](tests/sdk/CMakeLists.txt)。
- 依赖由消费端的包管理器或系统提供。移动 SDK 不会打包第三方动态库或驱动；保持工具链、架构和配置一致，切换前缀请新建消费端构建目录。

## 重现独立消费检查

在已配置编译器、依赖和 Ninja 的终端中从仓库根运行；输出目录必须尚不存在。配置项可用额外的 `-D` 参数传给两个消费项目。

```sh
python tests/sdk/relocate.py build/check-cpu --config Release --profiles foundation physics animation importers ui diffusion headless
python tests/sdk/relocate.py build/check-vk --config Debug --backend Vulkan --profiles graphics full
```

Windows 可选 `--backend DX12`。可追加 `--jpeg` 检查 JPEG 依赖。没有可用设备时 `--compile-only-gpu` 只编译链接图形检查，仍运行 CPU 测试，GPU 标记为 `not_verified`。

每个组合先构建独立 `add_subdirectory` 消费者，再安装、移动前缀并移走原源码和构建目录，最后用 `find_package` 重建。两边都检查逐头编译、API 链接与运行、父目录设置及未链接 SDK 的 C++17 目标。脚本还比较公开头清单并检查 Ninja 命令未引用旧路径。Headless 与 Full 另从构建树和移动后的安装树运行 Agent 测试。
