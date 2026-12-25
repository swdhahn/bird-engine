# Architecture: Rendering Pipeline

Bird Engine renders through an abstract pipeline interface (`bird::GraphicsPipeline`); three backends implement it completely and draw the same images: OpenGL (`bird::gl::GLPipeline`), which runs everywhere, Vulkan (`bird::vk::VKPipeline`) on desktop systems and Metal (`bird::metal::MLPipeline`) on Apple Silicon Macs. The renderer is **deferred by default**, with a **forward pass** for every surface that deferred shading cannot express. Every feature works on OpenGL 4.1, without compute shaders or storage buffers. Sections 1 and 2 describe the OpenGL frame; [section 8](#8-vulkan-renderer) tells where Vulkan differs, and [section 9](#9-metal-renderer) where Metal does.

---

## 1. Frame Overview

```
 GraphicsPipeline::buildRenderQueue      spatial partition query + frustum culling, bucketing, sorting
 gatherShadowCasters                     one partition query per shadow view
 GLFoliageRenderer::prepareFrame         instance uploads, impostor bakes, wind block, trample map, foliage culling
 planShadows                             cascades + atlas tiles, CPU only
        |
        v
 1. Shadow pass      caster depth (meshes, then instanced foliage) -> directional atlas (4 cascades)
                                  -> local atlas (spot: 1 tile, point: 6 tiles)
 2. G-buffer pass    opaque + masked lit surfaces, then instanced foliage -> RT0, RT1, HDR (emissive), depth
 3. Depth copy       G-buffer depth -> HDR target depth renderbuffer
 4. Lighting pass    fullscreen: IBL (or uniform ambient) + directional lights (+ cascaded shadows)
                     volumes: point spheres, spot cones, additive into HDR
 5. Skybox pass      HDR environment cubemap at depth = 1.0 (GL_LEQUAL, no depth write)
 6. Fog              volumetric grid (when enabled), then fullscreen fog over scene and sky
 7. Forward pass     unlit / force-forward opaque, transparency back to front,
                     then batched CPU billboard particles (GLParticleRenderer); applies fog itself
 8. Debug lines      into HDR
 9. Post-process     exposure + ACES tone map (or G-buffer debug view) -> LDR,
                     then FXAA -> default framebuffer
10. UI               orthographic overlay, untouched by post-processing
```

**Shadow range:** `WorldEnvironment::shadowDistance` (default 120 m) sets how far directional cascades reach; the value is clamped to `[1, camera far plane]`. Smaller values give sharper shadows nearby.

**Camera projection:** `Camera::setFieldOfViewDegrees` (default 70) and `Camera::setClipPlanes` (default 0.1 to 1000) change the projection at runtime. `worldToScreen` / `worldToViewport` project a world point for nameplates and markers (the `z` component is the distance in front of the camera, negative behind); `isOnScreen` tests visibility; `viewportToWorldDirection` builds picking rays.

Each pass occupies its own class under `src/renders/opengl/passes/`; `GLPipeline::renderWorld` only orchestrates them. `GLRenderState` caches fixed-function state, and each pass declares the complete state upon which the pass depends.

---

## 2. Render Targets (`GLRenderTargets`)

| Target | Format | Contents |
|---|---|---|
| RT0 | `SRGB8_ALPHA8` | base color (rgb), ambient occlusion (a) |
| RT1 | `RGBA16F` | octahedral normal (xy), roughness (z), metallic (w) |
| HDR | `RGBA16F` | emissive written by the G-buffer pass; every light accumulates on top |
| Depth | `DEPTH24_STENCIL8` texture | world position is reconstructed from depth and the inverse matrices |
| LDR | `RGBA8` | tone-mapped, sRGB-encoded input to FXAA |

The HDR texture is attached both to the G-buffer framebuffer (as RT2) and to the HDR framebuffer, which owns a separate depth renderbuffer. After the G-buffer pass, depth is blitted into that renderbuffer. Light volumes and forward surfaces can therefore depth-test while the lighting shaders sample the G-buffer depth texture, avoiding any sampling/attachment feedback loop.

---

## 3. Materials (`bird::Material`)

Materials follow the glTF **metallic-roughness** model:

- **Factors:** base color (rgba), metallic, roughness, emissive color and strength, alpha cutoff, normal scale, occlusion strength.
- **Texture slots (`TextureSlot`):** `BaseColor`, `MetallicRoughness` (glTF packing: G roughness, B metal), `Normal`, `Occlusion`, `Emissive`. The slot value equals the sampler binding. Base color and emissive textures load as sRGB through `ResourceManager::loadColorTexture`; data maps load linear through `loadTexture`.
- **Routing (`classifyMaterial`):**

| Material | Bucket | Pass |
|---|---|---|
| `Lit` + `Opaque` / `Masked` | `Deferred` | G-buffer, sorted by material then front to back |
| `Unlit`, or `setForceForward(true)` | `ForwardOpaque` | forward, before transparency |
| `Transparent` / `Additive` | `Transparent` | forward, sorted back to front, no depth writes |

A material owns a small std140 uniform block, re-uploaded only after a setter changes a value. A shader variant per texture combination is avoided: a `textureMask` bitfield tells the shaders which slots hold textures. `MeshComponent::setMaterial` and `setAllMaterials` override materials per component, leaving the shared, cached `Mesh` untouched.

**Baking:** `AssetLoader` writes version 2 material files (`src/build-tools/MaterialFormat.h`) holding PBR factors, the glTF alpha mode, double-sidedness, and texture roles. Meshes gain a tangent stream (xyz plus handedness). Legacy unversioned Blinn-Phong files still load: diffuse becomes base color, shininess maps to roughness, and the first texture becomes the base color map. Models rebake automatically when the source is newer or the material files predate version 2.

---

## 4. Lights (`bird::LightComponent`)

| Type | Geometry | Deferred evaluation | Shadows |
|---|---|---|---|
| `Directional` | host -Z axis | fullscreen pass | 4 cascades, practical split scheme, bounding-sphere fit with texel snapping (no shimmer) |
| `Point` | host position, `range` | sphere volume | six faces in the local atlas; the shader selects the face by major axis |
| `Spot` | host -Z axis, inner/outer cone | cone volume | one perspective tile in the local atlas |

- **Radiance** equals `color * intensity`. Point and spot lights fall off with the inverse square of distance, windowed smoothly to zero at `range`.
- **Volumes** rasterize both faces with depth test `GREATER` and depth clamping, so only surfaces inside the volume are shaded, including when the camera stands inside the light.
- **Forward lighting** uses a uniform block of up to 32 lights: every directional light, then visible local lights nearest the camera first (`selectForwardLights`).
- **Shadow atlases** are single `DEPTH32F` 2D textures with hardware comparison (`sampler2DShadow`) and 3x3 PCF, clamped inside each tile. `ShadowAtlas` is a power-of-two quadtree allocator; local lights are prioritized by projected size, degrade to smaller tiles under pressure, and finally render unshadowed. Acne is controlled by slope-scaled polygon offset in the caster pass, plus per-light depth and normal-offset biases in texel units.
- **Ambient light** and **exposure** are configured per camera through `WorldEnvironment` (`ambientColor`, `ambientIntensity`, `exposure`).

---

## 5. Shader Interfaces (`src/renders/generic/GpuLayouts.h`)

Every block is mirrored by a C++ struct whose std140 offsets are pinned with `static_assert`.

| Binding | Block / sampler | Contents |
|---|---|---|
| UBO 0 | `Global` | projection, view, their inverses, camera position, screen size, ambient, exposure, near/far, debug view, `timeParams` (x: seconds since start, wrapped hourly; y: frame delta; z: frame index) |
| UBO 1 | `Material` | PBR factors, texture mask, flags |
| UBO 2 | `Lights` | 32 `GpuLight` entries, counts |
| UBO 3 | `Shadows` | 64 shadow matrices, atlas rectangles, texel sizes, cascade splits |
| UBO 7, 8 | `Fog`, `FogVolumes` | camera fog, local fog volumes (see [Fog](fog.md)) |
| push | `ObjectConstants` / `LightVolume` / `ShadowConstants` | per-draw model data (at most 128 bytes) |
| samplers 0..4 | material slots | see `TextureSlot` |
| samplers 5..7 | G-buffer | albedo, normal, depth |
| samplers 8..9 | shadow atlases | directional, local |
| samplers 10..12 | IBL maps | diffuse irradiance cubemap, specular prefiltered cubemap, 2D BRDF integration LUT |
| sampler 14 | fog grid | 3D: light and transmittance up to each cell |

Shared GLSL lives in `assets/shaders/include/` (`globals`, `material`, `pbr`, `lights`, `shadows`, `gbuffer`, `fog`). The BRDF is Cook-Torrance with GGX distribution, height-correlated Smith visibility, and Schlick Fresnel. Vertex inputs use fixed locations for every mesh: position 0, normal 1, uv 2, tangent 3. Meshes without tangents fall back to a derivative-based tangent frame.

### Surface shaders (`ShaderMaterial`)

A `ShaderMaterial` replaces the standard PBR fragment stage with a shader that defines `SurfaceSample surface(SurfaceInput i)` and then includes exactly one entry point:

- `include/surface_deferred.glsl` for an opaque lit material. The sample is written to the G-buffer and lit by the deferred lights, shadows and image-based lighting.
- `include/surface_forward.glsl` when the material is unlit, transparent, additive, or `setForceForward(true)`. The same lights shade the sample in the forward pass.

`include/custom_material.glsl` supplies `SurfaceInput` (world position, normal, tangent, uv), `customParams[16]` and `customTexture0` through `customTexture4`. Those five samplers are the standard material slots, so `standardSurface(i)` still reads them as base color, metallic-roughness, normal, occlusion and emissive. The parameter block is a std140 uniform at binding `UBO_BINDING_CUSTOM_MATERIAL` (5). `setParameter` / `getParameter` address one `vec4`. There is no vertex hook: the engine vertex stage (`mesh.vert`, or `mesh_skinned.vert` when the mesh is skinned) stays in place, and shadow casters use the depth path.

Author the shader as Vulkan-style GLSL under `assets/shaders/` and bake it with `BuildTools`, the same way as an engine shader. Debug builds hot-reload the baked program and swap it on the materials that name that path. Terrain uses this path (`assets/shaders/terrain.frag`): layers occupy `customParams[0..7]` and `customTexture1..4`, and the free `customParams[8]` carries height blend, slope projection and macro variation. See [Terrain](terrain.md).

---

## 6. Debugging

- **Active renderer:** `APPLICATION->getRendererName()` (C++ and Dart) returns "OpenGL", "Vulkan", "Metal" or, without graphics, "headless". The sample game shows it in its overlay.
- **G-buffer views:** set `WorldEnvironment::debugView` to 1 (albedo), 2 (normals), 3 (roughness/metallic), or 4 (linear depth). The demos cycle views with **V** and accept `BIRD_DEBUG_VIEW=n`.
- **Frame statistics:** `APPLICATION->getFrameStats()` (C++ and Dart) returns the last completed frame's draw calls, triangles, shadow and UI draw calls, visible, culled and hidden meshes, shadow casters, lights, and frame time. Backends count draws through `frame_stats::recordDraw`.
- **Frame capture:** `BIRD_CAPTURE=/path/frame.ppm BIRD_CAPTURE_FRAME=120` writes the finished frame as a binary PPM. Add `BIRD_FRAME_STEP=0.0166667` to advance time by that many seconds per frame, whatever the frame rate, so that captures of separate runs or backends show the same moment.
- **GPU times (Vulkan):** the profiler lists each pass as `GPU <pass>`, a frame or two late. The same names label the passes in Xcode, RenderDoc and validation messages.
- **Metal:** `MTL_DEBUG_LAYER=1 MTL_SHADER_VALIDATION=1` turns on Apple's validation. `BIRD_ML_GPU_TIMES=1` prints the average GPU time of every render pass, vertex and fragment work apart, every 240 frames.
- **Shader variant:** `BIRD_GL_SHADER_TARGET=410`, `460` or `es300` forces the GLSL variant a context uses.
- **Capability fallbacks:** `BIRD_GL_CAPS_DISABLE=depthClamp,srgbWriteControl,linearDepthFiltering,volumetricFog` forces the fallback paths that OpenGL ES devices take, on any context.

---

## 7. OpenGL Profiles: Desktop GL, OpenGL ES and WebGL

One GL backend serves every OpenGL family. The CMake option `BIRD_GL_PROFILE` picks the API at build time:

| Profile | API | Function loading | Default for |
|---|---|---|---|
| `DESKTOP` | OpenGL 4.1+ core | GLEW | Linux, Windows, macOS |
| `ES` | OpenGL ES 3.0+ | Linked directly | Android, iOS, Emscripten (WebGL 2) |

`src/renders/opengl/GLApi.h` is the only header that includes GL declarations, and it selects the platform header for the profile. Optional features are detected at run time by `GLCapabilities`, so the passes branch on flags rather than `#ifdef`:

| Capability | Desktop | OpenGL ES | Fallback when absent |
|---|---|---|---|
| `depthClamp` | 3.2+ | `GL_EXT_depth_clamp` | Clamp requests are ignored; geometry past near/far clips |
| `srgbWriteControl` | Core | `GL_EXT_sRGB_write_control` | sRGB attachments always encode, so nothing to toggle |
| `debugOutput` | 4.3+ / `KHR_debug` | 3.2+ / `KHR_debug` | Not enabled |
| `halfFloatRenderTargets` | Core | 3.2+ / `EXT_color_buffer_(half_)float` | `GLRenderTargets` fails fast with a clear error |
| `volumetricFog` | Core | As `halfFloatRenderTargets` | Simple fog, without local volumes (see [Fog](fog.md)) |
| `linearDepthFiltering` | Core | Never | Depth textures without compare mode filter with `NEAREST` |

On ES and WebGL, 8-bit gray, gray-alpha and RGB textures upload as RGBA, since those APIs accept only exact internal-format pairings and WebGL has no swizzles. Uniforms are written with `glUniform*` on the bound program, which every API version supports.

To test the ES profile on a Linux desktop, configure with `-DBIRD_GL_PROFILE=ES` (requires the GLES and EGL development packages, e.g. `libgles-dev libegl-dev`); GLFW then opens an OpenGL ES 3.0 context through EGL.

---

## 8. Vulkan Renderer

Start a game with `--renderer vulkan`. The backend is built on desktop systems unless CMake is given `-DBIRD_RENDERER_VULKAN=OFF`, needs Vulkan 1.2 with dynamic rendering and synchronization2, and looks for the Vulkan loader when the game starts, so a binary also runs where there is none. On macOS it runs on MoltenVK (see [Building from Source](../getting_started/building_from_source.md)).

What a frame contains is decided in shared code, above all `GraphicsPipeline::prepareWorldFrame()`, `foliage/FoliageFrame.h` and `generic/FogFrame.h`; a backend only records it. A further backend starts from the same places.

### The frame

| Step | Difference from OpenGL |
|---|---|
| Foliage culling | A compute shader culls all views in one batch before the first pass |
| Shadows | One render pass per atlas, whatever the number of views |
| Fog grid | Two compute dispatches instead of draws into slices |
| G-buffer | Depth is `D32_SFLOAT` |
| HDR | Lighting, sky, fog, forward surfaces, particles and debug lines share one render pass. Depth is tested and sampled at once, read-only, so it is never copied. A second pass begins only when something must write depth |
| Tone mapping | Submitted before the window's image is acquired, so the GPU need not wait for the display |
| Window | FXAA and the UI in one pass |

Rigid meshes that share mesh and material become one instanced draw, and shadow casters one per mesh (`generic/DrawBatches.h`). They read their transforms per instance (`mesh_instanced.vert`, `shadow_depth_instanced.vert`). Skinned meshes and `ShaderMaterial` surfaces are drawn one by one.

### The parts

| Type | Role |
|---|---|
| `VKContext` | What everything shares: device, caches, frames, uploads |
| `VKDevice` | GPU, allocator (VMA) and queue. Numbers submissions, and destroys objects once the GPU is done with them |
| `VKFrames` | Two frames in flight: command buffers, frame memory, GPU timer |
| `VKCommands` | Records draws. Keeps bindings and state, and passes on only what changed |
| `VKFrameMemory` | Uniform blocks, instance transforms and staging copies that live for one frame |
| `VKPipelineCache` | Pipelines by program, vertex layout, state and target formats; compiled ones are kept between runs in the user data directory |
| `VKDescriptors` | Descriptor sets, reused while their contents are the same |

### Coordinates

The CPU side keeps OpenGL's conventions. `BuildTools` ends every SPIR-V vertex stage with a remapping of depth from [-1, 1] to [0, 1], and offscreen images store their rows in OpenGL's order, so shaders need no `#ifdef`. Only the window pass flips its viewport.

### Resource bindings

| Set | Contents |
|---|---|
| 0 | Uniform blocks, at the bindings of section 5, with dynamic offsets |
| 1 | Engine textures: samplers 5 to 14 |
| 2 | Material textures: samplers 0 to 4 |
| 3 | Compute shaders only: storage buffers 0 to 4, storage image 5 |

Shaders name only the binding; `BuildTools` assigns the set.

### Validation

Debug builds turn on the validation layer where it is installed and log its messages; `BIRD_VK_VALIDATION=0` or `=1` overrides that in any build. The tests treat a message as a failure.

---

## 9. Metal Renderer

`--renderer metal` selects it on Macs with Apple Silicon and macOS 13 or newer; OpenGL remains the default. The CMake option `BIRD_ENABLE_METAL` (on by default on macOS) builds it. It lives in `src/renders/metal/` and mirrors the classes of the OpenGL backend under the prefix `ML`. Its headers need Objective-C++, except `MLBackend.h`.

**Shaders.** There are no Metal-only shaders. `BuildTools` bakes a Metal variant of every GLSL stage, with OpenGL's conventions kept: clip space is converted in the vertex stage, and row 0 of a render target is its bottom row. CPU code, shadow atlases and shaders therefore need no special case. Front faces become clockwise, and the pass that draws into the window flips the image. Bindings follow one fixed map, shared by the baker and the renderer in `MLSlots.h`.

**Frames.** `MLContext` records a frame into one command buffer and lets the CPU run up to three frames ahead. Draws run later than they are recorded, so data the GPU may still read is never overwritten: each change of a uniform block goes to a new slice of `MLFrameArena`. `MLRenderEncoder` wraps a render pass and leaves out redundant state changes.

**What differs from OpenGL:**

- Lighting, skybox, fog, transparent surfaces, particles and debug lines share one render pass, so the GPU keeps the HDR image in tile memory between them. FXAA and UI share another.
- Views of at least 4000 foliage instances are culled per instance by `foliage_cull.comp`, and drawn indirectly. All views of a frame share one compute pass.
- Materials that are not masked draw with a fragment stage that cannot discard, so the GPU skips pixels that nearer surfaces hide. A custom surface shader may discard on its own and is exempt.
- Depth-only draws of opaque meshes have no fragment stage.

---

## 10. Backend Status

| Feature | OpenGL (`GLPipeline`) | Vulkan (`VKPipeline`) | Metal (`MLPipeline`) | DirectX 12 |
|---|---|---|---|---|
| **Status** | Complete (desktop GL and OpenGL ES 3.0) | Complete on desktop; tested on macOS (MoltenVK) only so far | Complete (Apple Silicon, opt-in) | Stub |
| **Shading** | Deferred + forward, PBR, HDR | Same | Same | None |
| **Shadows** | Cascaded, spot, point (atlas) | Same | Same | None |
| **Shader source** | Baked `.bird` (GLSL 410/460, GLSL ES 300) | Baked `.bird` (SPIR-V) | Baked `.bird` (MSL 2.3) | Planned |

---

## 10. Known Limitations and Next Steps

- Masked (alpha-tested) mesh materials cast fully opaque shadows; the mesh shadow path does not sample textures. Foliage casters are alpha-tested (see [Foliage](foliage.md)).
- Environment IBL is global per camera (`WorldEnvironment::environmentMap`); localized reflection probes are a future extension.
- MSAA is unavailable with the deferred path; FXAA remains the anti-aliasing solution, and TAA is the natural successor.
- Light volumes draw one call per light; instancing becomes worthwhile beyond a few hundred lights.
- Vulkan records commands on one thread, which takes one to two milliseconds per frame; `FrameBufferBuilder` has no Vulkan implementation, and nothing in the engine uses it.
- On OpenGL ES devices without `GL_EXT_depth_clamp`, shadow casters behind a light's near plane and light volumes past the far plane are clipped.

See [Spatial Partition](spatial_partition.md) for how meshes are indexed and queried, and [Foliage](foliage.md) for the instanced foliage path, its shader interfaces (UBO 6, sampler 13) and G-buffer translucency.
