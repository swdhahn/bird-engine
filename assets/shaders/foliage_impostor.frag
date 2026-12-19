#version 450

// Writes a foliage impostor into the G-buffer like any lit surface: the
// blended frames' albedo, their object-space normals rotated to world
// space, roughness and translucency, so deferred lights, shadows and image
// based lighting treat it as the mesh it replaces.

layout(location = 1) in vec2 fragQuadUV;
layout(location = 2) in vec4 fragFramesAB;
layout(location = 3) in vec4 fragFrameCWeights;
layout(location = 4) in vec4 fragFoliage;
layout(location = 5) in vec4 fragRotation;

layout(location = 0) out vec4 outAlbedoOcclusion;
layout(location = 1) out vec4 outNormalRoughnessMetallic;
layout(location = 2) out vec4 outEmissive;

#include "include/globals.glsl"
#include "include/foliage_common.glsl"
#include "include/gbuffer.glsl"

layout(binding = 0) uniform sampler2D impostorAlbedo;
layout(binding = 1) uniform sampler2D impostorNormal;

float ditherNoise() {
    float n = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
    return fract(n + fragFoliage.z * 0.61803398875);
}

vec2 atlasUV(vec2 cell) {
    float n = abs(foliage.prototypeParams.x);
    return (cell + clamp(fragQuadUV, vec2(0.002), vec2(0.998))) / n;
}

void main() {
    float noise = ditherNoise();
    if (noise >= fragFoliage.x || noise < fragFoliage.y) discard;

    float wA = fragFrameCWeights.z;
    float wB = fragFrameCWeights.w;
    float wC = max(1.0 - wA - wB, 0.0);
    vec2 uvA = atlasUV(fragFramesAB.xy);
    vec2 uvB = atlasUV(fragFramesAB.zw);
    vec2 uvC = atlasUV(fragFrameCWeights.xy);
    vec4 albedo = texture(impostorAlbedo, uvA) * wA + texture(impostorAlbedo, uvB) * wB +
                  texture(impostorAlbedo, uvC) * wC;
    if (albedo.a < 0.5) discard;
    vec4 packed = texture(impostorNormal, uvA) * wA + texture(impostorNormal, uvB) * wB +
                  texture(impostorNormal, uvC) * wC;
    // Background texels are zero: dividing by coverage restores the color.
    vec3 color = albedo.rgb / max(albedo.a, 1e-3);
    vec3 normalLocal = decodeNormal(packed.xy / max(packed.w, 1e-3) * 2.0 - 1.0);
    vec3 normalWorld = normalize(foliageRotate(normalize(fragRotation), normalLocal));
    float roughness = clamp(packed.z / max(packed.w, 1e-3), 0.02, 1.0);
    float translucency = clamp(foliage.lodBand.w, 0.0, 1.0);
    vec3 tinted = color * mix(vec3(1.06, 1.08, 1.0), vec3(0.86, 0.8, 0.62), fragFoliage.w);
    outAlbedoOcclusion = vec4(tinted, 1.0);
    outNormalRoughnessMetallic = vec4(encodeNormal(normalWorld), roughness,
                                      translucency > 0.0 ? -translucency : 0.0);
    outEmissive = vec4(0.0, 0.0, 0.0, 1.0);
}
