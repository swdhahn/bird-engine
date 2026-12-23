#ifndef BIRD_FOG_H
#define BIRD_FOG_H

#include <cstdint>
#include <vector>

#include "../../scene/Camera.h"
#include "Bounds.h"
#include "GpuLayouts.h"
#include "LightList.h"

namespace bird::fog {

/** Cells of the volumetric fog grid: across, down, and away from the camera. */
struct GridSize {
	uint32_t width;
	uint32_t height;
	uint32_t depth;
	bool operator==(const GridSize& other) const {
		return width == other.width && height == other.height && depth == other.depth;
	}
};

/** @return The grid of a quality level; unknown values count as Medium. */
GridSize gridSize(VolumetricFogQuality quality);

/** Whether fog is on; debug views are never fogged. */
bool isDrawn(const WorldEnvironment& environment);

/**
 * Whether volumetric fog should run.
 * @param supported The context can render to the grid.
 * @param embedded The context is OpenGL ES or WebGL, where Automatic is off.
 */
bool wantsVolumetric(const WorldEnvironment& environment, bool supported, bool embedded);

/** What resolve() needs besides the camera's settings. */
struct FrameContext {
	WorldVector3 renderOrigin{0.0};
	/** An environment map is bound, so fog can take the sky's color. */
	bool hasSky = false;
	/** The grid is filled this frame. */
	bool volumetric = false;
	/** How far the wind has carried the density pattern, in meters. */
	WorldVector3 drift{0.0};
};

/**
 * Turns the camera's settings into the shader block, replacing values that
 * are out of range or not finite. With fog disabled the block is all zero.
 * The brightest directional light becomes the sun.
 */
FogUBOData resolve(const WorldEnvironment& environment, const std::vector<LightSnapshot>& lights,
		const FrameContext& context);

/**
 * Density summed along a ray, as computed by include/fog.glsl: a uniform haze
 * plus fog that is even below a height and thins exponentially above it.
 * Exact, O(1).
 * @param eyeHeight Height of the ray's start, in the block's coordinates.
 * @param slope Vertical part of the unit ray direction.
 * @param from Distance along the ray where the sum begins (>= 0).
 * @param to Distance where the sum ends; nothing is summed before `from`.
 */
float opticalDepth(const FogUBOData& fog, float eyeHeight, float slope, float from, float to);

/** View depth where a slice boundary of the grid lies; slices grow with distance. */
float sliceDepth(float boundary, float sliceCount, float distance);

/** World-space state of a local fog volume, relative to the render origin. */
struct VolumeSnapshot {
	Vector3 position{0.0f};
	Quaternion rotation{1.0f, 0.0f, 0.0f, 0.0f};
	Vector3 halfSize{1.0f};
	Vector3 color{1.0f};
	float density = 0.0f;
	float edgeSoftness = 0.0f;
	float heightFalloff = 0.0f;
	bool sphere = false;
};

/**
 * Packs the volumes nearest the camera that touch both the view and the fog
 * range, up to MAX_FOG_VOLUMES. O(n log n).
 */
FogVolumesUBOData buildVolumesBlock(const std::vector<VolumeSnapshot>& volumes,
		const Vector3& cameraPosition, const Frustum& frustum, float distance);

}  // namespace bird::fog

#endif	// BIRD_FOG_H
