// Shadow projections; mirrors bird::ShadowUBOData (binding 3).
// Requires globals.glsl and lights.glsl.
layout(std140, binding = 3) uniform Shadows {
    mat4 shadowMatrices[64];
    vec4 shadowAtlasRects[64];   // xy offset, zw scale
    vec4 shadowMatrixParams[64]; // x texel size, y perspective flag
    vec4 cascadeSplits;          // far view distance per cascade
    vec4 shadowInfo;             // x cascades, y 1/dir atlas, z 1/local atlas
};

layout(binding = 8) uniform sampler2DShadow directionalShadowAtlas;
layout(binding = 9) uniform sampler2DShadow localShadowAtlas;

// Mirrors bird::shadow::selectCubeFace: +X, -X, +Y, -Y, +Z, -Z.
int selectCubeFace(vec3 v) {
    vec3 a = abs(v);
    if (a.x >= a.y && a.x >= a.z) return v.x >= 0.0 ? 0 : 1;
    if (a.y >= a.z) return v.y >= 0.0 ? 2 : 3;
    return v.z >= 0.0 ? 4 : 5;
}

// 3x3 hardware-filtered PCF, clamped inside the tile so that taps never
// read a neighbouring tile.
float filterShadow(bool directional, int index, vec3 tileCoord, float texel) {
    vec4 rect = shadowAtlasRects[index];
    vec2 lo = rect.xy + vec2(texel * 1.5);
    vec2 hi = rect.xy + rect.zw - vec2(texel * 1.5);
    vec2 center = rect.xy + tileCoord.xy * rect.zw;
    if (shadowInfo.w > 0.5) {
        vec3 c1 = vec3(clamp(center, lo, hi), tileCoord.z);
        return directional ? texture(directionalShadowAtlas, c1) : texture(localShadowAtlas, c1);
    }
    float lit = 0.0;
    for (int x = -1; x <= 1; x++) {
        for (int y = -1; y <= 1; y++) {
            vec3 coord = vec3(clamp(center + vec2(x, y) * texel, lo, hi),
                              tileCoord.z);
            lit += directional ? texture(directionalShadowAtlas, coord)
                               : texture(localShadowAtlas, coord);
        }
    }
    return lit / 9.0;
}

// Atlas tile coordinates and biased depth of a point; false outside the tile.
bool shadowTileCoord(int index, vec3 P, GpuLight light, out vec3 coord) {
    vec4 clip = shadowMatrices[index] * vec4(P, 1.0);
    coord = clip.xyz / clip.w * 0.5 + 0.5;
    if (any(lessThan(coord, vec3(0.0))) || any(greaterThan(coord, vec3(1.0)))) return false;
    coord.z -= light.shadowParams.z * (shadowMatrixParams[index].y > 0.5 ? 0.00002 : 0.0002);
    return true;
}

// Projects a normal-offset receiver into one shadow matrix and filters.
float sampleShadowMatrix(bool directional, int index, vec3 P, vec3 N,
                         float distanceToLight, GpuLight light) {
    vec4 params = shadowMatrixParams[index];
    bool perspectiveProjection = params.y > 0.5;
    float worldTexel =
        perspectiveProjection ? params.x * distanceToLight : params.x;
    vec3 offsetP = P + N * (light.shadowParams.w * worldTexel);
    vec3 coord;
    if (!shadowTileCoord(index, offsetP, light, coord)) return 1.0;
    float texel = directional ? shadowInfo.y : shadowInfo.z;
    return filterShadow(directional, index, coord, texel);
}

// Shadow matrix of a light that covers P, or -1 when nothing shadows P there.
int shadowMatrixIndex(GpuLight light, vec3 P) {
    int base = int(light.shadowParams.y);
    if (base < 0) return -1;
    float type = light.colorType.w;
    if (type == LIGHT_DIRECTIONAL) {
        int cascadeCount = int(shadowInfo.x);
        float viewDepth = -(view * vec4(P, 1.0)).z;
        for (int c = 0; c < cascadeCount; c++) {
            if (viewDepth < cascadeSplits[c]) return base + c;
        }
        return -1;
    }
    return type == LIGHT_POINT ? base + selectCubeFace(P - light.positionRange.xyz) : base;
}

// Visibility in [0, 1] of light at world position P.
float lightShadow(GpuLight light, vec3 P, vec3 N) {
    int index = shadowMatrixIndex(light, P);
    if (index < 0) return 1.0;
    bool directional = light.colorType.w == LIGHT_DIRECTIONAL;
    float distanceToLight = directional ? 0.0 : length(P - light.positionRange.xyz);
    return sampleShadowMatrix(directional, index, P, N, distanceToLight, light);
}

// lightShadow for a point in the air, with one sample instead of nine.
float lightShadowSingle(GpuLight light, vec3 P) {
    int index = shadowMatrixIndex(light, P);
    vec3 coord;
    if (index < 0 || !shadowTileCoord(index, P, light, coord)) return 1.0;
    vec4 rect = shadowAtlasRects[index];
    coord.xy = rect.xy + coord.xy * rect.zw;
    return light.colorType.w == LIGHT_DIRECTIONAL ? texture(directionalShadowAtlas, coord)
                                                  : texture(localShadowAtlas, coord);
}
