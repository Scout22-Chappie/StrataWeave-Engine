# 性能与稳定性基准

`sw-benchmark` 是无头 C++23 微基准，不创建图形设备。依赖 Foundation、Animation、GLTF、PhysicsCore、json-c 和带写入支持的 libpng。所有 GLB、PNG 均按固定公式在进程独占的临时目录中生成，退出时清理，无需游戏资源。

## 运行

从仓库根目录执行，按本机依赖位置补充 CMake 工具链或前缀：

```sh
cmake -S . -B build/bench -G Ninja -DCMAKE_BUILD_TYPE=Release -DSW_BUILD_ANIMATION=ON -DSW_BUILD_IMPORTERS=ON -DSW_BUILD_PHYSICS=ON -DSW_BUILD_BENCHMARKS=ON -DSW_BUILD_TESTS=ON
cmake --build build/bench --target sw-benchmark
build/bench/engine/benchmarks/sw-benchmark --quick --output build/bench/quick.json
build/bench/engine/benchmarks/sw-benchmark --full --output build/bench/full.json
ctest --test-dir build/bench -R '^SDK[.]benchmarks$' --output-on-failure
```

多配置生成器使用 `--config Release`，可执行文件在 `benchmarks/Release/` 下。默认 `--quick`；省略 `--output` 将 JSON 写至标准输出。退出码 0 表示负载及正确性检查完成，1 表示运行失败（见 `error` 与最后一个用例），2 表示参数或报告写入错误。没有硬件相关的时间达标线。

### 同源基线

以同一份 `benchmarks/` 驱动旧版 SDK；`SW_BASELINE_SOURCE` 指向独立的 0.1.0 源码根目录。保持相同编译器、配置、依赖版本、电源模式和模式参数，在同一台空闲机器上交替运行多次。

```sh
cmake -S benchmarks -B build/before -G Ninja -DCMAKE_BUILD_TYPE=Release -DSW_BASELINE_SOURCE=/path/to/StrataWeave-0.1.0
cmake --build build/before --target sw-benchmark
build/before/sw-benchmark --quick --output build/before/quick.json
```

仅比较两份报告中相同参数的实体、大世界、任务和刚体用例，以及 `core_process_peak_kib`。旧版没有通用场景导入接口，不能把缺失项当作零时间。建议比较每次运行的 p50，变化率为 `(新版 / 旧版 − 1) × 100%`，正数表示耗时增加。

## 度量口径

`strataweave.benchmarks.v1` 报告包含 SDK、平台、编译器、配置、硬件并发数、模式和 `results`。各 `*_ms` 记录单次操作的墙钟毫秒数，使用 `steady_clock`，输出 `samples / min / mean / p50 / p95 / max`，分位数取排序后的最近秩。帧、任务和实例化各预热一次，生成文件及准备世界不计时。导入包含读取、解析和解码，不清空文件系统缓存。快速模式以秒级回归为目标，单样本只作观测，不能估计尾延迟。

| `case` | 实际工作及检查 | 快速 / 完整采样数 |
|---|---|---:|
| `entities` | 100、1,000、10,000 个运动实体；`Scene::step` 和所有世界矩阵，逐帧核对位移 | 12 / 300 |
| `large_world` | 10,000 个实体，原点在 ±10¹² 米，验证相机相对坐标仍能区分 0.25 米位移 | 12 / 300 |
| `tasks` | 1 和 4 个工作线程；每批 32 个任务，各拆分 512 个大世界坐标，校验两组结果一致 | 8 / 100 |
| `rigid_bodies` | 256 动态球与固定地板；仅计 `World::step`，验证接触及快照 | 60 / 600 |
| `long_simulation` | 16 动态球，每秒轮流给出向上速度；60 Hz 固定步，检查非有限值、穿透和销毁 | 600 / 216,000 步（模拟 10 秒 / 1 小时，不是实时时长） |
| `triangles` | 导入 10,000、100,000、1,000,000 个索引三角形，核对网格边界和 UV | 1 / 8 |
| `shared_mesh` | 将一个网格实例化至 10,000 个节点，核对世界变换和共享引用 | 8 / 120 |
| `lod` | 10,000 个实例做视锥剔除，按 20、60 米阈值选择 128、32、2 三角形的场景 | 8 / 120 |
| `skinned` | 16 个双关节角色共享网格，求值动画，实例化时逐顶点 CPU 蒙皮并核对形变后的包围盒 | 8 / 120 |
| `texture` | GLB 引用 2048² 和 4096² RGBA8 PNG，核对解码像素、色彩空间和释放 | 1 / 8 |
| `load_unload` | 两次请求同一带纹理场景，分别测量异步请求至就绪、释放句柄及最后租约 | 10 / 500 |

