#ifndef BIRD_RENDER_SCALE_H
#define BIRD_RENDER_SCALE_H

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace bird::render_scale {

/** One sample per window pixel. */
constexpr float kMin = 1.0f;
/** Four samples per window pixel, as many as the resolve shader averages. */
constexpr float kMax = 2.0f;

/** Pixel dimensions of the targets the world is drawn into. */
struct TargetSize {
	uint32_t width;
	uint32_t height;
	bool operator==(const TargetSize& other) const {
		return width == other.width && height == other.height;
	}
};

/**
 * Size of the world's render targets for a window.
 *
 * @param width Window width in physical pixels.
 * @param height Window height in physical pixels.
 * @param scale Requested scale per axis, clamped to [kMin, kMax]; a
 *        non-finite value counts as kMin.
 * @param maxTextureSize Largest texture side the context supports; the scale
 *        is lowered for both axes alike when a side would exceed it, though
 *        never below kMin.
 * @return The size; each side is at least 1.
 */
inline TargetSize targetSize(uint32_t width, uint32_t height, float scale,
							 uint32_t maxTextureSize) {
	width = std::max(width, 1u);
	height = std::max(height, 1u);
	const double wanted = std::isfinite(scale) ? std::clamp(scale, kMin, kMax) : kMin;
	const double limit = static_cast<double>(maxTextureSize) / std::max(width, height);
	const double used = std::max(std::min(wanted, limit), static_cast<double>(kMin));
	return {static_cast<uint32_t>(std::lround(width * used)),
			static_cast<uint32_t>(std::lround(height * used))};
}

/**
 * Size of the world's render targets when a fixed image height is asked for
 * (WorldEnvironment::renderHeight), such as 1080.
 *
 * @param width Window width in physical pixels.
 * @param height Window height in physical pixels.
 * @param renderHeight Wanted height of the image in pixels; the width follows
 *        the window's aspect ratio. A smaller image is stretched to the
 *        window; a larger one is averaged down, at most kMax per axis.
 * @param maxTextureSize Largest texture side the context supports.
 * @return The size; each side is at least 1.
 */
inline TargetSize targetSizeForHeight(uint32_t width, uint32_t height,
									  uint32_t renderHeight,
									  uint32_t maxTextureSize) {
	width = std::max(width, 1u);
	height = std::max(height, 1u);
	const double limit = static_cast<double>(maxTextureSize) / std::max(width, height);
	const double scale = std::min({static_cast<double>(std::max(renderHeight, 1u)) / height,
								   static_cast<double>(kMax), limit});
	return {std::max(1u, static_cast<uint32_t>(std::lround(width * scale))),
			std::max(1u, static_cast<uint32_t>(std::lround(height * scale)))};
}

}  // namespace bird::render_scale

#endif	// BIRD_RENDER_SCALE_H
