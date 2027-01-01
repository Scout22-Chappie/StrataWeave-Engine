# 资产导入和使用

开启 `SW_BUILD_ANIMATION` 和 `SW_BUILD_IMPORTERS`，链接 `StrataWeave::GLTF`。导入不需要图形上下文。标准 `asset.glb` 独立有效；只有显式传入 `asset.swasset.json` 才启用附加契约。工具运行方式、报告和预算见 [Mandrel 交换契约](MANDREL_INTEGRATION.md)。

```cpp
#include <engine/resources/asset_contract.hpp>
#include <engine/resources/preview.hpp>

void preview(const std::filesystem::path& path, float distance) {
    auto prefab = omg::asset::loadPrefab(path);
    if (!prefab.scene.library.clips.empty())
        omg::asset::evaluateScene(prefab.scene, 0, .5f);
    auto instances = omg::asset::instantiatePrefab(prefab, distance);
    omg::asset::renderPreview(prefab.scene, instances, "preview.png", "frame", 640, 480,
                              prefab.selectScene(distance));
}
```

## 数据选择

- `loadGltfScene` 返回文件中全部场景、共享资源、依赖路径和兼容性报告。没有场景数组时以无父节点的节点为根；有场景但未指定默认场景时用索引 0。`instantiateScene(asset, index, root)` 按根与子节点顺序展开引用，不复制几何。每个 `Instance` 的 `mesh`、`node` 和 `skin` 是源数组索引，缺失时为 `none`。
- `loadStaticMesh`、`loadSkinnedMesh`、`loadMaterial`、`loadAnimationLibrary` 按零基索引选取，先验证完整资产。网格只持材质索引；需要解析这些引用时保留整个 `SceneAsset`。库包含所有动画节点和所选 Skin 的关节表，节点动画无需 Skin。`loadGltfCharacter` 是独立的兼容入口，不用于任意场景。
- animation 库保存父索引、静止 TRS 和初始形变权重。节点保存子索引和当前局部、世界矩阵与权重。`evaluateScene` 每次从静止值采样，随后重新实例化以更新包围盒。`worldVertex` 按形变、关节、世界变换顺序求值，适合离线检查和 CPU 预览。静态包围盒是局部 AABB 的保守仿射变换；形变网格按当前顶点求界。
- `inspectAsset` 统计各类资源及实例；`validateAsset` 返回 `valid`、异常信息和检查结果。必要能力不满足时拒绝；非必需能力见 `report`。通过引擎限制检查不等于通过 Khronos 完整规范测试。请在资产发布时保存 `asset.report.json`，并对比几何、材质、位置和目标后端像素。
- 资产键使用 sidecar 的 `asset_id` 或文件名。共享 CPU 资源使用 [ResourceManager](SCENE.md) 的句柄和快照；保留 `dependencies` 供文件监听器使用。加载器不后台轮询磁盘。组件只保存资源键，应用负责将实例、碰撞体及材质覆盖绑定到世界。

## 输入边界

本地相对 URI 经百分号解码和规范化后必须仍位于源文件目录；拒绝网络地址、绝对路径和外逃链接。支持 base64 数据 URI。单文件最大 128 MiB，JSON 最大 4 MiB，解码数组和外部数据按 384 MiB 预算计费；此值不是整个进程内存上限。遇到失败请保留错误和原始文件，不要将空网格当作成功。详见 [支持范围](GLTF_SUPPORT.md)。
