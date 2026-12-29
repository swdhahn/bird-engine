// Shadow projections; mirrors bird::ShadowUBOData (binding 3).
// Requires globals.glsl and lights.glsl.
layout(std140, binding = 3) uniform Shadows {
    mat4 shadowMatrices[64];
    vec4 shadowAtlasRects[64];   // xy offset, zw scale
    vec4 shadowMatrixParams[64]; // x texel size, y perspective flag
    vec4 cascadeSplits;          // far view distance per cascade
    vec4 shadowInfo;             // x cascades, y 1/dir atlas, z 1/local atlas
    vec4 terrainHorizon;         // x 1/width m (0 off), yz repeat start, w occlusion
                                 // or -1 - occlusion without sun (GpuLayouts.h)
};

layout(binding = 8) uniform sampler2DShadow directionalShadowAtlas;
layout(binding = 9) uniform sampler2DShadow localShadowAtlas;
// bird::TerrainHorizonMap: horizon elevations of directions 0-3 in the RGBA of
// the lower square, 4-7 in the upper, 0 flat to 1 straight up.
layout(binding = 15) uniform sampler2D terrainHorizonMap;

const float HORIZON_HALF_PI = 1.5707963;
// Radians over which the sun fades out behind a hill: the map's texels are
// meters wide, so its horizons are soft.
const float HORIZON_SUN_SOFTNESS = 0.04;

bool terrainHorizonsOn() { return terrainHorizon.x > 0.0; }

// Horizon elevations in radians at P: directions 0-3 in a, 4-7 in b, where
// direction k points along (cos, sin)(k * 45 degrees) in world X and Z.
// Filtered by hand across the map's repeat, which hardware filtering of its
// two squares would blur together.
void terrainHorizons(vec3 P, out vec4 a, out vec4 b) {
    float scale = terrainHorizon.x;
    vec2 uv = (P.xz + mod(renderOrigin.xz - terrainHorizon.yz, 1.0 / scale)) * scale;
    float n = float(textureSize(terrainHorizonMap, 0).x);
    vec2 t = uv * n - 0.5;
    vec2 cell = floor(t);
    vec2 f = t - cell;
    a = vec4(0.0);
    b = vec4(0.0);
    for (int k = 0; k < 4; k++) {
        vec2 o = vec2(float(k & 1), float(k >> 1));
        ivec2 c = ivec2(mod(cell + o, n));
        vec2 w2 = mix(1.0 - f, f, o);
        float w = w2.x * w2.y;
        a += w * texelFetch(terrainHorizonMap, c, 0);
        b += w * texelFetch(terrainHorizonMap, c + ivec2(0, int(n)), 0);
    }
    a *= HORIZON_HALF_PI;
    b *= HORIZON_HALF_PI;
}

// Share of a directional light that reaches P past the hills, from its
// horizons; 1 when terrain horizons hide no sun.
float terrainSunFromHorizons(vec4 a, vec4 b, GpuLight light) {
    if (terrainHorizon.w < 0.0) return 1.0;
    vec3 L = -light.directionCosOuter.xyz;
    float elevation = asin(clamp(L.y, -1.0, 1.0));
    float s = mod(atan(L.z, L.x) / (0.5 * HORIZON_HALF_PI), 8.0);
    int k0 = int(s) % 8;
    float h[8] = float[8](a.x, a.y, a.z, a.w, b.x, b.y, b.z, b.w);
    float horizon = mix(h[k0], h[(k0 + 1) % 8], fract(s));
    return smoothstep(horizon - HORIZON_SUN_SOFTNESS, horizon + HORIZON_SUN_SOFTNESS, elevation);
}

// Share of the sky light that reaches P past the hills, from its horizons:
// the part of a cosine-weighted sky above every horizon (1 - sin^2 of its
// elevation), as strong as WorldEnvironment::terrainOcclusion asks.
float terrainSkyFromHorizons(vec4 a, vec4 b) {
    float strength = terrainHorizon.w >= 0.0 ? terrainHorizon.w : -terrainHorizon.w - 1.0;
    vec4 sa = sin(a);
    vec4 sb = sin(b);
    float hidden = (dot(sa * sa, vec4(1.0)) + dot(sb * sb, vec4(1.0))) / 8.0;
    return 1.0 - strength * hidden;
}

// Share of a directional light that reaches P past the hills; 1 for other
// lights or without terrain horizons.
float terrainSunVisibility(GpuLight light, vec3 P) {
    if (!terrainHorizonsOn() || light.colorType.w != LIGHT_DIRECTIONAL ||
        terrainHorizon.w < 0.0) {
        return 1.0;
    }
    vec4 a, b;
    terrainHorizons(P, a, b);
    return terrainSunFromHorizons(a, b, light);
}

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

// Visibility in [0, 1] of light at world position P in its shadow maps.
float mappedShadow(GpuLight light, vec3 P, vec3 N) {
    int index = shadowMatrixIndex(light, P);
    if (index < 0) return 1.0;
    bool directional = light.colorType.w == LIGHT_DIRECTIONAL;
    float distanceToLight = directional ? 0.0 : length(P - light.positionRange.xyz);
    return sampleShadowMatrix(directional, index, P, N, distanceToLight, light);
}

// Visibility in [0, 1] of light at world position P: its shadow maps and,
// for the sun, the hills between.
float lightShadow(GpuLight light, vec3 P, vec3 N) {
    return min(mappedShadow(light, P, N), terrainSunVisibility(light, P));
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
