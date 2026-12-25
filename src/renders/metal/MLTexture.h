#ifndef BIRD_ML_TEXTURE_H
#define BIRD_ML_TEXTURE_H

#include <memory>

#include "../generic/Texture.h"
#include "MLApi.h"
#include "MLBindings.h"

namespace bird::metal {

/**
 * Metal 2D texture in GPU-only memory, which lets the GPU compress it.
 * Pixels arrive through staged copies.
 */
class MLTexture : public Texture {
   public:
	/**
	 * @throws std::runtime_error when Metal cannot create the texture.
	 */
	static std::shared_ptr<MLTexture> create(TextureDescription description);

	/** Use create(). Takes ownership of `data`, like Texture. */
	MLTexture(uint8_t* data, uint32_t width, uint32_t height, TextureFormat format,
			id<MTLTexture> storage, const MLTextureBinding& binding);

	/** The texture to render into or copy from. */
	id<MTLTexture> storage() const { return m_storage; }
	/** What shaders read: storage(), with gray formats widened, and its sampler. */
	const MLTextureBinding& binding() const { return m_binding; }

	/** Exchanges GPU textures too; safe on the main thread during hot reload. */
	void swapFrom(Texture& other) override;
	void updateRegion(uint32_t x, uint32_t y, uint32_t width, uint32_t height,
			const uint8_t* pixels) override;

   private:
	id<MTLTexture> m_storage;
	MLTextureBinding m_binding;
};

/**
 * Copies tightly packed pixels into level 0 of a texture, before any work of
 * the frame being recorded.
 * @param slice Cube face, or 0.
 */
void uploadPixels(id<MTLTexture> texture, uint32_t slice, const void* pixels,
		uint32_t bytesPerPixel, const MTLRegion& region);

/** The Metal side of a texture this backend created. */
inline const MLTexture& native(const Texture& texture) {
	return static_cast<const MLTexture&>(texture);
}

}  // namespace bird::metal

#endif	// BIRD_ML_TEXTURE_H
