# 通用渲染与离屏输出

`Graphics` 依赖 Foundation、SDL3 和所选 RHI，不需要 Importers 或原游戏素材。`StrataWeave::Platform` 提供 `Window`，`StrataWeave::RHI` 提供 `Device`。仅在开启 `SW_BUILD_GRAPHICS` 时查找图形依赖。Vulkan 需要 Vulkan 1.3、glslc；Windows DX12 需要 glslc、SPIRV-Cross、DXC 和 libpng。两者构建时都需要 Python 3.9+、spirv-val、spirv-dis。

## 独立示例

从仓库根目录执行（依赖需已在 CMake 搜索路径内）：

```sh
cmake -S examples/01_MinimalScene -B build/minimal -G Ninja -DSW_SOURCE="$PWD" -DOMG_RHI=Vulkan
cmake --build build/minimal --target sw_minimal_scene
./build/minimal/sw_minimal_scene
```

也可去掉 `SW_SOURCE`，改用 `-DCMAKE_PREFIX_PATH=<已安装的 SDK 前缀>`。Windows 可将后端改为 `-DOMG_RHI=DX12`。示例使用 SDL dummy 窗口、真实离屏设备、透视相机、球和平面、方向光阴影及点光，向当前工作目录写入 `minimal.ppm`。仍需可用的驱动或软件实现及验证层（DX12 为 Windows Graphics Tools）；没有设备不代表验证通过。`SDK.graphics` 还检查真实像素、透明实例交错、遮罩、纹理寻址与资源释放。

`SW_GRAPHICS_WORLD_EFFECTS` 默认开启以兼容旧场景。源码独立示例默认关闭；普通 SDK 构建可传 `-DSW_BUILD_GRAPHICS=ON -DSW_GRAPHICS_WORLD_EFFECTS=OFF`。此时只接受 `Material::Model::Pbr` 网格，不生成旧标签材质、室内和步行后处理变体，也不编译大气、云和植被风动代码。提交旧材质、行星半径、背景雾或步行后处理会报错。`planet_tone.frag` 是保留原文件名的深度感知色调映射变体，精简构建中不包含行星合成。完整构建可混用两类网格。

## 场景约定

- `Frame` 的普通相机使用右手系、裁剪深度 `[0,1]`、投影矩阵 Y 翻转；正交投影设 `orthographic=true`。`eyeWorld` 与模型采用同一坐标系。无需设置气候、行星、座舱或地表参数。`DirectionalLight::direction` 指向光源；最多 16 个局部光，`positionRange.w` 为半径，`colorIntensity.w` 为强度，点光用 `directionOuter.w=-2`，聚光用单位方向、外锥余弦及 `params.x` 内锥余弦。
- `Mesh::finalize()` 后按不可变快照共享。`submitInstance` 按距离选择近/远两个 LOD，分别裁剪相机与阴影视锥。`Draw::instances` 是相对模型的局部矩阵。蒙皮使用同一帧的矩阵调色板，每顶点四个权重；阴影与颜色共用变换。
- 显式选 `Material::Model::Pbr`：线性 RGB 顶点色、UV0、切线及其手性；不解码 `metalRough` 中的旧标签，不改写负 UV。使用 GGX 金属粗糙度、线性自发光因子、基色图、切线法线图（设置 `normalScale`，常用 1）及 ORM（R 遮蔽、G 粗糙、B 金属）。基色 RGBA8 图通常设置 `srgb=true`，法线/ORM 为线性；浮点 RGB 应已线性化。当前双面光栅化，不提供逐材质背面剔除、独立自发光图、UV1 或纹理变换。`Standard` 保留旧标签、图块权重及特效语义。
- `alphaCutoff>0` 为 MASK；`alphaBlend=true` 为非预乘 BLEND，二者互斥。透明度为 `opacity × 基色贴图 alpha`，常量透明度和阈值量化到千分之一。MASK 写深度且阴影沿用阈值；BLEND 不投影、不写深度。直接提交 `Draw` 时须将混合材质的 `castsShadow` 设为 `false`。
- 两后端先画不透明与遮罩，再按变换后网格包围盒中心的相机深度从远到近混合，等深保持提交与实例顺序。透明批次拆为单实例，可与其他批次交错；不透明批次仍为一次实例绘制。该方式不做逐三角形排序；相交透明面、大范围子网格和变形超出原包围盒的情况须拆分几何或另选技术。
- `TextureImage::wrapU/wrapV` 可分别设置 `Repeat`、`Clamp`、`Mirror`，默认 `Inherit` 沿用 `clamp`。使用线性过滤；Vulkan 视设备能力使用各向异性和 GPU mip，DX12 在 CPU 生成 mip，两者不保证像素逐位一致。

## 生命周期与诊断

在窗口线程创建、提交和销毁设备，窗口必须比设备长寿。默认读取可执行文件旁的 `shaders/`，或用 `Device` 第四参数指定完整目录。源码目标 `omg_shaders` 的 `SW_SHADER_DIRECTORY` 属性与安装包的 `StrataWeave_SHADER_DIR` 给出对应目录。每个变体独立跟踪实际包含文件；SPIR-V 验证和接口反射全部成功后才发布清单。DX12 从同一清单转换；Vulkan 在 Debug/RelWithDebInfo 可按清单变更重建已使用的管线。

`Frame::graph()` 可查询 `executionOrder()`、`uses()`、`lifetime()`、`transitions()` 和 `dot()`。`setOptics` 改变图的可达分支；关闭效果后，上一帧栅栏完成再释放不再使用的光学图像。网格和纹理按帧持有，额外网格可用 `residentMeshes` 固定。`Device::stats()` 给出绘制、上传和显式分配统计；不等于驱动总显存。`captureNext` 在下一次成功绘制时同步读回；两后端通用格式为 PPM，DX12 还可写 PNG。`draw` 返回 `false` 表示可恢复跳帧，抛异常后应销毁设备。

`sw_minimal_scene --benchmark` 先保存一次 PPM，再预热 4 帧并输出 31 帧的 JSON 统计。`draw_wall_p50_ms` 包含等待前一帧的时间，`gpu_p50_ms` 使用已完成提交的设备时间戳，设备不提供时间戳时为 `null`。`peak_device_local_bytes` 仅统计采样期间引擎显式设备分配，不是进程显存峰值。
