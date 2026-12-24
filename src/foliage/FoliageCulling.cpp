#include "FoliageCulling.h"

#include <algorithm>
#include <cmath>
#include <tuple>

#include "FoliagePrototype.h"

namespace bird::foliage {

FoliageView relativeView(const FoliageView& view, const WorldVector3& origin) {
	FoliageView moved = view;
	const Vector3 offset(origin - view.origin);
	moved.origin = origin;
	moved.cameraPosition = view.cameraPosition - offset;
	for (Vector4& plane : moved.frustum.planes) plane.w += glm::dot(Vector3(plane), offset);
	return moved;
}

float densityAt(float distance, float start, float end, float floor) {
	if (floor >= 1.0f || !(end > start)) return 1.0f;
	const float t = std::clamp((distance - start) / (end - start), 0.0f, 1.0f);
	const float s = t * t * (3.0f - 2.0f * t);
	return 1.0f - (1.0f - floor) * s;
}

float nearestDistance(const AABB& box, const Vector3& point) {
	if (box.isEmpty()) return 0.0f;
	const Vector3 clamped = glm::clamp(point, box.min, box.max);
	return glm::length(point - clamped);
}

float farthestDistance(const AABB& box, const Vector3& point) {
	if (box.isEmpty()) return 0.0f;
	const Vector3 far(
			std::abs(point.x - box.min.x) > std::abs(point.x - box.max.x) ? box.min.x : box.max.x,
			std::abs(point.y - box.min.y) > std::abs(point.y - box.max.y) ? box.min.y : box.max.y,
			std::abs(point.z - box.min.z) > std::abs(point.z - box.max.z) ? box.min.z : box.max.z);
	return glm::length(point - far);
}

std::vector<FoliageLodBand> lodBands(
		const FoliagePrototype& prototype, float projectionScale, bool shadow, bool impostorReady) {
	std::vector<FoliageLodBand> bands;
	const uint32_t levels = prototype.getLodCount();
	if (levels == 0) return bands;
	float limit = prototype.getMaxDrawDistance();
	if (shadow) limit = std::min(limit, prototype.getShadowDistance());
	const float radius = prototype.getBoundingRadius();
	const float scale = std::max(projectionScale, 1e-4f);
	float near = 0.0f;
	for (uint32_t level = 0; level < levels && near < limit; level++) {
		const float far = std::min(radius * scale / prototype.getLodScreenSize(level), limit);
		if (far > near) {
			FoliageLodBand band;
			band.lod = static_cast<uint8_t>(
					shadow ? std::min(level + prototype.getShadowLodBias(), levels - 1) : level);
			band.nearDistance = near;
			band.farDistance = far;
			bands.push_back(band);
			near = far;
		}
	}
	if (impostorReady && prototype.getImpostorMode() != FoliageImpostorMode::None && near < limit) {
		FoliageLodBand band;
		band.lod = FOLIAGE_IMPOSTOR_LOD;
		band.nearDistance = near;
		band.farDistance = limit;
		bands.push_back(band);
	}
	return bands;
}

std::vector<FoliageDrawBatch> batchDraws(std::vector<FoliageDraw>& draws) {
	draws.erase(std::remove_if(draws.begin(), draws.end(),
						[](const FoliageDraw& draw) { return draw.instanceCount == 0; }),
			draws.end());
	auto key = [](const FoliageDraw& draw) {
		return std::make_tuple(draw.prototype, draw.lod, draw.band);
	};
	std::stable_sort(draws.begin(), draws.end(),
			[&key](const FoliageDraw& a, const FoliageDraw& b) { return key(a) < key(b); });
	std::vector<FoliageDrawBatch> batches;
	for (uint32_t i = 0; i < draws.size(); i++) {
		if (batches.empty() || key(draws[batches.back().first]) != key(draws[i])) {
			batches.push_back(FoliageDrawBatch{i, 0});
		}
		batches.back().count++;
	}
	return batches;
}

uint32_t keptPrefix(const std::vector<FoliageInstance>& rankSorted, float density) {
	if (density >= 1.0f) return static_cast<uint32_t>(rankSorted.size());
	const auto end = std::lower_bound(rankSorted.begin(), rankSorted.end(), density,
			[](const FoliageInstance& instance, float value) { return instance.rank < value; });
	return static_cast<uint32_t>(end - rankSorted.begin());
}

}  // namespace bird::foliage
