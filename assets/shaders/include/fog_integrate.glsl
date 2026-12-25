// Adds the cells of the volumetric fog grid front to back. Requires
// globals.glsl. Shared by fog_integrate.frag (OpenGL) and .comp (Vulkan).
layout(binding = 0) uniform sampler3D scattering;

layout(push_constant) uniform IntegrateConstants {
    vec4 gridSize;  // width, height, slices, first slice drawn
    vec4 range;     // x fog distance (m)
} pc;

float boundaryDepth(float slice) {
    float fraction = slice / pc.gridSize.z;
    return pc.range.x * fraction * fraction;
}

// Light and transmittance behind a slice, given those before it.
vec4 advance(vec4 sum, ivec2 column, float slice, float rayScale) {
    if (slice >= pc.gridSize.z) return sum;
    vec4 cell = texelFetch(scattering, ivec3(column, int(slice)), 0);
    float span = (boundaryDepth(slice + 1.0) - boundaryDepth(slice)) * rayScale;
    float left = exp(-cell.a * span);
    // Exact for a cell of even density, so opacity does not depend on slices.
    float reach = cell.a > 1e-6 ? (1.0 - left) / cell.a : span;
    return vec4(sum.rgb + sum.a * cell.rgb * reach, sum.a * left);
}

// Length of the ray through a column per meter of view depth.
float rayScaleThrough(vec2 pixel) {
    vec4 far = inverseProjection * vec4(pixel / pc.gridSize.xy * 2.0 - 1.0, 1.0, 1.0);
    return length(far.xyz) / -far.z;
}
