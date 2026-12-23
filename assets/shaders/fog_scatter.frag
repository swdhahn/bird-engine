#version 450

// Volumetric fog, step 1: density and scattered light of four slices of the
// grid, blended with the previous frame's. rgb = light added per meter,
// a = density per meter. See GLVolumetricFog.
layout(location = 0) in vec2 fragTexCoord;
layout(location = 0) out vec4 outSlice0;
layout(location = 1) out vec4 outSlice1;
layout(location = 2) out vec4 outSlice2;
layout(location = 3) out vec4 outSlice3;

#include "include/globals.glsl"
#include "include/lights.glsl"

layout(std140, binding = 2) uniform Lights {
    GpuLight lights[32];
    ivec4 lightCounts;  // x total, y directional
};

#include "include/shadows.glsl"
#include "include/fog.glsl"

struct FogVolume {
    vec4 worldToLocal[3];  // rows
    vec4 halfSizeShape;    // xyz half size, w 1 for spheres
    vec4 colorDensity;
    vec4 params;           // edge softness (m), height falloff rate
};

layout(std140, binding = 8) uniform FogVolumes {
    FogVolume fogVolumes[16];
    ivec4 fogVolumeCounts;  // x total
};

layout(binding = 0) uniform sampler3D history;

layout(push_constant) uniform ScatterConstants {
    mat4 previousViewProjection;  // from this frame's coordinates
    vec4 gridSize;                // width, height, slices, first slice drawn
    vec4 sampling;                // jitter in [0, 1), share of the new sample
} pc;

float hash(vec3 p) {
    p = fract(mod(p, 256.0) * 0.1031);
    p += dot(p, p.zyx + 31.32);
    return fract((p.x + p.y) * p.z);
}

float valueNoise(vec3 p) {
    vec3 i = floor(p);
    vec3 f = fract(p);
    vec3 u = f * f * (3.0 - 2.0 * f);
    vec4 low = vec4(hash(i), hash(i + vec3(1.0, 0.0, 0.0)), hash(i + vec3(0.0, 1.0, 0.0)),
                    hash(i + vec3(1.0, 1.0, 0.0)));
    i.z += 1.0;
    vec4 high = vec4(hash(i), hash(i + vec3(1.0, 0.0, 0.0)), hash(i + vec3(0.0, 1.0, 0.0)),
                     hash(i + vec3(1.0, 1.0, 0.0)));
    vec4 plane = mix(low, high, u.z);
    vec2 line = mix(plane.xy, plane.zw, u.y);
    return mix(line.x, line.y, u.x);
}

// Density multiplier with an average of 1, so noise keeps the overall opacity.
float patchiness(vec3 P) {
    if (fogNoise.x <= 0.0) return 1.0;
    vec3 cell = P * fogNoise.y + fogNoiseOffset.xyz;
    float n = valueNoise(cell) * 0.67 + valueNoise(cell * 2.0) * 0.33;
    return max(1.0 + fogNoise.x * 2.0 * (2.0 * n - 1.0), 0.0);
}

// Density of a local volume at a point.
float volumeDensity(FogVolume volume, vec3 P) {
    vec4 point = vec4(P, 1.0);
    vec3 local = vec3(dot(volume.worldToLocal[0], point), dot(volume.worldToLocal[1], point),
                      dot(volume.worldToLocal[2], point));
    vec3 halfSize = volume.halfSizeShape.xyz;
    vec3 inside = halfSize - abs(local);
    float depth = volume.halfSizeShape.w > 0.5
                      ? (1.0 - length(local / halfSize)) * min(halfSize.x, min(halfSize.y, halfSize.z))
                      : min(inside.x, min(inside.y, inside.z));
    if (depth <= 0.0) return 0.0;
    return volume.colorDensity.w * smoothstep(0.0, volume.params.x, depth) *
           exp(-volume.params.y * (local.y + halfSize.y));
}

