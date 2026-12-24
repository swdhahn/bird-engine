#include "LandTerrainGenerator.h"

#include "LandSwell.h"

#include <algorithm>
#include <limits>
#include <atomic>
#include <cmath>

namespace bird {

namespace {

/** Quads along a block's lattice, and their edge in meters. */
constexpr int kQuads = 32;
constexpr double kSpacing = 8.0;
constexpr double kBlockSize = kQuads * kSpacing;
/** The swell changes so slowly that only every fourth lattice point needs it computed. */
constexpr int kSwellStep = 4;
/** Blocks remembered: the ground within about 3 km. Some 40 MB. */
constexpr size_t kMaxBlocks = 512;

/** Meters from the water's edge over which a valley climbs to the land around. */
constexpr float kValley = 260.0f;
/** Flat ground beside the water, in meters. */
constexpr float kBank = 6.0f;
/** A river or lake sets the water level this many meters beyond its edge. */
constexpr float kWaterReach = 12.0f;
/** Ground this little above the sea is beach. */
constexpr float kBeach = 1.6f;
/** Speed of a river in m/s: on level ground, per meter that it falls in a meter, at most. */
constexpr float kSlowest = 0.8f;
constexpr float kPerSlope = 25.0f;
constexpr float kFastest = 2.4f;
/** Meters into a lake over which a river, its bed and current, gives way to the lake. */
constexpr float kCalming = 25.0f;

/** Current in the middle of a piece; none in a lake. */
Vector2 currentOf(const WaterPiece& piece) {
	const double length = glm::length(piece.to - piece.from);
	if (length <= 0.0) return Vector2(0.0f);
	const float slope = (piece.fromLevel - piece.toLevel) / static_cast<float>(length);
	return Vector2((piece.to - piece.from) / length) *
		   std::min(kSlowest + kPerSlope * slope, kFastest);
}

/** The place in the river nearest to a position, going by how wide each one is. */
RiverPlace riverPlaceAt(const std::vector<WaterPiece>& pieces, const WorldVector2& position) {
	RiverPlace place;
	double nearest = std::numeric_limits<double>::max();
	for (const WaterPiece& piece : pieces) {
		if (piece.from == piece.to) continue;
		// Between lines square to the river at either end, so that no wedge is
		// left out at a bend or counted twice.
		const double begun = glm::dot(position - piece.from, piece.fromHeading);
		const double left = glm::dot(piece.to - position, piece.toHeading);
		if (begun + left <= 0.0) continue;
		const double t = std::clamp(begun / (begun + left), 0.0, 1.0);
		const WorldVector2 offset = position - glm::mix(piece.from, piece.to, t);
		// Outside a bend, the piece that ended lies closer than the one that
		// goes on, hence counts for more.
		const double beyond = std::max({0.0, -begun, -left});
		const double distance = (glm::length(offset) + 2.0 * beyond) /
								glm::mix(static_cast<double>(piece.fromHalfWidth),
										static_cast<double>(piece.toHalfWidth), t);
		if (distance >= nearest) continue;
		nearest = distance;
		const WorldVector2 heading =
				glm::normalize(glm::mix(piece.fromHeading, piece.toHeading, t));
		place.along = static_cast<float>(-glm::mix(piece.fromRemaining, piece.toRemaining, t));
		place.across =
				static_cast<float>(glm::dot(offset, WorldVector2(-heading.y, heading.x)));
		place.heading = Vector2(heading);
	}
	return place;
}

/** How far each biome's ground rises above the slow lie of the land. */
std::vector<TerrainNoise> reliefNoises(const LandSettings& land) {
	std::vector<TerrainNoise> noises;
	noises.reserve(land.biomes.size());
	for (const LandBiomeSettings& biome : land.biomes) {
		TerrainNoiseSettings settings;
		settings.seed = land.seed * 64u + 32u + biome.seed;
		settings.frequency = 1.0f / biome.width;
		settings.octaves = biome.detail;
		settings.gain = 0.45f;
		settings.baseHeight = biome.height;
		settings.amplitude = biome.hills;
		settings.ridged = biome.ridged;
		noises.emplace_back(settings);
	}
	return noises;
}

TerrainNoise snowEdge(uint32_t seed) {
	TerrainNoiseSettings settings;
	settings.seed = seed * 64u + 48u;
	settings.frequency = 1.0f / 60.0f;
	settings.octaves = 3;
	settings.amplitude = 14.0f;
	return TerrainNoise(settings);
}

uint64_t nextSerial() {
	static std::atomic<uint64_t> serial{0};
	return ++serial;
}


}  // namespace

struct LandTerrainGenerator::Block {
	WorldVector2 corner{0.0};
	std::array<Lie, (kQuads + 1) * (kQuads + 1)> lattice;
	std::vector<WaterPiece> water;
};

size_t LandTerrainGenerator::BlockIdHash::operator()(const BlockId& id) const {
	return RegionIdHash()(RegionId{id.x, id.z});
}

LandTerrainGenerator::LandTerrainGenerator(const LandSettings& settings)
	: m_regions(settings),
	  m_rivers(m_regions),
	  m_relief(reliefNoises(settings)),
	  m_snowEdge(snowEdge(settings.seed)),
	  m_serial(nextSerial()) {
	GroundRules rules;
	auto& [grass, dirt, rock, snow] = rules;
	grass.maxSlope = 26.0f;
	grass.maxHeight = 95.0f;
	grass.blend = 10.0f;
	dirt.minSlope = 20.0f;
	dirt.maxSlope = 38.0f;
	dirt.blend = 6.0f;
	dirt.strength = 0.8f;
	rock.minSlope = 36.0f;
	rock.blend = 6.0f;
	snow.minHeight = 95.0f;
	snow.maxSlope = 42.0f;
	snow.blend = 8.0f;
	setGroundRules(rules);
}

LandTerrainGenerator::~LandTerrainGenerator() = default;

std::shared_ptr<const LandTerrainGenerator::Block> LandTerrainGenerator::build(
		const BlockId& id) const {
	auto block = std::make_shared<Block>();
	block->corner = WorldVector2(
			static_cast<double>(id.x) * kBlockSize, static_cast<double>(id.z) * kBlockSize);
	BiomeBlender blender(m_regions);
	LandSwell swell(m_regions, m_rivers);
	std::array<std::array<float, kQuads / kSwellStep + 1>, kQuads / kSwellStep + 1> swells;
	for (int z = 0; z <= kQuads; z += kSwellStep) {
		for (int x = 0; x <= kQuads; x += kSwellStep) {
			swells[z / kSwellStep][x / kSwellStep] = swell.at(m_regions.toPlan(
					{static_cast<double>(id.x * kQuads + x) * kSpacing,
							static_cast<double>(id.z * kQuads + z) * kSpacing}));
		}
	}
	const auto swellAt = [&swells](int x, int z) {
		const int column = std::min(x / kSwellStep, kQuads / kSwellStep - 1);
		const int row = std::min(z / kSwellStep, kQuads / kSwellStep - 1);
		const float u = static_cast<float>(x) / kSwellStep - static_cast<float>(column);
		const float v = static_cast<float>(z) / kSwellStep - static_cast<float>(row);
		return glm::mix(glm::mix(swells[row][column], swells[row][column + 1], u),
				glm::mix(swells[row + 1][column], swells[row + 1][column + 1], u), v);
	};
	for (int z = 0; z <= kQuads; z++) {
		for (int x = 0; x <= kQuads; x++) {
			// From the index, so that neighboring blocks agree on shared points.
			const WorldVector2 position(
					static_cast<double>(id.x * kQuads + x) * kSpacing,
					static_cast<double>(id.z * kQuads + z) * kSpacing);
			Lie& lie = block->lattice[static_cast<size_t>(z * (kQuads + 1) + x)];
			lie.base = m_regions.baseHeight(position);
			lie.swell = swellAt(x, z);
			lie.biomes = blender.weights(m_regions.toPlan(position));
		}
	}
	block->water =
			m_rivers.piecesNear(block->corner, block->corner + kBlockSize, kValley);
	return block;
}

std::shared_ptr<const LandTerrainGenerator::Block> LandTerrainGenerator::remembered(
		const BlockId& id) const {
	{
		const std::lock_guard<std::mutex> lock(m_mutex);
		const auto found = m_index.find(id);
		if (found != m_index.end()) {
			m_blocks.splice(m_blocks.begin(), m_blocks, found->second);
			return found->second->block;
		}
	}
	// Two threads may build the same block at once; both arrive at the same one.
	std::shared_ptr<const Block> block = build(id);
	const std::lock_guard<std::mutex> lock(m_mutex);
	const auto found = m_index.find(id);
	if (found != m_index.end()) return found->second->block;
	m_blocks.push_front({id, block});
	m_index[id] = m_blocks.begin();
	if (m_blocks.size() > kMaxBlocks) {
		m_index.erase(m_blocks.back().id);
		m_blocks.pop_back();
	}
	return block;
}

const LandTerrainGenerator::Block& LandTerrainGenerator::blockAt(
		const WorldVector2& position) const {
	struct Latest {
		uint64_t serial = 0;
		BlockId id;
		std::shared_ptr<const Block> block;
	};
	thread_local Latest latest;
	const BlockId id{static_cast<int64_t>(std::floor(position.x / kBlockSize)),
			static_cast<int64_t>(std::floor(position.y / kBlockSize))};
	if (latest.serial != m_serial || !(latest.id == id)) latest = {m_serial, id, remembered(id)};
	return *latest.block;
}

LandTerrainGenerator::Lie LandTerrainGenerator::lieAt(
		const Block& block, const WorldVector2& position) const {
	const WorldVector2 local = (position - block.corner) / kSpacing;
	const int x = std::clamp(static_cast<int>(local.x), 0, kQuads - 1);
	const int z = std::clamp(static_cast<int>(local.y), 0, kQuads - 1);
	const float u = static_cast<float>(local.x - x), v = static_cast<float>(local.y - z);
	const std::array<float, 4> shares{
			(1.0f - u) * (1.0f - v), u * (1.0f - v), (1.0f - u) * v, u * v};
	const size_t first = static_cast<size_t>(z * (kQuads + 1) + x);
	const std::array<size_t, 4> nodes{
			first, first + 1, first + kQuads + 1, first + kQuads + 2};
	Lie result;
	for (size_t i = 0; i < nodes.size(); i++) {
		const Lie& node = block.lattice[nodes[i]];
		result.base += node.base * shares[i];
		result.swell += node.swell * shares[i];
		for (size_t b = 0; b < m_relief.size(); b++) {
			result.biomes[b] += node.biomes[b] * shares[i];
		}
	}
	return result;
}

LandTerrainGenerator::Water LandTerrainGenerator::waterAt(
		const Block& block, const WorldVector2& position) {
	Water water;
	float total = 0.0f, level = 0.0f, halfWidth = 0.0f, depth = 0.0f;
	Vector2 current(0.0f);
	// Rivers go on to the middle of their lakes, where they must not shape the bed.
	float river = 1.0f;
	for (const WaterPiece& piece : block.water) {
		if (piece.from != piece.to) continue;
		river = std::min(river, glm::smoothstep(-kCalming, 0.0f, piece.gapTo(position)));
	}
	for (const WaterPiece& piece : block.water) {
		const float gap = piece.gapTo(position);
		if (gap >= kValley) continue;
		const float t = piece.along(position);
		if (gap < water.gap) {
			water.gap = gap;
			water.lake = piece.from == piece.to;
		}
		// Falls to 0 where the piece goes out of reach, so nothing jumps.
		const float fade = 1.0f - std::max(gap, 0.0f) / kValley;
		const float distance = std::max(gap, 0.0f) + 1.0f;
		const float share = piece.from == piece.to ? 1.0f : river;
		const float weight = share * fade / (distance * distance);
		level += glm::mix(piece.fromLevel, piece.toLevel, t) * weight;
		halfWidth += glm::mix(piece.fromHalfWidth, piece.toHalfWidth, t) * weight;
		depth += piece.depth * weight;
		current += currentOf(piece) * weight;
		total += weight;
	}
	if (total > 0.0f) {
		water.level = level / total;
		water.halfWidth = halfWidth / total;
		water.depth = depth / total;
		water.current = current / total;
	}
	return water;
}

float LandTerrainGenerator::heightAt(
		const Lie& lie, const Water& water, const WorldVector2& position) const {
	float height = lie.base;
	// Relief grows with the land's own height, which keeps coasts low.
	const float inland = glm::smoothstep(0.3f, 7.0f, lie.base);
	if (inland > 0.0f) {
		float relief = 0.0f;
		for (size_t b = 0; b < m_relief.size(); b++) {
			if (lie.biomes[b] <= 0.0f) continue;
			relief += lie.biomes[b] * m_relief[b].sampleWorld(position.x, position.y);
		}
		height += inland * (std::max(relief, 0.0f) + lie.swell);
	}
	if (water.gap >= kValley) return height;

	float ground = water.level;
	if (water.gap < 0.0f) {
		const float shelf = std::min(water.halfWidth * 0.7f, 30.0f);
		ground -= water.depth * glm::smoothstep(0.0f, shelf, -water.gap);
	} else {
		ground += 0.7f * glm::smoothstep(0.0f, 3.0f, water.gap) + 0.02f * water.gap;
	}
	float influence = 1.0f - glm::smoothstep(kBank, kValley, water.gap);
	// A river may only cut into a beach or the sea floor, never build on them.
	if (ground > height) influence *= inland;
	return glm::mix(height, ground, influence);
}

float LandTerrainGenerator::wetness(const Water& water, float height) {
	const float bank = 1.0f - glm::smoothstep(0.5f, 4.0f, water.gap);
	const float beach = 1.0f - glm::smoothstep(kBeach * 0.7f, kBeach, height);
	return std::max(bank, beach);
}

void LandTerrainGenerator::heights(
		const WorldVector2* positions, size_t count, float* out) const {
	for (size_t i = 0; i < count; i++) {
		const Block& block = blockAt(positions[i]);
		out[i] = heightAt(lieAt(block, positions[i]), waterAt(block, positions[i]), positions[i]);
	}
}

Vector4 LandTerrainGenerator::groundWeights(const TerrainSurfacePoint& point) const {
	const Block& block = blockAt(point.position);
	// An uneven height gives the snow a ragged edge.
	const float height =
			point.height + m_snowEdge.sampleWorld(point.position.x, point.position.y);
	const Vector4 weights = TerrainSplatMap::weightsFromRules(
			getGroundRules(), height, point.slopeDegrees());
	const float wet = wetness(waterAt(block, point.position), point.height);
	return glm::mix(weights, Vector4(0.0f, 1.0f, 0.0f, 0.0f), wet);
}

float LandTerrainGenerator::foliageDensity(
		uint32_t /*prototype*/, const TerrainSurfacePoint& point) const {
	const Water water = waterAt(blockAt(point.position), point.position);
	return 1.0f - wetness(water, point.height);
}

WaterSurface LandTerrainGenerator::waterSurfaceAt(const WorldVector2& position) const {
	const Block& block = blockAt(position);
	const Water water = waterAt(block, position);
	if (water.gap >= kWaterReach) return {};
	WaterSurface surface;
	surface.level = std::max(water.level, 0.0f);
	// A river ends where the land does.
	surface.sea = 1.0f - glm::smoothstep(-1.0f, 1.0f, lieAt(block, position).base);
	// Slower along the banks.
	const float middle = glm::smoothstep(0.0f, water.halfWidth * 0.6f, -water.gap);
	surface.current = water.current * (1.0f - surface.sea) * glm::mix(0.35f, 1.0f, middle);
	surface.river = riverPlaceAt(block.water, position);
	return surface;
}

bool LandTerrainGenerator::hasInlandWater(
		const WorldVector2& low, const WorldVector2& high) const {
	return !m_rivers.piecesNear(low, high, kWaterReach).empty();
}

GroundColors LandTerrainGenerator::groundColorsAt(const WorldVector2& position) const {
	const Lie lie = lieAt(blockAt(position), position);
	const std::vector<LandBiomeSettings>& biomes = m_regions.settings().biomes;
	GroundColors mixed{Vector3(0.0f), Vector3(0.0f)};
	for (size_t b = 0; b < biomes.size(); b++) {
		mixed.grass += biomes[b].colors.grass * lie.biomes[b];
		mixed.soil += biomes[b].colors.soil * lie.biomes[b];
	}
	return mixed;
}

int32_t LandTerrainGenerator::biomeAt(const WorldVector2& position) const {
	const Block& block = blockAt(position);
	const Lie lie = lieAt(block, position);
	const Water water = waterAt(block, position);
	const float height = heightAt(lie, water, position);
	const auto number = [](LandWaterside place) { return static_cast<int32_t>(place); };
	if (water.gap < 0.0f && height < water.level && lie.base > 0.0f) {
		return number(water.lake ? LandWaterside::Lake : LandWaterside::River);
	}
	if (height < 0.0f) return number(LandWaterside::Sea);
	if (wetness(water, height) > 0.5f) {
		return number(water.gap < 4.0f ? LandWaterside::Riverbank : LandWaterside::Beach);
	}
	const auto largest = std::max_element(lie.biomes.begin(), lie.biomes.end());
	return static_cast<int32_t>(largest - lie.biomes.begin());
}

}  // namespace bird
