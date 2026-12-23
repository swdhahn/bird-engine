#version 450

// Volumetric fog, step 2: adds three slices, front to back, to the light and
// transmittance carried over from the slices before them.
layout(location = 0) in vec2 fragTexCoord;
layout(location = 0) out vec4 outSlice0;
layout(location = 1) out vec4 outSlice1;
layout(location = 2) out vec4 outSlice2;
layout(location = 3) out vec4 outCarry;

#include "include/globals.glsl"

layout(binding = 0) uniform sampler3D scattering;
layout(binding = 1) uniform sampler2D carried;

layout(push_constant) uniform IntegrateConstants {
    vec4 gridSize;  // width, height, slices, first slice drawn
    vec4 range;     // x fog distance (m)
} pc;

float boundaryDepth(float slice) {
    float fraction = slice / pc.gridSize.z;
    return pc.range.x * fraction * fraction;
}

vec4 advance(vec4 sum, float slice, float rayScale) {
    if (slice >= pc.gridSize.z) return sum;
    vec4 cell = texelFetch(scattering, ivec3(ivec2(gl_FragCoord.xy), int(slice)), 0);
    float span = (boundaryDepth(slice + 1.0) - boundaryDepth(slice)) * rayScale;
    float left = exp(-cell.a * span);
    // Exact for a cell of even density, so opacity does not depend on slices.
    float reach = cell.a > 1e-6 ? (1.0 - left) / cell.a : span;
    return vec4(sum.rgb + sum.a * cell.rgb * reach, sum.a * left);
}

void main() {
    float first = pc.gridSize.w;
    vec4 sum = first < 0.5 ? vec4(0.0, 0.0, 0.0, 1.0)
                           : texelFetch(carried, ivec2(gl_FragCoord.xy), 0);
    vec2 uv = gl_FragCoord.xy / pc.gridSize.xy;
    vec4 far = inverseProjection * vec4(uv * 2.0 - 1.0, 1.0, 1.0);
    float rayScale = length(far.xyz) / -far.z;  // ray length per meter of depth
    outSlice0 = advance(sum, first, rayScale);
    outSlice1 = advance(outSlice0, first + 1.0, rayScale);
    outSlice2 = advance(outSlice1, first + 2.0, rayScale);
    outCarry = outSlice2;
}
