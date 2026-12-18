#version 450

// Standard forward pass (unlit, transparent, additive, force-forward): the
// engine's PBR material, through the ShaderMaterial surface interface.
#include "include/custom_material.glsl"

SurfaceSample surface(SurfaceInput i) {
    return standardSurface(i);
}

#include "include/surface_forward.glsl"
