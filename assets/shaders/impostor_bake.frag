#version 450

// Impostor frame: gamma-encoded albedo with coverage, and the object-space
// normal (octahedral, biased to [0, 1]) with roughness and coverage.
layout(location = 0) in vec3 bakeNormal;
layout(location = 1) in vec2 bakeTexCoord;

layout(location = 0) out vec4 outAlbedo;
layout(location = 1) out vec4 outNormal;

#include "include/globals.glsl"
#include "include/material.glsl"
#include "include/gbuffer.glsl"

void main() {
    vec4 albedo = baseColor;
    if ((textureMask & TEX_BASE_COLOR) != 0u) {
        albedo *= texture(baseColorMap, bakeTexCoord);
    }
    float cutoff = (flags & FLAG_ALPHA_TEST) != 0u ? alphaCutoff : 0.01;
    if (albedo.a < cutoff) discard;
    vec3 n = normalize(bakeNormal);
    if (!gl_FrontFacing) n = -n;
    float r = roughness;
    if ((textureMask & TEX_METALLIC_ROUGHNESS) != 0u) {
        r *= texture(metallicRoughnessMap, bakeTexCoord).g;
    }
    outAlbedo = vec4(pow(clamp(albedo.rgb, 0.0, 1.0), vec3(1.0 / 2.2)), 1.0);
    outNormal = vec4(encodeNormal(n) * 0.5 + 0.5, clamp(r, 0.02, 1.0), 1.0);
}
