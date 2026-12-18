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

TerrainLodSelection select(const TerrainLodLayout& layout, const Vector3& viewer,
						   float minHeight, float maxHeight) {
	if (layout.chunksX == 0 || layout.chunksZ == 0 || layout.lodLevels == 0) {
		throw std::invalid_argument("TerrainLod::select: empty layout");
	}
	const uint32_t w = layout.chunksX, h = layout.chunksZ;
	TerrainLodSelection result;
	result.lods.resize(static_cast<size_t>(w) * h);
	result.stitchMasks.assign(result.lods.size(), 0);

	// Distance from the viewer to each chunk's bounding box.
	for (uint32_t z = 0; z < h; z++) {
		for (uint32_t x = 0; x < w; x++) {
			const float minX = x * layout.chunkSize, maxX = minX + layout.chunkSize;
			const float minZ = z * layout.chunkSize, maxZ = minZ + layout.chunkSize;
			const Vector3 closest(std::clamp(viewer.x, minX, maxX),
								  std::clamp(viewer.y, minHeight, maxHeight),
								  std::clamp(viewer.z, minZ, maxZ));
			result.lods[z * w + x] =
				levelForDistance(layout, glm::length(viewer - closest));
		}
	}

	// Neighbor rule |lod(a) - lod(b)| <= 1: lower each chunk to
	// min(own, neighbor + 1). A forward then a backward sweep propagate
	// the bound across the whole grid (a 4-connected distance transform).
	auto& lods = result.lods;
	for (uint32_t z = 0; z < h; z++) {
		for (uint32_t x = 0; x < w; x++) {
			uint8_t& l = lods[z * w + x];
			if (x > 0) l = std::min<uint8_t>(l, lods[z * w + x - 1] + 1);
			if (z > 0) l = std::min<uint8_t>(l, lods[(z - 1) * w + x] + 1);
		}
	}
	for (uint32_t z = h; z-- > 0;) {
		for (uint32_t x = w; x-- > 0;) {
			uint8_t& l = lods[z * w + x];
			if (x + 1 < w) l = std::min<uint8_t>(l, lods[z * w + x + 1] + 1);
			if (z + 1 < h) l = std::min<uint8_t>(l, lods[(z + 1) * w + x] + 1);
		}
	}

	for (uint32_t z = 0; z < h; z++) {
		for (uint32_t x = 0; x < w; x++) {
			const uint8_t l = lods[z * w + x];
			uint8_t mask = 0;
			if (z > 0 && lods[(z - 1) * w + x] > l) mask |= TERRAIN_EDGE_NORTH;
			if (z + 1 < h && lods[(z + 1) * w + x] > l) mask |= TERRAIN_EDGE_SOUTH;
			if (x > 0 && lods[z * w + x - 1] > l) mask |= TERRAIN_EDGE_WEST;
			if (x + 1 < w && lods[z * w + x + 1] > l) mask |= TERRAIN_EDGE_EAST;
			result.stitchMasks[z * w + x] = mask;
		}
	}
	return result;
}

}  // namespace bird::TerrainLod
