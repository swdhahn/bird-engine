#version 450

// Stock foliage vertex hook. Grass: bends with gusts, interactors and trampling.
#include "include/foliage_vertex.glsl"

FoliageVertex deform(FoliageVertex v, FoliageInstance inst) {
    return grassSway(v, inst);
}

#include "include/foliage_main.glsl"
