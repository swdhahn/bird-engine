#ifndef BIRD_VK_TEXTURE_H
#define BIRD_VK_TEXTURE_H

#include <memory>

#include "../generic/Texture.h"
#include "VKImage.h"

namespace bird::vk {

/** A 2D texture of the public API. */
class VKTexture : public Texture {
   public:
	explicit VKTexture(TextureDescription description);

	void swapFrom(Texture& other) override;
	void updateRegion(uint32_t x, uint32_t y, uint32_t width, uint32_t height,
			const uint8_t* pixels) override;

	VKImage& image() const {
		return *m_image;
	}

   private:
	std::unique_ptr<VKImage> m_image;
};

/** How shaders sample a texture that the Vulkan backend created. */
VKSampledImage sampledImage(const Texture& texture);

}  // namespace bird::vk

#endif	// BIRD_VK_TEXTURE_H
