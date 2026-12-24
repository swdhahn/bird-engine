#ifndef BIRD_TERRAIN_LANDTERRAINGENERATOR_H
#define BIRD_TERRAIN_LANDTERRAINGENERATOR_H

#include <array>
#include <cstdint>
#include <list>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "../util/Constants.h"
#include "RegionMap.h"
#include "RiverNetwork.h"
#include "TerrainGenerator.h"
#include "TerrainNoise.h"

namespace bird {

/**
 * Oceans, regions of different biomes, and rivers that run along the borders
 * down to the sea. Registered as "land"; the manifest may set seed,
 * regionSize, oceanSpacing, riverChance and biomes (see LandSettings), and
 * groundRules as for "noise". The sea lies at height 0.
 *
 * What changes slowly is computed on a coarse lattice, one block at a time,
 * and remembered; relief and rivers are exact. O(relief octaves + water
 * nearby) per point.
 */
class LandTerrainGenerator : public TerrainGenerator {
   public:
	/** @throws std::invalid_argument for a setting out of range. */
	explicit LandTerrainGenerator(const LandSettings& settings);
	~LandTerrainGenerator() override;

	void heights(const WorldVector2* positions, size_t count, float* out) const override;
	Vector4 groundWeights(const TerrainSurfacePoint& point) const override;
	/** Nothing grows under water or on the shore. */
	float foliageDensity(uint32_t prototype, const TerrainSurfacePoint& point) const override;
	/** Index into the biomes of the settings; under water and on the shore, a LandWaterside. */
	int32_t biomeAt(const WorldVector2& position) const override;
	bool hasGroundColors() const override {
		return true;
	}
	/** Those of the biomes here, by their shares. */
	GroundColors groundColorsAt(const WorldVector2& position) const override;
	bool hasWater() const override {
		return true;
	}
	/** That of a river or lake close by, else the sea's. */
	WaterSurface waterSurfaceAt(const WorldVector2& position) const override;
	bool hasInlandWater(const WorldVector2& low, const WorldVector2& high) const override;

	const RegionMap& regions() const {
		return m_regions;
	}
	const RiverNetwork& rivers() const {
		return m_rivers;
	}

   private:
	/** Everything but the relief, for one square of the world. */
	struct Block;
	/** The slowly changing values at one point. */
	struct Lie {
		float base = 0.0f;
		/** LandSwell::at(). */
		float swell = 0.0f;
		BiomeWeights biomes{};
	};
	/** The nearest river or lake, blended with others close by. */
	struct Water {
		/** Meters to the water's edge, negative in the water. */
		float gap = 1.0e9f;
		float level = 0.0f;
		float halfWidth = 1.0f;
		float depth = 0.0f;
		/** Meters per second, 0 in a lake. */
		Vector2 current{0.0f};
		/** Whether the nearest is a lake. */
		bool lake = false;
	};
	struct BlockId {
		int64_t x = 0, z = 0;
		bool operator==(const BlockId& other) const {
			return x == other.x && z == other.z;
		}
	};
	struct BlockIdHash {
		size_t operator()(const BlockId& id) const;
	};
	struct Entry {
		BlockId id;
		std::shared_ptr<const Block> block;
	};

	/** The block holding a position. Valid until this thread asks for another. */
	const Block& blockAt(const WorldVector2& position) const;
	std::shared_ptr<const Block> remembered(const BlockId& id) const;
	std::shared_ptr<const Block> build(const BlockId& id) const;

	Lie lieAt(const Block& block, const WorldVector2& position) const;
	static Water waterAt(const Block& block, const WorldVector2& position);
	float heightAt(const Lie& lie, const Water& water, const WorldVector2& position) const;
	/** 1 in water and on wet ground beside it, falling to 0 a few meters on. */
	static float wetness(const Water& water, float height);

	RegionMap m_regions;
	RiverNetwork m_rivers;
	/** One for each biome. */
	std::vector<TerrainNoise> m_relief;
	TerrainNoise m_snowEdge;
	/** Tells the generators of a process apart. */
	uint64_t m_serial;

	mutable std::mutex m_mutex;
	/** Latest first. */
	mutable std::list<Entry> m_blocks;
	mutable std::unordered_map<BlockId, std::list<Entry>::iterator, BlockIdHash> m_index;
};

}  // namespace bird

#endif	// BIRD_TERRAIN_LANDTERRAINGENERATOR_H
