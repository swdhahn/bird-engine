#include "BuiltinComponents.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <mutex>
#include <stdexcept>
#include <typeinfo>
#include <utility>

#include "../animation/skeletal/SkeletalAnimationComponent.h"
#include "../audio/AudioSourceComponent.h"
#include "../foliage/FoliageInteractor.h"
#include "../foliage/FoliageSystem.h"
#include "../network/replication/NetworkAnimationComponent.h"
#include "../physics/CharacterControllerComponent.h"
#include "../physics/RigidBodyComponent.h"
#include "../physics/VehicleComponent.h"
#include "../renders/generic/Material.h"
#include "../scene/components/FogVolumeComponent.h"
#include "../scene/components/LightComponent.h"
#include "../scene/components/MeshComponent.h"
#include "../scene/components/ParticleEmitter.h"
#include "../terrain/HeightField.h"
#include "../terrain/TerrainComponent.h"
#include "../terrain/TerrainFormat.h"
#include "../terrain/TerrainPackage.h"
#include "../util/ResourceManager.h"
#include "../world/StreamedWorld.h"
#include "../world/StreamingSource.h"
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

/** Lets the script factory build a serialized Dart script. Null without a factory. */
_own<Component> createLiveScript(Archive& ar) {
	const auto& factory = DartScriptRecord::getScriptFactory();
	if (!factory) return nullptr;
	std::string scriptClass;
	std::string scriptPath;
	ar.field("scriptClass", scriptClass);
	ar.field("scriptPath", scriptPath);
	std::map<std::string, SerializedValue> properties;
	readScriptProperties(properties, ar);
	return factory(scriptClass, scriptPath, properties);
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
	format::writeTerrainFile(absolute, terrain_package::capture(terrain));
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

/** A stored enumerator. @throws std::runtime_error when out of range. */
template <typename E>
void archiveEnum(Archive& ar, const char* name, E& value, E last) {
	int32_t raw = static_cast<int32_t>(value);
	if (!ar.field(name, raw) || ar.mode() == ArchiveMode::Write) return;
	if (raw < 0 || raw > static_cast<int32_t>(last)) {
		throw std::runtime_error(std::string("Scene file: invalid ") + name);
	}
	value = static_cast<E>(raw);
}

// The functions below run in both directions: an Archive reads or writes.

void archiveLayers(Archive& ar, PhysicsLayerMask& layers, PhysicsLayerMask& mask) {
	uint32_t stored = layers;
	if (ar.field("layers", stored)) layers = static_cast<PhysicsLayerMask>(stored);
	stored = mask;
	if (ar.field("mask", stored)) mask = static_cast<PhysicsLayerMask>(stored);
}

void archiveBody(Archive& ar, RigidBodySettings& s) {
	archiveEnum(ar, "motionType", s.motionType, MotionType::Dynamic);
	ar.field("mass", s.mass);
	ar.field("friction", s.friction);
	ar.field("restitution", s.restitution);
	ar.field("linearDamping", s.linearDamping);
	ar.field("angularDamping", s.angularDamping);
	ar.field("gravityFactor", s.gravityFactor);
	ar.field("isSensor", s.isSensor);
	ar.field("allowSleeping", s.allowSleeping);
	archiveLayers(ar, s.layers, s.mask);
}

void archiveCharacter(Archive& ar, CharacterSettings& s) {
	ar.field("height", s.height);
	ar.field("radius", s.radius);
	ar.field("maxSlopeDegrees", s.maxSlopeDegrees);
	ar.field("stepHeight", s.stepHeight);
	ar.field("stickToFloorDistance", s.stickToFloorDistance);
	ar.field("mass", s.mass);
	ar.field("pushStrength", s.pushStrength);
	ar.field("gravityFactor", s.gravityFactor);
	ar.field("knockbackGroundDamping", s.knockbackGroundDamping);
	ar.field("knockbackAirDamping", s.knockbackAirDamping);
	archiveLayers(ar, s.layers, s.mask);
}

void writeShape(Archive& ar, const CollisionShape& shape) {
	CollisionShape::Kind kind = shape.getKind();
	archiveEnum(ar, "shape", kind, CollisionShape::Kind::HeightField);
	std::string model = shape.getModelPath();
	Vector3 dimensions = shape.getDimensions();
	if (model.empty()) {
		ar.field("shapeSize", dimensions);
	} else {
		ar.field("shapeModel", model);
	}
}

/** @return An empty shape when the archive holds none. */
CollisionShape readShape(Archive& ar) {
	CollisionShape::Kind kind = CollisionShape::Kind::Empty;
	archiveEnum(ar, "shape", kind, CollisionShape::Kind::HeightField);
	if (kind == CollisionShape::Kind::Empty) return CollisionShape();
	std::string model;
	if (ar.field("shapeModel", model)) return CollisionShape::fromModel(kind, model);
	Vector3 dimensions(0.0f);
	ar.field("shapeSize", dimensions);
	return CollisionShape::primitive(kind, dimensions);
}

template <typename T>
void archiveCurve(Archive& ar, const char* name, Curve<T>& curve) {
	if (!ar.beginObject(name)) return;
	CurveInterpolation mode = curve.getInterpolation();
	archiveEnum(ar, "interpolation", mode, CurveInterpolation::CubicHermite);
	std::vector<Keyframe<T>> keys = curve.getKeys();
	size_t count = keys.size();
	if (ar.beginArray("keys", count)) {
		keys.resize(count);
		for (size_t i = 0; i < count; i++) {
			if (!ar.beginArrayElement(i)) continue;
			ar.field("time", keys[i].time);
			ar.field("value", keys[i].value);
			ar.field("in", keys[i].inTangent);
			ar.field("out", keys[i].outTangent);
			ar.endArrayElement();
		}
		ar.endArray();
	}
	ar.endObject();
	if (ar.mode() == ArchiveMode::Write) return;
	curve.setInterpolation(mode);
	curve.setKeys(std::move(keys));
}

void archiveBursts(Archive& ar, std::vector<ParticleBurst>& bursts) {
	size_t count = bursts.size();
	if (!ar.beginArray("bursts", count)) return;
	bursts.resize(count);
	for (size_t i = 0; i < count; i++) {
		if (!ar.beginArrayElement(i)) continue;
		ar.field("time", bursts[i].time);
		ar.field("minCount", bursts[i].minCount);
		ar.field("maxCount", bursts[i].maxCount);
		ar.endArrayElement();
	}
	ar.endArray();
}

void archiveVehicle(Archive& ar, VehicleSettings& s) {
	ar.field("engineTorque", s.engineTorque);
	ar.field("minRpm", s.minRpm);
	ar.field("maxRpm", s.maxRpm);
	ar.field("maxTiltDegrees", s.maxTiltDegrees);
	ar.field("antiRollStiffness", s.antiRollStiffness);
}

void archiveWheels(Archive& ar, std::vector<VehicleWheel>& wheels) {
	size_t count = wheels.size();
	if (!ar.beginArray("wheels", count)) return;
	wheels.resize(std::min(count, VehicleComponent::kMaxWheels));
	for (size_t i = 0; i < wheels.size(); i++) {
		if (!ar.beginArrayElement(i)) continue;
		VehicleWheel& wheel = wheels[i];
		ar.field("position", wheel.position);
		ar.field("radius", wheel.radius);
		ar.field("width", wheel.width);
		ar.field("suspensionTravel", wheel.suspensionTravel);
		ar.field("suspensionHz", wheel.suspensionHz);
		ar.field("suspensionDamping", wheel.suspensionDamping);
		ar.field("maxSteerDegrees", wheel.maxSteerDegrees);
		ar.field("driven", wheel.driven);
		ar.field("brakeTorque", wheel.brakeTorque);
		ar.field("handBrakeTorque", wheel.handBrakeTorque);
		ar.field("grip", wheel.grip);
		ar.endArrayElement();
	}
	ar.endArray();
}

void registerPhysicsComponents(ComponentRegistry& reg) {
	reg.registerComponent<VehicleComponent>(
			"VehicleComponent",
			[]() -> _own<Component> { return _own_mk<VehicleComponent>(); },
			[](ComponentMetaBuilder<VehicleComponent>& b) {
				b.factoryFromArchive([](Archive& ar) -> _own<Component> {
					VehicleSettings settings;
					archiveVehicle(ar, settings);
					auto vehicle = _own_mk<VehicleComponent>(settings);
					std::vector<VehicleWheel> wheels;
					archiveWheels(ar, wheels);
					for (const VehicleWheel& wheel : wheels) vehicle->addWheel(wheel);
					return vehicle;
				});
				b.customSerializer(
						[](const VehicleComponent& vehicle, Archive& ar) {
							VehicleSettings settings = vehicle.getSettings();
							archiveVehicle(ar, settings);
							std::vector<VehicleWheel> wheels;
							for (int i = 0; i < vehicle.getWheelCount(); i++) {
								wheels.push_back(vehicle.getWheel(i));
							}
							archiveWheels(ar, wheels);
						},
						[](VehicleComponent&, Archive&) {});
				// Machines that do not simulate the vehicle still turn its wheels.
				b.field("steering", &VehicleComponent::getSteering,
						 &VehicleComponent::_setShownSteering)
						.replicated(NetQuant{-1.0f, 1.0f, 0.01f});
			});
	reg.registerComponent<RigidBodyComponent>(
			"RigidBodyComponent",
			[]() -> _own<Component> {
				return _own_mk<RigidBodyComponent>(CollisionShape::box(Vector3(0.5f)));
			},
			[](ComponentMetaBuilder<RigidBodyComponent>& b) {
				b.serializableWhen([](const RigidBodyComponent& body) {
					return body.getShape().isSerializable();
				});
				b.factoryFromArchive([](Archive& ar) -> _own<Component> {
					RigidBodySettings settings;
					archiveBody(ar, settings);
					return _own_mk<RigidBodyComponent>(readShape(ar), settings);
				});
				b.customSerializer(
						[](const RigidBodyComponent& body, Archive& ar) {
							RigidBodySettings settings = body.getSettings();
							archiveBody(ar, settings);
							writeShape(ar, body.getShape());
						},
						[](RigidBodyComponent&, Archive&) {});
			});
	reg.registerComponent<CharacterControllerComponent>(
			"CharacterControllerComponent",
			[]() -> _own<Component> { return _own_mk<CharacterControllerComponent>(); },
			[](ComponentMetaBuilder<CharacterControllerComponent>& b) {
				b.serializableWhen([](const CharacterControllerComponent& character) {
					const CollisionShape& shape = character.getSettings().shape;
					return shape.isEmpty() || shape.isSerializable();
				});
				b.factoryFromArchive([](Archive& ar) -> _own<Component> {
					CharacterSettings settings;
					archiveCharacter(ar, settings);
					settings.shape = readShape(ar);
					return _own_mk<CharacterControllerComponent>(settings);
				});
				b.customSerializer(
						[](const CharacterControllerComponent& character, Archive& ar) {
							CharacterSettings settings = character.getSettings();
							archiveCharacter(ar, settings);
							if (!settings.shape.isEmpty()) writeShape(ar, settings.shape);
						},
						[](CharacterControllerComponent&, Archive&) {});
			});
}

_own<Component> readNetworkAnimation(Archive& ar) {
	auto animation = _own_mk<NetworkAnimationComponent>();
	bool ownerDrives = false;
	ar.field("ownerDrives", ownerDrives);
	animation->setOwnerDrives(ownerDrives);
	size_t count = 0;
	if (!ar.beginArray("shared", count)) return animation;
	for (size_t i = 0; i < count; i++) {
		if (!ar.beginArrayElement(i)) continue;
		NetworkAnimationComponent::Shared shared;
		ar.fieldEnum("kind", shared.kind);
		ar.field("name", shared.name);
		animation->share(shared.kind, shared.name);
		ar.endArrayElement();
	}
	ar.endArray();
	return animation;
}

void writeNetworkAnimation(const NetworkAnimationComponent& animation, Archive& ar) {
	bool ownerDrives = animation.getOwnerDrives();
	ar.field("ownerDrives", ownerDrives);
	size_t count = animation.getShared().size();
	if (!ar.beginArray("shared", count)) return;
	for (size_t i = 0; i < count; i++) {
		if (!ar.beginArrayElement(i)) continue;
		NetworkAnimationComponent::Shared shared = animation.getShared()[i];
		ar.fieldEnum("kind", shared.kind);
		ar.field("name", shared.name);
		ar.endArrayElement();
	}
	ar.endArray();
}

void registerAnimationComponents(ComponentRegistry& reg) {
	// A skeleton built in code has no file from which to load again.
	reg.registerComponent<SkeletalAnimationComponent>(
			"SkeletalAnimationComponent", {},
			[](ComponentMetaBuilder<SkeletalAnimationComponent>& b) {
				b.serializableWhen([](const SkeletalAnimationComponent& animation) {
					return !animation.getModelPath().empty();
				});
				b.factoryFromArchive([](Archive& ar) -> _own<Component> {
					std::string modelPath;
					bool rootMotion = false;
					ar.field("modelPath", modelPath);
					ar.field("autoApplyRootMotion", rootMotion);
					auto animation = _own_mk<SkeletalAnimationComponent>(modelPath);
					animation->setAutoApplyRootMotion(rootMotion);
					return animation;
				});
				b.customSerializer(
						[](const SkeletalAnimationComponent& animation, Archive& ar) {
							std::string modelPath = animation.getModelPath();
							bool rootMotion = animation.isAutoApplyRootMotionEnabled();
							ar.field("modelPath", modelPath);
							ar.field("autoApplyRootMotion", rootMotion);
						},
						[](SkeletalAnimationComponent&, Archive&) {});
			});
	reg.registerComponent<NetworkAnimationComponent>(
			"NetworkAnimationComponent",
			[]() -> _own<Component> { return _own_mk<NetworkAnimationComponent>(); },
			[](ComponentMetaBuilder<NetworkAnimationComponent>& b) {
				b.factoryFromArchive(readNetworkAnimation);
				b.customSerializer(
						writeNetworkAnimation, [](NetworkAnimationComponent&, Archive&) {});
			});
}

void registerEffectComponents(ComponentRegistry& reg) {
	// The texture of an emitter has no file name and is not saved.
	reg.registerComponent<ParticleEmitter>(
			"ParticleEmitter", [](ComponentMetaBuilder<ParticleEmitter>& b) {
				using E = ParticleEmitter;
				b.field<uint32_t>(
						"capacity",
						[](const E& e) { return static_cast<uint32_t>(e.getCapacity()); },
						[](E& e, const uint32_t& v) { e.setCapacity(v); });
				b.field<bool>(
						"playing", [](const E& e) { return e.isPlaying(); },
						[](E& e, const bool& v) { v ? e.play() : e.pause(); });
				b.field("looping", &E::isLooping, &E::setLooping);
				b.field("duration", &E::getDuration, &E::setDuration);
				b.field("spawnRate", &E::getSpawnRate, &E::setSpawnRate);
				b.field<Vector2>(
						"lifetime",
						[](const E& e) { return Vector2(e.getMinLifetime(), e.getMaxLifetime()); },
						[](E& e, const Vector2& v) { e.setLifetimeRange(v.x, v.y); });
				b.field<Vector2>(
						"speed",
						[](const E& e) {
							return Vector2(e.getMinInitialSpeed(), e.getMaxInitialSpeed());
						},
						[](E& e, const Vector2& v) { e.setInitialSpeedRange(v.x, v.y); });
				b.field<Vector3>(
						"direction", [](const E& e) { return e.getEmissionDirection(); },
						[](E& e, const Vector3& v) { e.setEmissionCone(v, e.getConeAngle()); });
				b.field<float>(
						"coneAngle", [](const E& e) { return e.getConeAngle(); },
						[](E& e, const float& v) {
							e.setEmissionCone(e.getEmissionDirection(), v);
						});
				b.field("gravity", &E::getGravity, &E::setGravity);
				b.field("drag", &E::getDrag, &E::setDrag);
				b.field("localSpace", &E::isLocalSpace, &E::setLocalSpace);
				b.field("offset", &E::getPositionOffset, &E::setPositionOffset);
				b.customSerializer(
						[](const E& e, Archive& ar) {
							ParticleBlendMode blend = e.getBlendMode();
							archiveEnum(ar, "blendMode", blend, ParticleBlendMode::Additive);
							std::vector<ParticleBurst> bursts = e.getBursts();
							archiveBursts(ar, bursts);
							Curve<Vector4> color = e.getColorOverLife();
							archiveCurve(ar, "colorOverLife", color);
							Curve<float> size = e.getSizeOverLife();
							archiveCurve(ar, "sizeOverLife", size);
						},
						[](E& e, Archive& ar) {
							ParticleBlendMode blend = e.getBlendMode();
							archiveEnum(ar, "blendMode", blend, ParticleBlendMode::Additive);
							e.setBlendMode(blend);
							std::vector<ParticleBurst> bursts;
							archiveBursts(ar, bursts);
							e.clearBursts();
							for (const ParticleBurst& burst : bursts) e.addBurst(burst);
							Curve<Vector4> color = e.getColorOverLife();
							archiveCurve(ar, "colorOverLife", color);
							e.setColorOverLife(std::move(color));
							Curve<float> size = e.getSizeOverLife();
							archiveCurve(ar, "sizeOverLife", size);
							e.setSizeOverLife(std::move(size));
						});
			});
	reg.registerComponent<AudioSourceComponent>(
			"AudioSourceComponent", [](ComponentMetaBuilder<AudioSourceComponent>& b) {
				using A = AudioSourceComponent;
				b.field("clip", &A::getClip, &A::setClip);
				b.field("bus", &A::getBus, &A::setBus);
				b.field("volume", &A::getVolume, &A::setVolume);
				b.field("pitch", &A::getPitch, &A::setPitch);
				b.field("pan", &A::getPan, &A::setPan);
				b.field("looping", &A::isLooping, &A::setLooping);
				b.field("streaming", &A::isStreaming, &A::setStreaming);
				b.field("spatialized", &A::isSpatialized, &A::setSpatialized);
				b.field("playOnInit", &A::getPlayOnInit, &A::setPlayOnInit);
				const auto archiveSpatial = [](Archive& ar, Audio3DSettings& s) {
					archiveEnum(
							ar, "attenuation", s.attenuation, AudioAttenuationModel::Exponential);
					ar.field("minDistance", s.minDistance);
					ar.field("maxDistance", s.maxDistance);
					ar.field("rolloff", s.rolloff);
					ar.field("minGain", s.minGain);
					ar.field("maxGain", s.maxGain);
					ar.field("dopplerFactor", s.dopplerFactor);
					ar.field("coneInnerAngle", s.coneInnerAngle);
					ar.field("coneOuterAngle", s.coneOuterAngle);
					ar.field("coneOuterGain", s.coneOuterGain);
				};
				b.customSerializer(
						[archiveSpatial](const A& source, Archive& ar) {
							Audio3DSettings settings = source.getSpatialSettings();
							archiveSpatial(ar, settings);
						},
						[archiveSpatial](A& source, Archive& ar) {
							Audio3DSettings settings = source.getSpatialSettings();
							archiveSpatial(ar, settings);
							source.setSpatialSettings(settings);
						});
			});
}

void archiveMaterial(Archive& ar, Material& m) {
	Vector4 baseColor = m.getBaseColor();
	float metallic = m.getMetallic(), roughness = m.getRoughness();
	Vector3 emissive = m.getEmissive();
	float emissiveStrength = m.getEmissiveStrength(), alphaCutoff = m.getAlphaCutoff();
	MaterialDomain domain = m.getDomain();
	BlendMode blend = m.getBlendMode();
	bool doubleSided = m.isDoubleSided(), castsShadows = m.castsShadows();
	ar.field("baseColor", baseColor);
	ar.field("metallic", metallic);
	ar.field("roughness", roughness);
	ar.field("emissive", emissive);
	ar.field("emissiveStrength", emissiveStrength);
	ar.field("alphaCutoff", alphaCutoff);
	archiveEnum(ar, "domain", domain, MaterialDomain::Unlit);
	archiveEnum(ar, "blendMode", blend, BlendMode::Additive);
	ar.field("doubleSided", doubleSided);
	ar.field("castsShadows", castsShadows);
	if (ar.mode() == ArchiveMode::Write) return;
	m.setBaseColor(baseColor).setMetallic(metallic).setRoughness(roughness);
	m.setEmissive(emissive).setEmissiveStrength(emissiveStrength).setAlphaCutoff(alphaCutoff);
	m.setDomain(domain)
			.setBlendMode(blend)
			.setDoubleSided(doubleSided)
			.setCastsShadows(castsShadows);
}

/** Textures and custom shaders have no file names: such overrides are not saved. */
bool isPlainMaterial(const Material& material) {
	if (typeid(material) != typeid(Material)) return false;
	for (uint8_t slot = 0; slot < static_cast<uint8_t>(TextureSlot::Count); slot++) {
		if (material.getTexture(static_cast<TextureSlot>(slot))) return false;
	}
	return true;
}

void writeMeshExtras(const MeshComponent& mesh, Archive& ar) {
	NavContribution navigation = mesh.getNavContribution();
	if (navigation != NavContribution::Auto) {
		archiveEnum(ar, "navContribution", navigation, NavContribution::Ignore);
	}
	std::vector<std::pair<uint32_t, Material*>> saved;
	const auto& overrides = mesh.getMaterialOverrides();
	for (size_t i = 0; i < overrides.size(); i++) {
		if (overrides[i] && isPlainMaterial(*overrides[i])) {
			saved.emplace_back(static_cast<uint32_t>(i), overrides[i].get());
		}
	}
	if (saved.empty()) return;
	size_t count = saved.size();
	if (!ar.beginArray("materials", count)) return;
	for (size_t i = 0; i < count; i++) {
		if (!ar.beginArrayElement(i)) continue;
		ar.field("mesh", saved[i].first);
		archiveMaterial(ar, *saved[i].second);
		ar.endArrayElement();
	}
	ar.endArray();
}

void readMeshExtras(MeshComponent& mesh, Archive& ar) {
	NavContribution navigation = mesh.getNavContribution();
	archiveEnum(ar, "navContribution", navigation, NavContribution::Ignore);
	mesh.setNavContribution(navigation);
	size_t count = 0;
	if (!ar.beginArray("materials", count)) return;
	for (size_t i = 0; i < count; i++) {
		if (!ar.beginArrayElement(i)) continue;
		uint32_t index = 0;
		ar.field("mesh", index);
		// The model may have changed since the scene was saved.
		if (index < mesh.getMeshes().size()) {
			_ref<Material> material = Material::create();
			archiveMaterial(ar, *material);
			mesh.setMaterial(static_cast<int>(index), std::move(material));
		}
		ar.endArrayElement();
	}
	ar.endArray();
}

}  // namespace

