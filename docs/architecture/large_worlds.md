# Architecture: Large Worlds & Streaming

A streamed world is a directory of cells. `StreamedWorld` loads the cells near the viewer on worker threads, inserts them into the scene within a per-frame budget, and removes them once the viewer departs. World positions are doubles, so a world may extend millions of meters from its origin.

---

## 1. Opening a World

```cpp
auto world = bird::_own_mk<bird::StreamedWorld>("assets/worlds/island");
bird::StreamedWorld* streamed = world.get();
rootScene->addComponent(std::move(world));

player->addComponent(bird::_own_mk<bird::StreamingSource>());
streamed->finishLoading();  // optional: a loading screen or a teleport
```

Cells load around every `StreamingSource`; without one, around the active camera. Objects of the root scene are always loaded: keep the player, the camera and the sun there.

---

## 2. The World Directory

| File | Contents |
|---|---|
| `world.bird.json` | `WorldManifest`: origin, cell size, load radius and cell list of each layer, foliage rules |
| `foliage.bird` | BFOL package holding the foliage prototypes |
| `cells/<x>_<z>.terrain.bird` | full-detail terrain tile |
| `cells/<x>_<z>.horizon.bird` | the same tile, coarse, for the distance |
| `cells/<x>_<z>.foliage.bird` | painted changes to the grown foliage (BFOV) |
| `cells/<x>_<z>.scene.bird` | objects, in the scene format |
| `cells/<x>_<z>.large.bird` | large objects, on a grid of four cells per side |

Convert a saved terrain with `BuildTools --split-terrain <terrain.bird> <world-dir> [--tile-quads <n>] [--surround]`. File names follow from cell coordinates, so a manifest cannot refer to files outside its directory.

---

## 3. Worlds Without End

The manifest's `mode` states where the ground comes from:

| Mode | Cells with a terrain file | All other cells |
|---|---|---|
| `handmade` | the file | nothing: the world ends there |
| `generated` | not permitted | the generator |
| `blended` | the file | the generator, bent to meet nearby files within `blendWidth` (default 128 m) |

- `BuildTools --new-world <world-dir> [--seed <n>]` writes a generated world.
- `--split-terrain ... --surround` writes a blended one.
- `WorldManifest::makeInfinite` does the same from code.
- `--world-map <world-dir> <map.bmp> [--size <meters>] [--pixels <n>] [--center <x> <z>] [--seed <n>]` draws generated ground from above, to judge a world or to look for a seed.

Manifests of version 1 open as handmade worlds. Cells are numbered with 32 bits, which permits some 5 x 10^11 m in every direction with 256 m cells.

### Writing a generator

The engine supplies two generators. `"land"` makes oceans, regions of different biomes, rivers and lakes (see below). `"noise"` is simple. Its parameter `mountains` raises highlands where a second, slow noise passes a threshold: `{"seed", "octaves", "frequency", "lacunarity", "gain", "height", "start", "full"}`. The ground begins to rise at the noise value `start` and has gained `height` meters at `full`. Without this parameter there are no mountains.

A game with its own ideas (biomes, islands, craters) derives from `TerrainGenerator` and registers the class **before** opening a world:

```cpp
class DuneGenerator : public bird::TerrainGenerator {
   public:
	explicit DuneGenerator(const bird::TerrainNoiseSettings& settings) : m_noise(settings) {}

	void heights(const bird::WorldVector2* positions, size_t count, float* out) const override {
		for (size_t i = 0; i < count; i++) {
			out[i] = m_noise.sampleWorld(positions[i].x, positions[i].y);
		}
	}

   private:
	bird::TerrainNoise m_noise;
};

bird::TerrainGeneratorRegistry::add("dunes", [](const bird::JsonValue& parameters) {
	bird::TerrainNoiseSettings settings;
	settings.ridged = true;
	settings.seed = bird::JsonReader(parameters, "dunes").integer<uint32_t>("seed", 0, 1 << 30);
	return std::make_unique<DuneGenerator>(settings);
});
```

The manifest stores the name and the parameters: `"generator": {"name": "dunes", "parameters": {"seed": 7}}`. Further functions are optional:

