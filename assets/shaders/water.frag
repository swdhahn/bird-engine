#version 450

// Low-poly seas, lakes and rivers of generated worlds. water.vert has moved
// the triangles; here each gets one flat normal. A river has finer triangles of
// its own, drawn here, that drift downstream while waves run beneath them.
// Surf rolls onto the shores of the sea; on rivers, foam drifts with the
// current and gathers around stones.
//   customParams[0..15]  stones that stand out of a river: x and z in the world
//                        modulo 2048 m, radius at the water, strength (0 = none)
#include "include/custom_material.glsl"
#include "include/water_noise.glsl"

const vec3 SEA_SHALLOW = vec3(0.07, 0.42, 0.43);
const vec3 SEA_DEEP = vec3(0.010, 0.10, 0.20);
const vec3 INLAND_SHALLOW = vec3(0.07, 0.27, 0.27);
const vec3 INLAND_DEEP = vec3(0.012, 0.095, 0.14);
// The sky and the depths, as the surface shows them from beneath.
const vec3 SKY_BELOW = vec3(0.30, 0.66, 0.82);
const vec3 DEPTHS_BELOW = vec3(0.012, 0.10, 0.19);
const vec3 FOAM = vec3(0.88, 0.95, 0.96);

// Meters at which the bottom is out of sight.
const float CLEAR_DEPTH = 4.5;
// How much steeper triangles are lit than they lie: calm water would
// otherwise look like one flat sheet.
const float SEA_RELIEF = 2.6;
const float INLAND_RELIEF = 6.0;
const float RIVER_RELIEF = 4.0;
// Meters over which triangles and river foam fade, being tiny beyond.
const float RELIEF_NEAR = 200.0;
const float RELIEF_FAR = 1000.0;
const float DRIFT_NEAR = 60.0;
const float DRIFT_FAR = 200.0;
// Edge in meters of the triangles that drift down a river, and their speed in
// m/s: slower than the waves and the foam.
const float FACET_SIZE = 1.6;
const float FACET_SPEED = 0.45;
// Meters per second at which foam drifts down a river.
const float FOAM_SPEED = 1.1;
// Deepest water in meters with rows of foam.
const float SURF_DEPTH = 1.9;

// The flat normal of this triangle, pointing up, made `relief` times steeper.
vec3 facetNormal(vec3 position, float relief) {
    vec3 n = normalize(cross(dFdx(position), dFdy(position)));
    if (n.y < 0.0) n = -n;
    return normalize(vec3(n.x * relief, max(n.y, 0.05), n.z * relief));
}

// The slope, downstream and across, of the drifting triangle at a place in a
// river. Triangles have corners on an uneven grid, each at the height of the
// waves where it is now.
vec2 driftingFacet(vec2 place) {
    vec2 drift = vec2(FACET_SPEED * timeParams.x, 0.0);
    vec2 q = (place - drift) / FACET_SIZE;
    vec2 first = floor(q) - 1.0;
    vec2 corners[16];
    for (int k = 0; k < 16; k++) {
        vec2 cell = first + vec2(k % 4, k / 4);
        corners[k] = cell + 0.6 * hash2(cell) - 0.3;
    }
    for (int k = 0; k < 9; k++) {
        int nw = (k / 3) * 4 + k % 3;
        // Every other square is cut along its other diagonal.
        vec2 cell = first + vec2(k % 3, k / 3);
        bool even = mod(cell.x + cell.y, 2.0) < 0.5;
        for (int half_ = 0; half_ < 2; half_++) {
            vec2 a = corners[even ? nw + 1 : nw];
            vec2 b = corners[even ? nw + 4 : nw + 5];
            vec2 c = corners[even ? nw + 5 * half_ : nw + 1 + 3 * half_];
            vec2 u = b - a, w = c - a, d = q - a;
            float area = u.x * w.y - u.y * w.x;
            float s = (d.x * w.y - d.y * w.x) / area;
            float t = (u.x * d.y - u.y * d.x) / area;
            if (s < 0.0 || t < 0.0 || s + t > 1.0) continue;
            float base = riverWaves(a * FACET_SIZE + drift);
            float du = riverWaves(b * FACET_SIZE + drift) - base;
            float dw = riverWaves(c * FACET_SIZE + drift) - base;
            return vec2(du * w.y - dw * u.y, dw * u.x - du * w.x) / (area * FACET_SIZE);
        }
    }
    return vec2(0.0);
}

