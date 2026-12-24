// Foliage vertex interface. A foliage vertex shader is:
//     #version 450
//     #include "include/foliage_vertex.glsl"
//     FoliageVertex deform(FoliageVertex v, FoliageInstance inst) { ... }
//     #include "include/foliage_main.glsl"
// deform() receives the vertex rotated and scaled into world orientation,
// relative to the instance origin, and returns it displaced. Density
// falloff, level-of-detail bands and dither fades are applied around it.

layout(location = 0) in vec3 position;
layout(location = 1) in vec3 normal;
layout(location = 2) in vec2 texCoord;
layout(location = 3) in vec4 tangent;

// Per-instance streams (bird::FoliageInstanceGpu).
layout(location = 7) in vec3 instancePosition;
layout(location = 8) in vec4 instanceRotation;    // snorm16 quaternion
layout(location = 9) in vec2 instanceScaleRank;   // float16 scale, rank
layout(location = 10) in vec4 instanceVariation;  // tint, phase, stiffness, seed
layout(location = 11) in vec3 systemOrigin;       // constant per system: offset of every instance

layout(location = 0) out vec3 fragWorldPos;
layout(location = 1) out vec3 fragNormal;
layout(location = 2) out vec2 fragTexCoord;
layout(location = 3) out vec4 fragTangent;
// x fade-out (keep where noise < x), y fade-in threshold (keep where
// noise >= y), z dither seed, w tint.
layout(location = 4) out vec4 fragFoliage;

#include "globals.glsl"
#include "foliage_common.glsl"

struct FoliageInstance {
    vec3 position;     // origin, relative to the render origin
    vec4 rotation;     // unit quaternion
    float scale;
    float rank;        // [0, 1): thinning order
    float tint;        // [0, 1]
    float phase;       // [0, 1): sway phase
    float stiffness;   // [0, 1]
    float seed;        // [0, 1): dither and variant seed
    float distance;    // to the main camera
};

struct FoliageVertex {
    vec3 position;     // world orientation, relative to the instance origin
    vec3 normal;       // world space
    vec2 uv;
    vec4 tangent;      // world xyz, w handedness
    float height01;    // object-space height / prototype height, clamped
};

FoliageInstance foliageInstance() {
    FoliageInstance inst;
    inst.position = systemOrigin + instancePosition;
    inst.rotation = normalize(instanceRotation);
    inst.scale = instanceScaleRank.x;
    inst.rank = instanceScaleRank.y;
    inst.tint = instanceVariation.x;
    inst.phase = instanceVariation.y;
    inst.stiffness = instanceVariation.z;
    inst.seed = instanceVariation.w;
    inst.distance = distance(inst.position, foliage.cameraPosition.xyz);
    return inst;
}

// The number in (0, 1] that a game gave this instance in place of a phase and
// stiffness, in steps of 1 / 65535 (bird::FoliageInstance::own).
float foliageOwnNumber(FoliageInstance inst) {
    return (floor(inst.phase * 255.0 + 0.5) * 256.0 + floor(inst.stiffness * 255.0 + 0.5)) / 65535.0;
}

float foliageTime() {
    return timeParams.x;
}

#include "foliage_wind.glsl"
