// Per-draw foliage constants (push constants on Vulkan, uniforms on OpenGL);
// mirrors bird::FoliagePushConstants. Shared by every foliage stage.
layout(push_constant) uniform FoliageConstants {
    mat4 viewProjection;      // camera, or the shadow view being rendered
    vec4 cameraPosition;      // xyz main camera (shadow views too); w impostor capture radius
    vec4 lodBand;             // band near, band far, crossfade width, translucency
    vec4 density;             // falloff start, end, floor, fade width (rank units)
    // Mesh levels: height, sway amplitude, canopy radius, interaction strength.
    // Impostors: frames per side (negative for octahedral), capture center xyz.
    vec4 prototypeParams;
} foliage;

#include "foliage_wind_block.glsl"

// Rotates v by the unit quaternion q (xyz vector part, w scalar).
vec3 foliageRotate(vec4 q, vec3 v) {
    return v + 2.0 * cross(q.xyz, cross(q.xyz, v) + q.w * v);
}

// Rotates v by the inverse of the unit quaternion q.
vec3 foliageRotateInverse(vec4 q, vec3 v) {
    return foliageRotate(vec4(-q.xyz, q.w), v);
}

// Fraction of instances kept at a camera distance (FoliageCulling::densityAt).
float foliageDensity(float distanceToCamera) {
    if (foliage.density.z >= 1.0 || foliage.density.y <= foliage.density.x) return 1.0;
    return 1.0 - (1.0 - foliage.density.z) *
                 smoothstep(foliage.density.x, foliage.density.y, distanceToCamera);
}

float foliageHash12(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

// Smooth value noise in [0, 1].
float foliageNoise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    float a = foliageHash12(i);
    float b = foliageHash12(i + vec2(1.0, 0.0));
    float c = foliageHash12(i + vec2(0.0, 1.0));
    float d = foliageHash12(i + vec2(1.0, 1.0));
    return mix(mix(a, b, u.x), mix(c, d, u.x), u.y);
}
