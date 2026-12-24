#ifndef BIRD_WORLD_GROUNDCOLORMAP_H
#define BIRD_WORLD_GROUNDCOLORMAP_H

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include "../util/Constants.h"
#include "WorldGrid.h"

namespace bird {

class TerrainGenerator;
class Texture;

/**
 * The colors a TerrainGenerator gives the ground, in one texture for each of
 * its first two layers, for the terrain and whatever else has to match it.
 *
 * The textures repeat over the endless world and are wide enough that no two
 * loaded cells share a place in them. Each cell writes its own part when its
 * ground arrives.
 */
class GroundColorMap {
   public:
	static constexpr uint32_t kLayers = 2;
	/** RGBA texels of one cell for each layer, row by row. */
	using Cell = std::array<std::vector<uint8_t>, kLayers>;

	/**
	 * @param generator Must have ground colors and outlive this.
	 * @param grid The cells that write().
	 * @param radius Distance in meters at which the farthest of them load.
	 */
	GroundColorMap(const TerrainGenerator& generator, const WorldGrid& grid, float radius);

	/** Colors of a cell. O(texels of a cell). Any thread. */
	Cell cell(const CellCoord& coord) const;
	/** Puts a cell's colors in the textures. Main thread, with a graphics context. */
	void write(const CellCoord& coord, const Cell& colors);

	/**
	 * Texture of a layer: 0 grass, 1 soil. Main thread, with a graphics context.
	 * @throws std::out_of_range for another layer.
	 */
	const std::shared_ptr<Texture>& texture(uint32_t layer);
	/**
	 * How shaders find a world position: x is 1 / width of the textures in
	 * meters, y and z the world X and Z where one of their repeats begins.
	 */
	Vector4 placement() const;

	/** Texels along a cell and along the textures. */
	uint32_t cellTexels() const {
		return m_cellTexels;
	}
	uint32_t texels() const {
		return m_cellTexels * m_cells;
	}

   private:
	void create();

	const TerrainGenerator& m_generator;
	WorldGrid m_grid;
	uint32_t m_cellTexels;
	/** Cells along the textures, a power of two. */
	uint32_t m_cells;
	std::array<std::shared_ptr<Texture>, kLayers> m_textures;
};

}  // namespace bird

#endif	// BIRD_WORLD_GROUNDCOLORMAP_H
