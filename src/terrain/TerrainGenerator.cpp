#include "TerrainGenerator.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <stdexcept>
#include <utility>

#include "../serialization/JsonReader.h"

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
		const JsonReader rule(list[i], "noise terrain generator: a ground rule");
		readReal(rule, "minHeight", rules[i].minHeight);
		readReal(rule, "maxHeight", rules[i].maxHeight);
		readReal(rule, "minSlope", rules[i].minSlope);
		readReal(rule, "maxSlope", rules[i].maxSlope);
		readReal(rule, "blend", rules[i].blend);
		readReal(rule, "strength", rules[i].strength);
	}
	return rules;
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
	if (json.has("groundRules")) generator->setGroundRules(rulesFromJson(json));
	return generator;
}

std::map<std::string, TerrainGeneratorRegistry::Factory>& factories() {
	static std::map<std::string, TerrainGeneratorRegistry::Factory> registered{
			{"noise", createNoiseGenerator}};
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

void TerrainGenerator::setGroundRules(const GroundRules& rules) {
	m_rules = rules;
}

NoiseTerrainGenerator::NoiseTerrainGenerator(const TerrainNoiseSettings& settings)
	: m_noise(settings) {}

void NoiseTerrainGenerator::heights(const WorldVector2* positions, size_t count, float* out) const {
	for (size_t i = 0; i < count; i++) {
		out[i] = m_noise.sampleWorld(positions[i].x, positions[i].y);
	}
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
