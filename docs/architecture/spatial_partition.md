# Architecture: Spatial Partition

Each `Scene` chooses the structure its renderables are indexed with. The renderer queries that structure for the camera frustum and for every shadow view instead of walking every mesh, so render-queue construction costs O(c + k) for c cells visited and k meshes returned.

---

## 1. Choosing a Structure

```cpp
bird::SpatialPartitionSettings settings;
settings.kind = bird::SpatialPartitionKind::HashedGrid;  // default
settings.baseCellSize = 16.0f;                           // finest level, meters
settings.levels = 3;                                     // 16, 64, 256 m cells
settings.levelRatio = 4;
scene->setSpatialPartitionSettings(settings);
```

| Kind | Suits |
|---|---|
| `HashedGrid` (default) | Open worlds, terrain, props, foliage. |
| `Flat` | Small scenes and reference results: every proxy tested. |

A sub-scene uses its nearest ancestor's partition until it sets its own; the root creates a default hashed grid lazily. Changing settings moves every mesh already indexed into the new structure (O(meshes in the subtree)). Loose octree and BVH strategies are issues #46 and #47.

---

## 2. Index, Not Restructure

The scene tree stays authoritative. A partition stores lightweight proxies (world bounds, the owning `MeshComponent`, its sub-mesh count) and returns every proxy that may intersect a query volume. Results are conservative and exactly match a brute-force frustum test (see `tests/SpatialPartitionTest.cpp`).

The hashed grid places a proxy in the finest level whose cell is at least the larger of its X and Z extents, in the cell holding its center; proxies larger than the coarsest level go to an overflow list. Cells link to the coarser cell containing them, so queries test coarse cells first and skip or accept whole subtrees. Bounds grow while proxies move within a cell and are tightened lazily when a cell loses a proxy.

---

## 3. Static and Dynamic Objects

`WorldObject::setStatic(true)` marks objects that rarely move. The renderer checks dynamic meshes' transform revisions every frame; a static mesh is checked only after its own object moved, so adding or moving m static objects costs O(m). Editing the geometry of an existing mesh rechecks every mesh once, since meshes are shared. Skinned meshes are always dynamic. Terrain chunks are static.

---

## 4. Statistics

`CullingStats` reports `partitionCulled` (sub-mesh draws rejected with their cells, included in `culled`), `partitionCellsTested` and `partitionCellsRejected`; `FrameStats::partitionCulledMeshes` exposes the first to Dart. `setFrustumCullingEnabled(false)` bypasses the partition entirely.

Shadow casters are gathered per shadow view with the same queries, so shadow cost follows what each cascade or light can see rather than the whole world.
