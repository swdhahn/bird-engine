#version 450

// Impostor level of foliage: a quad per instance facing the camera, with
// the frames of a baked atlas chosen from the view direction in the
// instance's local space. Billboards turn about +Y and blend two of 16
// azimuth frames; octahedral impostors face the camera and blend three
// frames of a hemi-octahedral grid.

layout(location = 0) in vec3 position;   // quad corner, xy in [-1, 1]
layout(location = 7) in vec3 instancePosition;
layout(location = 8) in vec4 instanceRotation;
layout(location = 9) in vec2 instanceScaleRank;
layout(location = 10) in vec4 instanceVariation;
layout(location = 11) in vec3 systemOrigin;

layout(location = 1) out vec2 fragQuadUV;
layout(location = 2) out vec4 fragFramesAB;      // frame A cell, frame B cell
layout(location = 3) out vec4 fragFrameCWeights; // frame C cell, weights of A and B
layout(location = 4) out vec4 fragFoliage;       // fade out, fade-in threshold, seed, tint
layout(location = 5) out vec4 fragRotation;

#include "include/globals.glsl"
#include "include/foliage_common.glsl"

vec2 hemiOctEncode(vec3 d) {
    d /= (abs(d.x) + abs(d.y) + abs(d.z));
    return vec2(d.x + d.z, d.x - d.z) * 0.5 + 0.5;
}

void main() {
    vec4 rotation = normalize(instanceRotation);
    float scale = instanceScaleRank.x;
    float rank = instanceScaleRank.y;
    vec3 centerLocal = foliage.prototypeParams.yzw;
    float radius = foliage.cameraPosition.w;
    vec3 origin = systemOrigin + instancePosition;
    vec3 centerWorld = origin + foliageRotate(rotation, centerLocal * scale);
    float dist = distance(origin, foliage.cameraPosition.xyz);

    float kept = foliageDensity(dist);
    float keep = 1.0 - smoothstep(kept - foliage.density.w, kept, rank);
    float crossfade = max(foliage.lodBand.z, 1e-3);
    float fadeIn = foliage.lodBand.x <= 0.0
                       ? 1.0
                       : smoothstep(foliage.lodBand.x - crossfade, foliage.lodBand.x, dist);
    float fadeOut = 1.0 - smoothstep(foliage.lodBand.y - crossfade, foliage.lodBand.y, dist);
    bool visible = keep > 0.0 && fadeIn > 0.0 && fadeOut > 0.0;

    vec3 toCamera = foliageRotateInverse(rotation, foliage.cameraPosition.xyz - centerWorld);
    float n = abs(foliage.prototypeParams.x);
    bool octahedral = foliage.prototypeParams.x < 0.0;
    vec3 rightL;
    vec3 upL;
    vec2 frameA;
    vec2 frameB;
    vec2 frameC;
    vec2 weights;
    if (!octahedral) {
        vec3 h = vec3(toCamera.x, 0.0, toCamera.z);
        h = dot(h, h) > 1e-10 ? normalize(h) : vec3(1.0, 0.0, 0.0);
        upL = vec3(0.0, 1.0, 0.0);
        rightL = cross(-h, upL);
        float frames = n * n;
        float angle = atan(h.z, h.x);
        if (angle < 0.0) angle += 6.28318530718;
        float f = angle / 6.28318530718 * frames;
        float f0 = floor(f);
        float w = f - f0;
        f0 = mod(f0, frames);
        float f1 = mod(f0 + 1.0, frames);
        frameA = vec2(mod(f0, n), floor(f0 / n));
        frameB = vec2(mod(f1, n), floor(f1 / n));
        frameC = frameA;
        weights = vec2(1.0 - w, w);
    } else {
        vec3 d = toCamera;
        d.y = max(d.y, 0.0);
        d = dot(d, d) > 1e-10 ? normalize(d) : vec3(0.0, 1.0, 0.0);
        vec3 forward = -d;
        vec3 upHint = abs(d.y) > 0.99 ? vec3(0.0, 0.0, -1.0) : vec3(0.0, 1.0, 0.0);
        rightL = normalize(cross(forward, upHint));
        upL = cross(rightL, forward);
        vec2 g = hemiOctEncode(d) * (n - 1.0);
        vec2 cell = clamp(floor(g), vec2(0.0), vec2(n - 2.0));
        vec2 f = clamp(g - cell, 0.0, 1.0);
        if (f.x + f.y < 1.0) {
            frameA = cell;
            frameB = cell + vec2(1.0, 0.0);
            frameC = cell + vec2(0.0, 1.0);
            weights = vec2(1.0 - f.x - f.y, f.x);
        } else {
            frameA = cell + vec2(1.0, 1.0);
            frameB = cell + vec2(1.0, 0.0);
            frameC = cell + vec2(0.0, 1.0);
            weights = vec2(f.x + f.y - 1.0, 1.0 - f.y);
        }
    }

    vec3 cornerLocal = (rightL * position.x + upL * position.y) * radius;
    vec3 world = centerWorld + foliageRotate(rotation, cornerLocal * scale * keep);
    if (!visible) world = centerWorld;
    gl_Position = foliage.viewProjection * vec4(world, 1.0);
    fragQuadUV = position.xy * 0.5 + 0.5;
    fragFramesAB = vec4(frameA, frameB);
    fragFrameCWeights = vec4(frameC, weights);
    fragFoliage = vec4(fadeOut, 1.0 - fadeIn, instanceVariation.w, instanceVariation.x);
    fragRotation = rotation;
}
