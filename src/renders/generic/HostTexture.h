#ifndef BIRD_HOSTTEXTURE_H
#define BIRD_HOSTTEXTURE_H

#include "Texture.h"

namespace bird {

/**
 * Texture for GRAPHICS_PIPELINE_NONE: dimensions and format only. Nothing
 * reads pixels back, so a dedicated server does not keep them.
 */
class HostTexture final : public Texture {
   public:
	HostTexture(uint32_t width, uint32_t height, TextureFormat format)
		: Texture(nullptr, width, height, format) {}
	void updateRegion(uint32_t, uint32_t, uint32_t, uint32_t, const uint8_t*) override {}
};

}  // namespace bird

#endif	// BIRD_HOSTTEXTURE_H
