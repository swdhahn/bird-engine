#version 450

// Stock foliage vertex hook. No deformation: rocks, stumps and rigid props.
#include "include/foliage_vertex.glsl"

FoliageVertex deform(FoliageVertex v, FoliageInstance inst) {
    return v;
}

#include "include/foliage_main.glsl"
