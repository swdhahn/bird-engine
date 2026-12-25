# Architecture: Foliage

Foliage draws grass, flowers, bushes and trees in the millions with instancing. A `FoliageSystem` on a `Scene` owns prototypes and their instances, culls them per chunk for the camera and every shadow view, thins them smoothly with distance, cross-fades levels of detail into baked impostors, sways them in the wind, and gives solid plants collision.

Everything runs on OpenGL 4.1, OpenGL ES 3.0 and WebGL 2. With Vulkan, Metal and OpenGL 4.6 a compute shader additionally culls single instances (see Culling).

---

## 1. The Pieces

| Type | Header | Role |
|---|---|---|
| `FoliagePrototype` | `foliage/FoliagePrototype.h` | One kind of plant: levels of detail and their screen-size switch points, material, impostor mode, density falloff, wind response, shadows, collision, chunk size. |
| `FoliageMaterial` | `foliage/FoliageMaterial.h` | A `ShaderMaterial` that also names a vertex hook. Defaults to masked, double-sided. |
| `FoliageSystem` | `foliage/FoliageSystem.h` | Component on a `Scene`: prototypes, chunked instances, scatter, edits, raycasts, collision streaming, trample settings, BFOL persistence. |
| `FoliageInteractor` | `foliage/FoliageInteractor.h` | Component that bends grass around its object, leaves trample trails and activates collision streaming. |
| `GLFoliageRenderer` | `renders/opengl/GLFoliageRenderer.h` | Uploads instance buffers, bakes impostors, fills the wind block, updates the trample map and issues the instanced draws. |
| `GLFoliageCuller` | `renders/opengl/GLFoliageCuller.h` | OpenGL 4.6 only: culls instances in a compute shader and writes indirect draws. |
| `VKFoliageRenderer`, `VKFoliageCuller` | `renders/vulkan/` | The same for Vulkan. What both do alike is in `foliage/FoliageFrame.h`, `FoliageCullBatch.h` and `ImpostorAtlas.h`. |
| `FoliageBrush` | `editor/FoliageBrush.h` | Level editor paint and erase brush (B toggles it; Shift erases). |

```cpp
auto grass = bird::FoliagePrototype::create("assets/models/grass_clump.obj");
grass->setMaterial(bird::FoliageMaterial::create(bird::FoliageMaterial::kGrassVertexShader,
                                                 bird::FoliageMaterial::kDefaultFragmentShader));
grass->setDensityFalloff(20.0f, 70.0f, 0.35f);  // start, end, floor
grass->generateLods(2);                          // meshoptimizer, at load time

auto system = bird::_own_mk<bird::FoliageSystem>();
bird::FoliageSystem* foliage = system.get();
scene->addComponent(std::move(system));
const uint32_t id = foliage->addPrototype(grass);

bird::FoliageScatterSettings meadow;
meadow.density = 3.0f;    // per square meter
meadow.splatLayer = 0;    // gated by the terrain's grass layer
foliage->scatterOnTerrain(terrain, id, meadow);
```

---

## 2. Chunks and Rank

Instances group by prototype into square chunks (16 m for plants under 4 m, 64 m otherwise; `setChunkSize` overrides). Inside a chunk they are stored sorted by **rank**, a stable hash of the instance id in [0, 1). Drawing the first N instances of a chunk therefore draws a uniform random subset.

Each instance is a 32-byte GPU record (`FoliageInstanceGpu`): position (3 x float32), rotation quaternion (4 x snorm16), scale and rank (2 x float16), tint, sway phase, stiffness and a dither seed (4 x unorm8), and its id. Each prototype owns one vertex buffer in which every chunk occupies its own range. Neither OpenGL 4.1 nor ES 3.0 has base-instance draws, so a draw rebases the instance attribute pointers (locations 7 to 10) to the chunk's offset. An edit uploads only the chunks it touched. The first upload of a new layer is spread over frames (16384 records each), and buffers of unloaded systems are reused, because drivers stall when megabytes are allocated and freed during streaming.

