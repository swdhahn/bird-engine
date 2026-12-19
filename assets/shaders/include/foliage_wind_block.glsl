// Wind, interactors and the trample region; mirrors bird::WindUBOData (binding 6).
layout(std140, binding = 6) uniform Wind {
    vec4 windDirection;           // xyz unit horizontal direction, w strength
    vec4 windGust;                // strength, scale (m), speed (m/s), turbulence
    vec4 trampleRegion;           // min x, min z, size (m), enabled (0 or 1)
    vec4 interactorInfo;          // x count
    vec4 interactors[16];         // xyz center, w radius
    vec4 interactorStrength[4];   // strengths, four per vec4
};

float interactorStrengthAt(int index) {
    vec4 packed = interactorStrength[index / 4];
    int lane = index - (index / 4) * 4;
    return lane == 0 ? packed.x : (lane == 1 ? packed.y : (lane == 2 ? packed.z : packed.w));
}
