# Architecture: Fog

Two kinds of fog share one set of settings on `WorldEnvironment` and agree wherever they meet.

| Kind | Appearance | Range | Runs on |
|---|---|---|---|
| Simple | Haze by distance, fog that settles below a height, brightening toward the sun | Whole view | Every platform |
| Volumetric | Additionally light shafts, shadows in the air, glow around lamps, drifting patches, local volumes | `volumetricFogDistance` (default 128 m); simple fog continues beyond | Desktop by default; elsewhere a game opts in |

Fog is off by default.

---

## 1. Using Fog

```cpp
bird::WorldEnvironment& env = camera->getWorldEnvironment();
env.fogEnabled = true;
env.fogDensity = 0.0005f;       // even haze: 37 % of the light remains after 2 km
env.fogHeightDensity = 0.02f;   // mist added at fogHeight and below
env.fogHeight = 12.0f;          // world height
env.fogHeightFalloff = 5.0f;    // the mist halves every 5 m above
env.volumetricFogNoise = 0.6f;  // drifting patches, moved by the wind settings
```

- **Color.** `fogSkyBlend` of 1 takes the color of the sky behind, so distant ground melts into the horizon; 0 uses `fogColor` alone. A camera without an `environmentMap` always uses `fogColor`.
- **Sun.** The brightest directional light brightens the fog around itself. `fogSunScattering` sets the strength and `fogAnisotropy` the tightness of that glow.
- **Landmarks.** `fogMaxOpacity` below 1 keeps distant shapes visible. `fogStart` keeps the air near the camera clear.
- **Sky.** `fogSkyAmount` is the share of fog beyond `volumetricFogDistance` that covers the sky. Fog nearer than that distance always covers the sky.
- **Platforms.** `volumetricFogMode` is `Automatic` (on for desktop, off for Android and web), `Off` or `On`. `fogEnabled` remains the master switch.
- **Cost.** `volumetricFogQuality` selects the grid: `Low` 80 x 45 x 32, `Medium` 160 x 90 x 64, `High` 240 x 135 x 96 cells.

Values that are out of range or not finite are replaced when rendering. Scenes store every setting; scenes saved before fog existed load with fog off. Debug views are never fogged.

### Local volumes

`FogVolumeComponent` places a box or an ellipsoid of fog at its object, turned with it:

```cpp
auto mist = bird::_own_mk<bird::FogVolumeComponent>();
mist->setShape(bird::FogVolumeShape::Sphere);
mist->setSize(bird::Vector3(12.0f, 4.0f, 12.0f));  // full extent in meters
mist->setDensity(0.12f);
mist->setEdgeSoftness(1.5f);                       // thickens over 1.5 m inward
hollow->addComponent(std::move(mist));
```

Volumes add to the camera's fog, whose densities may both be zero. They appear only where volumetric fog runs, and the nearest 16 in view are drawn. Scenes, streamed cells and Dart support them like any component.

---

## 2. How Fog Is Drawn

| Piece | Role |
|---|---|
| `renders/generic/Fog.h` | Validates settings, builds the shader blocks, selects volumes. No OpenGL, so tests need no window. |
| `passes/GLFogPass` | Uploads the blocks, fills the grid, then fogs the deferred scene and the sky in one fullscreen draw. |
| `GLVolumetricFog` | Owns and fills the volumetric grid. |
| `include/fog.glsl` | `fogTo(P, sky)`: the light fog adds and the share of the background left, for any point. |

The fullscreen pass runs after the skybox and before the forward pass. Transparent surfaces and particles are drawn later and call `fogTo` themselves, per pixel and per vertex respectively. Additive surfaces are only dimmed; adding the fog's own light once more would make them glow.

**Density** is an even haze plus fog that is constant below `fogHeight` and thins exponentially above. Its sum along a ray has an exact formula (`fog::opticalDepth`), so simple fog costs the same at any distance. The height is subtracted from the render origin in double precision, which keeps fog steady millions of meters from the world's origin.

**The grid** divides the view into cells whose depth grows with distance. Each frame:

1. `fog_scatter.frag` computes the density and the scattered light of every cell from the lights of the forward block and one shadow sample per light. It samples a different depth within each cell every frame and blends the result with the previous frame's grid, moved to where the camera looks now. A cut to another view (another camera, or a jump of 20 m) starts afresh.
2. `fog_integrate.frag` adds the slices from front to back. Each draw writes three slices and a small image from which the next draw continues, so no texture is read while being written.
3. `fogTo` samples the grid once, and adds simple fog from the grid's far side onward.

Vulkan runs the same two steps as compute shaders (`fog_scatter.comp`, `fog_integrate.comp`, `VKVolumetricFog`), which write the grid directly; the code they share with the fragment shaders is in `include/fog_scatter.glsl` and `include/fog_integrate.glsl`.

On OpenGL, fragment shaders write several slices of a 3D texture per draw, so OpenGL 4.1, OpenGL ES 3.0 and WebGL 2 all qualify. When a device cannot render to such a texture, the engine logs one warning and uses simple fog. `BIRD_GL_CAPS_DISABLE=volumetricFog` forces that path.

**Interfaces:** `Fog` block at UBO 7, `FogVolumes` at UBO 8, the grid at sampler 14.

---

## 3. Cost

GPU time at 1280 x 720 on a Radeon RX 9070 XT, flying over a 4 km forest:

| Mode | GPU time |
|---|---|
| Off | 0 |
| Simple | 0.01 ms |
| Volumetric, `Low` | 0.10 ms |
| Volumetric, `Medium` | 0.24 ms |
| Volumetric, `High` | 0.49 ms |

The grid's cost does not depend on the resolution; it rises with the number of lights and volumes in view. Phones have not been measured.

---

## 4. Limits

- Sun shadows end at `WorldEnvironment::shadowDistance` (120 m by default), and shafts of light with them.
- Beams thinner than a grid cell appear soft, and quickly moving lights leave a brief trail.
- Fog casts no shadows, and does not appear in environment maps or reflections.
- A game's own forward shaders that include `include/surface_forward.glsl` receive fog once they are baked again.

The demo chooses its fog with `BIRD_FOG=off`, `simple` or `volumetric`.
