// Fog between the camera and a point; mirrors bird::FogUBOData (binding 7) and
// bird::fog (Fog.cpp). Requires globals.glsl. A shader that already declares
// the prefiltered environment map names it in FOG_SKY_MAP before including.
layout(std140, binding = 7) uniform Fog {
    vec4 fogColor;         // rgb scattered ambient light, w blend toward the sky's color
    vec4 fogDensity;       // haze per meter, extra below a height, that height, falloff rate
    vec4 fogShape;         // start distance, greatest opacity, amount over the sky, anisotropy
    vec4 fogSunColor;      // rgb sunlight times scattering, w scattering
    vec4 fogSunDirection;  // xyz toward the sun
    vec4 fogGridInfo;      // range (m), 1 when the grid is filled, slice count, 1 when fog is on
    vec4 fogNoise;         // strength, cells per meter
    vec4 fogNoiseOffset;   // xyz cells at the render origin
};

// Accumulated light (rgb) and transmittance (a) to the far side of each cell.
layout(binding = 14) uniform sampler3D fogGrid;

#ifndef FOG_SKY_MAP
layout(binding = 11) uniform samplerCube fogSkyMap;
#define FOG_SKY_MAP fogSkyMap
#endif

const float FOG_SKY_LOD = 2.5;

bool fogEnabled() {
    return fogGridInfo.w > 0.5;
}

float fogHeightIntegral(float height) {
    return height < 0.0 ? height : (1.0 - exp(-fogDensity.w * height)) / fogDensity.w;
}

// Density summed along a unit ray from the camera; see bird::fog::opticalDepth.
float fogOpticalDepth(vec3 ray, float from, float to) {
    float span = to - from;
    if (span <= 0.0) return 0.0;
    float low = viewPos.y + ray.y * from - fogDensity.z;
    float high = viewPos.y + ray.y * to - fogDensity.z;
    float rise = high - low;
    float mean = abs(rise) > 0.05
                     ? (fogHeightIntegral(high) - fogHeightIntegral(low)) / rise
                     : exp(-fogDensity.w * max(0.5 * (low + high), 0.0));
    return span * (fogDensity.x + fogDensity.y * mean);
}

// Share of light turned toward the camera (Henyey-Greenstein), given the
// cosine between the view ray and the direction toward the light.
float fogPhase(float cosine) {
    float g = fogShape.w;
    float base = max(1.0 + g * g - 2.0 * g * cosine, 1e-4);
    return (1.0 - g * g) / (4.0 * 3.14159265359 * base * sqrt(base));
}

// Ambient light scattered toward the camera by dense fog along a ray. Below
// the horizon the sky's edge is used, not the ground of the environment map.
vec3 fogAmbient(vec3 ray) {
    if (fogColor.w <= 0.0) return fogColor.rgb;
    vec3 upward = vec3(ray.x, max(ray.y, 0.0) + 0.03, ray.z);
    return mix(fogColor.rgb, textureLod(FOG_SKY_MAP, upward, FOG_SKY_LOD).rgb, fogColor.w);
}

// Grid contents between the camera and a point no deeper than the range.
vec4 fogFromGrid(vec3 P, float viewDepth) {
    vec4 clip = perspective * view * vec4(P, 1.0);
    vec2 uv = clip.xy / clip.w * 0.5 + 0.5;
    float slices = fogGridInfo.z;
    float w = sqrt(clamp(viewDepth / fogGridInfo.x, 0.0, 1.0)) * slices;
    vec4 stored = textureLod(fogGrid, vec3(uv, (w - 0.5) / slices), 0.0);
    return mix(vec4(0.0, 0.0, 0.0, 1.0), stored, min(w, 1.0));
}

// Light the fog adds (rgb) and the share of the background left (a) for a
// point relative to the render origin. For the sky, pass a far point along the
// view ray: fog beyond the grid's range then counts by fogShape.z only.
vec4 fogTo(vec3 P, bool sky) {
    if (!fogEnabled()) return vec4(0.0, 0.0, 0.0, 1.0);
    vec3 toPoint = P - viewPos.xyz;
    float range = length(toPoint);
    float viewDepth = -(view * vec4(P, 1.0)).z;
    if (range < 1e-3 || viewDepth <= 0.0) return vec4(0.0, 0.0, 0.0, 1.0);
    vec3 ray = toPoint / range;

    // Where the ray leaves the grid; without a grid, the same point splits
    // the sky's near fog from its far fog, so both kinds of fog agree.
    float edge = min(fogGridInfo.x * range / viewDepth, range);
    bool grid = fogGridInfo.y > 0.5;
    vec3 light = vec3(0.0);
    float transmittance = 1.0;
    if (grid) {
        vec4 near = fogFromGrid(viewPos.xyz + ray * edge, min(viewDepth, fogGridInfo.x));
        light = near.rgb;
        transmittance = near.a;
    }
    float start = fogShape.x;
    float depth = fogOpticalDepth(ray, max(start, edge), range);
    if (sky) depth *= fogShape.z;
    if (!grid) depth += fogOpticalDepth(ray, start, edge);
    if (depth > 0.0) {
        vec3 source = fogAmbient(ray) + fogSunColor.rgb * fogPhase(dot(ray, fogSunDirection.xyz));
        float left = exp(-depth);
        light += transmittance * source * (1.0 - left);
        transmittance *= left;
    }
    float opacity = 1.0 - transmittance;
    float limit = opacity > fogShape.y ? fogShape.y / opacity : 1.0;
    return vec4(light * limit, 1.0 - opacity * limit);
}
