#ifndef BIRD_WORLD_TERRAINHORIZONMAP_H
#define BIRD_WORLD_TERRAINHORIZONMAP_H

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

#include "../util/Constants.h"
#include "WorldGrid.h"

namespace bird {

class TerrainGenerator;
class Texture;

namespace terrain_horizon {

/** Compass directions in which the horizon is measured, 45 degrees apart. */
constexpr uint32_t kDirections = 8;

/** Ground height in meters at world X and Z. */
using HeightSampler = std::function<float(double x, double z)>;

/**
 * Elevation in radians of the highest ground seen from a point on the
 * ground, in each of kDirections: direction k points along
 * (cos(k * 45 degrees), sin(k * 45 degrees)) in world X and Z. Ground lower
 * than the point gives 0. Looks out to maxDistance(), finely near the point
 * and coarsely far away.
 * @param heightAt Heights around the point, out to maxDistance().
 * @param x World X of the point.
 * @param z World Z of the point.
 */
std::array<float, kDirections> horizonAngles(const HeightSampler& heightAt, double x, double z);

/** How far horizonAngles() looks, in meters. */
float maxDistance();

/**
 * Encodes horizon angles as bytes, 0 for flat and 255 for straight up, the
 * way TerrainHorizonMap stores them.
 */
uint8_t encodeAngle(float radians);

}  // namespace terrain_horizon

/**
 * How high the surrounding ground rises in eight directions, over the loaded
 * world, for hills to shade the land: the sun is hidden wherever the horizon
 * toward it is higher than the sun, and the sky is partly hidden in valleys.
 * Shaders read both through include/shadows.glsl, at no cost per light.
 *
 * Like GroundColorMap, the texture repeats over the endless world and is
 * wide enough that no two loaded cells share a place in it. It holds two
 * squares one above the other: directions 0 to 3 in the RGBA of the lower,
 * 4 to 7 in the upper. Each cell writes its own part when it loads.
 */
class TerrainHorizonMap {
   public:
	/** RGBA texels of a cell: its rows for directions 0-3, then 4-7. */
	using Cell = std::vector<uint8_t>;

	/**
	 * @param generator Gives the heights; must outlive this.
	 * @param grid The cells that write().
	 * @param radius Distance in meters at which the farthest of them load.
	 */
	TerrainHorizonMap(const TerrainGenerator& generator, const WorldGrid& grid, float radius);

	/**
	 * Horizons of a cell. Reads about ten thousand heights from the
	 * generator. Any thread.
	 */
	Cell cell(const CellCoord& coord) const;
	/** Puts a cell's horizons in the texture. Main thread, with a graphics context. */
	void write(const CellCoord& coord, const Cell& horizons);

	/** The texture. Main thread, with a graphics context. */
	const std::shared_ptr<Texture>& texture();
	/**
	 * How shaders find a world position: x is 1 / width of the texture in
	 * meters, y and z the world X and Z where one of its repeats begins.
	 */
	Vector4 placement() const;

	/** Texels along a cell and along each square of the texture. */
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
	/** Cells along the texture, a power of two. */
	uint32_t m_cells;
	std::shared_ptr<Texture> m_texture;
};

}  // namespace bird

#endif	// BIRD_WORLD_TERRAINHORIZONMAP_H
