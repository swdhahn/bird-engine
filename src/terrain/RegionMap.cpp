#include "RegionMap.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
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
	require(!settings.biomes.empty() && settings.biomes.size() <= kMaxLandBiomes,
			"there must be 1 to 16 biomes");
	std::set<uint32_t> seeds;
	for (const LandBiomeSettings& biome : settings.biomes) {
		const auto requireOf = [&](bool condition, const char* message) {
			require(condition, ("biome " + biome.name + ": " + message).c_str());
		};
		requireOf(biome.climate.empty() == (&biome == &settings.biomes.back()),
				"every biome but the last needs a climate, and the last has none");
		requireOf(std::abs(biome.height) <= 2000.0f, "height must be in [-2000, 2000]");
		requireOf(biome.hills >= 0.0f && biome.hills <= 2000.0f, "hills must be in [0, 2000]");
		requireOf(biome.peak >= 0.0f && biome.peak <= 2000.0f, "peak must be in [0, 2000]");
		requireOf(biome.width >= 20.0f && biome.width <= 20000.0f, "width must be in [20, 20000]");
		requireOf(biome.detail >= 1 && biome.detail <= 16, "detail must be in [1, 16]");
		const auto isColor = [](const Vector3& color) {
			return glm::all(glm::greaterThanEqual(color, Vector3(0.0f))) &&
				   glm::all(glm::lessThanEqual(color, Vector3(1.0f)));
		};
		requireOf(isColor(biome.colors.grass) && isColor(biome.colors.soil),
				"colors must be in [0, 1]");
		requireOf(biome.seed < kMaxLandBiomes, "seed must be in [0, 15]");
		requireOf(seeds.insert(biome.seed).second, "another biome has the same seed");
	}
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

}  // namespace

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

std::vector<LandBiomeSettings> defaultLandBiomes() {
	const auto above = [](float least) {
		LandRange range;
		range.min = least;
		return range;
	};
	const auto below = [](float most) {
		LandRange range;
		range.max = most;
		return range;
	};
	LandClimate highland, mountain, cold, marsh, moist, warm, dry;
	highland.uplift = above(0.2f);
	highland.inland = above(0.06f);
	mountain.uplift = above(0.09f);
	cold.warmth = below(-0.24f);
	marsh.moisture = above(0.1f);
	marsh.inland = below(0.22f);
	moist.moisture = above(0.03f);
	warm.warmth = above(0.08f);
	dry.moisture = below(-0.16f);
	return {{"alpine", {highland}, 50.0f, 90.0f, 220.0f, 620.0f, 6, true, 6, {0.92f, 0.94f, 0.98f},
					{{0.50f, 0.58f, 0.46f}, {0.58f, 0.55f, 0.52f}}},
			{"pine", {mountain, cold}, 32.0f, 50.0f, 30.0f, 340.0f, 6, false, 5, {0.14f, 0.36f, 0.34f},
					{{0.37f, 0.50f, 0.33f}, {0.54f, 0.48f, 0.41f}}},
			{"wetland", {marsh}, 1.4f, 2.6f, 0.0f, 110.0f, 4, false, 3, {0.36f, 0.52f, 0.42f},
					{{0.43f, 0.53f, 0.33f}, {0.47f, 0.43f, 0.35f}}},
			{"forest", {moist}, 14.0f, 26.0f, 16.0f, 230.0f, 6, false, 1, {0.18f, 0.48f, 0.20f},
					{{0.47f, 0.61f, 0.35f}, {0.60f, 0.52f, 0.41f}}},
			{"autumn", {warm}, 11.0f, 20.0f, 16.0f, 200.0f, 6, false, 2, {0.84f, 0.50f, 0.18f},
					{{0.70f, 0.57f, 0.30f}, {0.64f, 0.50f, 0.37f}}},
			{"deadwood", {dry}, 7.0f, 13.0f, 8.0f, 120.0f, 5, false, 4, {0.58f, 0.50f, 0.40f},
					{{0.60f, 0.57f, 0.42f}, {0.60f, 0.55f, 0.48f}}},
			{"meadow", {}, 7.0f, 12.0f, 0.0f, 260.0f, 5, false, 0, {0.56f, 0.76f, 0.34f},
					{{0.56f, 0.66f, 0.36f}, {0.64f, 0.56f, 0.45f}}}};
}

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

size_t RegionMap::biome(const RegionId& cell) const {
	const WorldVector2 at = center(cell);
	const float land = continent(toWorld(at));
	const float uplift = m_uplift.sampleWorld(at.x, at.y);
	const float warmth = m_warmth.sampleWorld(at.x, at.y);
	const float moisture = m_moisture.sampleWorld(at.x, at.y);
	const auto isHere = [&](const LandClimate& climate) {
		return climate.uplift.contains(uplift) && climate.warmth.contains(warmth) &&
			   climate.moisture.contains(moisture) && climate.inland.contains(land);
	};
	const std::vector<LandBiomeSettings>& biomes = m_settings.biomes;
	const auto found = std::find_if(biomes.begin(), biomes.end() - 1, [&](const auto& biome) {
		return std::any_of(biome.climate.begin(), biome.climate.end(), isHere);
	});
	return static_cast<size_t>(found - biomes.begin());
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
		shares[near.biome] += share;
		total += share;
	}
	for (float& share : shares) share /= total;
	return shares;
}

}  // namespace bird
