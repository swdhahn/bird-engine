// Surface-shader interface shared by bird::ShaderMaterial and the engine's
// own gbuffer.frag / forward.frag.
//
// A surface shader is:
//     #version 450
//     #include "include/custom_material.glsl"
//     SurfaceSample surface(SurfaceInput i) { ... }
//     #include "include/surface_deferred.glsl"   // or surface_forward.glsl
//
// Include paths resolve relative to the including file. The vertex stage is
// the engine's mesh.vert (or mesh_skinned.vert), whose outputs are below.

layout(location = 0) in vec3 fragWorldPos;
layout(location = 1) in vec3 fragNormal;
layout(location = 2) in vec2 fragTexCoord;
layout(location = 3) in vec4 fragTangent;

#include "globals.glsl"
#include "material.glsl"

// ShaderMaterial::setParameter(index, value); mirrors CustomMaterialUBOData.
layout(std140, binding = 5) uniform CustomMaterial {
    vec4 customParams[16];
};

// ShaderMaterial::setCustomTexture(unit, texture). Units 0-4 alias the
// standard material slots (base color, metallic-roughness, normal,
// occlusion, emissive), so standardSurface() samples them by those roles.
layout(binding = 0) uniform sampler2D customTexture0;
layout(binding = 1) uniform sampler2D customTexture1;
layout(binding = 2) uniform sampler2D customTexture2;
layout(binding = 3) uniform sampler2D customTexture3;
layout(binding = 4) uniform sampler2D customTexture4;

struct SurfaceInput {
    vec3 worldPos;     // fragment position relative to renderOrigin (globals.glsl)
    vec3 normal;       // interpolated vertex normal, normalized, facing the viewer
    vec2 uv;           // first texture coordinate
    vec4 tangent;      // xyz tangent, w handedness; zero when the mesh has none
    bool frontFacing;
};

SurfaceInput surfaceInput() {
    SurfaceInput i;
    i.worldPos = fragWorldPos;
    i.normal = normalize(fragNormal);
    if (!gl_FrontFacing) i.normal = -i.normal;
    i.uv = fragTexCoord;
    i.tangent = fragTangent;
    i.frontFacing = gl_FrontFacing;
    return i;
}

// The engine's standard PBR sample of the Material properties and textures.
SurfaceSample standardSurface(SurfaceInput i) {
    // i.normal already faces the viewer, so it is passed as front-facing.
    return sampleSurface(i.worldPos, i.normal, i.tangent, i.uv, true);
}

// A plain surface: the material's constant properties, no textures.
SurfaceSample constantSurface(SurfaceInput i) {
    SurfaceSample s;
    s.albedo = baseColor;
    s.normal = i.normal;
    s.roughness = roughness;
    s.metallic = metallic;
    s.occlusion = 1.0;
    s.emissive = emissive.rgb * emissive.w;
    return s;
}

// Keeps a custom surface physically sane before shading.
SurfaceSample sanitizeSurface(SurfaceSample s, SurfaceInput i) {
    s.normal = dot(s.normal, s.normal) > 1e-8 ? normalize(s.normal) : i.normal;
    s.roughness = clamp(s.roughness, 0.02, 1.0);
    s.metallic = clamp(s.metallic, 0.0, 1.0);
    s.occlusion = clamp(s.occlusion, 0.0, 1.0);
    s.emissive = max(s.emissive, vec3(0.0));
    return s;
}
