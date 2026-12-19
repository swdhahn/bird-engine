// Foliage vertex entry point (see foliage_vertex.glsl). Applies density
// falloff, level-of-detail bands, dither fades and width compensation
// around the shader's deform().

void main() {
    FoliageInstance inst = foliageInstance();

    // Density falloff: instances ranked past the kept fraction shrink away.
    float kept = foliageDensity(inst.distance);
    float keep = 1.0 - smoothstep(kept - foliage.density.w, kept, inst.rank);

    // Level-of-detail band, cross-faded with the neighbors by dither.
    float bandNear = foliage.lodBand.x;
    float bandFar = foliage.lodBand.y;
    float crossfade = max(foliage.lodBand.z, 1e-3);
    float fadeIn = bandNear <= 0.0 ? 1.0 : smoothstep(bandNear - crossfade, bandNear, inst.distance);
    float fadeOut = 1.0 - smoothstep(bandFar - crossfade, bandFar, inst.distance);
    bool visible = keep > 0.0 && fadeIn > 0.0 && fadeOut > 0.0;

    // Fewer instances stay as wide: survivors widen to hold coverage.
    float widen = min(inversesqrt(max(kept, 1e-3)), 1.8);
    vec3 local = position * inst.scale * keep;
    local.xz *= widen;

    FoliageVertex v;
    v.position = foliageRotate(inst.rotation, local);
    v.normal = normalize(foliageRotate(inst.rotation, normal));
    v.uv = texCoord;
    v.tangent = vec4(foliageRotate(inst.rotation, tangent.xyz), tangent.w);
    v.height01 = clamp(position.y / max(foliage.prototypeParams.x, 1e-3), 0.0, 1.0);
    v = deform(v, inst);

    vec3 world = visible ? inst.position + v.position : inst.position;
    gl_Position = foliage.viewProjection * vec4(world, 1.0);
    fragWorldPos = world;
    fragNormal = v.normal;
    fragTexCoord = v.uv;
    fragTangent = v.tangent;
    fragFoliage = vec4(fadeOut, 1.0 - fadeIn, inst.seed, inst.tint);
}
