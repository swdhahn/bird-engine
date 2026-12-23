#include "TerrainPackage.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>

#include "../platform/VFS.h"
#include "../util/ResourceManager.h"

namespace bird::terrain_package {

namespace {

uint16_t quantizeHeight(float height, float minHeight, float maxHeight) {
	if (!(maxHeight > minHeight)) return 0;
	const double normalized = (static_cast<double>(height) - minHeight) /
							  (static_cast<double>(maxHeight) - minHeight);
	const long quantized = std::lround(std::clamp(normalized, 0.0, 1.0) * 65535.0);
	return static_cast<uint16_t>(quantized);
}

}  // namespace

format::TerrainFileData capture(const TerrainComponent& terrain) {
	const HeightField& field = terrain.getHeightField();
	const TerrainMaterial& material = terrain.getMaterial();
	const TerrainSplatMap& splat = material.getSplatMap();
	const TerrainSettings& settings = terrain.getSettings();
	format::TerrainFileData data;
	data.width = field.getWidth();
	data.depth = field.getDepth();
	data.spacing = field.getSpacing();
	data.minHeight = field.getMinHeight();
	data.maxHeight = field.getMaxHeight();
	const std::vector<float>& samples = field.getSamples();
	data.heights.resize(samples.size());
	for (size_t i = 0; i < samples.size(); i++) {
		data.heights[i] = quantizeHeight(samples[i], data.minHeight, data.maxHeight);
	}
	data.splatWidth = splat.getWidth();
	data.splatHeight = splat.getHeight();
	data.splat = splat.getPixels();
	data.chunkQuads = settings.chunkQuads;
	data.lodLevels = settings.lodLevels;
	data.lodDistance = settings.lodDistance;
	data.collision = settings.collision ? 1 : 0;
	data.castShadows = settings.castShadows ? 1 : 0;
	data.heightBlend = material.getHeightBlend();
	data.triplanarSlope = material.getTriplanarSlope();
	data.triplanarWidth = material.getTriplanarWidth();
	data.macroStrength = material.getMacroStrength();
	for (uint32_t layerIndex = 0; layerIndex < format::TERRAIN_LAYER_COUNT; layerIndex++) {
		const TerrainLayer& layer = material.getLayer(layerIndex);
		format::TerrainFileLayer& stored = data.layers[layerIndex];
		stored.tint[0] = layer.tint.x;
		stored.tint[1] = layer.tint.y;
		stored.tint[2] = layer.tint.z;
		stored.tiling = layer.tiling;
		stored.roughness = layer.roughness;
		stored.metallic = layer.metallic;
		stored.albedoPath = layer.albedoPath;
	}
	return data;
}

std::shared_ptr<HeightField> heightField(const format::TerrainFileData& data) {
	const float heightScale = std::max(data.maxHeight - data.minHeight, 0.0f);
	auto field = HeightField::fromNormalized(
			data.heights, data.width, data.depth, data.spacing, heightScale, data.minHeight);
	if (!data.apron.empty()) {
		std::vector<float> apron(data.apron.size());
		std::transform(data.apron.begin(), data.apron.end(), apron.begin(), [&](uint16_t sample) {
			return data.minHeight + sample * (heightScale / 65535.0f);
		});
		field->setApron(std::move(apron));
	}
	return field;
}

TerrainSettings settings(const format::TerrainFileData& data) {
	TerrainSettings settings;
	settings.chunkQuads = data.chunkQuads;
	settings.lodLevels = data.lodLevels;
	settings.lodDistance = data.lodDistance;
	settings.collision = data.collision != 0;
	settings.castShadows = data.castShadows != 0;
	return settings;
}

std::shared_ptr<TerrainMaterial> material(const format::TerrainFileData& data) {
	auto material = TerrainMaterial::create(data.splatWidth, data.splatHeight);
	material->getSplatMap().replacePixels(data.splat);
	material->setHeightBlend(data.heightBlend)
			.setTriplanarSlope(data.triplanarSlope)
			.setTriplanarWidth(data.triplanarWidth)
			.setMacroStrength(data.macroStrength);
	for (uint32_t layerIndex = 0; layerIndex < format::TERRAIN_LAYER_COUNT; layerIndex++) {
		const format::TerrainFileLayer& stored = data.layers[layerIndex];
		TerrainLayer layer;
		layer.tint = Vector3(stored.tint[0], stored.tint[1], stored.tint[2]);
		layer.tiling = stored.tiling;
		layer.roughness = stored.roughness;
		layer.metallic = stored.metallic;
		layer.albedoPath = stored.albedoPath;
		if (!layer.albedoPath.empty() && RESOURCE_MANAGER != nullptr) {
			layer.albedo = RESOURCE_MANAGER->loadColorTexture(layer.albedoPath);
		}
		material->setLayer(layerIndex, layer);
	}
	return material;
}

_own<TerrainComponent> component(const format::TerrainFileData& data) {
	return _own_mk<TerrainComponent>(heightField(data), material(data), settings(data));
}

format::TerrainFileData load(const std::string& path) {
	const auto bytes = platform::VFS::get().readFile(path);
	if (!bytes) throw std::runtime_error("TerrainPackage: cannot read " + path);
	return format::readTerrain(bytes->data(), bytes->size(), path);
}

}  // namespace bird::terrain_package
