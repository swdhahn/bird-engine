#version 450

// Moves the corners of a water sheet (bird::WaterCellLoader) as waves that
// depend on their place in the world, so neighboring sheets always fit. The
// fragment stage lights each triangle flat, which makes the water low-poly.
//
// The sheet gives the depth of the still water in texCoord.x, and in place of
// a normal the current in m/s (x and z) and how much this is the sea (y). In
// place of a tangent come the place in the river, meters downstream and meters
// from the middle, and the unit vector in which the river runs there.
// Passes on: fragTexCoord = depth, rise of the wave; the others unchanged.
#include "include/mesh_vertex.glsl"
#include "include/water_noise.glsl"

// Meters over which waves calm down, their triangles being tiny beyond.
const float WAVES_NEAR = 500.0;
const float WAVES_FAR = 1300.0;

// One wave: crests per 2048 m along x and z, which keeps waves whole when the
// render origin moves; height in meters. Speed follows from the length.
float wave(vec2 p, vec2 crests, float height) {
    vec2 k = crests * (6.28318531 / 2048.0);
    return height * sin(dot(k, p) - sqrt(9.81 * length(k)) * timeParams.x);
}

// Mirrored by bird::waveHeight (WaterWaves.cpp): change both.
float seaWaves(vec2 p) {
    float swell = wave(p, vec2(28.0, 14.0), 0.26) + wave(p, vec2(-20.0, 48.0), 0.18) +
                  wave(p, vec2(62.0, 50.0), 0.13) + wave(p, vec2(-96.0, 70.0), 0.10) +
                  wave(p, vec2(150.0, -40.0), 0.07);
    return swell + 0.08 * sin(timeParams.x * 1.4 + 14.0 * noise(p / 8.0));
}

float inlandWaves(vec2 p, float speed) {
    return mix(lakeWaves(p), riverWaves(tangent.xy),
               smoothstep(LAKE_CURRENT, RIVER_CURRENT, speed));
}

void main() {
    vec4 world = object.model * vec4(position, 1.0);
    vec2 p = world.xz + mod(renderOrigin.xz, 2048.0);
    float depth = texCoord.x;
    float sea = clamp(normal.y, 0.0, 1.0);

    float rise = 0.0;
    if (sea > 0.0) rise += sea * seaWaves(p);
    if (sea < 1.0) rise += (1.0 - sea) * inlandWaves(p, length(normal.xz));
    rise *= mix(0.2, 1.0, smoothstep(0.0, mix(0.6, 4.0, sea), depth));
    rise *= 1.0 - smoothstep(WAVES_NEAR, WAVES_FAR, distance(world.xyz, viewPos.xyz));
    world.y += rise;

    gl_Position = perspective * view * world;
    fragWorldPos = world.xyz;
    fragNormal = normal;
    fragTexCoord = vec2(depth, rise);
    fragTangent = tangent;
}
