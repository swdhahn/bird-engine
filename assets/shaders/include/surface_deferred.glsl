// Deferred entry point for surface shaders (see custom_material.glsl):
// writes surface(surfaceInput()) to the G-buffer for opaque, lit materials.

layout(location = 0) out vec4 outAlbedoOcclusion;
layout(location = 1) out vec4 outNormalRoughnessMetallic;
layout(location = 2) out vec4 outEmissive;

#include "gbuffer.glsl"

void main() {
    SurfaceInput i = surfaceInput();
    SurfaceSample s = surface(i);
    if ((flags & FLAG_ALPHA_TEST) != 0u && s.albedo.a < alphaCutoff) {
        discard;
    }
    s = sanitizeSurface(s, i);
    outAlbedoOcclusion = vec4(s.albedo.rgb, s.occlusion);
    outNormalRoughnessMetallic =
        vec4(encodeNormal(s.normal), s.roughness, s.metallic);
    outEmissive = vec4(s.emissive, 1.0);
}