---

## 3. Culling

Culling is hierarchical and CPU-side: coarse cells of 8 x 8 chunks, then chunks, against the view frustum and the prototype's maximum distance. Each chunk's nearest and farthest camera distances decide which level-of-detail bands it overlaps and how many ranked instances it needs. Cost per view is O(c + d) for c cells and chunks visited and d draws emitted, independent of the instance count.

Shadow views reuse the main camera's position for density and level choice, so shadows match what the camera sees; they stop at `setShadowDistance` and draw `setShadowLodBias` levels cheaper. Grass usually disables shadows.

With Vulkan, and on OpenGL 4.6 (`GLCapabilities::gpuCulling`), the chunk lists then pass through `foliage_cull.comp`: every instance is tested against its density, its band and the frustum, survivors are compacted, and one indirect draw per sub-mesh replaces the chunk draws of a run. Views of fewer than 10000 instances skip this pass, whose fixed cost would exceed its savings. `BIRD_GL_CAPS_DISABLE=gpuCulling` selects the portable path; both show the same plants (`tests/FoliageCullingCheck.h`). The Metal backend does the same from 4000 instances on (`MLFoliageCuller`, `tests/MLFoliageCullingTest.mm`). Instance and triangle counters then report the chunks' totals, an upper bound.

Counters land in `CullingStats` and `FrameStats` (`foliageChunkDraws`, `foliageInstances`, `foliageImpostors`).

---

## 4. Density Falloff

```
kept(d) = 1 - (1 - floor) * smoothstep(start, end, d)
```

The CPU draws a chunk's prefix of instances with `rank < kept(nearest distance)` (exact, by binary search). The vertex hook then evaluates `kept` at each instance's own distance: instances whose rank lies within the fade width below it shrink to nothing, and those above collapse to degenerate triangles. Because ranks are stable, the same blades fade in and out as the camera moves; because the test is per instance, chunk borders never show. Survivors widen by `min(1 / sqrt(kept), 1.8)` so ground coverage holds. A floor of 1 (the default) disables falloff.

---

## 5. Levels of Detail and Impostors

Level i is drawn while the plant's projected size (bounding radius over distance, times the projection scale) is at least `getLodScreenSize(i)`. Levels come from model files (`addLod`) or from `generateLods(count)`, which simplifies level 0 with the vendored meshoptimizer (topology-aware first, sloppy for leaf cards).

Neighboring bands cross-fade over `setCrossfadeWidth` meters with complementary screen-door dither: the outgoing level keeps pixels whose noise is below its fade, the incoming level keeps the rest, so no pixel is drawn twice or missed and the deferred path needs no blending.

Past the last level an impostor takes over when `setImpostorMode` is not `None`:

| Mode | Frames | Quad | Blend |
|---|---|---|---|
| `Billboard` | 16 azimuths (4 x 4 grid) | turns about +Y | two nearest azimuths |
| `Octahedral` | 8 x 8 hemi-octahedral grid | faces the camera | three frames of the grid triangle |

The renderer bakes the atlas on first use (one prototype per frame) by rendering level 0 orthographically into albedo and object-space-normal targets. The bake is cached next to the model as `<model>.impostor.<mode><size>.bird`; where that directory is not writable a warning is logged and the atlas stays in memory. Impostors write albedo, normal, roughness and translucency into the G-buffer, so lights, shadows and image-based lighting treat them like the mesh.

---

## 6. Shaders, Wind and Interaction

A foliage vertex shader defines one function between two includes:

```glsl
#version 450
#include "include/foliage_vertex.glsl"

FoliageVertex deform(FoliageVertex v, FoliageInstance inst) {
    return grassSway(v, inst);   // or treeSway, or anything custom
}

#include "include/foliage_main.glsl"
```

