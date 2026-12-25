// Shared vertex interface of the mesh programs (mesh.vert, mesh_skinned.vert
// and mesh_instanced.vert, which defines BIRD_INSTANCED_MESH): fixed attribute locations, the varyings the
// G-buffer and forward fragment stages read, and the per-draw constants.

layout(location = 0) in vec3 position;
layout(location = 1) in vec3 normal;
layout(location = 2) in vec2 texCoord;
layout(location = 3) in vec4 tangent;

layout(location = 0) out vec3 fragWorldPos;
layout(location = 1) out vec3 fragNormal;
layout(location = 2) out vec2 fragTexCoord;
layout(location = 3) out vec4 fragTangent;

#include "globals.glsl"

#ifdef BIRD_INSTANCED_MESH
#include "instance_transform.glsl"
#else
// Per-draw data: a push constant on Vulkan, plain uniforms on OpenGL.
layout(push_constant) uniform ObjectConstants {
    mat4 model;
    mat3 normalMatrix;
} object;

vec3 instancePoint(vec3 p) {
    return (object.model * vec4(p, 1.0)).xyz;
}
vec3 instanceDirection(vec3 d) {
    return mat3(object.model) * d;
}
vec3 instanceNormal(vec3 n) {
    return object.normalMatrix * n;
}
#endif

// Writes every output from object-space attributes.
void emitMeshVertex(vec3 localPosition, vec3 localNormal, vec4 localTangent) {
    fragWorldPos = instancePoint(localPosition);
    gl_Position = perspective * view * vec4(fragWorldPos, 1.0);
    fragNormal = instanceNormal(localNormal);
    fragTexCoord = texCoord;
    // Tangents transform with the model matrix; a zero tangent stays zero
    // and selects the derivative-based frame in the fragment stage.
    fragTangent = vec4(instanceDirection(localTangent.xyz), localTangent.w);
}
