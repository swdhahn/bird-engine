#ifndef BIRD_RENDER_ORIGIN_H
#define BIRD_RENDER_ORIGIN_H

#include <algorithm>
#include <cmath>

#include "../../util/Math.h"

namespace bird {

/**
 * Everything sent to the GPU is float and relative to the render origin, a
 * world grid point near the camera. Snapping to a coarse grid (instead of
 * following the camera) keeps static GPU data valid between frames.
 */
constexpr double RENDER_ORIGIN_GRID = 2048.0;

/** Shaders see the origin modulo this, exact in float, to anchor patterns. */
constexpr double RENDER_ORIGIN_WRAP = 65536.0;

/**
 * The origin to use for an eye position: the current one while the eye stays
 * within one grid step of it, otherwise the grid point nearest the eye.
 */
inline WorldVector3 renderOriginFor(const WorldVector3& current, const WorldVector3& eye) {
	const WorldVector3 offset = glm::abs(eye - current);
	if (std::max({offset.x, offset.y, offset.z}) <= RENDER_ORIGIN_GRID) return current;
	return glm::floor(eye / RENDER_ORIGIN_GRID + 0.5) * RENDER_ORIGIN_GRID;
}

/** The origin modulo RENDER_ORIGIN_WRAP, for GlobalUBOData::renderOrigin. */
inline Vector3 wrappedRenderOrigin(const WorldVector3& origin) {
	return Vector3(glm::mod(origin, RENDER_ORIGIN_WRAP));
}

}  // namespace bird

#endif	// BIRD_RENDER_ORIGIN_H
