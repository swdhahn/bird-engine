#include "FoliagePrototype.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>

#include "../Application.h"
#include "../physics/CollisionShape.h"
#include "../renders/generic/Material.h"
#include "../renders/generic/Mesh.h"
#include "../util/ResourceManager.h"
#include "FoliageLodGenerator.h"
#include "FoliageMaterial.h"
#include "ImpostorAtlas.h"

namespace bird {

namespace {

std::vector<_ref<Mesh>> loadMeshes(const std::string& path) {
	if (path.empty()) throw std::invalid_argument("FoliagePrototype: the model path is empty");
	if (RESOURCE_MANAGER == nullptr) {
		throw std::logic_error("FoliagePrototype: no ResourceManager to load " + path);
	}
	std::vector<_ref<Mesh>> meshes = RESOURCE_MANAGER->loadMesh(path);
	if (meshes.empty()) throw std::runtime_error("FoliagePrototype: " + path + " has no meshes");
	return meshes;
}

void requireMeshes(const std::vector<_ref<Mesh>>& meshes) {
	if (meshes.empty()) throw std::invalid_argument("FoliagePrototype: a level needs meshes");
	for (const auto& mesh : meshes) {
		if (!mesh) throw std::invalid_argument("FoliagePrototype: a level holds a null mesh");
	}
}

void requirePositive(float value, const char* what) {
	if (!(value > 0.0f) || !std::isfinite(value)) {
		throw std::invalid_argument(
				std::string("FoliagePrototype: ") + what + " must be positive and finite");
	}
}

}  // namespace

FoliagePrototype::FoliagePrototype(const std::string& lod0Path)
	: m_name(lod0Path), m_vertexShader(FoliageMaterial::kStaticVertexShader) {
	appendLod(loadMeshes(lod0Path), 0.0f, lod0Path);
}

FoliagePrototype::~FoliagePrototype() = default;

_ref<FoliagePrototype> FoliagePrototype::create(const std::string& lod0Path) {
	return std::make_shared<FoliagePrototype>(lod0Path);
}

_ref<FoliagePrototype> FoliagePrototype::fromMeshes(std::vector<_ref<Mesh>> lod0Meshes) {
	requireMeshes(lod0Meshes);
	_ref<FoliagePrototype> prototype(new FoliagePrototype());
	prototype->m_name = "in-memory foliage";
	prototype->m_vertexShader = FoliageMaterial::kStaticVertexShader;
	prototype->appendLod(std::move(lod0Meshes), 0.0f, "");
	return prototype;
}

void FoliagePrototype::setName(const std::string& name) {
	m_name = name;
}

void FoliagePrototype::appendLod(
		std::vector<_ref<Mesh>> meshes, float screenSize, std::string path) {
	requireMeshes(meshes);
	if (m_lods.size() >= FOLIAGE_MAX_LODS) {
		throw std::invalid_argument("FoliagePrototype: at most " +
									std::to_string(FOLIAGE_MAX_LODS) + " levels of detail");
	}
	Lod lod;
	lod.meshes = std::move(meshes);
	lod.screenSize = screenSize;
	lod.path = std::move(path);
	m_lods.push_back(std::move(lod));
	if (m_lods.size() == 1) {
		recomputeBounds();
		// Level 0 alone: hand over at 8% of the screen by default.
		m_lods[0].screenSize = 0.08f;
	}
	touch();
}

uint32_t FoliagePrototype::addLod(const std::string& path, float screenSize) {
	const uint32_t index = addLodMeshes(loadMeshes(path), screenSize);
	m_lods[index].path = path;
	return index;
}

uint32_t FoliagePrototype::addLodMeshes(std::vector<_ref<Mesh>> meshes, float screenSize) {
	requirePositive(screenSize, "screenSize");
	if (!m_lods.empty() && screenSize >= m_lods.back().screenSize) {
		throw std::invalid_argument(
				"FoliagePrototype: each level's screen size must be below the previous level's");
	}
	appendLod(std::move(meshes), screenSize, "");
	return static_cast<uint32_t>(m_lods.size() - 1);
}

uint32_t FoliagePrototype::generateLods(uint32_t count) {
	if (count == 0 || count > FOLIAGE_MAX_LODS) {
		throw std::invalid_argument("FoliagePrototype::generateLods: count must lie in [1, " +
									std::to_string(FOLIAGE_MAX_LODS) + "]");
	}
	m_lods.resize(1);
	float ratio = 1.0f;
	float screenSize = m_lods[0].screenSize;
	for (uint32_t level = 1; level < count; level++) {
		ratio *= 0.5f;
		screenSize *= 0.5f;
		std::vector<_ref<Mesh>> simplified;
		simplified.reserve(m_lods[0].meshes.size());
		for (const auto& mesh : m_lods[0].meshes) {
			simplified.push_back(foliage::simplifyMesh(mesh, ratio));
		}
		Lod lod;
		lod.meshes = std::move(simplified);
		lod.screenSize = screenSize;
		m_lods.push_back(std::move(lod));
	}
	touch();
	return static_cast<uint32_t>(m_lods.size());
}

void FoliagePrototype::setLodScreenSize(uint32_t lod, float screenSize) {
	if (lod >= m_lods.size()) throw std::out_of_range("FoliagePrototype: bad level of detail");
	requirePositive(screenSize, "screenSize");
	m_lods[lod].screenSize = screenSize;
	touch();
}

float FoliagePrototype::getLodScreenSize(uint32_t lod) const {
	if (lod >= m_lods.size()) throw std::out_of_range("FoliagePrototype: bad level of detail");
	return m_lods[lod].screenSize;
}

const std::string& FoliagePrototype::getLodPath(uint32_t lod) const {
	if (lod >= m_lods.size()) throw std::out_of_range("FoliagePrototype: bad level of detail");
	return m_lods[lod].path;
}

uint32_t FoliagePrototype::getLodTriangleCount(uint32_t lod) const {
	uint32_t total = 0;
	for (const auto& mesh : getLodMeshes(lod)) total += foliage::triangleCount(*mesh);
	return total;
}

const std::vector<_ref<Mesh>>& FoliagePrototype::getLodMeshes(uint32_t lod) const {
	if (lod >= m_lods.size()) throw std::out_of_range("FoliagePrototype: bad level of detail");
	return m_lods[lod].meshes;
}

void FoliagePrototype::setMaterial(_ref<Material> material) {
	m_material = std::move(material);
	touch();
}

void FoliagePrototype::setVertexShader(const std::string& path) {
	if (path.empty())
		throw std::invalid_argument("FoliagePrototype: the vertex shader path is empty");
	m_vertexShader = path;
	touch();
}

Material* FoliagePrototype::materialFor(uint32_t lod, uint32_t subMesh) const {
	if (m_material) return m_material.get();
	const auto& meshes = getLodMeshes(lod);
	if (subMesh >= meshes.size()) return nullptr;
	return meshes[subMesh]->getMaterial().get();
}

void FoliagePrototype::setDensityFalloff(float startDistance, float endDistance, float floor) {
	if (!(startDistance >= 0.0f) || !std::isfinite(startDistance)) {
		throw std::invalid_argument("FoliagePrototype: density start must be >= 0");
	}
	if (!(endDistance > startDistance) || !std::isfinite(endDistance)) {
		throw std::invalid_argument("FoliagePrototype: density end must exceed its start");
	}
	if (!(floor > 0.0f) || floor > 1.0f) {
		throw std::invalid_argument("FoliagePrototype: density floor must lie in (0, 1]");
	}
	m_densityStart = startDistance;
	m_densityEnd = endDistance;
	m_densityFloor = floor;
}

void FoliagePrototype::setDensityFadeWidth(float width) {
	if (!(width > 0.0f) || width > 1.0f) {
		throw std::invalid_argument("FoliagePrototype: density fade width must lie in (0, 1]");
	}
	m_densityFadeWidth = width;
}

void FoliagePrototype::setCrossfadeWidth(float meters) {
	if (!(meters >= 0.0f) || !std::isfinite(meters)) {
		throw std::invalid_argument("FoliagePrototype: crossfade width must be >= 0");
	}
	m_crossfadeWidth = meters;
}

void FoliagePrototype::setMaxDrawDistance(float meters) {
	requirePositive(meters, "maxDrawDistance");
	m_maxDrawDistance = meters;
}

void FoliagePrototype::setImpostorMode(FoliageImpostorMode mode) {
	if (mode == m_impostorMode) return;
	m_impostorMode = mode;
	m_impostorAtlas.reset();
	touch();
}

void FoliagePrototype::setImpostorFrameSize(uint32_t pixels) {
	if (pixels < 32 || pixels > 512 || (pixels & (pixels - 1)) != 0) {
		throw std::invalid_argument(
				"FoliagePrototype: impostor frame size must be a power of two in [32, 512]");
	}
	m_impostorFrameSize = pixels;
	m_impostorAtlas.reset();
	touch();
}

void FoliagePrototype::_setImpostorAtlas(std::shared_ptr<ImpostorAtlas> atlas) {
	m_impostorAtlas = std::move(atlas);
}

void FoliagePrototype::setCastShadows(bool castShadows) {
	m_castShadows = castShadows;
}

void FoliagePrototype::setShadowDistance(float meters) {
	requirePositive(meters, "shadowDistance");
	m_shadowDistance = meters;
}

void FoliagePrototype::setShadowLodBias(uint32_t bias) {
	m_shadowLodBias = bias;
}

void FoliagePrototype::setSwayAmplitude(float meters) {
	if (!(meters >= 0.0f) || !std::isfinite(meters)) {
		throw std::invalid_argument("FoliagePrototype: sway amplitude must be >= 0");
	}
	m_swayAmplitude = meters;
}

void FoliagePrototype::setTranslucency(float amount) {
	if (!(amount >= 0.0f) || amount > 1.0f) {
		throw std::invalid_argument("FoliagePrototype: translucency must lie in [0, 1]");
	}
	m_translucency = amount;
}

void FoliagePrototype::setInteractionStrength(float strength) {
	if (!(strength >= 0.0f) || !std::isfinite(strength)) {
		throw std::invalid_argument("FoliagePrototype: interaction strength must be >= 0");
	}
	m_interactionStrength = strength;
}

void FoliagePrototype::setCollision(FoliageCollisionKind kind, float radius, float height) {
	const bool capsule =
			kind == FoliageCollisionKind::Capsule || kind == FoliageCollisionKind::Sensor;
	if (capsule) {
		requirePositive(radius, "collision radius");
		if (!(height >= 2.0f * radius) || !std::isfinite(height)) {
			throw std::invalid_argument(
					"FoliagePrototype: collision height must be at least twice the radius");
		}
	}
	m_collisionMesh = kind == FoliageCollisionKind::Mesh
			? std::make_shared<const CollisionShape>(
					  CollisionShape::triangleMesh(m_lods.front().meshes))
			: nullptr;
	m_collisionKind = kind;
	m_collisionRadius = capsule ? radius : 0.0f;
	m_collisionHeight = capsule ? height : 0.0f;
	touch();
}

void FoliagePrototype::setChunkSize(float meters) {
	requirePositive(meters, "chunk size");
	m_chunkSize = meters;
	m_chunkSizeExplicit = true;
}

float FoliagePrototype::getBoundingRadius() const {
	if (m_localBounds.isEmpty()) return 0.5f;
	return std::max(glm::length(m_localBounds.extents()), 0.01f);
}

float FoliagePrototype::getHeight() const {
	if (m_localBounds.isEmpty()) return 1.0f;
	return std::max(m_localBounds.max.y, 0.01f);
}

void FoliagePrototype::recomputeBounds() {
	AABB bounds;
	for (const auto& mesh : m_lods.front().meshes) bounds.expand(mesh->getLocalBounds());
	m_localBounds = bounds;
	if (!m_chunkSizeExplicit) m_chunkSize = getHeight() < 4.0f ? 16.0f : 64.0f;
}

}  // namespace bird
