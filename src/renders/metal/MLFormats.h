#ifndef BIRD_ML_FORMATS_H
#define BIRD_ML_FORMATS_H

#include <cstdint>

#include "../generic/Texture.h"
#include "MLApi.h"

namespace bird::metal {

/** How a TextureFormat is stored on the GPU. */
struct MLPixelLayout {
	MTLPixelFormat format = MTLPixelFormatInvalid;
	uint32_t bytesPerPixel = 0;
	/** Channels of the source pixels to widen to RGBA first; 0 uploads them as they are. */
	uint32_t expandFrom = 0;
	/** Reads single-channel storage as gray, with full or stored alpha. */
	MTLTextureSwizzleChannels swizzle = MTLTextureSwizzleChannelsDefault;
	bool swizzled = false;
};

/**
 * Resolves the storage of a format. Apple GPUs have no 24-bit depth and no
 * three-channel formats; depth becomes 32-bit float and RGB becomes RGBA.
 * @throws std::invalid_argument when no storage format is set.
 */
MLPixelLayout pixelLayout(uint32_t format);

}  // namespace bird::metal

#endif	// BIRD_ML_FORMATS_H
