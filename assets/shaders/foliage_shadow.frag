#version 450

// Foliage shadow casters: the same dither fades as the camera sees, and
// alpha-tested leaves, so cards cast leaf-shaped shadows.
#include "include/foliage_surface.glsl"

void main() {
    foliageDither();
    if ((flags & FLAG_ALPHA_TEST) != 0u) {
        float alpha = baseColor.a;
        if ((textureMask & TEX_BASE_COLOR) != 0u) {
            alpha *= texture(baseColorMap, fragTexCoord).a;
        }
        if (alpha < alphaCutoff) discard;
    }
}
