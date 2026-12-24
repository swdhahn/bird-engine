#ifndef BIRD_TERRAIN_TERRAINLOD_H
#define BIRD_TERRAIN_TERRAINLOD_H

#include <cstdint>
#include <vector>

#include "../util/Math.h"

namespace bird {

/** Layout and distance thresholds for choosing chunk levels of detail. */
struct TerrainLodLayout {
	uint32_t chunksX = 1;
	uint32_t chunksZ = 1;
	/** Chunk edge length in meters. */
	float chunkSize = 32.0f;
	/** Levels 0 (full detail) .. lodLevels - 1. */
	uint32_t lodLevels = 4;
	/**
	 * Distance from the viewer to a chunk at which level 1 starts; each
	 * further level starts at twice the previous distance.
	 */
	float lodDistance = 64.0f;
};

/** Per-chunk results, row-major (z * chunksX + x). */
struct TerrainLodSelection {
	std::vector<uint8_t> lods;
	/** TerrainEdge bits of neighbors exactly one level coarser. */
	std::vector<uint8_t> stitchMasks;
};

/**
 * Chooses a level of detail per chunk from the viewer's distance, then
 * refines chunks so that edge neighbors differ by at most one level (which
 * TerrainMesher's stitching requires), and derives the stitch masks.
 *
 * Runs in O(chunks): two raster sweeps compute, for every chunk, the
 * minimum over all chunks c of lod(c) + manhattan distance, which is the
 * coarsest assignment satisfying the neighbor constraint.
 */
namespace TerrainLod {

/**
 * @param layout Terrain layout; chunk (x, z) spans
 *        [x, x + 1] * chunkSize by [z, z + 1] * chunkSize in local space.
 * @param viewer Viewer position in the terrain's local space.
 * @param minHeight, maxHeight Vertical extent used for chunk distances.
 * @throws std::invalid_argument on an empty layout or zero levels.
 */
TerrainLodSelection select(const TerrainLodLayout& layout, const Vector3& viewer,
						   float minHeight, float maxHeight);

/** Level of a grid slot that holds no chunk; it constrains nothing. */
constexpr uint8_t kAbsentChunk = 0xFF;

/**
 * Writes each chunk's distance-only level into a larger grid.
 * @param out Level of chunk (0, 0); row z starts at out + z * stride.
 */
void levelsByDistance(const TerrainLodLayout& layout, const Vector3& viewer, float minHeight,
		float maxHeight, uint8_t* out, size_t stride);

/** Refines a w x h grid until edge neighbors differ by at most one level. */
void constrainNeighbors(uint8_t* lods, uint32_t w, uint32_t h);

/** TerrainEdge bits of the neighbors of (x, z) that are coarser than it. */
uint8_t stitchMask(const uint8_t* lods, uint32_t w, uint32_t h, uint32_t x, uint32_t z);

/** Distance-only level for a viewer at `distance` meters (no neighbor rule). */
uint8_t levelForDistance(const TerrainLodLayout& layout, float distance);

}  // namespace TerrainLod

}  // namespace bird

#endif	// BIRD_TERRAIN_TERRAINLOD_H
