#version 450

// Fullscreen pass: fog over the deferred scene and the sky. Blended as
// color + destination * alpha.
layout(location = 0) in vec2 fragTexCoord;
layout(location = 0) out vec4 outColor;

#include "include/globals.glsl"
#include "include/gbuffer.glsl"
#include "include/fog.glsl"

layout(binding = 7) uniform sampler2D gDepth;

void main() {
    float depth = texture(gDepth, fragTexCoord).r;
    bool sky = depth >= 1.0;
    outColor = fogTo(reconstructWorldPosition(fragTexCoord, depth), sky);
}