// How far p lies from the border between two cells of a net, 0 on it.
float net(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    float nearest = 8.0, second = 8.0;
    for (int z = -1; z <= 1; z++) {
        for (int x = -1; x <= 1; x++) {
            vec2 cell = vec2(x, z);
            vec2 h = hash2(i + cell);
            vec2 to = cell + 0.5 + 0.42 * sin(timeParams.x * 0.5 + 6.2832 * h) - f;
            float d = dot(to, to);
            if (d < nearest) {
                second = nearest;
                nearest = d;
            } else {
                second = min(second, d);
            }
        }
    }
    return sqrt(second) - sqrt(nearest);
}

// Rows of surf that roll in and break up into a net, and the wash at the
// water's edge.
float surf(vec2 p, float depth) {
    if (depth > SURF_DEPTH) return 0.0;
    float uneven = noise(p / 8.0);
    float row = fract(depth * 1.5 + timeParams.x * 0.10 + 0.8 * uneven);
    float broken = smoothstep(0.3, 0.55, noise(p / 8.0 + 40.0));
    float rolling = 0.75 * exp(-row * 6.5) * broken * (1.0 - smoothstep(0.7, SURF_DEPTH, depth));
    float reach = 0.16 + 0.07 * sin(timeParams.x * 0.6 + 6.0 * uneven);
    float wash = 0.9 * (1.0 - smoothstep(0.0, reach, depth));
    return smoothstep(0.0, 0.05, max(rolling, wash) - net(p));
}

// White water around the stones: a cushion against the current and a tail
// that spreads behind.
float wakes(vec2 p, vec2 along, float speed) {
    float most = 0.0;
    for (int k = 0; k < 16; k++) {
        vec4 stone = customParams[k];
        if (stone.w <= 0.0) continue;
        vec2 from = mod(p - stone.xy + 1024.0, 2048.0) - 1024.0;
        float reach = 4.0 * stone.z + 3.0 * speed;
        float away = length(from);
        if (away > stone.z + reach) continue;
        float behind = dot(from, along);
        float aside = abs(dot(from, vec2(-along.y, along.x)));
        float ring = 1.0 - smoothstep(0.8 * stone.z, 1.2 * stone.z + 0.45, away);
        float width = stone.z * 0.9 + 0.22 * max(behind, 0.0);
        float tail = (1.0 - smoothstep(0.4 * width, width + 0.1, aside)) *
                     smoothstep(-0.3, 0.3, behind) * clamp(1.0 - behind / reach, 0.0, 1.0);
        most = max(most, stone.w * max(0.85 * ring, 0.6 * tail));
    }
    return most;
}

// Foam on a river: a net that drifts downstream, in loose flecks where the
// water runs fast, along the banks and in wakes.
float riverFoam(vec2 p, vec2 place, vec2 current, float depth) {
    float speed = length(current);
    if (speed < 0.05) return 0.0;
    vec2 q = place - vec2(FOAM_SPEED * timeParams.x, 0.0);
    float drifting = 0.42 * smoothstep(0.52, 0.7, noise(q / 4.0)) *
                     smoothstep(0.52, 0.72, noise(q + 31.0)) * smoothstep(0.4, 1.6, speed);
    float bank = 0.34 * (1.0 - smoothstep(0.0, 0.3, depth)) *
                 smoothstep(0.35, 0.65, noise(p / 4.0));
    float amount = max(max(drifting, bank), wakes(p, current / speed, speed)) *
                   smoothstep(0.05, 0.4, speed);
    if (amount <= 0.0) return 0.0;
    return smoothstep(0.0, 0.08, amount - net(q / 0.5));
}

