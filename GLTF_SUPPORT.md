# glTF 2.0 支持范围

下表针对 `omg::asset::loadGltfScene` 和随 Importers 发布的 CPU 预览器。GPU 列描述可由调用方映射到 `Frame` 的能力，**不表示存在自动 glTF → GPU 场景转换或完全一致的像素结果**。可机读版本见 [能力清单](strataweave.capabilities.json)。

| 内容 | 导入及运行时 | CPU 预览 | Vulkan / DX12 |
|---|---|---|---|
| GLB / JSON glTF | 2.0；BIN、相对 URI、base64、多 Buffer、交错和稀疏数据 | 共用导入器 | 不直接读文件 |
| 场景 | 多场景、层级、共享网格、实例、TRS、仿射 Matrix、镜像 | 场景选择、相机、逆转置法线、切线手性 | 通过模型矩阵和实例缓冲提交 |
| 图元 | TRIANGLES，有无索引均可，多图元与材质槽；其余拓扑拒绝 | 深度、背面剔除、逐像素混合 | 透明实例按深度排序 |
| 顶点 | POSITION、NORMAL、TANGENT、COLOR_0 RGB(A)、TEXCOORD_0/1 | 顶点色与透明度、两套 UV | 通用 PBR 使用 RGB、UV0 |
| 蒙皮 | 多 Skin、各自关节列表及逆绑定；最多 8 组 4 权重，在全部组上归一化 | 所有影响组参与变形 | 单组 4 影响，不能静默截断 |
| 形变及动画 | 每图元至多 256 目标，POSITION/NORMAL/TANGENT 增量，默认权重和节点覆盖；多片段、TRS、weights、STEP/LINEAR/CUBICSPLINE | 先形变后蒙皮；每个采样时刻重新求世界变换 | GPU 蒙皮；形变由调用方预处理 |
| 材质 | 金属粗糙度、独立 AO、法线、基色、自发光、双面、OPAQUE/MASK/BLEND | 线性空间 GGX、独立纹理、遮罩与混合 | PBR 基色、法线、打包 ORM、自发光因子；双面光栅化 |
| 采样 | 分轴 Repeat、Clamp、Mirror，保留过滤参数和变换 | 基础层最近或双线性，先解码 sRGB 再插值 | 线性及 mip；无逐纹理 UV 变换 |
| 扩展 | `KHR_texture_transform`、`KHR_materials_emissive_strength`、`KHR_materials_unlit`、`KHR_lights_punctual`、`EXT_mesh_gpu_instancing` 的标准 TRS 数据 | 对应采样、无光照、自发光、点/聚光/方向光和实例 | 只提供基础渲染接口 |
| 仅保留 | 材质上的 clearcoat、transmission、ior、sheen、anisotropy 等扩展 JSON | 按核心材质回退，报告差异 | 不声明对应扩展效果 |

`extensionsRequired` 中未实现的扩展直接报错，包括 Draco、Meshopt 和 BasisU。可选扩展使用 `extensionsUsed` 生成兼容性记录；根、场景、节点、网格、图元、材质、相机、灯光、皮肤的 `extras` 和 `extensions` 保存为 JSON 字符串。此模型不是可逐字往返的 glTF 编辑器。扩展的自定义顶点属性不作为通用顶点通道。节点矩阵不得和 TRS 同时出现；拒绝非仿射、剪切与不可分解矩阵。角色入口的单皮肤、烘焙网格、嵌入 PNG 等限制不适用于通用场景。

## 图像

- glTF 核心为 PNG 和 JPEG。PNG 8 位保留 RGBA，16 位保留浮点精度。JPEG 通过 `SW_WITH_JPEG=ON` 使用 libjpeg；未编入时 `inspect` 返回 `not_decoded`，`validate` 和需要该纹理的预览明确失败。基色和自发光的 RGB 从 sRGB 转线性；Alpha、法线和 ORM 保持线性。图像按源索引与色彩用途缓存。
- 非核心图像供本地工作流使用，不能据此推断其他 glTF 消费者可读。Radiance 支持 −Y +X RGBE 平铺及新式扫描线 RLE。OpenEXR 支持 v2 单部件扫描线、RGB(A) HALF/FLOAT、NONE/ZIPS/ZIP（zlib），不支持深度、瓦片或多部件。二者作为线性浮点处理。
- KTX2 读取显式 Vulkan 格式的二维基础层：RGBA8、BC1、BC3、BC5 UNORM；压缩块在 CPU 展开。不是 Basis Universal 转码器，不使用超压缩和原生 GPU 压缩上传。颜色解释按材质绑定。纹理单边最大 4096。

`SDK.importers` 检查完整带蒙皮 GLB 与旧入口，`SDK.scene_asset` 检查外部文件、共享几何、稀疏访问、PNG、镜像和错误路径，`SDK.contract` 检查机械关节附件、碰撞体和 LOD，`SDK.preview` 和 `SDK.asset_cli` 检查实际输出像素。单项通过不等于完整规范认证。
