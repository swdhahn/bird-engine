#version 450

// Standard G-buffer pass: the engine's PBR material, written through the
// same surface-shader interface ShaderMaterial uses.
#include "include/custom_material.glsl"

SurfaceSample surface(SurfaceInput i) {
    return standardSurface(i);
}

#include "include/surface_deferred.glsl"
