#version 450

// mesh.vert for many objects in one draw: transforms come per instance.
#define BIRD_INSTANCED_MESH
#include "include/mesh_vertex.glsl"

void main() {
    emitMeshVertex(position, normal, tangent);
}
