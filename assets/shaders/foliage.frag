#version 450

// The engine's default foliage surface: standard PBR material, alpha
// tested, with per-instance tint, dither fades and translucency.
#include "include/foliage_surface.glsl"

SurfaceSample surface(SurfaceInput i) {
    return standardSurface(i);
}

#include "include/foliage_surface_deferred.glsl"
