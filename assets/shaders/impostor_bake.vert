#version 450

// Renders a foliage prototype's level 0 into one impostor frame.
layout(location = 0) in vec3 position;
layout(location = 1) in vec3 normal;
layout(location = 2) in vec2 texCoord;

layout(location = 0) out vec3 bakeNormal;
layout(location = 1) out vec2 bakeTexCoord;

layout(push_constant) uniform BakeConstants {
    mat4 viewProjection;
    vec4 options;   // x = 1 when the mesh has texture coordinates
} bake;

void main() {
    gl_Position = bake.viewProjection * vec4(position, 1.0);
    bakeNormal = normal;
    bakeTexCoord = texCoord;
}