- `groundWeights` chooses the four ground layers. The default applies rules of height and slope (`setGroundRules`).
- `foliageDensity` thins the plants of a foliage rule, for clearings or biomes. The function applies to generated cells only.
- `biomeAt` numbers the landscapes. A game reads the number through `StreamedWorld::getBiome(x, z)`, in Dart as well, so that its plants and creatures match the ground.
- `hasWater` and `waterSurfaceAt` tell where water stands and how it runs. The world then draws it (see below). `StreamedWorld::getWaterLevel(x, z)` hands the level to a game, and `getWaterSurface(x, z)` the level plus the swell of the sea at this moment, for swimmers and boats.

**The one obligation:** a result must depend solely on the position and the generator's settings. Neighboring tiles are generated independently, on several threads, and meet without a seam only on that condition. Use `TerrainNoise::sampleWorld`, which neither repeats nor loses precision far from the origin; `sample` does both. `BiomeGenerator` in `test/main.cpp` is a complete example.

Generators are written in C++, because Dart code cannot run on the worker threads. Dart games open worlds whose manifests name a registered generator.

### The land generator

| Parameter | Default | Meaning |
|---|---|---|
| `seed` | 1 | Another seed is another world |
| `regionSize` | 2000 | Typical width of a region of one biome, in meters |
| `oceanSpacing` | 14000 | Typical distance between oceans, in meters |
| `riverChance` | 0.6 | Chance that a river springs where one could |
| `groundRules` | | The four ground layers, as for `"noise"` |
| `biomes` | the seven below | Up to 16 kinds of landscape, see below |

1. **Ocean** (`RegionMap::continent`): one very broad noise decides where the sea is and how high the land lies. The sea stands at height 0.
2. **Regions** (`RegionMap`): the cells of a hexagonal grid with displaced corners, bent by noise. Uplift, warmth, moisture and height at a region's center choose its biome: the first in the list whose climate fits.
3. **Rivers** (`RiverNetwork`): three regions meet at each corner. Water there takes the border toward the lowest neighboring corner on the ocean noise, so rivers follow borders, join, widen and reach the sea. Where every neighbor is higher, a lake forms. Chance omits springs only, hence no river breaks off.
4. **Ground** (`LandTerrainGenerator`): the slow height, the relief of the biomes here (blended near borders), and the valleys that rivers cut. `WaterPiece` holds the level and width of the water.
5. **Water** (`WaterCellLoader`): one sheet of triangles for each cell follows `waterSurfaceAt`, flat on a sea or lake and sloping along a river, so waters join without gaps or overlaps. Triangles are 4 m wide at sea and 2 m wide near rivers and lakes; where the two meet, the finer sheet drops every other corner of its edge. `water.vert` moves the corners as waves that depend on world coordinates alone, and `water.frag` lights each triangle flat, draws surf at sea, slides finer triangles, waves and foam down each river along its `RiverPlace` (meters downstream and from the middle), and lets that foam gather around the stones that the game names in the parameters of `getWaterMaterial()`. A game needs `water.vert`, `water.frag` and `include/water_noise.glsl` among its own shaders. Seen from below, the surface shows the sky through a round window overhead and the depths around it. Water has no effect on physics: a game moves its swimmers itself.

Each entry of `biomes` describes one landscape:

```json
{
  "name": "pine",
  "climate": [{ "uplift": { "min": 0.09 } }, { "warmth": { "max": -0.24 } }],
  "ground": { "height": 36, "hills": 55, "width": 340, "detail": 6, "ridged": false, "seed": 5 },
  "mapColor": [0.14, 0.36, 0.34],
  "colors": { "grass": [0.37, 0.5, 0.33], "soil": [0.54, 0.48, 0.41] }
}
```

- `climate` lists the places where the biome may lie; any one suffices. A place limits `uplift`, `warmth`, `moisture` and `inland` (0 at the coast) by `min` and `max`; the values reach from about -0.6 to 0.6. The last biome has no climate and takes every region that is left.
- `ground` spans about `height` ± `hills` meters above the slow lie of the land, in hills some `width` meters wide with `detail` octaves. `peak` (0 when left out) makes the ground climb toward the middle: by that many meters in a region of usual size, and up to twice as many in a larger area. It is measured from all land with a lower peak (`LandSwell`), so foothills go on rising into the mountains behind them; beside rivers it stays down. Each biome needs a `seed` of its own from 0 to 15; keep it, so that the hills stay when biomes are added or reordered.
- `mapColor` is its color on `BuildTools --world-map`.
- `colors` are those of the first two ground layers, red, green and blue as in a picture. They replace the tints of layers without a texture out to the horizon, and blend across borders. `StreamedWorld::getGroundColorMap(layer)` and `getGroundColorPlacement()` hand the same colors to a game's own shaders, such as those of grass; `terrain.frag` shows how to read them. A generator of your own provides them through `hasGroundColors()` and `groundColorsAt()`.

