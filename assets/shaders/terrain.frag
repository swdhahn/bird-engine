#version 450

// Terrain splat surface (bird::TerrainMaterial), a ShaderMaterial shader:
//   customTexture0      control map, RGBA = weights of layers 0..3 (uv)
//   customTexture1..4   layer albedo textures
//   customParams[i]     layer i: x tiling (meters per repeat), y roughness,
//                       z metallic, w 1 when the layer has a texture
//   customParams[4 + i] layer i: rgb tint (linear), w 1 when customTexture1 + i
//                       is a map of the layer's color over the world instead
//   customParams[9]     the color maps: x 1 / width in meters, y and z the world
//                       X and Z where one of their repeats begins
//   customParams[8]     x height-blend sharpness (0 leaves weights unchanged)
//                       y slope in degrees where side projection begins
//                       z width in degrees of the fade onto that projection
//                       w macro-variation strength (0 unchanged, 1 full)
#include "include/custom_material.glsl"

// Lattice points repeat every 256 cells, which keeps the sine argument small and
// lets uvs wrap (see worldUv).
float hash(vec2 p) {
    p = mod(p, 256.0);
    return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453);
}

float valueNoise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    return mix(mix(hash(i), hash(i + vec2(1.0, 0.0)), u.x),
               mix(hash(i + vec2(0.0, 1.0)), hash(i + vec2(1.0, 1.0)), u.x), u.y);
}

// 0 on flat ground, 1 once the slope has passed the fade in customParams[8].
float sideWeight(vec3 normal) {
    float slope = degrees(acos(clamp(normal.y, 0.0, 1.0)));
    float start = customParams[8].y;
    float end = start + max(customParams[8].z, 1e-3);
    return smoothstep(start, end, slope);
}

// Projection plane coordinates in meters: top-down XZ, blended toward the
// dominant vertical axis so cliffs receive the same texture upright.
vec2 projectSurface(vec3 worldPos, vec3 normal) {
    vec2 side = abs(normal.x) > abs(normal.z) ? worldPos.zy : worldPos.xy;
    return mix(worldPos.xz, side, sideWeight(normal));
}

// Texture repeats at a projected position. The render origin is a multiple of
// 2048 m, so adding it modulo 256 repeats keeps textures and noise in place
// when the origin moves, without the precision loss of large uvs.
vec2 worldUv(vec2 projected, vec2 projectedOrigin, float tiling) {
    float t = max(tiling, 1e-3);
    return projected / t + mod(projectedOrigin / t, 256.0);
}

// Height-blend noise repeats with the layer textures, a few meters apart. Far
// ground cannot show it, so its 16 hashes fade out over this range (meters).
const float HEIGHT_BLEND_NEAR = 120.0;
const float HEIGHT_BLEND_FAR = 200.0;

// Place in the color maps, exact far from the origin of the world too.
vec2 colorMapUv(vec2 worldXz) {
    float scale = customParams[9].x;
    if (scale <= 0.0) return vec2(0.0);
    return (worldXz + mod(renderOrigin.xz - customParams[9].yz, 1.0 / scale)) * scale;
}

vec3 layerAlbedo(sampler2D albedoMap, vec4 params, vec4 tint, vec2 uv, vec2 mapUv) {
    if (tint.w > 0.5) return textureLod(albedoMap, mapUv, 0.0).rgb;
    vec3 color = tint.rgb;
    if (params.w > 0.5) color *= texture(albedoMap, uv).rgb;
    return color;
}

vec4 blendHeights(vec4 weights, vec2 uv0, vec2 uv1, vec2 uv2, vec2 uv3, float viewDistance) {
    float sharpness = customParams[8].x *
                      (1.0 - smoothstep(HEIGHT_BLEND_NEAR, HEIGHT_BLEND_FAR, viewDistance));
    if (abs(sharpness) < 1e-5) return weights;
    weights.r *= exp(sharpness * (valueNoise(uv0) - 0.5));
    weights.g *= exp(sharpness * (valueNoise(uv1) - 0.5));
    weights.b *= exp(sharpness * (valueNoise(uv2) - 0.5));
    weights.a *= exp(sharpness * (valueNoise(uv3) - 0.5));
    return weights;
}

SurfaceSample surface(SurfaceInput i) {
    vec2 projected = projectSurface(i.worldPos, i.normal);
    vec2 origin = projectSurface(renderOrigin.xyz, i.normal);
    vec2 uv0 = worldUv(projected, origin, customParams[0].x);
    vec2 uv1 = worldUv(projected, origin, customParams[1].x);
    vec2 uv2 = worldUv(projected, origin, customParams[2].x);
    vec2 uv3 = worldUv(projected, origin, customParams[3].x);

    // uv 0 and 1 fall on the centers of the border texels, so neighboring
    // world tiles, which share them, blend without a seam.
    vec2 controlSize = vec2(textureSize(customTexture0, 0));
    vec4 w = texture(customTexture0, (i.uv * (controlSize - 1.0) + 0.5) / controlSize);
    w = blendHeights(w, uv0, uv1, uv2, uv3, distance(i.worldPos, viewPos.xyz));
    w /= max(w.r + w.g + w.b + w.a, 1e-4);

    vec2 mapUv = colorMapUv(i.worldPos.xz);
    vec3 albedo =
        w.r * layerAlbedo(customTexture1, customParams[0], customParams[4], uv0, mapUv) +
        w.g * layerAlbedo(customTexture2, customParams[1], customParams[5], uv1, mapUv) +
        w.b * layerAlbedo(customTexture3, customParams[2], customParams[6], uv2, mapUv) +
        w.a * layerAlbedo(customTexture4, customParams[3], customParams[7], uv3, mapUv);

    float macro = clamp(customParams[8].w, 0.0, 1.0);
    float variation = 0.85 + 0.30 * valueNoise(i.worldPos.xz * 0.03 + mod(renderOrigin.xz * 0.03, 256.0));
    albedo *= mix(1.0, variation, macro);

    SurfaceSample s;
    s.albedo = vec4(albedo, 1.0);
    s.normal = i.normal;
    s.roughness = dot(w, vec4(customParams[0].y, customParams[1].y,
                              customParams[2].y, customParams[3].y));
    s.metallic = dot(w, vec4(customParams[0].z, customParams[1].z,
                             customParams[2].z, customParams[3].z));
    s.occlusion = 1.0;
    s.emissive = vec3(0.0);
    return s;
}

#include "include/surface_deferred.glsl"
