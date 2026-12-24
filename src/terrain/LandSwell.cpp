#include "LandSwell.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <set>

namespace bird {

namespace {

/** Regions this many cells away still count. */
constexpr int64_t kRings = 2;
/** Regions beyond those are at least this far, in border lengths. */
constexpr double kUnseen = 2.2;
/** The ground climbs up to this far from lower land, in region sizes. */
constexpr double kFarthest = 1.0;
/** Rounds the crest between two flanks, in region sizes. */
constexpr double kRounding = 0.06;
/** Width of a valley's flank, in region sizes. */
constexpr double kFlank = 0.45;

double distanceToLine(const WorldVector2& a, const WorldVector2& b, const WorldVector2& p) {
	const WorldVector2 edge = b - a, offset = p - a;
	const double along = std::clamp(glm::dot(offset, edge) / glm::dot(edge, edge), 0.0, 1.0);
	return glm::length(offset - edge * along);
}

}  // namespace

LandSwell::LandSwell(const RegionMap& map, const RiverNetwork& rivers)
	: m_map(map), m_rivers(rivers) {
	std::set<float> levels;
	for (const LandBiomeSettings& biome : map.settings().biomes) levels.insert(biome.peak);
	levels.erase(0.0f);
	m_levels.assign(levels.begin(), levels.end());
}

const LandSwell::Region& LandSwell::region(const RegionId& cell) {
	const auto found = m_regions.find(cell);
	if (found != m_regions.end()) return found->second;
	Region region;
	const std::array<CornerId, 6> ids = RegionMap::cornersOf(cell);
	const auto runs = [this](const CornerId& from, const CornerId& to) {
		return m_rivers.corner(from).downstream == to && m_rivers.flow(from) > 0;
	};
	for (size_t i = 0; i < ids.size(); i++) {
		const CornerId& next = ids[(i + 1) % ids.size()];
		region.corners[i] = m_map.corner(ids[i]);
		region.river[i] = runs(ids[i], next) || runs(next, ids[i]);
	}
	region.peak = m_map.settings().biomes[m_map.biome(cell)].peak;
	return m_regions.emplace(cell, region).first->second;
}

float LandSwell::at(const WorldVector2& plan) {
	if (m_levels.empty()) return 0.0f;
	const double size = m_map.settings().regionSize;
	const double rounding = kRounding * size, unseen = kUnseen * m_map.borderLength();
	const RegionId home = m_map.cellAt(plan);

	struct Near {
		float peak;
		/** Falls with the distance, to 0 where regions go out of sight. */
		double pull;
	};
	std::vector<Near> near;
	near.reserve(19);
	double river = std::numeric_limits<double>::max();
	for (int64_t r = -kRings; r <= kRings; r++) {
		for (int64_t q = -kRings; q <= kRings; q++) {
			if (std::abs(q + r) > kRings) continue;
			const Region& other = region({home.q + q, home.r + r});
			for (size_t i = 0; i < other.corners.size(); i++) {
				if (!other.river[i]) continue;
				river = std::min(river,
						distanceToLine(other.corners[i], other.corners[(i + 1) % 6], plan));
			}
			if (other.peak >= m_levels.back()) continue;
			const double distance = std::max(signedDistance(other.corners, plan), 0.0);
			near.push_back({other.peak, std::max(std::exp(-distance / rounding) -
														 std::exp(-unseen / rounding),
												0.0)});
		}
	}

	double swell = 0.0;
	float below = 0.0f;
	for (const float level : m_levels) {
		// A smooth minimum of the distances to all land lower than this level.
		double pull = std::exp(-kFarthest * size / rounding);
		for (const Near& other : near) {
			if (other.peak < level) pull += other.pull;
		}
		const double inside = std::max(-rounding * std::log(pull), 0.0);
		swell += (level - below) * inside / (0.5 * size);
		below = level;
	}
	return static_cast<float>(swell * glm::smoothstep(0.0, kFlank * size, river));
}

}  // namespace bird
