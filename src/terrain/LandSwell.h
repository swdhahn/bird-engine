#ifndef BIRD_TERRAIN_LANDSWELL_H
#define BIRD_TERRAIN_LANDSWELL_H

#include <array>
#include <unordered_map>
#include <vector>

#include "RegionMap.h"
#include "RiverNetwork.h"

namespace bird {

/**
 * How far the ground rises toward the middle of each biome.
 *
 * Land with a peak climbs evenly with the distance from everything lower than
 * it, over all adjoining regions together. Foothills therefore go on rising
 * into the mountains behind them, and the highest ground lies in the middle of
 * the range. Beside rivers it stays down, so that they run in valleys instead
 * of canyons. Remembers the regions around; used by one thread.
 */
class LandSwell {
   public:
	/** @param map, rivers Must outlive this. */
	LandSwell(const RegionMap& map, const RiverNetwork& rivers);

	/** Meters above the edge of the biome at a plan position; continuous. O(peaks). */
	float at(const WorldVector2& plan);

   private:
	struct Region {
		std::array<WorldVector2, 6> corners;
		/** Whether a river runs along the border from each corner to the next. */
		std::array<bool, 6> river{};
		float peak = 0.0f;
	};
	const Region& region(const RegionId& cell);

	const RegionMap& m_map;
	const RiverNetwork& m_rivers;
	/** The different peaks of all biomes, lowest first, without 0. */
	std::vector<float> m_levels;
	std::unordered_map<RegionId, Region, RegionIdHash> m_regions;
};

}  // namespace bird

#endif	// BIRD_TERRAIN_LANDSWELL_H
