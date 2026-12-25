#version 450

// shadow_depth.vert for many objects in one draw.
layout(location = 0) in vec3 position;

#include "include/instance_transform.glsl"

layout(push_constant) uniform ShadowConstants {
    mat4 lightViewProjection;
} caster;

void main() {
    gl_Position = caster.lightViewProjection *
                  vec4(instancePoint(position), 1.0);
}
