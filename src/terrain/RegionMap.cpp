#include "RegionMap.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <string>

namespace bird {

namespace {

const double kSqrt3 = std::sqrt(3.0);

/** How far corners move, in border lengths. More could turn a region inside out. */
constexpr double kCornerShift = 0.3;
/** Half the width over which two biomes merge, in meters. */
constexpr double kBlend = 220.0;
/** Bend of the plan, in region sizes. */
constexpr float kBend = 0.17f;
/** Meanders on top of the bend, in meters. */
constexpr float kMeander = 45.0f;

uint64_t mixBits(uint64_t z) {
	z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
	z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
	return z ^ (z >> 31);
}

uint64_t hashOf(const RegionId& id) {
	const uint64_t q = static_cast<uint64_t>(id.q), r = static_cast<uint64_t>(id.r);
	return mixBits(mixBits(q * 0x9E3779B97F4A7C15ull) + r * 0xC2B2AE3D27D4EB4Full + 1);
}

/** Checked before the noises are made of the settings. */
const LandSettings& checked(const LandSettings& settings) {
	const auto require = [](bool condition, const char* message) {
		if (!condition) throw std::invalid_argument(std::string("LandSettings: ") + message);
	};
	require(settings.regionSize >= 400.0f && settings.regionSize <= 20000.0f,
			"regionSize must be in [400, 20000]");
	require(settings.oceanSpacing >= 2000.0f && settings.oceanSpacing <= 200000.0f,
			"oceanSpacing must be in [2000, 200000]");
	require(settings.riverChance >= 0.0f && settings.riverChance <= 1.0f,
			"riverChance must be in [0, 1]");
	return settings;
}

/** @param wavelength Meters between the broadest features. */
TerrainNoise noise(const LandSettings& settings, uint32_t index, float wavelength,
		uint32_t octaves, float amplitude = 1.0f) {
	TerrainNoiseSettings result;
	result.seed = settings.seed * 64u + index;
	result.frequency = 1.0f / wavelength;
	result.octaves = octaves;
	result.amplitude = amplitude;
	return TerrainNoise(result);
}

/** Distance to a polygon's outline, negative inside. */
double signedDistance(const std::array<WorldVector2, 6>& polygon, const WorldVector2& p) {
	double nearest = std::numeric_limits<double>::max();
	bool inside = false;
	for (size_t i = 0, j = polygon.size() - 1; i < polygon.size(); j = i++) {
		const WorldVector2 edge = polygon[j] - polygon[i], offset = p - polygon[i];
		const double along = std::clamp(glm::dot(offset, edge) / glm::dot(edge, edge), 0.0, 1.0);
		const WorldVector2 gap = offset - edge * along;
		nearest = std::min(nearest, glm::dot(gap, gap));
		if ((polygon[i].y > p.y) != (polygon[j].y > p.y) &&
				p.x < edge.x * (p.y - polygon[i].y) / edge.y + polygon[i].x) {
			inside = !inside;
		}
	}
	return inside ? -std::sqrt(nearest) : std::sqrt(nearest);
}

}  // namespace

size_t RegionIdHash::operator()(const RegionId& id) const {
	return static_cast<size_t>(hashOf(id));
}

size_t RegionIdHash::operator()(const CornerId& id) const {
	return static_cast<size_t>(mixBits(hashOf(id.cell) + (id.south ? 2 : 1)));
}

RegionMap::RegionMap(const LandSettings& settings)
	: m_settings(checked(settings)),
	  m_side(settings.regionSize / kSqrt3),
	  m_bendX(noise(settings, 0, settings.regionSize * 0.8f, 3, settings.regionSize * kBend)),
	  m_bendZ(noise(settings, 1, settings.regionSize * 0.8f, 3, settings.regionSize * kBend)),
	  m_meanderX(noise(settings, 7, 420.0f, 2, kMeander)),
	  m_meanderZ(noise(settings, 8, 420.0f, 2, kMeander)),
	  m_continent(noise(settings, 2, settings.oceanSpacing, 2)),
	  m_coast(noise(settings, 3, 2400.0f, 6, 0.06f)),
	  m_uplift(noise(settings, 4, settings.regionSize * 4.0f, 2)),
	  m_warmth(noise(settings, 5, settings.regionSize * 3.0f, 2)),
	  m_moisture(noise(settings, 6, settings.regionSize * 3.0f, 2)) {}

double RegionMap::maxBend() const {
	return std::sqrt(2.0) * (m_settings.regionSize * kBend + kMeander);
}

WorldVector2 RegionMap::toPlan(const WorldVector2& world) const {
	return world +
		   WorldVector2(m_bendX.sampleWorld(world.x, world.y), m_bendZ.sampleWorld(world.x, world.y)) +
		   WorldVector2(m_meanderX.sampleWorld(world.x, world.y),
				   m_meanderZ.sampleWorld(world.x, world.y));
}

WorldVector2 RegionMap::toWorld(const WorldVector2& plan) const {
	// The bend changes more slowly than the position, so this closes in on the
	// one position whose image is the plan position.
	WorldVector2 world = plan;
	for (int i = 0; i < 40; i++) {
		const WorldVector2 miss = plan - toPlan(world);
		world += miss;
		if (glm::dot(miss, miss) < 1.0e-4) break;
	}
	return world;
}

float RegionMap::continent(const WorldVector2& world) const {
	// Raised a little, for more land than ocean.
	return m_continent.sampleWorld(world.x, world.y) + 0.1f;
}

float RegionMap::heightOf(float continent) {
	return continent * (continent > 0.0f ? 90.0f : 160.0f);
}

float RegionMap::baseHeight(const WorldVector2& world) const {
	return heightOf(continent(world) + m_coast.sampleWorld(world.x, world.y));
}

RegionId RegionMap::cellAt(const WorldVector2& plan) const {
	const double r = plan.y / (1.5 * m_side);
	const double q = plan.x / (kSqrt3 * m_side) - r * 0.5;
	const double s = -q - r;
	double roundQ = std::round(q), roundR = std::round(r);
	const double roundS = std::round(s);
	const double offQ = std::abs(roundQ - q), offR = std::abs(roundR - r),
				 offS = std::abs(roundS - s);
	if (offQ > offR && offQ > offS) {
		roundQ = -roundR - roundS;
	} else if (offR > offS) {
		roundR = -roundQ - roundS;
	}
	return {static_cast<int64_t>(roundQ), static_cast<int64_t>(roundR)};
}

WorldVector2 RegionMap::center(const RegionId& cell) const {
	const double q = static_cast<double>(cell.q), r = static_cast<double>(cell.r);
	return {kSqrt3 * m_side * (q + r * 0.5), 1.5 * m_side * r};
}

LandBiome RegionMap::biome(const RegionId& cell) const {
	const WorldVector2 at = center(cell);
	const float land = continent(toWorld(at));
	const float uplift = m_uplift.sampleWorld(at.x, at.y);
	const float warmth = m_warmth.sampleWorld(at.x, at.y);
	const float moisture = m_moisture.sampleWorld(at.x, at.y);
	if (uplift > 0.2f && land > 0.06f) return LandBiome::Alpine;
	if (uplift > 0.09f || warmth < -0.24f) return LandBiome::Pine;
	if (moisture > 0.1f && land < 0.22f) return LandBiome::Wetland;
	if (moisture > 0.03f) return LandBiome::Forest;
	if (warmth > 0.08f) return LandBiome::Autumn;
	if (moisture < -0.16f) return LandBiome::Deadwood;
	return LandBiome::Meadow;
}

WorldVector2 RegionMap::corner(const CornerId& id) const {
	const double angle = random(id, 1) * 2.0 * 3.14159265358979323846;
	const double shift = std::sqrt(random(id, 2)) * kCornerShift * m_side;
	return center(id.cell) + WorldVector2(std::cos(angle) * shift,
									 std::sin(angle) * shift + (id.south ? m_side : -m_side));
}

std::array<CornerId, 6> RegionMap::cornersOf(const RegionId& cell) {
	const auto [q, r] = cell;
	return {{{{q, r}, false}, {{q + 1, r - 1}, true}, {{q, r + 1}, false}, {{q, r}, true},
			{{q - 1, r + 1}, false}, {{q, r - 1}, true}}};
}

std::array<CornerId, 3> RegionMap::neighborsOf(const CornerId& id) {
	const auto [q, r] = id.cell;
	if (id.south) {
		return {{{{q - 1, r + 2}, false}, {{q, r + 1}, false}, {{q - 1, r + 1}, false}}};
	}
	return {{{{q + 1, r - 2}, true}, {{q, r - 1}, true}, {{q + 1, r - 1}, true}}};
}

float RegionMap::random(const CornerId& id, uint32_t salt) const {
	const uint64_t seed = static_cast<uint64_t>(m_settings.seed) << 32 | salt;
	const uint64_t bits = mixBits(RegionIdHash()(id) ^ mixBits(seed));
	return static_cast<float>(bits >> 40) / static_cast<float>(1u << 24);
}

const BiomeBlender::Region& BiomeBlender::region(const RegionId& cell) {
	const auto found = m_regions.find(cell);
	if (found != m_regions.end()) return found->second;
	Region region;
	const std::array<CornerId, 6> ids = RegionMap::cornersOf(cell);
	for (size_t i = 0; i < ids.size(); i++) region.corners[i] = m_map.corner(ids[i]);
	region.biome = m_map.biome(cell);
	return m_regions.emplace(cell, region).first->second;
}

BiomeWeights BiomeBlender::weights(const WorldVector2& plan) {
	// Corners move too little for a region farther away to reach here.
	static constexpr std::array<std::array<int64_t, 2>, 7> kNear{
			{{0, 0}, {1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, -1}, {-1, 1}}};
	const RegionId home = m_map.cellAt(plan);
	BiomeWeights shares{};
	float total = 0.0f;
	for (const auto& [q, r] : kNear) {
		const Region& near = region({home.q + q, home.r + r});
		const double distance = signedDistance(near.corners, plan);
		const float share = static_cast<float>(glm::smoothstep(kBlend, -kBlend, distance));
		shares[static_cast<size_t>(near.biome)] += share;
		total += share;
	}
	for (float& share : shares) share /= total;
	return shares;
}

}  // namespace bird
