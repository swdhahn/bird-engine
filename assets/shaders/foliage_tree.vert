#version 450

// Stock foliage vertex hook. Trees: trunk bend, branch sway and leaf flutter.
#include "include/foliage_vertex.glsl"

FoliageVertex deform(FoliageVertex v, FoliageInstance inst) {
    return treeSway(v, inst);
}

#include "include/foliage_main.glsl"
