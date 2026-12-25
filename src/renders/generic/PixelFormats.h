#ifndef BIRD_PIXEL_FORMATS_H
#define BIRD_PIXEL_FORMATS_H

#include <cstdint>
#include <vector>

namespace bird {

/** @return Channel count of an 8-bit color format, or 0 for other formats. */
uint32_t eightBitChannels(uint32_t format);

/**
 * Expands 8-bit gray, gray-alpha or RGB pixels to RGBA; gray replicates
 * into the color channels, missing alpha becomes opaque. O(width * height).
 */
std::vector<uint8_t> expandToRgba(
		const uint8_t* pixels, uint32_t width, uint32_t height, uint32_t channels);

}  // namespace bird

#endif	// BIRD_PIXEL_FORMATS_H
