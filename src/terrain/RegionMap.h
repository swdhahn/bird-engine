#ifndef BIRD_TERRAIN_REGIONMAP_H
#define BIRD_TERRAIN_REGIONMAP_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <unordered_map>
#include <vector>

#include "TerrainGenerator.h"
#include "TerrainNoise.h"

namespace bird {

/** Most biomes in one land. */
inline constexpr size_t kMaxLandBiomes = 16;

/** Places by and in the water, numbered after all biomes that a land may have. */
enum class LandWaterside : uint8_t { Beach = kMaxLandBiomes, Riverbank, River, Lake, Sea };

/** Share of each biome at a point, 0 for those the land lacks; they sum to 1. */
using BiomeWeights = std::array<float, kMaxLandBiomes>;

/** Values strictly between two limits. */
struct LandRange {
	float min = -std::numeric_limits<float>::infinity();
	float max = std::numeric_limits<float>::infinity();

	bool contains(float value) const {
		return value > min && value < max;
	}
};

/** A kind of place where a biome lies: all four hold there. Each is about -0.6 to 0.6. */
struct LandClimate {
	/** High where mountains rise. */
	LandRange uplift;
	LandRange warmth;
	LandRange moisture;
	/** RegionMap::continent(): 0 on the coast, more farther inland. */
	LandRange inland;
};

/** One kind of landscape. */
struct LandBiomeSettings {
	std::string name;
	/** Where it lies: any of these. The last biome has none and takes what is left. */
	std::vector<LandClimate> climate;
	/** The ground spans about height +- hills meters above the slow lie of the land. */
	float height = 7.0f;
	float hills = 12.0f;
	/**
	 * Meters by which the middle of a region of usual size stands above its
	 * edge, in [0, 2000]. Larger areas climb on, to twice as much.
	 */
	float peak = 0.0f;
	/** Typical width of a hill in meters. */
	float width = 260.0f;
	/** Octaves of ever smaller hills, in [1, 16]. */
	uint32_t detail = 5;
	/** Sharp ridges instead of round hills. */
	bool ridged = false;
	/** Selects the hills, below kMaxLandBiomes: another for each biome. */
	uint32_t seed = 0;
	/** Red, green and blue on a map of the world. */
	Vector3 mapColor{0.6f};
	/** What grass and bare soil look like here. */
	GroundColors colors;
};

/** Alpine, pine, wetland, forest, autumn, deadwood and meadow. */
std::vector<LandBiomeSettings> defaultLandBiomes();

/** What decides the layout of a land. */
struct LandSettings {
	/** Same seed, same land on every platform. */
	uint32_t seed = 1;
	/** Typical width of a region in meters, in [400, 20000]. */
	float regionSize = 2000.0f;
	/** Typical distance between one ocean and the next in meters, in [2000, 200000]. */
	float oceanSpacing = 14000.0f;
	/** Chance, in [0, 1], that a river springs where one could. */
	float riverChance = 0.6f;
	/**
	 * At most kMaxLandBiomes. A region takes the first whose climate it has.
	 * Games see a biome's place in this list as its number.
	 */
	std::vector<LandBiomeSettings> biomes = defaultLandBiomes();
};

/** A cell of the hexagonal grid beneath the regions (axial coordinates). */
struct RegionId {
	int64_t q = 0, r = 0;
	bool operator==(const RegionId& other) const {
		return q == other.q && r == other.r;
	}
};

/** A corner where three regions meet: the north or south tip of a grid cell. */
struct CornerId {
	RegionId cell;
	bool south = false;
	bool operator==(const CornerId& other) const {
		return cell == other.cell && south == other.south;
	}
};

struct RegionIdHash {
	size_t operator()(const RegionId& id) const;
	size_t operator()(const CornerId& id) const;
};

/** Distance to a polygon's outline, negative inside. */
double signedDistance(const std::array<WorldVector2, 6>& polygon, const WorldVector2& p);

/**
 * Divides an endless plane into land and ocean, and into regions of one biome.
 *
 * Regions are the cells of a hexagonal grid whose corners are moved about at
 * random. They are straight-edged on a plan; noise bends the plan into the
 * world, which makes the borders wind. Immutable, so any thread may use one.
 */
class RegionMap {
   public:
	/** @throws std::invalid_argument for a setting out of range. */
	explicit RegionMap(const LandSettings& settings);

	const LandSettings& settings() const {
		return m_settings;
	}

	/** Where a world position lies on the plan. */
	WorldVector2 toPlan(const WorldVector2& world) const;
	/** The world position lying at a plan position: the inverse of toPlan(). */
	WorldVector2 toWorld(const WorldVector2& plan) const;

	/**
	 * The broad noise that decides where oceans are, about -0.7 to 0.7. Ocean
	 * lies below 0, and the way down leads to the sea.
	 */
	float continent(const WorldVector2& world) const;
	/** Ground height that a continent() value stands for, without any relief. */
	static float heightOf(float continent);
	/** heightOf() the continent here, with small bays and headlands. */
	float baseHeight(const WorldVector2& world) const;

	RegionId cellAt(const WorldVector2& plan) const;
	/** A cell's center on the plan before its corners moved. */
	WorldVector2 center(const RegionId& cell) const;
	/** Index into the biomes of the settings. O(biomes). */
	size_t biome(const RegionId& cell) const;
	/** Plan position of a corner. */
	WorldVector2 corner(const CornerId& id) const;
	/** Corners of a region in order around it. */
	static std::array<CornerId, 6> cornersOf(const RegionId& cell);
	/** The corners at the other end of the three borders that meet here. */
	static std::array<CornerId, 3> neighborsOf(const CornerId& id);

	/** A reproducible number in [0, 1) for a corner. @param salt Selects the sequence. */
	float random(const CornerId& id, uint32_t salt) const;

	/** Length of an unmoved region border in meters. */
	double borderLength() const {
		return m_side;
	}

	/**
	 * Most meters between a position and its image on the plan. Gradient noise
	 * stays within its amplitude on each axis.
	 */
	double maxBend() const;

   private:
	LandSettings m_settings;
	double m_side;
	TerrainNoise m_bendX, m_bendZ;
	TerrainNoise m_meanderX, m_meanderZ;
	TerrainNoise m_continent, m_coast;
	TerrainNoise m_uplift, m_warmth, m_moisture;
};

/** Biome shares near one place; remembers the regions around. Used by one thread. */
class BiomeBlender {
   public:
	explicit BiomeBlender(const RegionMap& map) : m_map(map) {}

	/** Shares at a plan position. They change smoothly across borders. O(1). */
	BiomeWeights weights(const WorldVector2& plan);

   private:
	struct Region {
		std::array<WorldVector2, 6> corners;
		size_t biome = 0;
	};
	const Region& region(const RegionId& cell);

	const RegionMap& m_map;
	std::unordered_map<RegionId, Region, RegionIdHash> m_regions;
};

}  // namespace bird

#endif	// BIRD_TERRAIN_REGIONMAP_H