`deform` receives the vertex rotated and scaled to world orientation, relative to the instance origin. Density falloff, band fades and width compensation are applied around it, so a custom hook cannot break them. The fragment stage is a surface shader: include `include/foliage_surface.glsl`, define `surface()`, end with `include/foliage_surface_deferred.glsl`. Stock files: `foliage_static.vert`, `foliage_grass.vert`, `foliage_tree.vert`, `foliage.frag`.

Shadows pair the same vertex hook with `foliage_shadow.frag`, which dithers and alpha-tests, so shadows sway with the leaves and leaf cards cast leaf-shaped shadows.

**Wind** comes from `WorldEnvironment` (`windDirection`, `windStrength`, `windGustStrength`, `windGustScale`, `windGustSpeed`, `windTurbulence`) through the `Wind` block at binding 6. Gusts are value noise scrolling downwind. `grassSway` bends by height squared; `treeSway` combines trunk bend, branch sway and leaf flutter from the vertex's height and distance to the trunk axis. Every sway term depends only on the vertex position, never on its normal, so flat-shaded models (one copy of each corner per face) do not split at their edges.

**Interactors**: up to 16 `FoliageInteractor` spheres nearest the camera reach the shaders each frame; grass bends away from them. With `FoliageSystem::setTrampleEnabled(true)`, a 256 x 256 trample map around the camera records their footprints and recovers over `setTrampleRecoveryTime` seconds.

**Translucency** (`setTranslucency`) is stored as a negative value in the G-buffer's metallic channel; the directional and volume lighting passes add a back-lit and forward-scattering term for it.

| Binding | Contents |
|---|---|
| UBO 6 | `Wind`: direction and strength, gusts, trample region, interactors |
| sampler 13 | trample map (vertex stage) |
| push constants | `FoliagePushConstants`: view-projection, camera, band, density, prototype parameters (128 bytes) |

---

## 7. Collision and Queries

Prototypes declare `FoliageCollisionKind::Capsule` (solid) or `Sensor` (overlaps only) with a radius and height, or `Mesh` for the exact triangles of level 0 (rocks, fallen logs), one shape that all instances share. Each chunk within `setCollisionRadius` (default 128 m) of the camera or an activating interactor gets one static Jolt body holding a compound of every instance's shape; it is released beyond 1.25 times the radius. Bodies use physics layer 5 by default (`setCollisionLayers`).

`raycast` tests instance capsules (or bounding spheres) analytically, so it works whether or not bodies are built. `removeInstance`, `removeInstancesInSphere` and `removeInstancesInRadius` (a vertical cylinder) edit chunks and rebuild only the touched bodies.

---

## 8. Persistence

`saveToFile` writes a BFOL package: each prototype by its model and shader paths, material parameters and settings, plus every instance. Material textures are not stored, since a `Texture` does not know its file. Scenes save a `FoliageSystem` as a sibling `<owner uuid>.foliage.bird` and store its path as `foliageAsset`, like terrain. Prototypes built from in-memory meshes cannot be saved; the save throws a clear error.

---

## 9. Dart

`FoliagePrototype`, `FoliageMaterial`, `FoliageSystem`, `FoliageInteractor`, `FoliageScatterSettings`, `FoliageHit` and `SpatialPartitionSettings` are generated into the Dart API. `addInstances` takes eight floats per instance (x, y, z, yaw, scale, tint, ground alignment, reserved); a `Float32List` crosses as one block copy. `addInstancesOnSlopes` also takes the rise of the ground along X and Z for each instance, which then leans toward the ground's normal by its alignment. `raycast` returns `FoliageHit?`.

---

## 10. Limits and Follow-ups

- Impostor bakes use each material's base color, roughness and vertex normals; custom surface shaders and normal maps are not baked. Base color and metallic-roughness maps apply only to meshes with texture coordinates; an untextured mesh bakes from the constant material values, so a `ShaderMaterial` may keep any data in its custom texture units without tinting the bake.
- Foliage edits from the editor brush are not on the undo stack.
- Tree sway weights are procedural; authored vertex-color weights are issue #50.
- CPU occlusion culling is issue #48; parallel shadow-view culling is issue #52.
