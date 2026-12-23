#version 450

// Showcase ShaderMaterial: flowing lava. Cooled crust drifts over glowing
// cracks that pulse with time.
//   customParams[0].x  time in seconds (set every frame by the scene)
//   customParams[1]    rgb glow color, w glow strength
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

SurfaceSample surface(SurfaceInput i) {
    float t = customParams[0].x;
    // Project on the dominant axis so every face of a box gets the pattern.
    vec3 n = abs(i.normal);
    vec3 world = i.worldPos + renderOrigin.xyz;
    vec2 p = n.y > max(n.x, n.z) ? world.xz : (n.x > n.z ? world.zy : world.xy);
    p = p * 2.5 + vec2(t * 0.15, t * 0.05);
    float crust = valueNoise(p) * 0.6 + valueNoise(p * 2.7 - t * 0.2) * 0.4;
    float cracks = smoothstep(0.42, 0.18, abs(crust - 0.5));
    float pulse = 0.75 + 0.25 * sin(t * 2.0 + crust * 6.0);

    SurfaceSample s = constantSurface(i);
    s.albedo = vec4(mix(vec3(0.05, 0.04, 0.04), vec3(0.25, 0.08, 0.03), cracks), 1.0);
    s.roughness = mix(0.9, 0.4, cracks);
    s.metallic = 0.0;
    s.emissive = customParams[1].rgb * customParams[1].w * cracks * pulse;
    return s;
}

#include "include/surface_deferred.glsl"