A biome's number is its place in the list. Without the parameter: alpine, pine, wetland, forest, autumn, deadwood, meadow. By and in the water: 16 beach, 17 riverbank, 18 river, 19 lake, 20 sea.

### Placing things on the ground

`StreamedWorld::getGroundHeight(x, z)` answers even before a cell has loaded. For rocks or villages without end, add a `CellLoader` of your own with `addLayer` and read the ground from `getTerrainSource()`, which is safe on any thread.

### Seeing far

Generated and blended worlds add coarse rings beyond the horizon, by default to 6 km and 16 km (`ringRadii`). A chunk of a ring covers one cell of the level before and disappears once that cell is complete, so no hole shows while cells load. The camera must see as far: `camera->setClipPlanes(0.5f, 20000.0f)`. Keep the near plane at 0.5 m or beyond, since the default of 0.1 m leaves too little depth precision at such distances.

Changing a generator or its parameters after foliage was painted may detach erased plants from the plants they refer to.

---

## 4. Layers and Cells

Each kind of content is a layer of `WorldStreamer` with its own grid, radius and `CellLoader`. Default load radii:

| Layer | Radius | Notes |
|---|---|---|
| terrain | 768 m | collision and full detail |
| horizon | 4096 m (2048 m with rings) | no collision, no foliage |
| rings | 6144 m, 16384 m | cells of 1024 m and 4096 m; not in handmade worlds |
| foliage | 256 m per rule | keep the radius above the prototype's draw distance |
| objects | 384 m | |
| large objects | 1536 m | |

A cell passes through `Queued`, `Loading` (worker thread), `Activating` (a part per frame) and `Active`. It unloads beyond 1.25 times its load radius; that margin prevents repeated loading at a border. A cell that cannot be read becomes `Failed`, is logged, and is tried again once the viewer has left and returned.

`setBudgetMilliseconds` bounds the main-thread time per frame (default 2 ms). One activation step is never interrupted, so a frame may exceed the budget by the length of that step. Builds without threads (WebGL) load one cell per frame on the main thread.

A new content type needs only a `CellLoader`: `load()` runs on a worker and must not touch the scene or OpenGL; the `CellContent` it returns enters the scene through `activate()`.

---

## 5. Terrain, Foliage and Objects

- **Terrain.** Neighboring tiles repeat their border samples and know the next ones (the apron), so heights, normals and layer blending meet without a seam. `TerrainTileSet` selects levels of detail across all loaded tiles at once.
- **Foliage.** Every cell grows its plants from the manifest's rules on a worker. Instance ids derive from the scatter grid, so the same plants return regardless of load order. Only painted differences are stored.
- **Foliage from game code.** `StreamedWorld::growFoliage(prototypes, rules, loadRadius)` adds a foliage layer whose prototypes and rules come from the game rather than the manifest, also from Dart. Its cells grow on worker threads like any other; `getCellScene(layer, x, z)` reaches the foliage of a loaded cell, for instance to clear plants from beneath a building. Such changes are not stored.
- **Objects.** `streamObject` moves an object of the root scene into the world. A dynamic object that crosses a border joins the cell it enters, or the root scene when that cell is not loaded. An object that left its cell is not created a second time when the cell reloads.

`save()` writes edited cells; edited and selected cells stay pinned in the level editor until then.

---

## 6. Double Precision

`WorldVector3` and `WorldAABB` hold doubles. Object positions, physics (Jolt with `JPH_DOUBLE_PRECISION`), the spatial partition and queries use them. Rotation, scale and mesh data remain floats.

Shaders receive floats relative to the **render origin**, a point near the camera that moves in steps of 2048 m. Custom shaders must therefore treat `worldPos` as relative. For patterns that must stay fixed to the ground, add `renderOrigin.xz` from `include/globals.glsl`, which wraps every 65536 m.

---

## 7. Limits

- Navigation meshes do not stream.
- Digging into or painting the ground of streamed tiles is not saved.
- Generated ground is a height per position: no caves, no overhangs, no rivers that follow the land.
- Particle emitter textures, and material overrides that use textures or custom shaders, are not saved with streamed objects.
- Physics broad-phase optimization after large activations is not performed.
