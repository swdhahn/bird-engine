# Terrain

Terrain is a height field cut into chunks. One `HeightField` is the source of truth. Meshes, static colliders, height queries, raycasts and navmesh baking all read that grid. The component lives on a `Scene` object and creates one child per chunk.

---

## 1. The Pieces

| Type | Header | Role |
|------|--------|------|
| `HeightField` | `terrain/HeightField.h` | Regular grid of heights in meters. Edits, bilinear queries, normals, and a full-resolution raycast. |
| `TerrainNoise` | `terrain/TerrainNoise.h` | Seeded fractal noise used by `HeightField::generate`. `sampleWorld` is the variant for unbounded worlds: precise far away and never repeating. |
| `TerrainGenerator` | `terrain/TerrainGenerator.h` | Interface with which a game invents the ground of an endless world: see [Large Worlds](large_worlds.md). |
| `TerrainMesher` | `terrain/TerrainMesher.h` | Chunk positions, normals and geomipmap index lists. Pure CPU; the tests call it directly. |
| `TerrainLod` | `terrain/TerrainLod.h` | Picks a level per chunk from the viewer distance and keeps neighbors within one level. |
| `TerrainSplatMap` | `terrain/TerrainSplatMap.h` | RGBA8 control map, four layers, normalized weights. |
| `TerrainMaterial` | `terrain/TerrainMaterial.h` | `ShaderMaterial` running `assets/shaders/terrain.frag`. |
| `TerrainComponent` | `terrain/TerrainComponent.h` | Builds the chunks, follows the owner, rebuilds edits, selects LOD and uploads the control map. |

A heightmap authored as a 16-bit PNG (`<name>.height.png`) bakes to `BHGT` and loads through `HeightField::loadHeightmap`. A whole terrain saved with a scene uses the separate `BTRN` package described below.

---

## 2. Layout

`TerrainSettings::chunkQuads` is a power of two. The field must be `(chunks * chunkQuads + 1)` samples on each axis, so neighboring chunks share their edge samples and the seam is one set of vertices. `lodLevels` levels are legal when `2^lodLevels <= chunkQuads`. Level L keeps every `2^L`-th vertex. An edge whose neighbor is one level coarser is stitched to that neighbor's step, so the mesh has no cracks and no T-junctions.

Positions in a chunk are relative to the chunk origin. The terrain itself spans the owner's world position plus `[0, sizeX]` on X and `[0, sizeZ]` on Z. The owner's rotation and scale are ignored. After `init`, a change in the owner's world translation moves every chunk by the same delta.

Collision is optional. When it is on, each chunk gets a static Jolt heightfield. Jolt requires at least four samples on a side, so `chunkQuads < 4` with collision enabled is rejected at construction. The same value can be set again after `init`; a different value throws, because the bodies already exist. `castShadows` updates the shared material immediately. `lodDistance` is the viewer distance where level 1 begins, and each further level doubles that distance.

---

## 3. Edits

`HeightField::setSample` records an inclusive dirty rectangle and bumps a revision. On the next `process`, the component expands that rectangle by one sample (so normals on the border stay shared with the neighbor) and rebuilds every chunk the rectangle touches. A sample that lands exactly on a chunk boundary rebuilds both chunks. The rebuild replaces positions, normals and the chunk bounds, and replaces the static collider with `RigidBodyComponent::setShape`. A navmesh is not updated; call `buildNavMesh` again.

`paintLayer` paints a circle in meters. The splat brush is an ellipse in UV on a non-square terrain, which is what keeps the brush round on the ground. `TerrainSplatMap::paint` with a single radius remains a circle in UV. The material uploads the first control map in full and later edits with `Texture::updateRegion` (`glTexSubImage2D`) over the dirty texels. The control map is clamp-to-edge, linear, and has no mipmaps.

`raycast` tests the two triangles of every grid cell at full resolution, from either side, and returns the closest hit in world space. Showcase painting uses this ray, so a coarse level of detail cannot move the brush off the true surface.

---

## 4. Shading

`terrain.frag` is a surface shader. It includes `custom_material.glsl` and `surface_deferred.glsl`. No extra samplers are bound.

| Slot | Contents |
|------|----------|
| `customTexture0` | Control map. RGBA weights of layers 0..3. |
| `customTexture1..4` | Layer albedo, sampled in world space. |
| `customParams[i]` | Layer i: tiling in meters, roughness, metallic, and 1 when a texture is set. |
| `customParams[4 + i]` | Layer i tint, linear. |
| `customParams[8]` | Height-blend sharpness, triplanar slope in degrees, fade width in degrees, macro strength. |

A sharpness of zero leaves the splat weights unchanged. Any other value multiplies each weight by `exp(sharpness * (noise - 0.5))` and renormalizes, which breaks up soft layer borders. Slope projection blends world-space XZ toward the dominant vertical axis with `smoothstep`, so cliffs show the albedo upright. Macro strength 0 leaves the color alone; strength 1 multiplies by a low-frequency world-space variation. The defaults are sharpness 6, slope 40 degrees, width 18 degrees and macro strength 1.

`TerrainLayer::albedoPath` is the asset path stored in the package. A `Texture` does not remember where it was loaded from, so the path has to live on the layer. On load, a non-empty path is resolved with `ResourceManager::loadColorTexture` when a resource manager exists.

---

## 5. Persistence

Saving a scene with `SceneSerializer::saveSceneToFile` writes a sibling `BTRN` package and stores its path on the component as `terrainAsset`. The scene JSON also stores `lodDistance`, `collision` and `castShadows`. Those three override the values inside the package, so a scene can retune LOD or shadows without a new height field. Chunk layout and the collision flag cannot change after `init`.

The package is little-endian. Heights are `uint16` quantized across `[minHeight, maxHeight]`; a flat field stores zeros and dequantizes with a height scale of zero. Version 2 may add an apron: the samples just outside the field, which let neighboring tiles compute identical border normals. Version 1 files still load. The splat block is RGBA8. Four layers follow, each with a tint, tiling, roughness, metallic and an albedo path. The reader rejects a bad magic, an unknown version, implausible dimensions, a truncated file and trailing bytes.

Chunk objects are ephemeral. `serializeEntityNode` skips them, so a saved scene does not contain a mesh child per chunk and a prefab diff does not treat those children as overrides. `init` builds the chunks again. An in-memory `serializeSceneToJson` has no scene directory; a terrain with no asset path then fails the save, because there is nowhere to put the package.

---

## 6. What Stays Out

The following are deliberately not part of this terrain:

- Texture arrays, extra samplers, a custom vertex stage, geomorphing and screen-space LOD.
- Holes, navigation areas and editor brushes. Terrain larger than one component streams in tiles: see [Large Worlds](large_worlds.md). Grass and trees are a separate system: see [Foliage](foliage.md), whose `scatterOnTerrain` reads the splat map. Terrain chunks are marked static for the [spatial partition](spatial_partition.md).
- Skirts within a terrain. Stitching already closes the cracks; only the distant horizon tiles of a streamed world carry skirts.

`buildNavMesh` bakes one level of detail for the whole field through the existing navmesh path. Coarser levels bake faster; finer levels follow the ground more closely.
