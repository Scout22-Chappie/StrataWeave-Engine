# 场景、预制体与 CPU 资源

仅链接 `StrataWeave::Foundation`（GLM 与 Threads）。场景、实体注册表、资源目录和事件分派由各自的所有者线程访问；加载函数在工作线程执行，不能反向调用目录或等待未完成任务。

## 场景

```cpp
#include <engine/scene/scene.hpp>
#include <array>

omg::Scene scene;
auto room = scene.create();
auto lamp = scene.create({{0, 2.5, 0}});
scene.setParent(lamp, room);
scene.entities().add<omg::SceneLight>(lamp);
auto prefab = scene.capture(room);
const std::array changes{omg::PrefabOverride{0, omg::Transform{{6, 0, 0}}}};
auto second = scene.instantiate(prefab, {}, changes);
scene.save("rooms.swscene");
auto restored = omg::Scene::load("rooms.swscene");
```

- `Entity` 包含所有者、槽位和代数。移除后不可复用旧句柄；加载得到新场景和新句柄。`entities().each<A,B>(...)` 查询同时含两个组件的实体；支持只读查询和 `has<A,B>`。查询期间禁止增删实体和组件。
- 局部变换为平移（双精度米）、旋转、缩放。`setParent` 保留局部变换，拒绝环；`children({})` 返回根。`destroy` 使直接子节点成为根，`destroyTree` 删除整支。`worldMatrix64` 返回双精度世界矩阵；`worldMatrix(e, origin)` 先减去原点再转单精度。`setWorldPosition` 反解父级变换，父级不可逆时抛异常。
- `capture(root)` 按广度优先记录一支，索引 0 为根，保留根的局部变换；无参数时按槽位记录整个森林。`instantiate` 按节点索引返回句柄，可把所有根挂到一个父节点。覆盖按顺序添加或替换组件；`MaterialOverride` 只替换已有材质槽。非法覆盖回滚新实体，不改模板或其他实例。
- `ScenePrefab::save/load` 与 `Scene::save/load` 共用 SWSC v1 二进制格式（小端、四元数 XYZW）。保存前校验，临时文件写完后替换；读取上限 64 MiB、262144 节点。拒绝非法引用、环、缺失变换、非法数值、未知版本、截断和尾随数据。只保存组件值和资源键，不打包网格、材质或运行时句柄。
- `MeshRenderer` 记录共享网格键、按槽排列的材质键和形变权重，`SkinnedMeshRenderer` 为同一实体附加皮肤键。`SceneLight` 使用线性颜色，锥角为弧度，范围 0 表示不限制。`Scene::step` 推进局部速度及播放中的 `SceneAnimation` 时钟（秒）。动画采样、绘制和 `SceneBody` / `SceneCollider` 对应的物理对象由应用连接可选模块，Foundation 不执行这些后端操作。

## 异步资源

```cpp
#include <engine/resources/resource_manager.hpp>

omg::TaskSystem pool(2);
omg::ResourceManager cache(pool);
auto file = cache.requestFile(omg::ResourceType::mesh, "mesh.bin");
auto size = cache.requestAfter<std::size_t>(omg::ResourceType::mesh, "mesh.byteCount",
    [](const omg::ResourceManager::Bytes &data) { return data.size(); }, file);
cache.release(file); // 派生资源仍持有输入
cache.wait(size);
auto snapshot = cache.get(size);
cache.release(size); // snapshot 仍可读取
```

- 相同类型和名称的请求复用首次加载函数；表示类型和依赖顺序必须一致。每次请求对应一次 `release`，复制句柄不计引用。`requestAfter` 只能引用已有且仍持有的资源；工作线程按实参顺序接收只读输入，输入失败时不执行派生加载。`dependencies` 返回借用视图，条目被逐出时失效。
- 文件变更由应用检测，调用 `reload(handle)` 异步重新加载本项及所有下游；仍有相关任务运行则返回 `false`。加载函数及其捕获对象须支持重复调用并覆盖任务生命周期。`state`、`error`、`wait` 针对最新尝试，`wait` 重新抛出原异常；`get` 返回最近成功的不可变快照，首次成功前为空。`dispatchEvents` 在所有者线程分发加载、失败和卸载通知。
- 默认最后一个引用释放即移出目录。`releaseAfter(handle, task)` 把一份引用交给任务，终止后由 `collect()` 或 `dispatchEvents()` 回收；目录应存活到回收完成。`references` 包括外部引用、等待回收的引用与依赖边。
- 正数 `setBudget(bytes)` 允许缓存空闲条目，每帧调用 `collect()`，超预算时先逐出最久未使用的空闲项。仍被引用的资源不会强制释放。`residentBytes()` 统计目录当前可读的 CPU 载荷，不含外部快照、临时解码、索引与显存。字节数组按长度计，其余默认 `sizeof(T)`；含堆内存的加载函数可返回 `ResourcePayload<T>{value, bytes}` 指定总额。

## 多房间示例

启用 `SW_BUILD_EXAMPLES=ON`，或用 `cmake -S examples/05_Architecture -B build-rooms -DCMAKE_PREFIX_PATH=<SDK安装前缀>` 独立配置。构建并运行 `sw_05_Architecture [输出.swscene]`。示例用同一个立方体网格的两个材质槽搭建三个房间，分别覆盖地面材质，并计算各房间地面中心的直接漫反射；不需要 GPU 或外部素材。
