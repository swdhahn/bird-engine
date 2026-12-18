#version 450

// Terrain splat surface (bird::TerrainMaterial), a ShaderMaterial shader:
//   customTexture0      control map, RGBA = weights of layers 0..3 (uv)
//   customTexture1..4   layer albedo textures
//   customParams[i]     layer i: x tiling (meters per repeat), y roughness,
//                       z metallic, w 1 when the layer has a texture
//   customParams[4 + i] layer i: rgb tint (linear)
//   customParams[8]     x height-blend sharpness (0 leaves weights unchanged)
//                       y slope in degrees where side projection begins
//                       z width in degrees of the fade onto that projection
//                       w macro-variation strength (0 unchanged, 1 full)
#include "include/custom_material.glsl"

float hash(vec2 p) {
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

// World-space UV in texture repeats: top-down XZ, blended toward the
// dominant vertical axis so cliffs receive the same texture upright.
vec2 layerUv(vec3 worldPos, vec3 normal, float tiling) {
    vec2 side = abs(normal.x) > abs(normal.z) ? worldPos.zy : worldPos.xy;
    vec2 projected = mix(worldPos.xz, side, sideWeight(normal));
    return projected / max(tiling, 1e-3);
}

vec3 layerAlbedo(sampler2D albedoMap, vec4 params, vec4 tint, vec2 uv) {
    vec3 color = tint.rgb;
    if (params.w > 0.5) color *= texture(albedoMap, uv).rgb;
    return color;
}

vec4 blendHeights(vec4 weights, vec2 uv0, vec2 uv1, vec2 uv2, vec2 uv3) {
    float sharpness = customParams[8].x;
    if (abs(sharpness) < 1e-5) return weights;
    weights.r *= exp(sharpness * (valueNoise(uv0) - 0.5));
    weights.g *= exp(sharpness * (valueNoise(uv1) - 0.5));
    weights.b *= exp(sharpness * (valueNoise(uv2) - 0.5));
    weights.a *= exp(sharpness * (valueNoise(uv3) - 0.5));
    return weights;
}

SurfaceSample surface(SurfaceInput i) {
    vec2 uv0 = layerUv(i.worldPos, i.normal, customParams[0].x);
    vec2 uv1 = layerUv(i.worldPos, i.normal, customParams[1].x);
    vec2 uv2 = layerUv(i.worldPos, i.normal, customParams[2].x);
    vec2 uv3 = layerUv(i.worldPos, i.normal, customParams[3].x);

    vec4 w = texture(customTexture0, i.uv);
    w = blendHeights(w, uv0, uv1, uv2, uv3);
    w /= max(w.r + w.g + w.b + w.a, 1e-4);

    vec3 albedo =
        w.r * layerAlbedo(customTexture1, customParams[0], customParams[4], uv0) +
        w.g * layerAlbedo(customTexture2, customParams[1], customParams[5], uv1) +
        w.b * layerAlbedo(customTexture3, customParams[2], customParams[6], uv2) +
        w.a * layerAlbedo(customTexture4, customParams[3], customParams[7], uv3);

    float macro = clamp(customParams[8].w, 0.0, 1.0);
    float variation = 0.85 + 0.30 * valueNoise(i.worldPos.xz * 0.03);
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
