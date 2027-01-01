# 无头场景预览

开启 `SW_BUILD_IMPORTERS`，链接 `StrataWeave::GLTF`。预览由 CPU 光栅化并用 libpng 写出，不依赖窗口、GPU、行星或天气模块。

```cpp
#include <engine/resources/preview.hpp>

void capture(const std::filesystem::path &source) {
    auto scene = omg::asset::loadGltfScene(source);
    omg::asset::renderPreview(scene, "frame.png", "frame", 960, 540);
    omg::asset::renderPreview(scene, "depth.png", "depth", 960, 540);
}
```

`renderPreview(asset, output, pass="frame", width=512, height=512, scene=none)` 同步渲染当前姿态；动画采样用 `evaluateScene`。`none` 表示默认场景。也可在 `asset` 后插入 `std::span<const Instance>`，只绘制指定实例（如 `instantiatePrefab` 选出的 LOD）；相机和灯光仍取自所选场景。请保持节点世界矩阵、实例和变形包围盒与姿态一致。

按场景根及子节点顺序深度优先选取第一台相机，沿局部 −Z 观察、+Y 向上。支持正交、透视及无限远透视；指定宽高比时居中留黑边。无相机则从 +X、+Y、+Z 方向正交取景，自动包围全部实例。左上角为像素原点，背景为黑色。

| pass | PNG 数据（按原始通道读取） |
|---|---|
| `frame` | RGB8，线性光照及混合后裁到 [0,1] 并编码为 sRGB。 |
| `depth` | 灰度 16 位，背景 0。令 `d` 为沿视轴的米制距离，`n`、`f` 为近远裁面。编码 `1 + round(65534 × (f−d)/(f−n))`；无限远改用 `n/d`。越近越亮。 |
| `normal` | RGB8，含法线贴图的世界空间法线；解码为 `2 × RGB / 255 − 1`。 |
| `object_id` | RGB8，`R + 256 × G + 65536 × B` 为节点索引加一，0 为背景。同一节点的多个实例共享 ID。 |

单面剔除考虑镜像变换。`MASK` 按阈值裁剪；`BLEND` 在不透明深度测试后逐像素从远到近混合。非颜色通道取最近可见表面（包括透明度大于零的混合层），不混合 ID、深度或法线。

颜色通道使用金属度/粗糙度 PBR（GGX）、近似环境光、遮蔽和自发光；支持顶点色、两套 UV、纹理变换、切线空间法线及无光照材质。支持方向光、点光和聚光灯；场景无灯时补一盏方向光。仅采样基础纹理层，不生成阴影或执行 GPU 后处理，不能作为 Vulkan/DX12 验证结果。

单边 1–8192 像素，总计不超过 16,777,216 像素。透明层存储随通过深度测试的混合片元数增长。输出目录须已存在；非法参数、越界节点 ID、PNG 写入失败等通过异常报告。