// Light scattered toward the camera by white fog of density 1, without ambient.
vec3 scatteredLight(vec3 P, vec3 ray, float cellSize) {
    vec3 sum = vec3(0.0);
    for (int i = 0; i < lightCounts.x; i++) {
        GpuLight light = lights[i];
        vec3 L;
        vec3 radiance;
        if (i < lightCounts.y) {
            L = -light.directionCosOuter.xyz;
            radiance = light.colorType.rgb * fogSunColor.w;
        } else {
            // Within a cell of the lamp its light is averaged, not infinite.
            vec3 toLight = light.positionRange.xyz - P;
            float squared = dot(toLight, toLight);
            if (squared > light.positionRange.w * light.positionRange.w) continue;
            L = toLight * inversesqrt(max(squared, 1e-6));
            float attenuation = distanceAttenuation(max(squared, 0.25 * cellSize * cellSize + 0.01),
                                                    light.positionRange.w);
            if (light.colorType.w == LIGHT_SPOT) {
                attenuation *= spotAttenuation(L, light.directionCosOuter.xyz,
                                               light.directionCosOuter.w, light.shadowParams.x);
            }
            radiance = light.colorType.rgb * attenuation;
        }
        if (dot(radiance, radiance) <= 0.0) continue;
        sum += radiance * fogPhase(dot(ray, L)) * lightShadowSingle(light, P);
    }
    return sum;
}

float boundaryDepth(float slice) {
    float fraction = slice / pc.gridSize.z;
    return fogGridInfo.x * fraction * fraction;
}

vec4 cell(float slice, vec2 uv, vec3 viewRay) {
    // A different depth within the cell each frame; history averages them.
    float offset = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))) +
                         pc.sampling.x);
    vec3 P = (inverseView * vec4(viewRay * boundaryDepth(slice + offset), 1.0)).xyz;
    vec3 toPoint = P - viewPos.xyz;
    float range = length(toPoint);
    vec3 ray = toPoint / max(range, 1e-4);

    float density = 0.0;
    if (range >= fogShape.x) {
        density = fogDensity.x +
                  fogDensity.y * exp(-fogDensity.w * max(P.y - fogDensity.z, 0.0));
    }
    vec3 tint = vec3(density);
    for (int i = 0; i < fogVolumeCounts.x; i++) {
        float local = volumeDensity(fogVolumes[i], P);
        density += local;
        tint += local * fogVolumes[i].colorDensity.rgb;
    }
    vec4 current = vec4(0.0);
    if (density > 0.0) {
        float patches = patchiness(P);
        float cellSize = boundaryDepth(slice + 1.0) - boundaryDepth(slice);
        vec3 source = fogAmbient(ray) + scatteredLight(P, ray, cellSize);
        current = vec4(tint * source, density) * patches;
    }

    if (pc.sampling.y >= 1.0) return current;
    vec3 center = (inverseView * vec4(viewRay * boundaryDepth(slice + 0.5), 1.0)).xyz;
    vec4 clip = pc.previousViewProjection * vec4(center, 1.0);
    if (clip.w <= 0.0) return current;
    vec3 before = vec3(clip.xy / clip.w * 0.5 + 0.5, sqrt(clip.w / fogGridInfo.x));
    if (any(lessThan(before, vec3(0.0))) || any(greaterThan(before, vec3(1.0)))) return current;
    return mix(textureLod(history, before, 0.0), current, pc.sampling.y);
}

void main() {
    vec2 uv = gl_FragCoord.xy / pc.gridSize.xy;
    vec4 far = inverseProjection * vec4(uv * 2.0 - 1.0, 1.0, 1.0);
    vec3 viewRay = far.xyz / -far.z;  // reaches view depth 1
    float first = pc.gridSize.w;
    outSlice0 = cell(first, uv, viewRay);
    outSlice1 = cell(first + 1.0, uv, viewRay);
    outSlice2 = cell(first + 2.0, uv, viewRay);
    outSlice3 = cell(first + 3.0, uv, viewRay);
}
