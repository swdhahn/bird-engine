// Foliage surface-shader interface. A foliage fragment shader is:
//     #version 450
//     #include "include/foliage_surface.glsl"
//     SurfaceSample surface(SurfaceInput i) { ... }
//     #include "include/foliage_surface_deferred.glsl"
// Everything custom_material.glsl offers is available (standardSurface,
// customParams, customTexture0..4), plus the instance's tint and fades.

#include "custom_material.glsl"
#include "foliage_common.glsl"

layout(location = 4) in vec4 fragFoliage;

// Screen-space noise in [0, 1), offset per instance. Neighboring levels of
// detail use the same noise, so their dither masks are exact complements.
float foliageDitherNoise() {
    float n = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
    return fract(n + fragFoliage.z * 0.61803398875);
}

// Discards the pixels this level does not own while cross-fading.
void foliageDither() {
    float n = foliageDitherNoise();
    if (n >= fragFoliage.x || n < fragFoliage.y) discard;
}

// Per-instance color variation: 0 cooler and lighter, 1 warmer and darker.
vec3 foliageTint(vec3 albedo) {
    return albedo * mix(vec3(1.06, 1.08, 1.0), vec3(0.86, 0.8, 0.62), fragFoliage.w);
}
