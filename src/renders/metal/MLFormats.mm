#include "MLFormats.h"

#include <stdexcept>

namespace bird::metal {

MLPixelLayout pixelLayout(uint32_t format) {
	if (isDepthFormat(format)) return {MTLPixelFormatDepth32Float, 4};
	if (format & FORMAT_RGBA16F) return {MTLPixelFormatRGBA16Float, 8};
	if (format & FORMAT_RG16F) return {MTLPixelFormatRG16Float, 4};

	const bool srgb = (format & FORMAT_SRGB) != 0;
	const MTLPixelFormat rgba = srgb ? MTLPixelFormatRGBA8Unorm_sRGB : MTLPixelFormatRGBA8Unorm;
	if (format & FORMAT_8RGBA) return {rgba, 4};
	if (format & FORMAT_8RGB) return {rgba, 4, 3};
	if (format & FORMAT_8GA) {
		// Two-channel sRGB would decode alpha as a color.
		if (srgb) return {rgba, 4, 2};
		return {MTLPixelFormatRG8Unorm, 2, 0,
				MTLTextureSwizzleChannelsMake(MTLTextureSwizzleRed, MTLTextureSwizzleRed,
						MTLTextureSwizzleRed, MTLTextureSwizzleGreen),
				true};
	}
	if (format & FORMAT_8G) {
		return {srgb ? MTLPixelFormatR8Unorm_sRGB : MTLPixelFormatR8Unorm, 1, 0,
				MTLTextureSwizzleChannelsMake(MTLTextureSwizzleRed, MTLTextureSwizzleRed,
						MTLTextureSwizzleRed, MTLTextureSwizzleOne),
				true};
	}
	throw std::invalid_argument("TextureBuilder: no storage format specified.");
}

}  // namespace bird::metal