void registerBuiltinComponents() {
	static std::once_flag s_once;
	std::call_once(s_once, []() {
		auto& reg = ComponentRegistry::instance();

		registerPhysicsComponents(reg);
		registerEffectComponents(reg);
		registerAnimationComponents(reg);

		// ------------------------------------------------------ StreamedWorld
		reg.registerComponent<StreamedWorld>(
				"StreamedWorld", []() -> _own<Component> { return nullptr; },
				[](ComponentMetaBuilder<StreamedWorld>& b) {
					b.factoryFromArchive([](Archive& ar) -> _own<Component> {
						std::string stored;
						if (!ar.field("directory", stored) || stored.empty()) {
							throw std::runtime_error("StreamedWorld: scene is missing directory");
						}
						return _own_mk<StreamedWorld>(
								joinTerrainPath(terrainAssetDirectory(ar), stored));
					});
					b.customSerializer(
							[](const StreamedWorld& world, Archive& ar) {
								const std::string scene = terrainAssetDirectory(ar);
								std::string stored = world.getDirectory();
								if (!scene.empty()) stored = relativeTerrainPath(stored, scene);
								ar.field("directory", stored);
							},
							[](StreamedWorld&, Archive&) {});
				});

		// --------------------------------------------------- StreamingSource
		reg.registerComponent<StreamingSource>(
				"StreamingSource", [](ComponentMetaBuilder<StreamingSource>&) {});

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

		// -------------------------------------------------- FogVolumeComponent
		reg.registerComponent<FogVolumeComponent>(
				"FogVolumeComponent", [](ComponentMetaBuilder<FogVolumeComponent>& b) {
					b.enumField<FogVolumeShape>(
							"shape", [](const FogVolumeComponent& f) { return f.getShape(); },
							[](FogVolumeComponent& f, FogVolumeShape shape) { f.setShape(shape); });
					b.field("size", &FogVolumeComponent::getSize, &FogVolumeComponent::setSize);
					b.field("color", &FogVolumeComponent::getColor, &FogVolumeComponent::setColor);
					b.field("density", &FogVolumeComponent::getDensity,
							&FogVolumeComponent::setDensity);
					b.field("edgeSoftness", &FogVolumeComponent::getEdgeSoftness,
							&FogVolumeComponent::setEdgeSoftness);
					b.field("heightFalloff", &FogVolumeComponent::getHeightFalloff,
							&FogVolumeComponent::setHeightFalloff);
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
				b.customSerializer(writeMeshExtras, readMeshExtras);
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
					auto terrain = terrain_package::component(terrain_package::load(absolute));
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
					if (auto live = createLiveScript(ar)) return live;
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
				b.factoryFromArchive([](Archive& ar) -> _own<Component> {
					if (auto live = createLiveScript(ar)) return live;
					return _own_mk<DartScriptComponent>(nullptr, nullptr, nullptr, nullptr);
				});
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
