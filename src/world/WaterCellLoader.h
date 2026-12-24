#ifndef BIRD_WORLD_WATERCELLLOADER_H
#define BIRD_WORLD_WATERCELLLOADER_H

#include <cstdint>
#include <memory>
#include <unordered_set>
#include <vector>

#include "../terrain/TerrainGenerator.h"
#include "CellLoader.h"
#include "WorldGrid.h"

namespace bird {

class ShaderMaterial;
class TerrainTileSource;

/** The water of one cell as a triangle list, relative to the cell's corner. */
struct WaterSheet {
	/** xyz triplets. */
	std::vector<float> positions;
	/** A triplet per vertex in place of a normal: current along X, share of sea, current along Z. */
	std::vector<float> currents;
	/** A pair per vertex: the water's depth in meters (negative over dry ground), and 0. */
	std::vector<float> textureCoords;
	/** Four per vertex in place of a tangent: RiverPlace along, across, heading along X and Z. */
	std::vector<float> places;
	std::vector<uint32_t> indices;
};

/**
 * Covers the water of a square of generated ground with one sheet of uneven
 * triangles at the level of the still water: flat on a sea or lake, sloping
 * along a river. Sheets of neighboring squares fit without gaps or overlaps,
 * though triangles are finer near rivers and lakes. The sheet reaches a little
 * into the banks, which hide its edge. Any thread. O((cell size / 2 m)^2).
 *
 * @param corner World position of the square's minimum corner.
 * @param cellSize A multiple of 4 m.
 */
WaterSheet buildWaterSheet(
		const TerrainGenerator& ground, const WorldVector2& corner, double cellSize);

/** Streams the water of a world whose generator has any. */
class WaterCellLoader : public CellLoader {
   public:
	/**
	 * @param source Its generator must have water.
	 * @param authored Cells whose ground comes from files; they get no water.
	 */
	WaterCellLoader(std::shared_ptr<const TerrainTileSource> source, const WorldGrid& grid,
			std::unordered_set<CellCoord, CellCoordHash> authored);

	bool hasCell(const CellCoord& coord) const override;
	std::unique_ptr<CellContent> load(
			const CellCoord& coord, const CancellationToken& token) const override;

	/** What all water is drawn with. */
	const std::shared_ptr<ShaderMaterial>& material() const {
		return m_material;
	}

   private:
	std::shared_ptr<const TerrainTileSource> m_source;
	WorldGrid m_grid;
	std::unordered_set<CellCoord, CellCoordHash> m_authored;
	/** Shared by every cell, so that the renderer need not switch. */
	std::shared_ptr<ShaderMaterial> m_material;
};

}  // namespace bird

#endif	// BIRD_WORLD_WATERCELLLOADER_H
