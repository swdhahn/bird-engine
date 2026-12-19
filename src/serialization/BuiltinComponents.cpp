#include "BuiltinComponents.h"

#include "../foliage/FoliageInteractor.h"
#include "../foliage/FoliageSystem.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <mutex>
#include <stdexcept>

#include "../scene/components/LightComponent.h"
#include "../scene/components/MeshComponent.h"
#include "../terrain/HeightField.h"
#include "../terrain/TerrainComponent.h"
#include "../terrain/TerrainFormat.h"
#include "../util/ResourceManager.h"
#include "ComponentRegistry.h"
#include "DartScriptRecord.h"

#ifdef BIRD_ENABLE_DART
#include "../dart/DartScriptComponent.h"
#endif

namespace bird {

namespace {

void writeScriptProperties(const std::map<std::string, SerializedValue>& props,
						   Archive& ar) {
	size_t count = props.size();
	if (ar.beginArray("properties", count)) {
		size_t idx = 0;
		for (const auto& kv : props) {
			if (ar.beginArrayElement(idx++)) {
				std::string key = kv.first;
				SerializedValue val = kv.second;
				ar.field("name", key);
				ar.field("value", val);
				ar.endArrayElement();
			}
		}
		ar.endArray();
	}
}

void readScriptProperties(std::map<std::string, SerializedValue>& props,
						  Archive& ar) {
	props.clear();
	size_t count = 0;
	if (ar.beginArray("properties", count)) {
		for (size_t i = 0; i < count; ++i) {
			if (ar.beginArrayElement(i)) {
				std::string key;
				SerializedValue val;
				if (ar.field("name", key)) {
					ar.field("value", val);
					props[key] = std::move(val);
				}
				ar.endArrayElement();
			}
		}
		ar.endArray();
	}
}

bool terrainPathIsAbsolute(const std::string& path) {
	return !path.empty() && path.front() == '/';
}

std::string terrainAssetDirectory(const Archive& ar) {
	const SerializationContext* context = ar.context();
	return context != nullptr ? context->assetDirectory : std::string();
}

std::string joinTerrainPath(const std::string& directory, const std::string& stored) {
	if (terrainPathIsAbsolute(stored) || directory.empty()) return stored;
	return (std::filesystem::path(directory) / stored).generic_string();
}

std::string relativeTerrainPath(const std::string& written, const std::string& directory) {
	std::error_code error;
	const std::filesystem::path relative =
		std::filesystem::relative(std::filesystem::path(written), directory, error);
	const std::string text = relative.generic_string();
	if (error || text.empty() || text == "." || text.rfind("..", 0) == 0) return written;
	return text;
}

uint16_t quantizeHeight(float height, float minHeight, float maxHeight) {
	if (!(maxHeight > minHeight)) return 0;
	const double normalized =
		(static_cast<double>(height) - minHeight) / (static_cast<double>(maxHeight) - minHeight);
	const long quantized = std::lround(std::clamp(normalized, 0.0, 1.0) * 65535.0);
	return static_cast<uint16_t>(quantized);
}

format::TerrainFileData packageFrom(const TerrainComponent& terrain) {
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

_own<TerrainComponent> componentFromPackage(const format::TerrainFileData& data) {
	const float heightScale =
		data.maxHeight > data.minHeight ? data.maxHeight - data.minHeight : 0.0f;
	auto field = HeightField::fromNormalized(data.heights, data.width, data.depth, data.spacing,
											 heightScale, data.minHeight);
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
	TerrainSettings settings;
	settings.chunkQuads = data.chunkQuads;
	settings.lodLevels = data.lodLevels;
	settings.lodDistance = data.lodDistance;
	settings.collision = data.collision != 0;
	settings.castShadows = data.castShadows != 0;
	return _own_mk<TerrainComponent>(std::move(field), std::move(material), settings);
}

void writeTerrainAsset(const TerrainComponent& terrain, Archive& ar) {
	const std::string directory = terrainAssetDirectory(ar);
	std::string stored = terrain.getAssetPath();
	std::string absolute;
	if (stored.empty()) {
		if (directory.empty()) {
			throw std::logic_error(
				"TerrainComponent: saving terrain requires a scene directory or an asset path");
		}
		WorldObject* owner = const_cast<TerrainComponent&>(terrain).world_object();
		if (owner == nullptr) {
			throw std::logic_error("TerrainComponent: saving terrain requires an owner");
		}
		stored = owner->getUUIDString() + ".terrain.bird";
		absolute = (std::filesystem::path(directory) / stored).generic_string();
	} else {
		absolute = joinTerrainPath(directory, stored);
	}
	format::writeTerrainFile(absolute, packageFrom(terrain));
	if (!directory.empty()) stored = relativeTerrainPath(absolute, directory);
	terrain.rememberAssetPath(stored);
	ar.field("terrainAsset", stored);
}

void writeFoliageAsset(const FoliageSystem& foliage, Archive& ar) {
	const std::string directory = terrainAssetDirectory(ar);
	std::string stored = foliage.getAssetPath();
	std::string absolute;
	if (stored.empty()) {
		if (directory.empty()) {
			throw std::logic_error(
				"FoliageSystem: saving foliage requires a scene directory or an asset path");
		}
		WorldObject* owner = const_cast<FoliageSystem&>(foliage).world_object();
		if (owner == nullptr) {
			throw std::logic_error("FoliageSystem: saving foliage requires an owner");
		}
		stored = owner->getUUIDString() + ".foliage.bird";
		absolute = (std::filesystem::path(directory) / stored).generic_string();
	} else {
		absolute = joinTerrainPath(directory, stored);
	}
	foliage.saveToFile(absolute);
	if (!directory.empty()) stored = relativeTerrainPath(absolute, directory);
	foliage.rememberAssetPath(stored);
	ar.field("foliageAsset", stored);
}

}  // namespace

void registerBuiltinComponents() {
	static std::once_flag s_once;
	std::call_once(s_once, []() {
		auto& reg = ComponentRegistry::instance();

		// ------------------------------------------------------ LightComponent
		reg.registerComponent<LightComponent>(
			"LightComponent",
			[]() -> _own<Component> {
				return _own_mk<LightComponent>(LightType::Point);
			},
			[](ComponentMetaBuilder<LightComponent>& b) {
				b.factoryFromArchive([](Archive& ar) -> _own<Component> {
					int32_t rawType = static_cast<int32_t>(LightType::Point);
					ar.field("lightType", rawType);
					return _own_mk<LightComponent>(
						static_cast<LightType>(rawType));
				});
				b.enumField<LightType>(
					"lightType",
					[](const LightComponent& l) { return l.getType(); },
					[](LightComponent&, LightType) {
						// Immutable after construction; handled by factoryFromArchive.
					});
				b.field("color", &LightComponent::getColor,
						&LightComponent::setColor);
				b.field("intensity", &LightComponent::getIntensity,
						&LightComponent::setIntensity);
				b.field("range", &LightComponent::getRange,
						&LightComponent::setRange);
				b.field<float>(
					"innerConeAngle",
					[](const LightComponent& l) { return l.getInnerConeAngle(); },
					[](LightComponent& l, const float& v) {
						l.setConeAngles(v, l.getOuterConeAngle());
					});
				b.field<float>(
					"outerConeAngle",
					[](const LightComponent& l) { return l.getOuterConeAngle(); },
					[](LightComponent& l, const float& v) {
						l.setConeAngles(l.getInnerConeAngle(), v);
					});
				b.field("castsShadows", &LightComponent::getCastsShadows,
						&LightComponent::setCastsShadows);
				b.field("shadowDepthBias", &LightComponent::getShadowDepthBias,
						&LightComponent::setShadowDepthBias);
				b.field("shadowNormalBias", &LightComponent::getShadowNormalBias,
						&LightComponent::setShadowNormalBias);
			});

		// ------------------------------------------------------- MeshComponent
		reg.registerComponent<MeshComponent>(
			"MeshComponent",
			[]() -> _own<Component> {
				return _own_mk<MeshComponent>(std::vector<_ref<Mesh>>{});
			},
			[](ComponentMetaBuilder<MeshComponent>& b) {
				b.factoryFromArchive([](Archive& ar) -> _own<Component> {
					std::string assetPath;
					ar.field("assetPath", assetPath);
					if (!assetPath.empty() && RESOURCE_MANAGER != nullptr) {
						return _own_mk<MeshComponent>(assetPath);
					}
					auto comp = _own_mk<MeshComponent>(std::vector<_ref<Mesh>>{});
					comp->setAssetPath(assetPath);
					return comp;
				});
				b.field("assetPath", &MeshComponent::getAssetPath,
						&MeshComponent::setAssetPath);
			});

		// ---------------------------------------------------- TerrainComponent
		reg.registerComponent<TerrainComponent>(
			"TerrainComponent",
			[]() -> _own<Component> {
				TerrainSettings settings;
				const uint32_t samples = settings.chunkQuads + 1;
				return _own_mk<TerrainComponent>(
					std::make_shared<HeightField>(samples, samples, 1.0f),
					TerrainMaterial::create(64), settings);
			},
			[](ComponentMetaBuilder<TerrainComponent>& b) {
				b.factoryFromArchive([](Archive& ar) -> _own<Component> {
					std::string stored;
					if (!ar.field("terrainAsset", stored) || stored.empty()) {
						throw std::runtime_error(
							"TerrainComponent: scene is missing terrainAsset");
					}
					const std::string absolute =
						joinTerrainPath(terrainAssetDirectory(ar), stored);
					auto terrain = componentFromPackage(format::readTerrainFile(absolute));
					terrain->rememberAssetPath(stored);
					return terrain;
				});
				b.field<float>(
					"lodDistance",
					[](const TerrainComponent& terrain) { return terrain.getLodDistance(); },
					[](TerrainComponent& terrain, const float& distance) {
						terrain.setLodDistance(distance);
					});
				b.field<bool>(
					"collision",
					[](const TerrainComponent& terrain) { return terrain.getCollision(); },
					[](TerrainComponent& terrain, const bool& enabled) {
						terrain.setCollision(enabled);
					});
				b.field<bool>(
					"castShadows",
					[](const TerrainComponent& terrain) { return terrain.getCastShadows(); },
					[](TerrainComponent& terrain, const bool& enabled) {
						terrain.setCastShadows(enabled);
					});
				b.customSerializer(
					[](const TerrainComponent& terrain, Archive& ar) {
						writeTerrainAsset(terrain, ar);
					},
					[](TerrainComponent&, Archive&) {});
			});

		// ------------------------------------------------------ FoliageSystem
		reg.registerComponent<FoliageSystem>(
			"FoliageSystem",
			[]() -> _own<Component> { return _own_mk<FoliageSystem>(); },
			[](ComponentMetaBuilder<FoliageSystem>& b) {
				b.factoryFromArchive([](Archive& ar) -> _own<Component> {
					auto foliage = _own_mk<FoliageSystem>();
					std::string stored;
					if (ar.field("foliageAsset", stored) && !stored.empty()) {
						foliage->loadFromFile(joinTerrainPath(terrainAssetDirectory(ar), stored));
						foliage->rememberAssetPath(stored);
					}
					return foliage;
				});
				b.field<float>(
					"collisionRadius",
					[](const FoliageSystem& f) { return f.getCollisionRadius(); },
					[](FoliageSystem& f, const float& v) { f.setCollisionRadius(v); });
				b.field<bool>(
					"trampleEnabled",
					[](const FoliageSystem& f) { return f.isTrampleEnabled(); },
					[](FoliageSystem& f, const bool& v) { f.setTrampleEnabled(v); });
				b.customSerializer(
					[](const FoliageSystem& foliage, Archive& ar) { writeFoliageAsset(foliage, ar); },
					[](FoliageSystem&, Archive&) {});
			});

		// -------------------------------------------------- FoliageInteractor
		reg.registerComponent<FoliageInteractor>(
			"FoliageInteractor",
			[]() -> _own<Component> { return _own_mk<FoliageInteractor>(); },
			[](ComponentMetaBuilder<FoliageInteractor>& b) {
				b.field<float>(
					"radius", [](const FoliageInteractor& i) { return i.getRadius(); },
					[](FoliageInteractor& i, const float& v) { i.setRadius(v); });
				b.field<float>(
					"strength", [](const FoliageInteractor& i) { return i.getStrength(); },
					[](FoliageInteractor& i, const float& v) { i.setStrength(v); });
				b.field("offset", &FoliageInteractor::getOffset, &FoliageInteractor::setOffset);
				b.field<bool>(
					"activatesCollision",
					[](const FoliageInteractor& i) { return i.getActivatesCollision(); },
					[](FoliageInteractor& i, const bool& v) { i.setActivatesCollision(v); });
			});

		// --------------------------------------------------------- DartScript
		reg.registerComponent<DartScriptRecord>(
			"DartScript",
			[]() -> _own<Component> { return _own_mk<DartScriptRecord>(); },
			[](ComponentMetaBuilder<DartScriptRecord>& b) {
				b.field("scriptClass", &DartScriptRecord::getScriptClass,
						&DartScriptRecord::setScriptClass);
				b.field("scriptPath", &DartScriptRecord::getScriptPath,
						&DartScriptRecord::setScriptPath);
				b.factoryFromArchive([](Archive& ar) -> _own<Component> {
					if (const auto& factory = DartScriptRecord::getScriptFactory()) {
						std::string scriptClass;
						std::string scriptPath;
						ar.field("scriptClass", scriptClass);
						ar.field("scriptPath", scriptPath);
						std::map<std::string, SerializedValue> props;
						readScriptProperties(props, ar);
						if (auto live = factory(scriptClass, scriptPath, props)) {
							return live;
						}
					}
					return _own_mk<DartScriptRecord>();
				});
				b.customSerializer(
					[](const DartScriptRecord& rec, Archive& ar) {
						writeScriptProperties(rec.getProperties(), ar);
					},
					[](DartScriptRecord& rec, Archive& ar) {
						readScriptProperties(rec.getProperties(), ar);
					});
				b.dynamicFields(
					[](const DartScriptRecord& rec,
					   const std::string& name) -> std::optional<SerializedValue> {
						return rec.getProperty(name);
					},
					[](DartScriptRecord& rec, const std::string& name,
					   const SerializedValue& val,
					   const SerializationContext* ctx) -> bool {
						SerializedValue applied = val;
						if (applied.isEntityRef() && ctx) {
							applied = SerializedValue(
								ctx->remapEntityRef(applied.asEntityRef()));
						}
						rec.setProperty(name, std::move(applied));
						return true;
					},
					[](const DartScriptRecord& rec) {
						std::vector<std::pair<std::string, SerializedValue>> out;
						out.reserve(rec.getProperties().size());
						for (const auto& kv : rec.getProperties()) {
							out.emplace_back(kv.first, kv.second);
						}
						return out;
					});
			});

#ifdef BIRD_ENABLE_DART
		// Register live DartScriptComponent serialization alongside DartScriptRecord.
		reg.registerComponent<DartScriptComponent>(
			"DartScriptComponent",
			[]() -> _own<Component> {
				return _own_mk<DartScriptComponent>(nullptr, nullptr, nullptr,
													nullptr);
			},
			[](ComponentMetaBuilder<DartScriptComponent>& b) {
				b.field("scriptClass", &DartScriptComponent::getScriptClass,
						&DartScriptComponent::setScriptClass);
				b.field("scriptPath", &DartScriptComponent::getScriptPath,
						&DartScriptComponent::setScriptPath);
				b.customSerializer(
					[](const DartScriptComponent& comp, Archive& ar) {
						std::map<std::string, SerializedValue> ordered(
							comp.getProperties().begin(),
							comp.getProperties().end());
						writeScriptProperties(ordered, ar);
					},
					[](DartScriptComponent& comp, Archive& ar) {
						std::map<std::string, SerializedValue> ordered;
						readScriptProperties(ordered, ar);
						comp.getProperties().clear();
						for (auto& kv : ordered) {
							comp.setProperty(kv.first, std::move(kv.second));
						}
					});
				b.dynamicFields(
					[](const DartScriptComponent& comp,
					   const std::string& name) -> std::optional<SerializedValue> {
						auto it = comp.getProperties().find(name);
						if (it == comp.getProperties().end()) return std::nullopt;
						return it->second;
					},
					[](DartScriptComponent& comp, const std::string& name,
					   const SerializedValue& val,
					   const SerializationContext* ctx) -> bool {
						SerializedValue applied = val;
						if (applied.isEntityRef() && ctx) {
							applied = SerializedValue(
								ctx->remapEntityRef(applied.asEntityRef()));
						}
						comp.setProperty(name, std::move(applied));
						return true;
					},
					[](const DartScriptComponent& comp) {
						std::vector<std::pair<std::string, SerializedValue>> out;
						out.reserve(comp.getProperties().size());
						for (const auto& kv : comp.getProperties()) {
							out.emplace_back(kv.first, kv.second);
						}
						return out;
					});
			});
#endif
	});
}

}  // namespace bird
