#include "TerrainMesher.h"

#include <stdexcept>
#include <string>

#include "../util/Math.h"
#include "HeightField.h"

namespace bird::TerrainMesher {

bool isValidChunkLayout(uint32_t quads, uint32_t lodLevels) {
	const bool powerOfTwo = quads >= 2 && (quads & (quads - 1)) == 0;
	// The coarsest level still needs one stitched step (2 * step) per edge.
	return powerOfTwo && lodLevels >= 1 && lodLevels <= 16 &&
		   (1u << lodLevels) <= quads;
}

TerrainChunkGeometry buildChunkGeometry(const HeightField& field, uint32_t chunkX,
										uint32_t chunkZ, uint32_t quads) {
	const uint32_t startX = chunkX * quads;
	const uint32_t startZ = chunkZ * quads;
	if (startX + quads >= field.getWidth() || startZ + quads >= field.getDepth()) {
		throw std::invalid_argument("TerrainMesher::buildChunkGeometry: chunk (" +
									std::to_string(chunkX) + ", " + std::to_string(chunkZ) +
									") extends past the height field");
	}
	const uint32_t side = quads + 1;
	const float spacing = field.getSpacing();
	const float uScale = 1.0f / static_cast<float>(field.getWidth() - 1);
	const float vScale = 1.0f / static_cast<float>(field.getDepth() - 1);

	TerrainChunkGeometry geometry;
	geometry.positions.reserve(side * side * 3);
	geometry.normals.reserve(side * side * 3);
	geometry.uvs.reserve(side * side * 2);
	for (uint32_t z = 0; z < side; z++) {
		for (uint32_t x = 0; x < side; x++) {
			const int32_t sx = static_cast<int32_t>(startX + x);
			const int32_t sz = static_cast<int32_t>(startZ + z);
			geometry.positions.insert(geometry.positions.end(),
									  {x * spacing, field.getSample(sx, sz), z * spacing});
			// Normals come from the whole field, so lighting is seamless
			// across chunk borders and unchanged by the level of detail.
			const Vector3 n = field.getSampleNormal(sx, sz);
			geometry.normals.insert(geometry.normals.end(), {n.x, n.y, n.z});
			geometry.uvs.insert(geometry.uvs.end(), {sx * uScale, sz * vScale});
		}
	}
	return geometry;
}

std::vector<uint32_t> buildChunkIndices(uint32_t quads, uint32_t lod, uint8_t stitchMask) {
	const uint32_t step = 1u << lod;
	if (lod >= 16 || step > quads || quads % step != 0 ||
		(stitchMask != 0 && quads % (step * 2) != 0)) {
		throw std::invalid_argument("TerrainMesher::buildChunkIndices: level " +
									std::to_string(lod) + " does not fit " +
									std::to_string(quads) + " quads");
	}
	const uint32_t side = quads + 1;

	// Stitching: on an edge whose neighbor is coarser, every vertex lying
	// between two of the neighbor's vertices is replaced by the previous
	// one along the edge. The triangles touching it collapse into a fan
	// that ends on the coarse vertices, which removes the T-junctions.
	// (Moving a vertex along its own edge line never flips a triangle.)
	const auto remap = [&](uint32_t x, uint32_t z) {
		const uint32_t coarse = step * 2;
		if ((stitchMask & TERRAIN_EDGE_NORTH) && z == 0 && x % coarse != 0) x -= step;
		if ((stitchMask & TERRAIN_EDGE_SOUTH) && z == quads && x % coarse != 0) x -= step;
		if ((stitchMask & TERRAIN_EDGE_WEST) && x == 0 && z % coarse != 0) z -= step;
		if ((stitchMask & TERRAIN_EDGE_EAST) && x == quads && z % coarse != 0) z -= step;
		return z * side + x;
	};

	std::vector<uint32_t> indices;
	const uint32_t cells = quads / step;
	indices.reserve(static_cast<size_t>(cells) * cells * 6);
	const auto emit = [&](uint32_t a, uint32_t b, uint32_t c) {
		// Stitching can collapse a triangle to repeated or collinear
		// vertices (two stitched edges meeting at a corner); the exact
		// integer cross product in grid space drops both kinds.
		const int64_t ax = a % side, az = a / side;
		const int64_t bx = b % side, bz = b / side;
		const int64_t cx = c % side, cz = c / side;
		if ((bz - az) * (cx - ax) - (bx - ax) * (cz - az) == 0) return;
		indices.insert(indices.end(), {a, b, c});
	};
	for (uint32_t z = 0; z < quads; z += step) {
		for (uint32_t x = 0; x < quads; x += step) {
			const uint32_t a = remap(x, z);
			const uint32_t b = remap(x + step, z);
			const uint32_t c = remap(x, z + step);
			const uint32_t d = remap(x + step, z + step);
			// Counter-clockwise seen from +Y (x right, z toward the viewer).
			emit(a, c, b);
			emit(b, c, d);
		}
	}
	return indices;
}

}  // namespace bird::TerrainMesher
