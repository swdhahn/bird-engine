#ifndef BIRD_WORLD_TERRAINTILESOURCE_H
#define BIRD_WORLD_TERRAINTILESOURCE_H

#include <functional>
#include <future>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "../terrain/TerrainFormat.h"
#include "WorldGrid.h"
#include "WorldManifest.h"

namespace bird {

class HeightField;
class TerrainGenerator;

/** The ground of one cell. Immutable, so any thread may read it. */
struct TerrainTile {
	/** Heights relative to the grid origin, with the neighboring samples as apron. */
	std::shared_ptr<const HeightField> heights;
	/** Splat texels, chunk layout and look; its height arrays are empty. */
	format::TerrainFileData look;
	/** Read from a file rather than generated. */
	bool authored = false;
};

/** One resolution of the ground. Level 0 is full detail, level 1 the horizon, then the rings. */
struct TerrainLevel {
	/** Edge of a cell, in world cells. */
	uint32_t cellScale = 1;
	float loadRadius = 0.0f;
	/** Height samples between the borders of a generated cell. */
	uint32_t quads = 0;
	uint32_t splatSize = 0;
	/** From the second ring on, a chunk covers one cell of the level before. */
	uint32_t chunkQuads = 0;
};

/**
 * Answers what the ground of a cell is, whether it comes from a file, from the
 * world's generator, or from both. Terrain, foliage and games share one source,
 * so they always see the same ground. Any thread.
 */
class TerrainTileSource {
   public:
	/**
	 * @param generator Null for a handmade world.
	 * @throws std::invalid_argument when another world lacks a generator.
	 */
	TerrainTileSource(std::string directory, const WorldManifest& manifest,
			std::unique_ptr<const TerrainGenerator> generator);
	~TerrainTileSource();

	/**
	 * Creates the generator the manifest names. Main thread.
	 * @throws std::runtime_error as TerrainGeneratorRegistry::create().
	 */
	static std::shared_ptr<const TerrainTileSource> open(
			const std::string& directory, const WorldManifest& manifest);

	const std::vector<TerrainLevel>& levels() const {
		return m_levels;
	}
	/** The grid of a level's cells. */
	WorldGrid grid(size_t level) const;
	/** Null for a handmade world. */
	const TerrainGenerator* generator() const {
		return m_generator.get();
	}

	bool hasCell(size_t level, const CellCoord& coord) const;

	/**
	 * Reads or generates a cell. Full-detail tiles are remembered for a while,
	 * since terrain and foliage ask for the same ones.
	 *
	 * @throws std::out_of_range for a cell without ground.
	 * @throws std::runtime_error when a file is missing or malformed or differs
	 *         from the world's resolution, or when the generator returns a
	 *         height that is not finite.
	 */
	std::shared_ptr<const TerrainTile> tile(size_t level, const CellCoord& coord) const;

	/**
	 * Full-detail ground height at a world position, on the same surface the
	 * terrain shows. Generated ground takes microseconds, for no tile is built;
	 * within the blend width of a terrain file, up to a millisecond.
	 * @throws as tile().
	 */
	double heightAt(double worldX, double worldZ) const;

   private:
	class Surface;

	/** Remembers the latest tiles; simultaneous requests for one tile share the work. */
	class Cache {
	   public:
		using Build = std::function<std::shared_ptr<const TerrainTile>()>;
		explicit Cache(size_t capacity) : m_capacity(capacity) {}
		std::shared_ptr<const TerrainTile> get(const CellCoord& coord, const Build& build);

	   private:
		using Result = std::shared_future<std::shared_ptr<const TerrainTile>>;
		struct Entry {
			CellCoord coord;
			Result result;
		};
		std::mutex m_mutex;
		size_t m_capacity;
		/** Latest first. */
		std::list<Entry> m_entries;
		std::unordered_map<CellCoord, std::list<Entry>::iterator, CellCoordHash> m_index;
	};

	bool isAuthored(const CellCoord& coord, bool coarse) const;
	std::shared_ptr<const TerrainTile> authored(const CellCoord& coord, bool coarse) const;
	std::shared_ptr<const TerrainTile> generate(size_t level, const CellCoord& coord) const;
	std::shared_ptr<const TerrainTile> surround(const std::shared_ptr<const TerrainTile>& file,
			size_t level, const CellCoord& coord) const;
	std::vector<uint8_t> generateSplat(const Surface& surface, const HeightField& heights,
			size_t level, const CellCoord& coord) const;

	std::string m_directory;
	/** The manifest's cell lists are those at opening: terrain files do not come and go. */
	WorldManifest m_manifest;
	std::unique_ptr<const TerrainGenerator> m_generator;
	std::vector<TerrainLevel> m_levels;
	mutable Cache m_tiles;
	mutable Cache m_authoredTiles;
	mutable Cache m_authoredHorizon;
};

}  // namespace bird

#endif	// BIRD_WORLD_TERRAINTILESOURCE_H
