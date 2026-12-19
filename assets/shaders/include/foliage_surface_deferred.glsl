// Deferred entry point for foliage surface shaders (see foliage_surface.glsl).
// Translucency travels in the metallic channel as a negative value; the
// lighting passes turn it into back-lighting.

layout(location = 0) out vec4 outAlbedoOcclusion;
layout(location = 1) out vec4 outNormalRoughnessMetallic;
layout(location = 2) out vec4 outEmissive;

#include "gbuffer.glsl"

void main() {
    foliageDither();
    SurfaceInput i = surfaceInput();
    SurfaceSample s = surface(i);
    if ((flags & FLAG_ALPHA_TEST) != 0u && s.albedo.a < alphaCutoff) {
        discard;
    }
    s = sanitizeSurface(s, i);
    float translucency = clamp(foliage.lodBand.w, 0.0, 1.0);
    outAlbedoOcclusion = vec4(foliageTint(s.albedo.rgb), s.occlusion);
    outNormalRoughnessMetallic = vec4(encodeNormal(s.normal), s.roughness,
                                      translucency > 0.0 ? -translucency : s.metallic);
    outEmissive = vec4(s.emissive, 1.0);
}
