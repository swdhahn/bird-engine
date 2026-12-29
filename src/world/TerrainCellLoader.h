#ifndef BIRD_WORLD_TERRAINCELLLOADER_H
#define BIRD_WORLD_TERRAINCELLLOADER_H

#include <memory>
#include <unordered_map>
#include <vector>

#include "CellLoader.h"

namespace bird {

class GroundColorMap;
class TerrainHorizonMap;
class TerrainComponent;
class TerrainTileSource;

/** The complete terrain tiles of one level now in the world. Main thread. */
class TerrainTileSet {
   public:
	void add(const CellCoord& coord, TerrainComponent* terrain);
	void remove(const CellCoord& coord);
	bool contains(const CellCoord& coord) const {
		return m_tiles.count(coord) != 0;
	}
	const std::unordered_map<CellCoord, TerrainComponent*, CellCoordHash>& tiles() const {
		return m_tiles;
	}
	/** Tile holding a coordinate, or null. */
	TerrainComponent* find(const CellCoord& coord) const;

	/**
	 * Re-selects levels of detail over all tiles together, so chunks stitch
	 * across tile borders as they do inside one. Does nothing until the viewer
	 * moved noticeably or tiles changed. O(chunks of all tiles).
	 * @throws std::logic_error when tiles have different chunk layouts.
	 */
	void updateLods(const WorldVector3& viewer);

	/**
	 * Hides every chunk whose ground a finer level shows. A chunk covers one
	 * cell of that level. Does nothing until either set changed.
	 */
	void hideCovered(const TerrainTileSet& finer);

   private:
	std::unordered_map<CellCoord, TerrainComponent*, CellCoordHash> m_tiles;
	std::vector<uint8_t> m_lods;
	WorldVector3 m_viewer{0.0};
	bool m_changed = false;
	/** Counts changes; m_finerRevision is the finer set's count last seen. */
	uint64_t m_revision = 0;
	uint64_t m_finerRevision = 0;
};

/** Streams the terrain tiles of one level of a TerrainTileSource. */
class TerrainCellLoader : public CellLoader {
   public:
	/**
	 * @param tiles Receives this level's tiles.
	 * @param finer Tiles of the level before, or null for full detail.
	 * @param colors Receives the ground's colors and lends them to the tiles,
	 *        whose grid must be its own; null leaves the layers' tints.
	 * @param horizons Receives the horizons of each cell, whose grid must be
	 *        its own; null computes none.
	 */
	TerrainCellLoader(std::shared_ptr<const TerrainTileSource> source, size_t level,
			std::shared_ptr<TerrainTileSet> tiles, std::shared_ptr<const TerrainTileSet> finer,
			std::shared_ptr<GroundColorMap> colors = nullptr,
			std::shared_ptr<TerrainHorizonMap> horizons = nullptr);

	bool hasCell(const CellCoord& coord) const override;
	std::unique_ptr<CellContent> load(
			const CellCoord& coord, const CancellationToken& token) const override;
	void update(const WorldVector3& viewer) override;

   private:
	std::shared_ptr<const TerrainTileSource> m_source;
	size_t m_level;
	std::shared_ptr<TerrainTileSet> m_tiles;
	std::shared_ptr<const TerrainTileSet> m_finer;
	std::shared_ptr<GroundColorMap> m_colors;
	std::shared_ptr<TerrainHorizonMap> m_horizons;
};

}  // namespace bird

#endif	// BIRD_WORLD_TERRAINCELLLOADER_H
