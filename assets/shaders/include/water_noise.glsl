// Noise for water.vert and water.frag. Requires globals.glsl. Patterns repeat
// every 256 cells: with cells of a power of two meters, up to 8, they stay in
// place when the render origin moves by 2048 m.

vec2 hash2(vec2 cell) {
    cell = mod(cell, 256.0);
    return fract(sin(vec2(dot(cell, vec2(127.1, 311.7)), dot(cell, vec2(269.5, 183.3)))) *
                 43758.5453);
}

// Smooth noise in [0, 1].
float noise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    return mix(mix(hash2(i).x, hash2(i + vec2(1.0, 0.0)).x, u.x),
               mix(hash2(i + vec2(0.0, 1.0)).x, hash2(i + vec2(1.0, 1.0)).x, u.x), u.y);
}

// Height in meters of the bumps that a light breeze moves over a lake.
float lakeWaves(vec2 p) {
    vec2 breeze = timeParams.x * vec2(0.20, 0.13);
    return 0.09 * (noise(p / 8.0 - breeze) + noise(p / 4.0 + 1.7 * breeze) - 1.0);
}

// Speeds in m/s of the current between which a lake's waves give way to a river's.
const float LAKE_CURRENT = 0.05;
const float RIVER_CURRENT = 0.25;

// Rivers use their own coordinates (bird::RiverPlace): meters downstream and
// meters from the middle. Patterns that slide along them follow every bend and
// never need to start over.

// A sine that repeats every `span` meters. Rivers are long, and sines of large
// numbers coarse.
float ripple(float meters, float span, float bend) {
    return sin(6.28318531 * fract(meters / span) + bend);
}

// Height in meters of the small waves that run down a river, at a place that
// stays still. Repeats every 1024 m along the river.
float riverWaves(vec2 place) {
    float t = timeParams.x;
    float uneven = noise(vec2(place.x - 0.8 * t, place.y) / 4.0);
    return 0.050 * ripple(place.x - 1.5 * t, 1024.0 / 183.0, 0.35 * place.y + 4.0 * uneven) +
           0.030 * ripple(place.x - 1.9 * t, 1024.0 / 301.0, -0.60 * place.y + 3.0 * uneven) +
           0.030 * (2.0 * noise(vec2(place.x - 1.2 * t, place.y) / 2.0) - 1.0);
}
