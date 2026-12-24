#include "FoliageScatter.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>

#include "../terrain/HeightField.h"
#include "../terrain/TerrainSplatMap.h"

namespace bird::foliage {

namespace {

uint32_t hashCell(int32_t x, int32_t z, uint32_t seed) {
	uint32_t h = static_cast<uint32_t>(x) * 0x8DA6B343u ^ static_cast<uint32_t>(z) * 0xD8163841u ^
				 seed * 0xCB1AB31Fu;
	h ^= h >> 16;
	h *= 0x7FEB352Du;
	h ^= h >> 15;
	h *= 0x846CA68Bu;
	h ^= h >> 16;
	return h;
}

float unitFromHash(uint32_t h) {
	return static_cast<float>(h >> 8) * (1.0f / 16777216.0f);
}

}  // namespace

std::vector<FoliageInstance> scatter(const HeightField& field, const TerrainSplatMap& splat,
		const Vector3& terrainOffset, const FoliageScatterSettings& settings, uint32_t firstId) {
	if (!(settings.density > 0.0f) || !std::isfinite(settings.density)) {
		throw std::invalid_argument("FoliageScatterSettings: density must be positive");
	}
	if (settings.splatLayer > 3 || settings.splatLayer < -1) {
		throw std::invalid_argument("FoliageScatterSettings: splatLayer must be -1 or 0 to 3");
	}
	if (!(settings.minScale > 0.0f) || settings.maxScale < settings.minScale) {
		throw std::invalid_argument("FoliageScatterSettings: need 0 < minScale <= maxScale");
	}
	const float sizeX = field.getSizeX();
	const float sizeZ = field.getSizeZ();
	const float spacing = 1.0f / std::sqrt(settings.density);
	const int32_t cellsX = static_cast<int32_t>(std::ceil(sizeX / spacing));
	const int32_t cellsZ = static_cast<int32_t>(std::ceil(sizeZ / spacing));
	const float minSlopeCos =
			std::cos(glm::radians(std::clamp(settings.maxSlopeDegrees, 0.0f, 90.0f)));
	const float alignment = std::clamp(settings.groundAlignment, 0.0f, 1.0f);

	if (settings.areaMax.x < settings.areaMin.x || settings.areaMax.y < settings.areaMin.y) {
		throw std::invalid_argument("FoliageScatterSettings: areaMax must not be below areaMin");
	}
	// Grid cells overlapping the requested area (cells stay anchored to the
	// terrain origin, so a sub-area places exactly what a full scatter would).
	auto cellRange = [spacing](float origin, float low, float high, int32_t cells) {
		const float first = std::floor((std::max(low, origin) - origin) / spacing);
		const float last = std::ceil((std::min(high, origin + cells * spacing) - origin) / spacing);
		return std::make_pair(
				static_cast<int32_t>(std::clamp(first, 0.0f, static_cast<float>(cells))),
				static_cast<int32_t>(std::clamp(last, 0.0f, static_cast<float>(cells))));
	};
	const auto [beginX, endX] =
			cellRange(terrainOffset.x, settings.areaMin.x, settings.areaMax.x, cellsX);
	const auto [beginZ, endZ] =
			cellRange(terrainOffset.z, settings.areaMin.y, settings.areaMax.y, cellsZ);

	std::vector<FoliageInstance> placed;
	for (int32_t cz = beginZ; cz < endZ; cz++) {
		for (int32_t cx = beginX; cx < endX; cx++) {
			if (placed.size() >= settings.maxInstances) break;
			const uint32_t h0 = hashCell(cx, cz, settings.seed);
			const uint32_t h1 = hashCell(cx, cz, settings.seed ^ 0x51ED270Bu);
			const uint32_t h2 = hashCell(cx, cz, settings.seed ^ 0x2C1B3C6Du);
			const float x = terrainOffset.x + (static_cast<float>(cx) + unitFromHash(h0)) * spacing;
			const float z = terrainOffset.z + (static_cast<float>(cz) + unitFromHash(h1)) * spacing;
			if (x < settings.areaMin.x || x > settings.areaMax.x || z < settings.areaMin.y ||
					z > settings.areaMax.y) {
				continue;
			}
			// The last row and column reach past the field.
			if (x > terrainOffset.x + sizeX || z > terrainOffset.z + sizeZ) continue;
			if (settings.splatLayer >= 0) {
				const float u = std::clamp((x - terrainOffset.x) / sizeX, 0.0f, 1.0f);
				const float v = std::clamp((z - terrainOffset.z) / sizeZ, 0.0f, 1.0f);
				const uint32_t tx = static_cast<uint32_t>(std::lround(u * (splat.getWidth() - 1)));
				const uint32_t ty = static_cast<uint32_t>(std::lround(v * (splat.getHeight() - 1)));
				const float weight = splat.getWeights(tx, ty)[settings.splatLayer];
				const float probability = std::clamp(
						weight / std::max(settings.splatWeightForFull, 1e-3f), 0.0f, 1.0f);
				if (unitFromHash(h2) >= probability) continue;
			}
			const float localX = x - terrainOffset.x;
			const float localZ = z - terrainOffset.z;
			const float y = terrainOffset.y + field.getHeightAt(localX, localZ);
			if (y < settings.minHeight || y > settings.maxHeight) continue;
			const Vector3 normal = field.getNormalAt(localX, localZ);
			if (normal.y < minSlopeCos) continue;
			const uint32_t h3 = hashCell(cx, cz, settings.seed ^ 0x9E3779B9u);
			const uint32_t h4 = hashCell(cx, cz, settings.seed ^ 0x85EBCA6Bu);
			const float values[FOLIAGE_INSTANCE_FLOATS] = {x, y, z,
					unitFromHash(h3) * 6.28318530718f,
					settings.minScale + (settings.maxScale - settings.minScale) * unitFromHash(h4),
					unitFromHash(h4 ^ h3), alignment, 0.0f};
			placed.push_back(foliage::fromFloats(values, normal,
					firstId + static_cast<uint32_t>(cz) * static_cast<uint32_t>(cellsX) +
							static_cast<uint32_t>(cx)));
		}
	}
	return placed;
}

}  // namespace bird::foliage
