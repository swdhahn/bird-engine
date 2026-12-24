#include "TerrainGenerator.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <stdexcept>
#include <utility>

#include "../serialization/JsonReader.h"
#include "LandTerrainGenerator.h"

namespace bird {

namespace {

TerrainGenerator::GroundRules defaultGroundRules() {
	TerrainGenerator::GroundRules rules;
	auto& [grass, dirt, rock, snow] = rules;
	grass.maxSlope = 24.0f;
	grass.maxHeight = 60.0f;
	grass.blend = 10.0f;
	dirt.minSlope = 18.0f;
	dirt.maxSlope = 36.0f;
	dirt.blend = 6.0f;
	dirt.strength = 0.8f;
	rock.minSlope = 34.0f;
	rock.blend = 6.0f;
	snow.minHeight = 95.0f;
	snow.maxSlope = 45.0f;
	snow.blend = 18.0f;
	return rules;
}

/** Overwrites a value when the object has the key. */
void readReal(const JsonReader& json, const char* key, float& value) {
	if (json.has(key)) value = json.real(key);
}

TerrainGenerator::GroundRules rulesFromJson(const JsonReader& json) {
	TerrainGenerator::GroundRules rules;
	const JsonValue::Array& list = json.array("groundRules");
	if (list.size() != rules.size()) json.fail("needs four groundRules");
	for (size_t i = 0; i < rules.size(); i++) {
		const JsonReader rule(list[i], "terrain generator: a ground rule");
		readReal(rule, "minHeight", rules[i].minHeight);
		readReal(rule, "maxHeight", rules[i].maxHeight);
		readReal(rule, "minSlope", rules[i].minSlope);
		readReal(rule, "maxSlope", rules[i].maxSlope);
		readReal(rule, "blend", rules[i].blend);
		readReal(rule, "strength", rules[i].strength);
	}
	return rules;
}

/** Every parameter is optional; the seed defaults to one that differs from the hills'. */
TerrainMountains mountainsFromJson(const JsonReader& json, uint32_t hillSeed) {
	TerrainMountains mountains;
	mountains.noise.seed = json.has("seed") ? json.integer<uint32_t>("seed", 0, UINT32_MAX)
											: hillSeed ^ 0x4D4F554Eu;
	mountains.noise.frequency = 0.0008f;
	mountains.noise.octaves = 4;
	if (json.has("octaves")) mountains.noise.octaves = json.integer<uint32_t>("octaves", 1, 16);
	readReal(json, "frequency", mountains.noise.frequency);
	readReal(json, "lacunarity", mountains.noise.lacunarity);
	readReal(json, "gain", mountains.noise.gain);
	readReal(json, "height", mountains.height);
	readReal(json, "start", mountains.start);
	readReal(json, "full", mountains.full);
	return mountains;
}

/** Every parameter is optional and defaults to TerrainNoiseSettings. */
std::unique_ptr<TerrainGenerator> createNoiseGenerator(const JsonValue& parameters) {
	const JsonReader json(parameters, "noise terrain generator");
	TerrainNoiseSettings settings;
	if (json.has("seed")) settings.seed = json.integer<uint32_t>("seed", 0, UINT32_MAX);
	if (json.has("octaves")) settings.octaves = json.integer<uint32_t>("octaves", 1, 16);
	readReal(json, "frequency", settings.frequency);
	readReal(json, "lacunarity", settings.lacunarity);
	readReal(json, "gain", settings.gain);
	readReal(json, "amplitude", settings.amplitude);
	readReal(json, "baseHeight", settings.baseHeight);
	if (json.has("ridged")) settings.ridged = json.boolean("ridged");
	auto generator = std::make_unique<NoiseTerrainGenerator>(settings);
	if (json.has("mountains")) {
		generator->setMountains(mountainsFromJson(json.object("mountains"), settings.seed));
	}
	if (json.has("groundRules")) generator->setGroundRules(rulesFromJson(json));
	return generator;
}

LandRange rangeFromJson(const JsonReader& json, const char* key) {
	LandRange range;
	if (!json.has(key)) return range;
	const JsonReader limits = json.object(key);
	readReal(limits, "min", range.min);
	readReal(limits, "max", range.max);
	return range;
}

Vector3 colorFromJson(const JsonReader& json, const char* key) {
	const JsonValue::Array& color = json.array(key);
	if (color.size() != 3) json.fail(std::string("needs three numbers for ") + key);
	Vector3 result;
	for (int i = 0; i < 3; i++) {
		result[i] = static_cast<float>(color[static_cast<size_t>(i)].asDouble());
	}
	return result;
}

LandBiomeSettings biomeFromJson(const JsonValue& value) {
	const JsonReader json(value, "land terrain generator: a biome");
	LandBiomeSettings biome;
	biome.name = json.text("name");
	if (json.has("climate")) {
		for (const JsonValue& entry : json.array("climate")) {
			const JsonReader climate(entry, "land terrain generator: climate of " + biome.name);
			biome.climate.push_back(
					{rangeFromJson(climate, "uplift"), rangeFromJson(climate, "warmth"),
							rangeFromJson(climate, "moisture"), rangeFromJson(climate, "inland")});
		}
	}
	const JsonReader ground = json.object("ground");
	biome.height = ground.real("height");
	biome.hills = ground.real("hills");
	readReal(ground, "peak", biome.peak);
	biome.width = ground.real("width");
	biome.detail = ground.integer<uint32_t>("detail", 1, 16);
	biome.seed = ground.integer<uint32_t>("seed", 0, kMaxLandBiomes - 1);
	if (ground.has("ridged")) biome.ridged = ground.boolean("ridged");
	if (json.has("mapColor")) biome.mapColor = colorFromJson(json, "mapColor");
	if (json.has("colors")) {
		const JsonReader colors = json.object("colors");
		biome.colors = {colorFromJson(colors, "grass"), colorFromJson(colors, "soil")};
	}
	return biome;
}

/** Every parameter is optional and defaults to LandSettings. */
std::unique_ptr<TerrainGenerator> createLandGenerator(const JsonValue& parameters) {
	const JsonReader json(parameters, "land terrain generator");
	LandSettings settings;
	if (json.has("seed")) settings.seed = json.integer<uint32_t>("seed", 0, UINT32_MAX);
	readReal(json, "regionSize", settings.regionSize);
	readReal(json, "oceanSpacing", settings.oceanSpacing);
	readReal(json, "riverChance", settings.riverChance);
	if (json.has("biomes")) {
		settings.biomes.clear();
		for (const JsonValue& biome : json.array("biomes")) {
			settings.biomes.push_back(biomeFromJson(biome));
		}
	}
	auto generator = std::make_unique<LandTerrainGenerator>(settings);
	if (json.has("groundRules")) generator->setGroundRules(rulesFromJson(json));
	return generator;
}

std::map<std::string, TerrainGeneratorRegistry::Factory>& factories() {
	static std::map<std::string, TerrainGeneratorRegistry::Factory> registered{
			{"noise", createNoiseGenerator}, {"land", createLandGenerator}};
	return registered;
}

}  // namespace

float TerrainSurfacePoint::slopeDegrees() const {
	return glm::degrees(std::acos(std::clamp(normal.y, -1.0f, 1.0f)));
}

TerrainGenerator::TerrainGenerator() : m_rules(defaultGroundRules()) {}

TerrainGenerator::~TerrainGenerator() = default;

Vector4 TerrainGenerator::groundWeights(const TerrainSurfacePoint& point) const {
	return TerrainSplatMap::weightsFromRules(m_rules, point.height, point.slopeDegrees());
}

float TerrainGenerator::foliageDensity(
		uint32_t /*prototype*/, const TerrainSurfacePoint& /*point*/) const {
	return 1.0f;
}

bool TerrainGenerator::hasGroundColors() const {
	return false;
}

GroundColors TerrainGenerator::groundColorsAt(const WorldVector2& /*position*/) const {
	return {};
}

int32_t TerrainGenerator::biomeAt(const WorldVector2& /*position*/) const {
	return -1;
}

bool TerrainGenerator::hasWater() const {
	return false;
}

WaterSurface TerrainGenerator::waterSurfaceAt(const WorldVector2& /*position*/) const {
	return {};
}

bool TerrainGenerator::hasInlandWater(
		const WorldVector2& /*low*/, const WorldVector2& /*high*/) const {
	return false;
}

void TerrainGenerator::setGroundRules(const GroundRules& rules) {
	m_rules = rules;
}

NoiseTerrainGenerator::NoiseTerrainGenerator(const TerrainNoiseSettings& settings)
	: m_noise(settings) {}

void NoiseTerrainGenerator::heights(const WorldVector2* positions, size_t count, float* out) const {
	for (size_t i = 0; i < count; i++) {
		out[i] = m_noise.sampleWorld(positions[i].x, positions[i].y);
		if (!m_mountainNoise) continue;
		const float rise = m_mountainNoise->sampleWorld(positions[i].x, positions[i].y);
		out[i] += m_mountains.height * glm::smoothstep(m_mountains.start, m_mountains.full, rise);
	}
}

void NoiseTerrainGenerator::setMountains(TerrainMountains mountains) {
	if (!std::isfinite(mountains.height) || !std::isfinite(mountains.start) ||
			!std::isfinite(mountains.full) || !(mountains.full > mountains.start)) {
		throw std::invalid_argument(
				"NoiseTerrainGenerator: mountains need finite values and start below full");
	}
	mountains.noise.amplitude = 1.0f;
	mountains.noise.baseHeight = 0.0f;
	m_mountainNoise.emplace(mountains.noise);
	m_mountains = mountains;
}

void TerrainGeneratorRegistry::add(const std::string& name, Factory factory) {
	if (name.empty() || !factory) {
		throw std::invalid_argument("TerrainGeneratorRegistry::add: needs a name and a factory");
	}
	factories()[name] = std::move(factory);
}

std::unique_ptr<TerrainGenerator> TerrainGeneratorRegistry::create(
		const std::string& name, const JsonValue& parameters) {
	const auto found = factories().find(name);
	if (found == factories().end()) {
		std::string known;
		for (const auto& [registered, factory] : factories()) known += " " + registered;
		throw std::runtime_error("TerrainGeneratorRegistry: no generator is registered as \"" +
								 name + "\"; known:" + known);
	}
	std::unique_ptr<TerrainGenerator> generator = found->second(parameters);
	if (!generator) {
		throw std::runtime_error(
				"TerrainGeneratorRegistry: the factory of \"" + name + "\" returned nothing");
	}
	return generator;
}

}  // namespace bird
