//
// Created by Seth Hahn on 11/17/22.
//

#ifndef BIRD_TEXTURE_H
#define BIRD_TEXTURE_H

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "../../util/Constants.h"
#include "../../util/Resource.h"

namespace bird {

/**
 * Texture pixel formats and modifier flags.
 *
 * The 8-bit layouts equal (1 << channelCount), which the baked texture loader
 * relies upon. Exactly one storage format must be set; FORMAT_SRGB modifies
 * the 8-bit color formats only.
 */
enum TextureFormat {
	FORMAT_HAS_MIPMAPS = 1,
	FORMAT_8G = 1 << 1,
	FORMAT_8GA = 1 << 2,
	FORMAT_8RGB = 1 << 3,
	FORMAT_8RGBA = 1 << 4,
	/** Half-float RGBA; HDR light accumulation and G-buffer normals. */
	FORMAT_RGBA16F = 1 << 5,
	/** Half-float RG. */
	FORMAT_RG16F = 1 << 6,
	/** Packed depth/stencil, sampleable as depth. */
	FORMAT_DEPTH24_STENCIL8 = 1 << 7,
	/** 32-bit float depth; shadow atlases. */
	FORMAT_DEPTH32F = 1 << 8,
	/** Stores 8-bit color as sRGB so sampling returns linear values. */
	FORMAT_SRGB = 1 << 9
};

/** @return True when the format holds depth (and optionally stencil). */
constexpr bool isDepthFormat(uint32_t format) {
	return (format & (FORMAT_DEPTH24_STENCIL8 | FORMAT_DEPTH32F)) != 0;
}

/** @return True when the format holds floating-point color. */
constexpr bool isFloatColorFormat(uint32_t format) {
	return (format & (FORMAT_RGBA16F | FORMAT_RG16F)) != 0;
}

class Texture;

/** Everything a graphics backend needs to create a 2D texture. */
struct TextureDescription {
	/** Pixel bytes matching the format, or null for uninitialized storage. */
	std::unique_ptr<uint8_t[]> pixels;
	uint32_t width = 0;
	uint32_t height = 0;
	/**
	 * One storage format, plus FORMAT_SRGB when it holds sRGB colors and
	 * FORMAT_HAS_MIPMAPS when the backend shall generate a mip chain.
	 */
	TextureFormat format = FORMAT_8RGBA;
	bool nearestFiltering = false;
	/** Clamps coordinates to the edge instead of repeating. */
	bool clampToEdge = false;
	/** Samples through a depth comparison (sampler2DShadow). */
	bool depthCompare = false;
};

/**
 * Fluent builder for configuring and uploading 2D GPU textures created in
 * code. Image files on disk load through ResourceManager::loadTexture or
 * loadColorTexture instead, which cache by path.
 */
class TextureBuilder {
   public:
	/**
	 * Describes a texture initialized from pixel memory.
	 * @param pData Pixel bytes matching the format; ownership passes to the
	 *        texture. May be nullptr for uninitialized storage.
	 * @param width Width in pixels.
	 * @param height Height in pixels.
	 * @param format Storage format.
	 */
	TextureBuilder(uint8_t* pData, uint32_t width, uint32_t height,
				   TextureFormat format);

	/**
	 * Describes an uninitialized texture, such as a render target.
	 * @param width Width in pixels.
	 * @param height Height in pixels.
	 * @param format Storage format.
	 */
	TextureBuilder(uint32_t width, uint32_t height, TextureFormat format);

	/** Enables automatic mipmap level generation on GPU upload. */
	TextureBuilder& generateMipMaps();

	/** Sets minification/magnification filter to bilinear interpolation. */
	TextureBuilder& filterLinear();

	/** Sets minification/magnification filter to nearest-neighbor (pixelated). */
	TextureBuilder& filterNearest();

	/** Stores 8-bit color data as sRGB (albedo, emissive, UI imagery). */
	TextureBuilder& srgb();

	/** Clamps texture coordinates to the edge instead of repeating. */
	TextureBuilder& clampToEdge();

	/**
	 * Enables hardware depth comparison (sampler2DShadow) on a depth format.
	 * @throws std::logic_error at build() when the format is not depth.
	 */
	TextureBuilder& depthCompare();

	/** Instantiates and uploads the GPU texture using the active backend. */
	std::shared_ptr<Texture> build();

   private:
	uint8_t* m_pData = nullptr;
	uint32_t m_width, m_height, m_channels;
	TextureFormat m_format;
	bool m_generateMipMaps = false;
	bool m_linearFiltering = false;
	bool m_nearestFiltering = false;
	bool m_srgb = false;
	bool m_clampToEdge = false;
	bool m_depthCompare = false;
};

/**
 * 2D GPU texture resource.
 *
 * Owns raw pixel memory and dimensions. Implements Resource serialization
 * for reading/writing cached .bird textures.
 */
class Texture : public Resource {
   public:
	explicit Texture(uint8_t* data, uint32_t width, uint32_t height,
					 TextureFormat format);
	virtual ~Texture();

	void read() override;
	void write() override;

	const TextureFormat& getFormat();
	uint32_t getWidth();
	uint32_t getHeight();

	/**
	 * Swaps CPU pixel storage, dimensions, format, and backend GPU handle in
	 * place with another Texture.
	 *
	 * Existing std::shared_ptr<Texture> holders (materials, UI, user scripts)
	 * observe the updated image immediately on the next draw while `other`'s
	 * destructor releases the previous GPU handle and pixel buffer.
	 *
	 * @param other Freshly uploaded Texture to swap into *this.
	 */
	BIRD_NO_EXPORT virtual void swapFrom(Texture& other);

	/**
	 * Replaces a rectangle of an existing FORMAT_8RGBA image, sRGB or not.
	 * `pixels` is tightly packed RGBA, `width` * `height` * 4 bytes.
	 *
	 * @throws std::invalid_argument when the rectangle is empty or outside
	 *         the image, or the format is not FORMAT_8RGBA.
	 * @throws std::logic_error when the texture has mipmaps or the backend
	 *         cannot update a sub-rectangle.
	 */
	virtual void updateRegion(uint32_t x, uint32_t y, uint32_t width, uint32_t height,
							  const uint8_t* pixels);

   protected:
	/**
	 * Checks a rectangle for updateRegion(), which lists what this throws,
	 * and copies it into the CPU pixels.
	 */
	void storeRegion(uint32_t x, uint32_t y, uint32_t width, uint32_t height,
					 const uint8_t* pixels);

	uint8_t* m_pData;
	uint32_t m_width, m_height;
	TextureFormat m_format;

   private:
	Texture(const Texture& tex);
	Texture(const Texture&& tex);
};

}  // namespace bird

#endif	// BIRD_TEXTURE_H
