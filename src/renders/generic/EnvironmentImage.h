#ifndef BIRD_ENVIRONMENT_IMAGE_H
#define BIRD_ENVIRONMENT_IMAGE_H

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace bird {

/** Decoded pixels an EnvironmentMap is made from. */
struct EnvironmentImage {
	uint32_t width = 0;
	uint32_t height = 0;
	/** Linear RGBA, tightly packed; of a cubemap, face after face. */
	std::vector<float> pixels;
};

/**
 * Decodes an equirectangular image, bottom row first.
 * @param path Image readable through the VFS, such as a Radiance .hdr.
 * @throws std::runtime_error when it is missing or cannot be decoded.
 */
EnvironmentImage loadEquirectangularImage(const std::string& path);

/**
 * Decodes the faces of a cubemap, top row first.
 * @param paths +X, -X, +Y, -Y, +Z, -Z.
 * @throws std::runtime_error when a face is missing, not square, or differs
 *         in size from the first.
 */
EnvironmentImage loadCubemapImage(const std::array<std::string, 6>& paths);

/**
 * Checks pixels a game supplies and adds alpha where they have none.
 * @param channels 3 (RGB) or 4 (RGBA).
 * @throws std::invalid_argument on a null pointer, no pixels, or another
 *         number of channels.
 */
EnvironmentImage copyEquirectangularPixels(
		const float* pixels, uint32_t width, uint32_t height, uint32_t channels);

}  // namespace bird

#endif	// BIRD_ENVIRONMENT_IMAGE_H
