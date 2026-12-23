#ifndef BIRD_TERRAIN_TERRAINMESHER_H
#define BIRD_TERRAIN_TERRAINMESHER_H

#include <cstdint>
#include <vector>

namespace bird {

class HeightField;

/**
 * Chunk edges, as bits of a stitch mask: a set bit means the neighbor on
 * that side is one level of detail coarser, so the edge must match it.
 */
enum TerrainEdge : uint8_t {
	TERRAIN_EDGE_NORTH = 1,	 // -Z
	TERRAIN_EDGE_SOUTH = 2,	 // +Z
	TERRAIN_EDGE_WEST = 4,	 // -X
	TERRAIN_EDGE_EAST = 8,	 // +X
	TERRAIN_EDGE_ALL = 15
};

/** CPU vertex streams of one terrain chunk, positions relative to its origin. */
struct TerrainChunkGeometry {
	std::vector<float> positions;  // xyz per vertex
	std::vector<float> normals;	   // xyz per vertex
	std::vector<float> uvs;		   // uv per vertex, 0..1 across the whole terrain
};

/**
 * Pure terrain geometry: chunk vertex streams and the geomipmapped index
 * lists that select a level of detail. Free of GPU types for testing.
 *
 * A chunk covers `quads` x `quads` grid cells, so (quads + 1)^2 vertices
 * laid out row-major (z * (quads + 1) + x). Level of detail L keeps every
 * 2^L-th vertex. An edge in the stitch mask is drawn at level L + 1 so it
 * meets the coarser neighbor's edge exactly (no cracks or T-junctions).
 */
namespace TerrainMesher {

/** Whether `quads` is a power of two that supports `lodLevels` levels. */
bool isValidChunkLayout(uint32_t quads, uint32_t lodLevels);

/**
 * Builds a chunk's vertex streams from a height field.
 *
 * @param chunkX Chunk column; the chunk starts at sample chunkX * quads.
 * @param chunkZ Chunk row; the chunk starts at sample chunkZ * quads.
 * @throws std::invalid_argument when the chunk extends past the field.
 */
TerrainChunkGeometry buildChunkGeometry(const HeightField& field, uint32_t chunkX,
										uint32_t chunkZ, uint32_t quads);

/**
 * Builds the triangle list of one level of detail with stitched edges.
 * Zero-area triangles are omitted. Winding is counter-clockwise seen
 * from above (+Y).
 *
 * @param quads Cells per chunk edge (power of two).
 * @param lod Level of detail; the cell step is 2^lod.
 * @param stitchMask TerrainEdge bits whose neighbor is one level coarser.
 * @throws std::invalid_argument when the step (or the stitched step for a
 *         non-empty mask) does not divide quads.
 */
std::vector<uint32_t> buildChunkIndices(uint32_t quads, uint32_t lod, uint8_t stitchMask);

/**
 * Appends vertices for walls hanging from a chunk's four edges. The walls hide
 * the gaps toward neighbors drawn at another resolution.
 *
 * @param depth Height of the walls in meters.
 */
void addChunkSkirt(TerrainChunkGeometry& geometry, uint32_t quads, float depth);

/** Triangles of the walls addChunkSkirt() prepares, visible from both sides. */
std::vector<uint32_t> buildSkirtIndices(uint32_t quads);

}  // namespace TerrainMesher

}  // namespace bird

#endif	// BIRD_TERRAIN_TERRAINMESHER_H
