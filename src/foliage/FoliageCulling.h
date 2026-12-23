#ifndef BIRD_FOLIAGE_CULLING_H
#define BIRD_FOLIAGE_CULLING_H

#include <cstdint>
#include <vector>

#include "../renders/generic/Bounds.h"
#include "../util/Constants.h"
#include "FoliageTypes.h"

namespace bird {

class FoliagePrototype;

/** One view foliage is culled for: the camera, or one shadow view. */
struct BIRD_NO_EXPORT FoliageView {
	/** World position every coordinate of the view is relative to. */
	WorldVector3 origin{0.0};
	/** Culling volume of the view. */
	Frustum frustum;
	/**
	 * Position of the main camera. Shadow views keep the camera's position,
	 * so density and level choices match what the camera sees.
	 */
	Vector3 cameraPosition{0.0f};
	/** 1 / tan(vertical field of view / 2) of the main camera. */
	float projectionScale = 1.0f;
	/** True for shadow views: shadow distance, casting flag and level bias apply. */
	bool shadow = false;
};

/** One instanced draw: a chunk's instance prefix in one level (or the impostor). */
struct BIRD_NO_EXPORT FoliageDraw {
	uint32_t prototype = 0;
	/** Mesh level, or FOLIAGE_IMPOSTOR_LOD. */
	uint8_t lod = 0;
	/** Band index, for shaders: band b spans [bandNear, bandFar]. */
	uint8_t band = 0;
	/** First instance in the prototype's GPU buffer. */
	uint32_t firstInstance = 0;
	/** Instances drawn: the chunk's ranked prefix needed at its nearest point. */
	uint32_t instanceCount = 0;
	/** Camera distance where the band begins (its fade-in ends). */
	float bandNear = 0.0f;
	/** Camera distance where the band ends (its fade-out ends). */
	float bandFar = 0.0f;
	/** Distance from the camera to the chunk; draws of one state run near to far. */
	float distance = 0.0f;
};

/**
 * A run of draws in one list that share prototype, level and band, so one
 * shader, material and push-constant state serves them all; only the
 * instance range differs. Indexes [first, first + count) of the list.
 */
struct BIRD_NO_EXPORT FoliageDrawBatch {
	uint32_t first = 0;
	uint32_t count = 0;
};

/** A camera-distance range drawn with one level of detail (or the impostor). */
struct BIRD_NO_EXPORT FoliageLodBand {
	/** Mesh level, or FOLIAGE_IMPOSTOR_LOD. */
	uint8_t lod = 0;
	float nearDistance = 0.0f;
	float farDistance = 0.0f;
};

namespace foliage {

/** The same view with its coordinates relative to another world position. */
BIRD_NO_EXPORT FoliageView relativeView(const FoliageView& view, const WorldVector3& origin);

/**
 * Fraction of instances kept at a camera distance:
 * 1 - (1 - floor) * smoothstep(start, end, distance).
 */
BIRD_NO_EXPORT float densityAt(float distance, float start, float end, float floor);

/** Distance from a point to the nearest point of a box (0 inside). */
BIRD_NO_EXPORT float nearestDistance(const AABB& box, const Vector3& point);

/** Distance from a point to the farthest corner of a box. */
BIRD_NO_EXPORT float farthestDistance(const AABB& box, const Vector3& point);

/**
 * The prototype's distance bands for a camera: one per mesh level, then
 * the impostor band when impostorReady, capped at the maximum draw
 * distance (and the shadow distance for shadow views). Level i hands over
 * at radius * projectionScale / screenSize(i). Shadow bands draw level
 * min(i + shadowLodBias, last); empty bands are dropped.
 */
BIRD_NO_EXPORT std::vector<FoliageLodBand> lodBands(
		const FoliagePrototype& prototype, float projectionScale, bool shadow, bool impostorReady);

/**
 * Reorders draws so those sharing prototype, level and band are adjacent
 * (stable, so chunk order within a run is kept) and returns the runs.
 * Draws with no instances are dropped. O(d log d) for d draws.
 */
BIRD_NO_EXPORT std::vector<FoliageDrawBatch> batchDraws(std::vector<FoliageDraw>& draws);

/**
 * Instances of a rank-sorted run that the shader may keep when the
 * nearest point of their chunk lies at a given density: those with
 * rank < density. O(log n).
 */
BIRD_NO_EXPORT uint32_t keptPrefix(const std::vector<FoliageInstance>& rankSorted, float density);

}  // namespace foliage

}  // namespace bird

#endif	// BIRD_FOLIAGE_CULLING_H