`process_peak_kib` 是整个进程的工作集峰值（Windows）或 RSS 峰值（Linux），包含测试数据生成、分配器和采样开销；`core_process_peak_kib` 在进入资产用例前读取。二者不是逐场景净分配量。`release: passed` 仅证明对应生命周期检查通过：刚体句柄失效、物理世界 PMR 分配归零、缓存索引恢复空闲状态及场景和纹理弱引用过期。它不代表已检测所有内存泄漏，也不要求系统立即回收工作集。

`cpu_frame_ms` 是各行定义的 CPU 工作量，不是端到端渲染帧时间。无头报告中的 `gpu_frame_ms`、`draw_calls`、`peak_vram_bytes`、`shader_compile_ms` 均为 `not_verified`；实例数和选中三角形数不是实测绘制调用数。真实设备和构建测量单列如下。

## 0.2.0 实测

Windows x64，i7-6800K，MSVC 19.52，Ninja Release。相同基准驱动分别编译到 0.1.0 归档和 0.2.0，先各做一次快速检查，再各执行一次 `--full`。下表为完整模式进程内 p50（毫秒），不是多轮独立进程的均值。

| CPU 工作量 | 0.1.0 | 0.2.0 |
|---|---:|---:|
| 100 实体 | 0.0158 | 0.0174 |
| 1,000 实体 | 0.0934 | 0.1123 |
| 10,000 实体 | 1.2108 | 1.4869 |
| 10,000 实体，10¹² 米原点 | 1.6498 | 1.4206 |
| 32 项任务，1 线程 | 1.1401 | 1.0018 |
| 32 项任务，4 线程 | 0.5395 | 0.4380 |
| 256 动态刚体，一步 | 0.2690 | 0.2579 |
| 16 动态刚体，一步，持续 216,000 步 | 0.0123 | 0.0125 |

**普通 10,000 实体用例本轮慢 22.8%。** 其他规模的普通实体用例也变慢，不能据大世界或任务行推断整体加速。核心阶段进程峰值从 13,852 增至 15,244 KiB。应在固定频率和负载下重复测量，并把步进与逐实体矩阵查询分开分析。两版均完成一小时模拟；0.2.0 销毁刚体后计数内存归零。

| 0.2.0 新增负载，无旧版对照 | p50 毫秒 |
|---|---:|
| GLB 1 万 / 10 万 / 100 万三角形 | 1.6702 / 10.4552 / 124.8163 |
| 10,000 个共享实例 | 2.9724 |
| 三档 LOD 与可见性 | 0.4829 |
| 16 个蒙皮实例，动画与 CPU 变形 | 0.6341 |
| 2K / 4K PNG 场景加载 | 22.8539 / 85.9927 |
| 500 次加载至就绪 / 释放 | 0.7113 / 0.0076 |

包含资产阶段的进程峰值 79,140 KiB。纹理、缓存条目和最终租约释放检查通过。不能用该峰值减去旧版核心峰值计算资产系统净内存。

### 物理 GPU 与 Shader

GTX 1050 Ti，640×400 离屏，开启验证，世界效果构建，固定相机与场景；运行 `sw_minimal_scene --benchmark`，不计首次读回，预热 4 帧，采 31 帧。不同 API 的时间戳范围并不保证完全相同。

| 后端 | `draw` 墙钟 p50 ms | GPU p50 ms | 每帧绘制 | 引擎设备本地分配峰值（字节） |
|---|---:|---:|---:|---:|
| Vulkan | 1.1244 | 0.271072 | 4 | 18,731,040 |
| DX12 | 0.6665 | 0.264192 | 4 | 17,563,648 |

未测驱动内部或进程总显存峰值。精简 Vulkan 的 21 个 SPIR-V 变体在空构建目录、并行度 2 下，`cmake --build <目录> --target omg_shaders` 墙钟 28,956.9 ms，含预处理、编译、校验、反射及发布，测量期间另有构建负载。无修改再次调用 530.5 ms，Ninja 报告无需构建。该数字不是单个 Shader 编译延迟。