SurfaceSample surface(SurfaceInput i) {
    float rise = i.uv.y;
    float depth = i.uv.x + rise;
    if (depth < -0.2) discard;
    vec2 p = i.worldPos.xz + mod(renderOrigin.xz, 2048.0);
    vec2 current = fragNormal.xz;
    float sea = clamp(fragNormal.y, 0.0, 1.0);
    float viewDistance = distance(i.worldPos, viewPos.xyz);
    float relief = 1.0 - smoothstep(RELIEF_NEAR, RELIEF_FAR, viewDistance);

    float murk = 1.0 - exp(-max(depth, 0.0) * (3.0 / CLEAR_DEPTH));
    vec3 water = mix(mix(INLAND_SHALLOW, INLAND_DEEP, murk), mix(SEA_SHALLOW, SEA_DEEP, murk), sea);
    // Crests are a little brighter.
    water *= 1.0 + sea * clamp(rise, -0.5, 0.5);

    float foam = sea > 0.3 ? surf(p, max(depth, 0.0)) * smoothstep(0.3, 0.7, sea) : 0.0;
    float near = 1.0 - smoothstep(DRIFT_NEAR, DRIFT_FAR, viewDistance);
    if (sea < 0.7 && near > 0.0) {
        float drift = riverFoam(p, fragTangent.xy, current, max(depth, 0.0));
        foam = max(foam, 0.85 * near * (1.0 - smoothstep(0.3, 0.7, sea)) * drift);
    }

    SurfaceSample s = constantSurface(i);
    s.normal = facetNormal(i.worldPos, relief * mix(INLAND_RELIEF, SEA_RELIEF, sea));
    float river = smoothstep(0.05, 0.4, length(current)) * (1.0 - sea) * near;
    if (river > 0.0) {
        vec2 slope = driftingFacet(fragTangent.xy) * smoothstep(0.0, 0.5, depth);
        vec2 heading = normalize(fragTangent.zw);
        vec2 tilt = -(slope.x * heading + slope.y * vec2(-heading.y, heading.x));
        vec3 facet = normalize(vec3(tilt.x, 1.0 / RIVER_RELIEF, tilt.y));
        s.normal = normalize(mix(s.normal, facet, river));
    }
    // An even sky would reflect alike from every triangle, so tilt shades them.
    float shade = clamp(0.8 + 1.4 * dot(s.normal.xz, vec2(0.8, 0.6)), 0.4, 1.0);
    shade = mix(shade, 1.0, foam);
    vec3 view = normalize(viewPos.xyz - i.worldPos);
    if (view.y < 0.0) {
        // Seen from below: the sky shows only through a round window overhead,
        // since flatter looks are reflected (Snell's law, 48.6 degrees).
        s.normal = -s.normal;
        float window = smoothstep(0.35, 0.80, dot(s.normal, view));
        s.albedo = vec4(0.0, 0.0, 0.0, 0.94);
        s.emissive = mix(DEPTHS_BELOW * (0.5 + shade), SKY_BELOW, window) *
                     mix(1.0, 0.6, foam);
        s.roughness = 1.0;
        s.metallic = 0.0;
        return s;
    }
    float glance = pow(1.0 - clamp(dot(s.normal, view), 0.0, 1.0), 4.0);
    float body = mix(mix(0.30, 0.94, murk), 1.0, glance) * smoothstep(0.0, 0.15, depth);
    s.albedo = vec4(shade * mix(water, FOAM, foam),
                    max(body, foam * 0.92));
    s.roughness = mix(0.24, 0.85, foam);
    s.metallic = 0.0;
    s.occlusion = shade;
    return s;
}

#include "include/surface_forward.glsl"
