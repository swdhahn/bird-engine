#version 450

// Volumetric fog, step 2: adds three slices, front to back, to the light and
// transmittance carried over from the slices before them.
layout(location = 0) in vec2 fragTexCoord;
layout(location = 0) out vec4 outSlice0;
layout(location = 1) out vec4 outSlice1;
layout(location = 2) out vec4 outSlice2;
layout(location = 3) out vec4 outCarry;

#include "include/globals.glsl"
#include "include/fog_integrate.glsl"

layout(binding = 1) uniform sampler2D carried;

void main() {
    float first = pc.gridSize.w;
    ivec2 column = ivec2(gl_FragCoord.xy);
    vec4 sum = first < 0.5 ? vec4(0.0, 0.0, 0.0, 1.0) : texelFetch(carried, column, 0);
    float rayScale = rayScaleThrough(gl_FragCoord.xy);
    outSlice0 = advance(sum, column, first, rayScale);
    outSlice1 = advance(outSlice0, column, first + 1.0, rayScale);
    outSlice2 = advance(outSlice1, column, first + 2.0, rayScale);
    outCarry = outSlice2;
}
