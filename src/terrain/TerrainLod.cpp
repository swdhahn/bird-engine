#include "TerrainLod.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

#include "TerrainMesher.h"

namespace bird::TerrainLod {

uint8_t levelForDistance(const TerrainLodLayout& layout, float distance) {
	uint8_t level = 0;
	float threshold = layout.lodDistance;
	while (level + 1u < layout.lodLevels && distance >= threshold) {
		level++;
		threshold *= 2.0f;
	}
	return level;
}

void levelsByDistance(const TerrainLodLayout& layout, const Vector3& viewer, float minHeight,
		float maxHeight, uint8_t* out, size_t stride) {
	// Distance from the viewer to each chunk's bounding box.
	for (uint32_t z = 0; z < layout.chunksZ; z++) {
		for (uint32_t x = 0; x < layout.chunksX; x++) {
			const float minX = x * layout.chunkSize, maxX = minX + layout.chunkSize;
			const float minZ = z * layout.chunkSize, maxZ = minZ + layout.chunkSize;
			const Vector3 closest(std::clamp(viewer.x, minX, maxX),
								  std::clamp(viewer.y, minHeight, maxHeight),
								  std::clamp(viewer.z, minZ, maxZ));
			out[z * stride + x] = levelForDistance(layout, glm::length(viewer - closest));
		}
	}
}

void constrainNeighbors(uint8_t* lods, uint32_t w, uint32_t h) {
	// Neighbor rule |lod(a) - lod(b)| <= 1: lower each chunk to
	// min(own, neighbor + 1). A forward then a backward sweep propagate
	// the bound across the whole grid (a 4-connected distance transform).
	const auto lower = [lods](size_t chunk, size_t neighbor) {
		if (lods[chunk] == kAbsentChunk || lods[neighbor] == kAbsentChunk) return;
		lods[chunk] = std::min<uint8_t>(lods[chunk], lods[neighbor] + 1);
	};
	for (size_t z = 0; z < h; z++) {
		for (size_t x = 0; x < w; x++) {
			if (x > 0) lower(z * w + x, z * w + x - 1);
			if (z > 0) lower(z * w + x, (z - 1) * w + x);
		}
	}
	for (size_t z = h; z-- > 0;) {
		for (size_t x = w; x-- > 0;) {
			if (x + 1 < w) lower(z * w + x, z * w + x + 1);
			if (z + 1 < h) lower(z * w + x, (z + 1) * w + x);
		}
	}
}

uint8_t stitchMask(const uint8_t* lods, uint32_t w, uint32_t h, uint32_t x, uint32_t z) {
	const size_t chunk = static_cast<size_t>(z) * w + x;
	const auto coarser = [lods, chunk](size_t neighbor) {
		return lods[neighbor] != kAbsentChunk && lods[neighbor] > lods[chunk];
	};
	uint8_t mask = 0;
	if (z > 0 && coarser(chunk - w)) mask |= TERRAIN_EDGE_NORTH;
	if (z + 1 < h && coarser(chunk + w)) mask |= TERRAIN_EDGE_SOUTH;
	if (x > 0 && coarser(chunk - 1)) mask |= TERRAIN_EDGE_WEST;
	if (x + 1 < w && coarser(chunk + 1)) mask |= TERRAIN_EDGE_EAST;
	return mask;
}

TerrainLodSelection select(
		const TerrainLodLayout& layout, const Vector3& viewer, float minHeight, float maxHeight) {
	if (layout.chunksX == 0 || layout.chunksZ == 0 || layout.lodLevels == 0) {
		throw std::invalid_argument("TerrainLod::select: empty layout");
	}
	const uint32_t w = layout.chunksX, h = layout.chunksZ;
	TerrainLodSelection result;
	result.lods.resize(static_cast<size_t>(w) * h);
	levelsByDistance(layout, viewer, minHeight, maxHeight, result.lods.data(), w);
	constrainNeighbors(result.lods.data(), w, h);
	result.stitchMasks.reserve(result.lods.size());
	for (uint32_t z = 0; z < h; z++) {
		for (uint32_t x = 0; x < w; x++) {
			result.stitchMasks.push_back(stitchMask(result.lods.data(), w, h, x, z));
		}
	}
	return result;
}

}  // namespace bird::TerrainLod
