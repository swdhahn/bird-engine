#ifndef BIRD_FOLIAGE_SCATTER_H
#define BIRD_FOLIAGE_SCATTER_H

#include <cstdint>
#include <vector>

#include "../util/Constants.h"
#include "../util/Math.h"
#include "FoliageTypes.h"

namespace bird {

class HeightField;
class TerrainSplatMap;

/** Rules for scattering a prototype over a terrain. */
struct FoliageScatterSettings {
	/** Instances per square meter where every rule passes (> 0). */
	float density = 4.0f;
	/** Terrain splat layer (0 to 3) whose weight gates placement; -1 ignores the splat map. */
	int32_t splatLayer = -1;
	/** Splat weight at which placement probability reaches 1; lower weights thin linearly. */
	float splatWeightForFull = 0.6f;
	/** Steepest ground accepted, in degrees. */
	float maxSlopeDegrees = 35.0f;
	/** Lowest accepted ground height (meters above the instances' origin). */
	float minHeight = -1.0e9f;
	/** Highest accepted ground height (meters above the instances' origin). */
	float maxHeight = 1.0e9f;
	/** Smallest instance scale. */
	float minScale = 0.8f;
	/** Largest instance scale. */
	float maxScale = 1.2f;
	/** How far instances tilt toward the ground normal, in [0, 1]. */
	float groundAlignment = 0.6f;
	/** Seed: the same seed and terrain always produce the same placement. */
	uint32_t seed = 1;
	/** Upper bound on instances placed by one call (guards against runaway density). */
	uint32_t maxInstances = 4000000;
	/** XZ minimum of the area to cover, relative to the instances' origin (default: everywhere). */
	Vector2 areaMin{-1.0e9f, -1.0e9f};
	/** XZ maximum of the area to cover, relative to the instances' origin (default: everywhere). */
	Vector2 areaMax{1.0e9f, 1.0e9f};
};

namespace foliage {

/**
 * Places instances over a height field on a jittered grid, filtered by splat
 * weight, slope and height. A pure function of its arguments, so it can run on
 * any thread and always yields the same instances for the same input.
 *
 * @param terrainOffset Position of the field's (0, 0) corner relative to the
 *        origin instances are expressed in.
 * @param firstId Id of grid cell 0. An instance's id is firstId plus its cell,
 *        so ids survive edits to the ground elsewhere.
 * @throws std::invalid_argument when a setting is out of range.
 */
BIRD_NO_EXPORT std::vector<FoliageInstance> scatter(const HeightField& field,
		const TerrainSplatMap& splat, const Vector3& terrainOffset,
		const FoliageScatterSettings& settings, uint32_t firstId);

}  // namespace foliage

}  // namespace bird

#endif	// BIRD_FOLIAGE_SCATTER_H
