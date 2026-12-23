#include "WorldManifest.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

#include "../serialization/JsonReader.h"

namespace bird {

namespace {

constexpr const char* kFormat = "bird_world";
constexpr int32_t kSchemaVersion = 2;
constexpr const char* kModeNames[] = {"handmade", "generated", "blended"};
constexpr size_t kMaxRings = 4;
constexpr size_t kMaxFoliageRules = 64;

JsonValue layerToJson(const WorldLayerManifest& layer) {
	// Sorted, so saving twice produces the same file.
	std::vector<CellCoord> cells(layer.cells.begin(), layer.cells.end());
	std::sort(cells.begin(), cells.end(), [](const CellCoord& a, const CellCoord& b) {
		return a.z != b.z ? a.z < b.z : a.x < b.x;
	});
	JsonValue list = JsonValue::array();
	for (const CellCoord& cell : cells) {
		list.pushBack(JsonValue(JsonValue::Array{JsonValue(cell.x), JsonValue(cell.z)}));
	}
	JsonValue json = JsonValue::object();
	json.set("loadRadius", layer.loadRadius);
	json.set("cellScale", layer.cellScale);
	json.set("cells", std::move(list));
	return json;
}

WorldLayerManifest layerFromJson(const JsonReader& json) {
	WorldLayerManifest layer;
	layer.loadRadius = json.real("loadRadius", 1.0, 1.0e6);
	layer.cellScale = json.integer<uint32_t>("cellScale", 1, 1024);
	for (const JsonValue& cell : json.array("cells")) {
		constexpr int64_t kLimit = std::numeric_limits<int32_t>::max();
		if (!cell.isArray() || cell.size() != 2 || !cell.asArray()[0].isInt() ||
				!cell.asArray()[1].isInt() || std::abs(cell.asArray()[0].asInt()) > kLimit ||
				std::abs(cell.asArray()[1].asInt()) > kLimit) {
			json.fail("has an invalid cell");
		}
		layer.cells.insert({static_cast<int32_t>(cell.asArray()[0].asInt()),
				static_cast<int32_t>(cell.asArray()[1].asInt())});
	}
	return layer;
}

JsonValue ruleToJson(const WorldFoliageRule& rule) {
	const FoliageScatterSettings& s = rule.scatter;
	JsonValue json = JsonValue::object();
	json.set("prototype", rule.prototype);
	json.set("loadRadius", rule.loadRadius);
	json.set("density", s.density);
	json.set("splatLayer", s.splatLayer);
	json.set("splatWeightForFull", s.splatWeightForFull);
	json.set("maxSlopeDegrees", s.maxSlopeDegrees);
	json.set("minHeight", s.minHeight);
	json.set("maxHeight", s.maxHeight);
	json.set("minScale", s.minScale);
	json.set("maxScale", s.maxScale);
	json.set("groundAlignment", s.groundAlignment);
	json.set("seed", s.seed);
	return json;
}

WorldFoliageRule ruleFromJson(const JsonReader& json) {
	WorldFoliageRule rule;
	rule.prototype = json.integer<uint32_t>("prototype", 0, 4095);
	rule.loadRadius = json.real("loadRadius", 1.0, 1.0e6);
	FoliageScatterSettings& s = rule.scatter;
	s.density = json.real("density", 1.0e-6, 200.0);
	s.splatLayer = json.integer<int32_t>("splatLayer", -1, 3);
	s.splatWeightForFull = json.real("splatWeightForFull", 0.0, 1.0);
	s.maxSlopeDegrees = json.real("maxSlopeDegrees", 0.0, 90.0);
	s.minHeight = json.real("minHeight");
	s.maxHeight = json.real("maxHeight");
	s.minScale = json.real("minScale", 1.0e-3, 1.0e3);
	s.maxScale = json.real("maxScale", s.minScale, 1.0e3);
	s.groundAlignment = json.real("groundAlignment", 0.0, 1.0);
	s.seed = json.integer<uint32_t>("seed", 0, std::numeric_limits<uint32_t>::max());
	return rule;
}

JsonValue groundToJson(const WorldGround& ground) {
	const format::TerrainFileData& look = ground.look;
	JsonValue json = JsonValue::object();
	json.set("tileQuads", ground.tileQuads);
	json.set("splatSize", ground.splatSize);
	json.set("chunkQuads", look.chunkQuads);
	json.set("lodLevels", look.lodLevels);
	json.set("lodDistance", look.lodDistance);
	json.set("collision", look.collision != 0);
	json.set("castShadows", look.castShadows != 0);
	json.set("heightBlend", look.heightBlend);
	json.set("triplanarSlope", look.triplanarSlope);
	json.set("triplanarWidth", look.triplanarWidth);
	json.set("macroStrength", look.macroStrength);
	JsonValue layers = JsonValue::array();
	for (const format::TerrainFileLayer& layer : look.layers) {
		JsonValue item = JsonValue::object();
		item.set("tint", JsonValue(JsonValue::Array{JsonValue(layer.tint[0]),
								 JsonValue(layer.tint[1]), JsonValue(layer.tint[2])}));
		item.set("tiling", layer.tiling);
		item.set("roughness", layer.roughness);
		item.set("metallic", layer.metallic);
		item.set("albedo", layer.albedoPath);
		layers.pushBack(std::move(item));
	}
	json.set("layers", std::move(layers));
	return json;
}

WorldGround groundFromJson(const JsonReader& json) {
	const auto powerOfTwo = [](uint32_t value) { return (value & (value - 1)) == 0; };
	WorldGround ground;
	format::TerrainFileData& look = ground.look;
	ground.tileQuads = json.integer<uint32_t>("tileQuads", 16, 1024);
	ground.splatSize = json.integer<uint32_t>("splatSize", 2, 1025);
	look.chunkQuads = json.integer<uint32_t>("chunkQuads", 4, ground.tileQuads);
	look.lodLevels = json.integer<uint32_t>("lodLevels", 1, 10);
	if (!powerOfTwo(ground.tileQuads) || !powerOfTwo(look.chunkQuads) ||
			(1u << look.lodLevels) > look.chunkQuads) {
		json.fail(
				"needs powers of two for tileQuads and chunkQuads, and 2^lodLevels <= "
				"chunkQuads");
	}
	look.lodDistance = json.real("lodDistance", 1.0, 1.0e6);
	look.collision = json.boolean("collision") ? 1 : 0;
	look.castShadows = json.boolean("castShadows") ? 1 : 0;
	look.heightBlend = json.real("heightBlend");
	look.triplanarSlope = json.real("triplanarSlope");
	look.triplanarWidth = json.real("triplanarWidth");
	look.macroStrength = json.real("macroStrength");
	const JsonValue::Array& layers = json.array("layers");
	if (layers.size() != format::TERRAIN_LAYER_COUNT) json.fail("needs four layers");
	for (size_t i = 0; i < layers.size(); i++) {
		const JsonReader item(layers[i], "WorldManifest: a ground layer");
		format::TerrainFileLayer& layer = look.layers[i];
		const JsonValue::Array& tint = item.array("tint");
		if (tint.size() != 3) item.fail("has an invalid tint");
		for (size_t c = 0; c < 3; c++) {
			if (!tint[c].isNumber()) item.fail("has an invalid tint");
			layer.tint[c] = static_cast<float>(tint[c].asDouble());
		}
		layer.tiling = item.real("tiling", 1.0e-3, 1.0e6);
		layer.roughness = item.real("roughness", 0.0, 1.0);
		layer.metallic = item.real("metallic", 0.0, 1.0);
		layer.albedoPath = item.text("albedo");
	}
	return ground;
}

void generationFromJson(const JsonReader& json, WorldManifest& world) {
	const auto name = std::find(std::begin(kModeNames), std::end(kModeNames), json.text("mode"));
	if (name == std::end(kModeNames)) json.fail("has an unknown mode");
	world.mode = static_cast<WorldMode>(name - std::begin(kModeNames));
	if (world.mode == WorldMode::Handmade) return;
	if (world.mode == WorldMode::Generated &&
			!(world.terrain.cells.empty() && world.horizon.cells.empty())) {
		json.fail("lists terrain cells, which a generated world has none of");
	}
	if (world.terrain.cells != world.horizon.cells) {
		json.fail("needs a horizon cell for every terrain cell");
	}
	if (world.terrain.cellScale != 1 || world.horizon.cellScale != 1) {
		json.fail("needs a cellScale of 1 for terrain and horizon");
	}
	const JsonReader generator = json.object("generator");
	world.generator = generator.text("name");
	world.generatorParameters = generator.at("parameters");
	if (!world.generatorParameters.isObject()) generator.fail("needs an object for parameters");
	world.blendWidth = json.real("blendWidth", 1.0, world.grid.cellSize);
	world.ground = groundFromJson(json.object("ground"));
	const JsonValue::Array& radii = json.array("ringRadii");
	if (radii.size() > kMaxRings) json.fail("has too many ringRadii");
	float previous = world.horizon.loadRadius;
	for (const JsonValue& radius : radii) {
		const float value = static_cast<float>(radius.asDouble());
		if (!radius.isNumber() || !(value > previous && value <= 1.0e6f)) {
			json.fail("needs ringRadii that grow, beyond the horizon's loadRadius");
		}
		world.ringRadii.push_back(value);
		previous = value;
	}
}

}  // namespace

WorldGround::WorldGround() {
	constexpr float kTints[format::TERRAIN_LAYER_COUNT][3] = {{0.20f, 0.34f, 0.11f},
			{0.36f, 0.27f, 0.17f}, {0.33f, 0.32f, 0.31f}, {0.88f, 0.90f, 0.95f}};
	for (uint32_t i = 0; i < format::TERRAIN_LAYER_COUNT; i++) {
		std::copy(std::begin(kTints[i]), std::end(kTints[i]), look.layers[i].tint);
	}
	look.layers[3].roughness = 0.55f;
	look.lodDistance = 120.0f;
}

void WorldManifest::makeInfinite(const std::string& generatorName, JsonValue parameters) {
	mode = terrain.cells.empty() ? WorldMode::Generated : WorldMode::Blended;
	generator = generatorName;
	generatorParameters = std::move(parameters);
	blendWidth = std::min(blendWidth, static_cast<float>(grid.cellSize));
	horizon.loadRadius = 2048.0f;
	ringRadii = {6144.0f, 16384.0f};
}

std::string WorldManifest::toJson() const {
	JsonValue json = JsonValue::object();
	json.set("format", kFormat);
	json.set("schema_version", kSchemaVersion);
	json.set("origin", JsonValue(JsonValue::Array{JsonValue(grid.origin.x),
							   JsonValue(grid.origin.y), JsonValue(grid.origin.z)}));
	json.set("cellSize", grid.cellSize);
	json.set("terrain", layerToJson(terrain));
	json.set("horizon", layerToJson(horizon));
	json.set("objects", layerToJson(objects));
	json.set("largeObjects", layerToJson(largeObjects));
	json.set("trample", trample);
	JsonValue rules = JsonValue::array();
	for (const WorldFoliageRule& rule : foliage) rules.pushBack(ruleToJson(rule));
	json.set("foliage", std::move(rules));
	json.set("mode", kModeNames[static_cast<size_t>(mode)]);
	if (mode == WorldMode::Handmade) return json.dump(1);
	JsonValue source = JsonValue::object();
	source.set("name", generator);
	source.set("parameters", generatorParameters);
	json.set("generator", std::move(source));
	json.set("blendWidth", blendWidth);
	json.set("ground", groundToJson(ground));
	JsonValue radii = JsonValue::array();
	for (float radius : ringRadii) radii.pushBack(JsonValue(radius));
	json.set("ringRadii", std::move(radii));
	return json.dump(1);
}

WorldManifest WorldManifest::parse(const std::string& text, const std::string& source) {
	std::string error;
	const std::optional<JsonValue> document = JsonValue::parse(text, &error);
	if (!document) throw std::runtime_error("WorldManifest: " + source + ": " + error);
	const JsonReader json(*document, "WorldManifest: " + source);
	if (json.at("format").asString() != kFormat) json.fail("is not a world manifest");
	const int32_t version = json.integer<int32_t>("schema_version", 1, kSchemaVersion);

	WorldManifest manifest;
	const JsonValue::Array& origin = json.array("origin");
	if (origin.size() != 3) json.fail("has an invalid origin");
	for (int axis = 0; axis < 3; axis++) {
		const JsonValue& value = origin[static_cast<size_t>(axis)];
		if (!value.isNumber() || !std::isfinite(value.asDouble()))
			json.fail("has an invalid origin");
		manifest.grid.origin[axis] = value.asDouble();
	}
	manifest.grid.cellSize = json.number("cellSize", 1.0, 65536.0);
	manifest.terrain = layerFromJson(json.object("terrain"));
	manifest.horizon = layerFromJson(json.object("horizon"));
	manifest.objects = layerFromJson(json.object("objects"));
	manifest.largeObjects = layerFromJson(json.object("largeObjects"));
	manifest.trample = json.at("trample").asBool();
	const JsonValue::Array& rules = json.array("foliage");
	if (rules.size() > kMaxFoliageRules) json.fail("has too many foliage rules");
	for (const JsonValue& rule : rules) {
		manifest.foliage.push_back(
				ruleFromJson(JsonReader(rule, "WorldManifest: " + source + " foliage rule")));
	}
	// Version 1 knew only terrain files.
	if (version >= 2) generationFromJson(json, manifest);
	return manifest;
}

std::string WorldManifest::cellPath(
		const std::string& directory, const CellCoord& coord, const char* suffix) {
	return directory + "/cells/" + std::to_string(coord.x) + "_" + std::to_string(coord.z) + suffix;
}

}  // namespace bird
