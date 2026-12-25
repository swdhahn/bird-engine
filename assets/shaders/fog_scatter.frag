#version 450

// Volumetric fog, step 1: fills four slices of the grid. See GLVolumetricFog.
layout(location = 0) in vec2 fragTexCoord;
layout(location = 0) out vec4 outSlice0;
layout(location = 1) out vec4 outSlice1;
layout(location = 2) out vec4 outSlice2;
layout(location = 3) out vec4 outSlice3;

#include "include/fog_scatter.glsl"

void main() {
    vec2 pixel = gl_FragCoord.xy;
    vec3 viewRay = viewRayThrough(pixel);
    float first = pc.gridSize.w;
    outSlice0 = cell(first, pixel, viewRay);
    outSlice1 = cell(first + 1.0, pixel, viewRay);
    outSlice2 = cell(first + 2.0, pixel, viewRay);
    outSlice3 = cell(first + 3.0, pixel, viewRay);
}
