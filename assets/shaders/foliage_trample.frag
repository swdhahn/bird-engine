#version 450

// Trample map update: the previous map, shifted when the region follows
// the camera and decayed toward rest, plus every interactor's footprint.
// Output: flatten direction (rg, biased), amount (b).
layout(location = 0) in vec2 fragTexCoord;
layout(location = 0) out vec4 outTrample;

#include "include/foliage_wind_block.glsl"

layout(push_constant) uniform TrampleConstants {
    vec4 region;   // min x, min z, size (m), decay multiplier for this frame
    vec4 shift;    // uv offset from this map to the previous one (xy)
} trample;

layout(binding = 0) uniform sampler2D previousTrample;

void main() {
    vec2 previousUV = fragTexCoord + trample.shift.xy;
    vec4 previous = vec4(0.5, 0.5, 0.0, 1.0);
    if (all(greaterThanEqual(previousUV, vec2(0.0))) && all(lessThanEqual(previousUV, vec2(1.0)))) {
        previous = texture(previousTrample, previousUV);
    }
    vec2 direction = previous.rg * 2.0 - 1.0;
    float amount = previous.b * trample.region.w;
    vec2 world = trample.region.xy + fragTexCoord * trample.region.z;
    int count = int(interactorInfo.x);
    for (int i = 0; i < 16; i++) {
        if (i >= count) break;
        vec2 offset = world - interactors[i].xz;
        float radius = max(interactors[i].w, 1e-3);
        float d = length(offset);
        if (d < radius) {
            float a = clamp((1.0 - d / radius) * 1.5, 0.0, 1.0) *
                      min(interactorStrengthAt(i), 1.0);
            if (a > amount) {
                amount = a;
                if (d > 1e-4) direction = offset / d;
            }
        }
    }
    outTrample = vec4(direction * 0.5 + 0.5, amount, 1.0);
}
