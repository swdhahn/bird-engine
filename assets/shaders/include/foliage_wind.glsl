// Stock foliage deformations: gusting wind, interactors and trampling.
// Included by foliage_vertex.glsl; call them from deform().

layout(binding = 13) uniform sampler2D trampleMap;

// Beyond this camera distance interactors, trampling, flutter and the fine
// gust octave move a plant by less than a pixel, so they are skipped.
const float FOLIAGE_DETAIL_DISTANCE = 90.0;

// Gust intensity in [0, 1] at a world position: noise scrolling downwind.
float foliageGust(vec2 worldXZ, float distanceToCamera) {
    vec2 dir = windDirection.xz;
    float scale = max(windGust.y, 1.0);
    vec2 p = (worldXZ + renderOrigin.xz - dir * windGust.z * foliageTime()) / scale;
    // Fades to the octave's mean first, so crossing the limit never pops.
    float fine = 1.0 - smoothstep(0.6 * FOLIAGE_DETAIL_DISTANCE, FOLIAGE_DETAIL_DISTANCE,
                                  distanceToCamera);
    float n = foliageNoise(p) * 0.65 + 0.175;
    if (fine > 0.0) n += (foliageNoise(p * 2.7 + 17.0) - 0.5) * 0.35 * fine;
    return clamp(n * (1.0 + windGust.w) - windGust.w * 0.5, 0.0, 1.0);
}

// Horizontal push away from every interactor sphere, scaled by influence.
vec3 foliageInteraction(vec3 worldPos, float strength) {
    vec3 push = vec3(0.0);
    int count = int(interactorInfo.x);
    for (int i = 0; i < 16; i++) {
        if (i >= count) break;
        vec3 offset = worldPos - interactors[i].xyz;
        offset.y = 0.0;
        float radius = max(interactors[i].w, 1e-3);
        float d = length(offset);
        if (d < radius && d > 1e-4) {
            float influence = 1.0 - d / radius;
            push += offset / d * influence * influence * interactorStrengthAt(i);
        }
    }
    return push * strength;
}

// Trail left in the trample map: xy flatten direction, z amount in [0, 1].
vec3 foliageTrample(vec3 worldPos) {
    if (trampleRegion.w < 0.5) return vec3(0.0);
    vec2 uv = (worldPos.xz - trampleRegion.xy) / trampleRegion.z;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) return vec3(0.0);
    vec4 t = textureLod(trampleMap, uv, 0.0);
    return vec3(t.rg * 2.0 - 1.0, t.b);
}

// Bends a vertex horizontally by `offset` while keeping its distance from
// the instance origin roughly constant (no stretching).
FoliageVertex foliageBend(FoliageVertex v, vec3 offset) {
    float len = length(v.position);
    v.position += offset;
    float newLen = length(v.position);
    if (newLen > 1e-5) v.position *= len / newLen;
    return v;
}

// Grass: bends by height squared with gusts, interactors and trampling.
FoliageVertex grassSway(FoliageVertex v, FoliageInstance inst) {
    float h = v.height01 * v.height01;
    float height = foliage.prototypeParams.x * inst.scale;
    float amplitude = foliage.prototypeParams.y;
    vec3 dir = vec3(windDirection.x, 0.0, windDirection.z);
    float gust = foliageGust(inst.position.xz, inst.distance);
    float t = foliageTime() * (1.6 + inst.stiffness) + inst.phase * 6.2831853;
    float sway = windDirection.w * (0.55 + 0.45 * sin(t + dot(inst.position.xz + renderOrigin.xz, dir.xz) * 0.35))
               + windGust.x * gust;
    vec3 offset = dir * sway * amplitude * h / (0.6 + inst.stiffness);
    if (inst.distance < FOLIAGE_DETAIL_DISTANCE) {
        offset += vec3(sin(t * 2.3), 0.0, cos(t * 1.9)) * windGust.w * 0.08 * amplitude * h;
        offset += foliageInteraction(inst.position + v.position, foliage.prototypeParams.w) *
                  height * h;
        vec3 trample = foliageTrample(inst.position);
        offset += vec3(trample.x, 0.0, trample.y) * trample.z * height * 0.9 * v.height01;
    }
    return foliageBend(v, offset);
}

// Trees: trunk bend, branch sway and leaf flutter. Weights come from the
// vertex's height and its distance from the trunk axis. Only the position
// drives the motion, so vertices that share a position stay together.
FoliageVertex treeSway(FoliageVertex v, FoliageInstance inst) {
    float height = max(foliage.prototypeParams.x * inst.scale, 1e-3);
    float canopy = max(foliage.prototypeParams.z * inst.scale, 1e-3);
    float amplitude = foliage.prototypeParams.y;
    vec3 dir = vec3(windDirection.x, 0.0, windDirection.z);
    float gust = foliageGust(inst.position.xz, inst.distance);
    float strength = windDirection.w + windGust.x * gust;
    float t = foliageTime() + inst.phase * 6.2831853;

    // Trunk: slow bend growing with height squared.
    float trunkWeight = v.height01 * v.height01;
    float trunk = strength * (0.7 + 0.3 * sin(t * 0.9)) / (0.7 + inst.stiffness);
    vec3 offset = dir * trunk * amplitude * trunkWeight;

    // Branches: faster sway, perpendicular too, growing with distance from the trunk.
    float radial = clamp(length(v.position.xz) / canopy, 0.0, 1.0);
    vec3 side = vec3(-dir.z, 0.0, dir.x);
    float branchPhase = t * 2.1 + dot(v.position, vec3(0.7, 0.3, 0.5));
    offset += (dir * sin(branchPhase) + side * cos(branchPhase * 0.8)) *
              radial * strength * amplitude * 0.35;

    if (inst.distance < FOLIAGE_DETAIL_DISTANCE) {
        // Leaves: small fast flutter at the canopy's edge, in a direction hashed
        // from the position. Every term depends on the position alone, so the
        // per-face copies of a corner in flat-shaded models (same position,
        // different normals) move together and the surface never splits.
        float seed = foliageHash12(v.position.xz * 13.0 + v.position.y * 7.0) * 6.2831853;
        vec3 flutterDir = vec3(cos(seed), 0.6 * sin(seed * 1.7), sin(seed));
        float flutter = sin(t * 9.0 + seed);
        offset += flutterDir * flutter * radial * radial * strength * amplitude * 0.08;

        offset += foliageInteraction(inst.position + v.position, foliage.prototypeParams.w) *
                  height * 0.05 * trunkWeight;
    }
    return foliageBend(v, offset);
}
