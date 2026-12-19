#include "FoliageSystem.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>

#include "../Application.h"
#include "../physics/CollisionShape.h"
#include "../physics/RigidBodyComponent.h"
#include "../renders/GraphicsPipeline.h"
#include "../renders/generic/FrustumCuller.h"
#include "../scene/Camera.h"
#include "../scene/Scene.h"
#include "../scene/SpatialPartition.h"
#include "../terrain/TerrainComponent.h"
#include "FoliageInteractor.h"
#include "FoliagePackage.h"

namespace bird {

namespace {

/** Coarse cells span this many chunks per side. */
constexpr int32_t kSuperCellChunks = 8;
/** Collision bodies release only beyond this multiple of the radius (hysteresis). */
constexpr float kCollisionReleaseFactor = 1.25f;

int32_t floorToCell(float coordinate, float size) {
	return static_cast<int32_t>(std::floor(coordinate / size));
}

int32_t floorDiv(int32_t value, int32_t divisor) {
	int32_t q = value / divisor;
	if ((value % divisor != 0) && ((value < 0) != (divisor < 0))) q--;
	return q;
}

bool rayIntersectsBox(const Vector3& origin, const Vector3& inverseDirection, const AABB& box,
		float maxDistance) {
	float tMin = 0.0f;
	float tMax = maxDistance;
	for (int axis = 0; axis < 3; axis++) {
		const float t1 = (box.min[axis] - origin[axis]) * inverseDirection[axis];
		const float t2 = (box.max[axis] - origin[axis]) * inverseDirection[axis];
		tMin = std::max(tMin, std::min(t1, t2));
		tMax = std::min(tMax, std::max(t1, t2));
	}
	return tMin <= tMax;
}

/** Smallest t >= 0 where the ray meets a sphere, or a negative value. */
float raySphere(
		const Vector3& origin, const Vector3& direction, const Vector3& center, float radius) {
	const Vector3 oc = origin - center;
	const float b = glm::dot(oc, direction);
	const float c = glm::dot(oc, oc) - radius * radius;
	const float discriminant = b * b - c;
	if (discriminant < 0.0f) return -1.0f;
	const float root = std::sqrt(discriminant);
	const float t0 = -b - root;
	if (t0 >= 0.0f) return t0;
	const float t1 = -b + root;
	return t1 >= 0.0f ? 0.0f : -1.0f;  // origin inside: hit at 0
}

/** Smallest t >= 0 where the ray meets a capsule (segment a-b, radius r), or negative. */
float rayCapsule(const Vector3& origin, const Vector3& direction, const Vector3& a,
		const Vector3& b, float radius) {
	const Vector3 axis = b - a;
	const float axisLength2 = glm::dot(axis, axis);
	float best = -1.0f;
	auto consider = [&best](float t) {
		if (t >= 0.0f && (best < 0.0f || t < best)) best = t;
	};
	if (axisLength2 > 1e-10f) {
		// Infinite cylinder, then clip to the segment.
		const Vector3 ao = origin - a;
		const float dAxis = glm::dot(direction, axis);
		const float oAxis = glm::dot(ao, axis);
		const float qa = axisLength2 - dAxis * dAxis;
		const float qb = axisLength2 * glm::dot(ao, direction) - oAxis * dAxis;
		const float qc =
				axisLength2 * glm::dot(ao, ao) - oAxis * oAxis - radius * radius * axisLength2;
		const float h = qb * qb - qa * qc;
		if (qa > 1e-10f && h >= 0.0f) {
			const float t = (-qb - std::sqrt(h)) / qa;
			const float y = oAxis + t * dAxis;
			if (y > 0.0f && y < axisLength2) consider(t);
		}
	}
	consider(raySphere(origin, direction, a, radius));
	consider(raySphere(origin, direction, b, radius));
	return best;
}

uint32_t hashCell(int32_t x, int32_t z, uint32_t seed) {
	uint32_t h = static_cast<uint32_t>(x) * 0x8DA6B343u ^ static_cast<uint32_t>(z) * 0xD8163841u ^
				 seed * 0xCB1AB31Fu;
	h ^= h >> 16;
	h *= 0x7FEB352Du;
	h ^= h >> 15;
	h *= 0x846CA68Bu;
	h ^= h >> 16;
	return h;
}

float unitFromHash(uint32_t h) {
	return static_cast<float>(h >> 8) * (1.0f / 16777216.0f);
}

}  // namespace

FoliageSystem::FoliageSystem() = default;

FoliageSystem::~FoliageSystem() {
	if (m_registered && APPLICATION && APPLICATION->getGraphicsPipeline()) {
		APPLICATION->getGraphicsPipeline()->removeFoliageSystem(this);
	}
}

void FoliageSystem::init() {
	if (dynamic_cast<Scene*>(world_object()) == nullptr) {
		throw std::logic_error("FoliageSystem: attach the system to a Scene object");
	}
	if (APPLICATION && APPLICATION->getGraphicsPipeline()) {
		APPLICATION->getGraphicsPipeline()->addFoliageSystem(this);
		m_registered = true;
	}
}

void FoliageSystem::deinit() {
	releaseAllCollision();
	if (m_registered && APPLICATION && APPLICATION->getGraphicsPipeline()) {
		APPLICATION->getGraphicsPipeline()->removeFoliageSystem(this);
	}
	m_registered = false;
}

void FoliageSystem::process(float) {
	updateCollision();
}

// ------------------------------------------------------------ prototypes

uint32_t FoliageSystem::addPrototype(_ref<FoliagePrototype> prototype) {
	if (!prototype) throw std::invalid_argument("FoliageSystem::addPrototype: prototype is null");
	Layer layer;
	layer.prototype = std::move(prototype);
	layer.chunkSize = layer.prototype->getChunkSize();
	m_layers.push_back(std::move(layer));
	m_prototypeRevision++;
	return static_cast<uint32_t>(m_layers.size() - 1);
}

FoliageSystem::Layer& FoliageSystem::layer(uint32_t prototypeId) {
	if (prototypeId >= m_layers.size() || !m_layers[prototypeId].prototype) {
		throw std::out_of_range("FoliageSystem: unknown prototype " + std::to_string(prototypeId));
	}
	return m_layers[prototypeId];
}

const FoliageSystem::Layer& FoliageSystem::layer(uint32_t prototypeId) const {
	return const_cast<FoliageSystem*>(this)->layer(prototypeId);
}

_ref<FoliagePrototype> FoliageSystem::getPrototype(uint32_t prototypeId) const {
	return layer(prototypeId).prototype;
}

void FoliageSystem::removePrototype(uint32_t prototypeId) {
	Layer& target = layer(prototypeId);
	for (Chunk& chunk : target.chunks) releaseCollision(chunk);
	Layer empty;
	empty.gpuRevision = target.gpuRevision + 1;
	target = std::move(empty);
	m_prototypeRevision++;
}

// ------------------------------------------------------------- instances

FoliageSystem::Chunk& FoliageSystem::chunkFor(Layer& layer, const Vector3& position) {
	const int32_t x = floorToCell(position.x, layer.chunkSize);
	const int32_t z = floorToCell(position.z, layer.chunkSize);
	const uint64_t key = HashedGridSpatialPartition::cellKey(0, x, z);
	auto found = layer.chunkLookup.find(key);
	if (found != layer.chunkLookup.end()) return layer.chunks[found->second];
	Chunk chunk;
	chunk.x = x;
	chunk.z = z;
	layer.chunks.push_back(std::move(chunk));
	layer.chunkLookup[key] = static_cast<uint32_t>(layer.chunks.size() - 1);
	return layer.chunks.back();
}

Vector3 FoliageSystem::instanceCenter(const Layer& layer, const FoliageInstance& instance) const {
	return instance.position +
		   instance.rotation * (layer.prototype->getLocalBounds().center() * instance.scale);
}

float FoliageSystem::instanceRadius(const Layer& layer, const FoliageInstance& instance) const {
	return layer.prototype->getBoundingRadius() * instance.scale;
}

void FoliageSystem::recomputeChunkBounds(const Layer& layer, Chunk& chunk) const {
	AABB bounds;
	const float sway = layer.prototype->getSwayAmplitude();
	for (const FoliageInstance& instance : chunk.instances) {
		const Vector3 center = instanceCenter(layer, instance);
		const float radius = instanceRadius(layer, instance) + sway;
		bounds.expand(center - Vector3(radius));
		bounds.expand(center + Vector3(radius));
	}
	chunk.bounds = bounds;
}

void FoliageSystem::insert(Layer& layer, const FoliageInstance& instance) {
	Chunk& chunk = chunkFor(layer, instance.position);
	const auto position = std::lower_bound(chunk.instances.begin(), chunk.instances.end(),
			instance.rank,
			[](const FoliageInstance& existing, float rank) { return existing.rank < rank; });
	chunk.instances.insert(position, instance);
	const Vector3 center = instanceCenter(layer, instance);
	const float radius = instanceRadius(layer, instance) + layer.prototype->getSwayAmplitude();
	chunk.bounds.expand(center - Vector3(radius));
	chunk.bounds.expand(center + Vector3(radius));
	layer.instanceChunk[instance.id] = HashedGridSpatialPartition::cellKey(0, chunk.x, chunk.z);
	chunk.collisionDirty = true;
	layer.layoutDirty = true;
}

uint32_t FoliageSystem::addInstances(uint32_t prototypeId, const std::vector<float>& packed) {
	Layer& target = layer(prototypeId);
	if (packed.size() % FOLIAGE_INSTANCE_FLOATS != 0) {
		throw std::invalid_argument(
				"FoliageSystem::addInstances: the list length must be a multiple of 8");
	}
	const size_t count = packed.size() / FOLIAGE_INSTANCE_FLOATS;
	// Validate everything first, so a bad entry adds nothing.
	std::vector<FoliageInstance> parsed;
	parsed.reserve(count);
	const uint32_t firstId = target.nextId;
	for (size_t i = 0; i < count; i++) {
		parsed.push_back(foliage::fromFloats(&packed[i * FOLIAGE_INSTANCE_FLOATS],
				Vector3(0.0f, 1.0f, 0.0f), firstId + static_cast<uint32_t>(i)));
	}
	for (const FoliageInstance& instance : parsed) insert(target, instance);
	target.nextId += static_cast<uint32_t>(count);
	return firstId;
}

uint32_t FoliageSystem::addInstance(
		uint32_t prototypeId, const Vector3& position, float yaw, float scale) {
	return addInstances(
			prototypeId, {position.x, position.y, position.z, yaw, scale, 0.5f, 0.0f, 0.0f});
}

uint32_t FoliageSystem::scatterOnTerrain(
		TerrainComponent* terrain, uint32_t prototypeId, const FoliageScatterSettings& settings) {
	if (terrain == nullptr)
		throw std::invalid_argument("FoliageSystem::scatterOnTerrain: terrain is null");
	Layer& target = layer(prototypeId);
	if (!(settings.density > 0.0f) || !std::isfinite(settings.density)) {
		throw std::invalid_argument("FoliageScatterSettings: density must be positive");
	}
	if (settings.splatLayer > 3 || settings.splatLayer < -1) {
		throw std::invalid_argument("FoliageScatterSettings: splatLayer must be -1 or 0 to 3");
	}
	if (!(settings.minScale > 0.0f) || settings.maxScale < settings.minScale) {
		throw std::invalid_argument("FoliageScatterSettings: need 0 < minScale <= maxScale");
	}
	const HeightField& field = terrain->getHeightField();
	const Vector3 origin = terrain->getOrigin();
	const float sizeX = field.getSizeX();
	const float sizeZ = field.getSizeZ();
	const float spacing = 1.0f / std::sqrt(settings.density);
	const int32_t cellsX = static_cast<int32_t>(std::floor(sizeX / spacing));
	const int32_t cellsZ = static_cast<int32_t>(std::floor(sizeZ / spacing));
	const float minSlopeCos =
			std::cos(glm::radians(std::clamp(settings.maxSlopeDegrees, 0.0f, 90.0f)));
	const TerrainSplatMap& splat = terrain->getMaterial().getSplatMap();
	const float alignment = std::clamp(settings.groundAlignment, 0.0f, 1.0f);

	if (settings.areaMax.x < settings.areaMin.x || settings.areaMax.y < settings.areaMin.y) {
		throw std::invalid_argument("FoliageScatterSettings: areaMax must not be below areaMin");
	}
	// Grid cells overlapping the requested area (cells stay anchored to the
	// terrain origin, so a sub-area places exactly what a full scatter would).
	auto cellRange = [spacing](float origin, float low, float high, int32_t cells) {
		const float first = std::floor((std::max(low, origin) - origin) / spacing);
		const float last = std::ceil((std::min(high, origin + cells * spacing) - origin) / spacing);
		return std::make_pair(
				static_cast<int32_t>(std::clamp(first, 0.0f, static_cast<float>(cells))),
				static_cast<int32_t>(std::clamp(last, 0.0f, static_cast<float>(cells))));
	};
	const auto [beginX, endX] = cellRange(origin.x, settings.areaMin.x, settings.areaMax.x, cellsX);
	const auto [beginZ, endZ] = cellRange(origin.z, settings.areaMin.y, settings.areaMax.y, cellsZ);

	std::vector<FoliageInstance> placed;
	for (int32_t cz = beginZ; cz < endZ; cz++) {
		for (int32_t cx = beginX; cx < endX; cx++) {
			if (placed.size() >= settings.maxInstances) break;
			const uint32_t h0 = hashCell(cx, cz, settings.seed);
			const uint32_t h1 = hashCell(cx, cz, settings.seed ^ 0x51ED270Bu);
			const uint32_t h2 = hashCell(cx, cz, settings.seed ^ 0x2C1B3C6Du);
			const float x = origin.x + (static_cast<float>(cx) + unitFromHash(h0)) * spacing;
			const float z = origin.z + (static_cast<float>(cz) + unitFromHash(h1)) * spacing;
			if (x < settings.areaMin.x || x > settings.areaMax.x || z < settings.areaMin.y ||
					z > settings.areaMax.y) {
				continue;
			}
			if (settings.splatLayer >= 0) {
				const float u = std::clamp((x - origin.x) / sizeX, 0.0f, 1.0f);
				const float v = std::clamp((z - origin.z) / sizeZ, 0.0f, 1.0f);
				const uint32_t tx = static_cast<uint32_t>(std::lround(u * (splat.getWidth() - 1)));
				const uint32_t ty = static_cast<uint32_t>(std::lround(v * (splat.getHeight() - 1)));
				const float weight = splat.getWeights(tx, ty)[settings.splatLayer];
				const float probability = std::clamp(
						weight / std::max(settings.splatWeightForFull, 1e-3f), 0.0f, 1.0f);
				if (unitFromHash(h2) >= probability) continue;
			}
			const float y = terrain->getHeightAt(x, z);
			if (y < settings.minHeight || y > settings.maxHeight) continue;
			const Vector3 normal = terrain->getNormalAt(x, z);
			if (normal.y < minSlopeCos) continue;
			const uint32_t h3 = hashCell(cx, cz, settings.seed ^ 0x9E3779B9u);
			const uint32_t h4 = hashCell(cx, cz, settings.seed ^ 0x85EBCA6Bu);
			const float values[FOLIAGE_INSTANCE_FLOATS] = {x, y, z,
					unitFromHash(h3) * 6.28318530718f,
					settings.minScale + (settings.maxScale - settings.minScale) * unitFromHash(h4),
					unitFromHash(h4 ^ h3), alignment, 0.0f};
			placed.push_back(foliage::fromFloats(
					values, normal, target.nextId + static_cast<uint32_t>(placed.size())));
		}
	}
	for (const FoliageInstance& instance : placed) insert(target, instance);
	target.nextId += static_cast<uint32_t>(placed.size());
	return static_cast<uint32_t>(placed.size());
}

void FoliageSystem::markEdited(Layer& layer, Chunk& chunk) {
	recomputeChunkBounds(layer, chunk);
	chunk.collisionDirty = true;
	layer.layoutDirty = true;
}

bool FoliageSystem::removeInstance(uint32_t prototypeId, uint32_t instanceId) {
	Layer& target = layer(prototypeId);
	auto found = target.instanceChunk.find(instanceId);
	if (found == target.instanceChunk.end()) return false;
	Chunk& chunk = target.chunks[target.chunkLookup.at(found->second)];
	auto it = std::find_if(chunk.instances.begin(), chunk.instances.end(),
			[instanceId](const FoliageInstance& i) { return i.id == instanceId; });
	if (it == chunk.instances.end()) return false;
	chunk.instances.erase(it);
	target.instanceChunk.erase(found);
	markEdited(target, chunk);
	eraseEmptyChunks(target);
	return true;
}

uint32_t FoliageSystem::removeWhere(
		const Vector3& center, float radius, int32_t prototypeId, bool horizontal) {
	if (!(radius >= 0.0f)) throw std::invalid_argument("FoliageSystem: radius must be >= 0");
	uint32_t removed = 0;
	const float radius2 = radius * radius;
	for (uint32_t id = 0; id < m_layers.size(); id++) {
		if (prototypeId >= 0 && static_cast<uint32_t>(prototypeId) != id) continue;
		Layer& target = m_layers[id];
		if (!target.prototype) continue;
		bool any = false;
		for (Chunk& chunk : target.chunks) {
			Vector3 probe = center;
			if (horizontal) probe.y = std::clamp(center.y, chunk.bounds.min.y, chunk.bounds.max.y);
			if (foliage::nearestDistance(chunk.bounds, probe) > radius) continue;
			const size_t before = chunk.instances.size();
			chunk.instances.erase(std::remove_if(chunk.instances.begin(), chunk.instances.end(),
										  [&](const FoliageInstance& instance) {
											  Vector3 d = instance.position - center;
											  if (horizontal) d.y = 0.0f;
											  if (glm::dot(d, d) > radius2) return false;
											  target.instanceChunk.erase(instance.id);
											  return true;
										  }),
					chunk.instances.end());
			if (chunk.instances.size() != before) {
				removed += static_cast<uint32_t>(before - chunk.instances.size());
				markEdited(target, chunk);
				any = true;
			}
		}
		if (any) eraseEmptyChunks(target);
	}
	return removed;
}

uint32_t FoliageSystem::removeInstancesInSphere(
		const Vector3& center, float radius, int32_t prototypeId) {
	return removeWhere(center, radius, prototypeId, false);
}

uint32_t FoliageSystem::removeInstancesInRadius(
		const Vector3& center, float radius, int32_t prototypeId) {
	return removeWhere(center, radius, prototypeId, true);
}

uint32_t FoliageSystem::countInstancesInRadius(
		const Vector3& center, float radius, int32_t prototypeId) const {
	if (!(radius >= 0.0f)) throw std::invalid_argument("FoliageSystem: radius must be >= 0");
	uint32_t count = 0;
	const float radius2 = radius * radius;
	for (uint32_t id = 0; id < m_layers.size(); id++) {
		if (prototypeId >= 0 && static_cast<uint32_t>(prototypeId) != id) continue;
		const Layer& target = m_layers[id];
		if (!target.prototype) continue;
		for (const Chunk& chunk : target.chunks) {
			Vector3 probe = center;
			probe.y = std::clamp(center.y, chunk.bounds.min.y, chunk.bounds.max.y);
			if (foliage::nearestDistance(chunk.bounds, probe) > radius) continue;
			for (const FoliageInstance& instance : chunk.instances) {
				const float dx = instance.position.x - center.x;
				const float dz = instance.position.z - center.z;
				if (dx * dx + dz * dz <= radius2) count++;
			}
		}
	}
	return count;
}

void FoliageSystem::clearInstances(uint32_t prototypeId) {
	Layer& target = layer(prototypeId);
	for (Chunk& chunk : target.chunks) releaseCollision(chunk);
	target.chunks.clear();
	target.chunkLookup.clear();
	target.instanceChunk.clear();
	target.superCells.clear();
	target.layoutDirty = true;
}

void FoliageSystem::eraseEmptyChunks(Layer& layer) {
	bool erased = false;
	for (size_t i = 0; i < layer.chunks.size();) {
		if (!layer.chunks[i].instances.empty()) {
			i++;
			continue;
		}
		releaseCollision(layer.chunks[i]);
		layer.chunks[i] = std::move(layer.chunks.back());
		layer.chunks.pop_back();
		erased = true;
	}
	if (!erased) return;
	layer.chunkLookup.clear();
	for (uint32_t i = 0; i < layer.chunks.size(); i++) {
		layer.chunkLookup[HashedGridSpatialPartition::cellKey(
				0, layer.chunks[i].x, layer.chunks[i].z)] = i;
	}
	layer.layoutDirty = true;
}

uint32_t FoliageSystem::getInstanceCount(uint32_t prototypeId) const {
	return static_cast<uint32_t>(layer(prototypeId).instanceChunk.size());
}

uint32_t FoliageSystem::getTotalInstanceCount() const {
	uint32_t total = 0;
	for (const Layer& entry : m_layers) total += static_cast<uint32_t>(entry.instanceChunk.size());
	return total;
}

Vector3 FoliageSystem::getInstancePosition(uint32_t prototypeId, uint32_t instanceId) const {
	const Layer& target = layer(prototypeId);
	auto found = target.instanceChunk.find(instanceId);
	if (found == target.instanceChunk.end()) {
		throw std::out_of_range("FoliageSystem: unknown instance " + std::to_string(instanceId));
	}
	const Chunk& chunk = target.chunks[target.chunkLookup.at(found->second)];
	for (const FoliageInstance& instance : chunk.instances) {
		if (instance.id == instanceId) return instance.position;
	}
	throw std::out_of_range("FoliageSystem: unknown instance " + std::to_string(instanceId));
}

std::vector<float> FoliageSystem::getInstances(uint32_t prototypeId) const {
	const Layer& target = layer(prototypeId);
	std::vector<float> out;
	out.reserve(target.instanceChunk.size() * FOLIAGE_INSTANCE_FLOATS);
	for (const Chunk& chunk : target.chunks) {
		for (const FoliageInstance& instance : chunk.instances) {
			float values[FOLIAGE_INSTANCE_FLOATS];
			foliage::toFloats(instance, values);
			out.insert(out.end(), values, values + FOLIAGE_INSTANCE_FLOATS);
		}
	}
	return out;
}

uint32_t FoliageSystem::getChunkCount(uint32_t prototypeId) const {
	return static_cast<uint32_t>(layer(prototypeId).chunks.size());
}

std::optional<FoliageHit> FoliageSystem::raycast(
		const Vector3& origin, const Vector3& direction, float maxDistance) const {
	const float length = glm::length(direction);
	if (!(length > 1e-8f)) throw std::invalid_argument("FoliageSystem::raycast: zero direction");
	if (!(maxDistance >= 0.0f))
		throw std::invalid_argument("FoliageSystem::raycast: negative distance");
	const Vector3 dir = direction / length;
	const Vector3 inverse(1.0f / (std::abs(dir.x) > 1e-12f ? dir.x : 1e-12f),
			1.0f / (std::abs(dir.y) > 1e-12f ? dir.y : 1e-12f),
			1.0f / (std::abs(dir.z) > 1e-12f ? dir.z : 1e-12f));
	std::optional<FoliageHit> best;
	for (uint32_t id = 0; id < m_layers.size(); id++) {
		const Layer& target = m_layers[id];
		if (!target.prototype) continue;
		const FoliagePrototype& prototype = *target.prototype;
		const bool capsule = prototype.getCollisionKind() != FoliageCollisionKind::None;
		for (const Chunk& chunk : target.chunks) {
			const float limit = best ? best->distance : maxDistance;
			if (!rayIntersectsBox(origin, inverse, chunk.bounds, limit)) continue;
			for (const FoliageInstance& instance : chunk.instances) {
				float t;
				if (capsule) {
					const float radius = prototype.getCollisionRadius() * instance.scale;
					const float height = prototype.getCollisionHeight() * instance.scale;
					const Vector3 up = instance.rotation * Vector3(0.0f, 1.0f, 0.0f);
					const Vector3 a = instance.position + up * radius;
					const Vector3 b = instance.position + up * std::max(height - radius, radius);
					t = rayCapsule(origin, dir, a, b, radius);
				} else {
					t = raySphere(origin, dir, instanceCenter(target, instance),
							instanceRadius(target, instance));
				}
				if (t < 0.0f || t > maxDistance || (best && t >= best->distance)) continue;
				FoliageHit hit;
				hit.prototypeId = id;
				hit.instanceId = instance.id;
				hit.instancePosition = instance.position;
				hit.point = origin + dir * t;
				hit.distance = t;
				best = hit;
			}
		}
	}
	return best;
}

// --------------------------------------------------------------- layout

void FoliageSystem::rebuildLayout(Layer& layer) {
	// Deterministic order (by cell) keeps GPU uploads stable across runs.
	std::sort(layer.chunks.begin(), layer.chunks.end(),
			[](const Chunk& a, const Chunk& b) { return a.z != b.z ? a.z < b.z : a.x < b.x; });
	layer.chunkLookup.clear();
	layer.superCells.clear();
	layer.gpu.clear();
	size_t total = 0;
	for (const Chunk& chunk : layer.chunks) total += chunk.instances.size();
	layer.gpu.reserve(total);
	for (uint32_t i = 0; i < layer.chunks.size(); i++) {
		Chunk& chunk = layer.chunks[i];
		layer.chunkLookup[HashedGridSpatialPartition::cellKey(0, chunk.x, chunk.z)] = i;
		chunk.gpuOffset = static_cast<uint32_t>(layer.gpu.size());
		for (const FoliageInstance& instance : chunk.instances) {
			layer.gpu.push_back(foliage::pack(instance));
		}
		const uint64_t superKey = HashedGridSpatialPartition::cellKey(
				1, floorDiv(chunk.x, kSuperCellChunks), floorDiv(chunk.z, kSuperCellChunks));
		SuperCell& cell = layer.superCells[superKey];
		cell.bounds.expand(chunk.bounds);
		cell.chunks.push_back(i);
	}
	layer.layoutDirty = false;
	layer.gpuRevision++;
}

const std::vector<FoliageInstanceGpu>& FoliageSystem::gpuInstances(uint32_t prototypeId) {
	static const std::vector<FoliageInstanceGpu> kEmpty;
	if (prototypeId >= m_layers.size() || !m_layers[prototypeId].prototype) return kEmpty;
	Layer& target = m_layers[prototypeId];
	if (target.layoutDirty) rebuildLayout(target);
	return target.gpu;
}

uint64_t FoliageSystem::gpuRevision(uint32_t prototypeId) const {
	if (prototypeId >= m_layers.size()) return 0;
	return m_layers[prototypeId].gpuRevision + (m_layers[prototypeId].layoutDirty ? 1u : 0u);
}

void FoliageSystem::buildDrawList(const FoliageView& view, const std::vector<bool>& impostorReady,
		std::vector<FoliageDraw>& out, CullingStats* stats) {
	for (uint32_t id = 0; id < m_layers.size(); id++) {
		Layer& target = m_layers[id];
		if (!target.prototype || target.chunks.empty()) continue;
		const FoliagePrototype& prototype = *target.prototype;
		if (view.shadow && !prototype.getCastShadows()) continue;
		if (target.layoutDirty) rebuildLayout(target);
		const bool impostor = id < impostorReady.size() && impostorReady[id];
		const std::vector<FoliageLodBand> bands =
				foliage::lodBands(prototype, view.projectionScale, view.shadow, impostor);
		if (bands.empty()) continue;
		const float crossfade = prototype.getCrossfadeWidth();
		const float limit = bands.back().farDistance;
		for (auto& [key, cell] : target.superCells) {
			(void)key;
			if (foliage::nearestDistance(cell.bounds, view.cameraPosition) > limit) continue;
			if (!view.frustum.intersects(cell.bounds)) continue;
			for (uint32_t chunkIndex : cell.chunks) {
				const Chunk& chunk = target.chunks[chunkIndex];
				if (stats && !view.shadow) stats->foliageChunksTested++;
				const float dMin = foliage::nearestDistance(chunk.bounds, view.cameraPosition);
				if (dMin > limit) continue;
				if (!view.frustum.intersects(chunk.bounds)) continue;
				const float dMax = foliage::farthestDistance(chunk.bounds, view.cameraPosition);
				const float density = foliage::densityAt(dMin, prototype.getDensityStart(),
						prototype.getDensityEnd(), prototype.getDensityFloor());
				const uint32_t count = foliage::keptPrefix(chunk.instances, density);
				if (count == 0) continue;
				for (size_t b = 0; b < bands.size(); b++) {
					const FoliageLodBand& band = bands[b];
					// Band b draws over [near - crossfade, far] (its fade-in precedes near).
					const float bandStart = b == 0 ? 0.0f : band.nearDistance - crossfade;
					if (dMax < bandStart || dMin > band.farDistance) continue;
					FoliageDraw draw;
					draw.prototype = id;
					draw.lod = band.lod;
					draw.band = static_cast<uint8_t>(b);
					draw.firstInstance = chunk.gpuOffset;
					draw.instanceCount = count;
					draw.bandNear = b == 0 ? 0.0f : band.nearDistance;
					draw.bandFar = band.farDistance;
					out.push_back(draw);
					if (stats && !view.shadow) {
						stats->foliageChunksDrawn++;
						if (band.lod == FOLIAGE_IMPOSTOR_LOD) {
							stats->foliageImpostors += count;
						} else {
							stats->foliageInstances += count;
						}
					}
				}
			}
		}
	}
	std::stable_sort(out.begin(), out.end(), [](const FoliageDraw& a, const FoliageDraw& b) {
		if (a.prototype != b.prototype) return a.prototype < b.prototype;
		return a.lod < b.lod;
	});
}

// ------------------------------------------------------------ collision

void FoliageSystem::setCollisionRadius(float meters) {
	if (!(meters >= 0.0f) || !std::isfinite(meters)) {
		throw std::invalid_argument("FoliageSystem: collision radius must be >= 0");
	}
	m_collisionRadius = meters;
}

uint32_t FoliageSystem::getCollisionChunkCount() const {
	uint32_t count = 0;
	for (const Layer& entry : m_layers) {
		for (const Chunk& chunk : entry.chunks) count += chunk.collisionObject != nullptr ? 1u : 0u;
	}
	return count;
}

void FoliageSystem::setCollisionLayers(PhysicsLayerMask layers, PhysicsLayerMask mask) {
	m_collisionLayers = layers;
	m_collisionMask = mask;
	for (Layer& entry : m_layers) {
		for (Chunk& chunk : entry.chunks) {
			if (chunk.collisionObject) chunk.collisionDirty = true;
		}
	}
}

void FoliageSystem::releaseCollision(Chunk& chunk) {
	if (chunk.collisionObject == nullptr) return;
	if (auto* owner = dynamic_cast<Scene*>(world_object())) {
		owner->removeChild(chunk.collisionObject);
	}
	chunk.collisionObject = nullptr;
}

void FoliageSystem::releaseAllCollision() {
	for (Layer& entry : m_layers) {
		for (Chunk& chunk : entry.chunks) releaseCollision(chunk);
	}
}

void FoliageSystem::buildCollision(Layer& layer, Chunk& chunk) {
	releaseCollision(chunk);
	auto* owner = dynamic_cast<Scene*>(world_object());
	if (owner == nullptr || chunk.instances.empty()) return;
	const FoliagePrototype& prototype = *layer.prototype;
	std::vector<CollisionShape::Part> parts;
	parts.reserve(chunk.instances.size());
	for (const FoliageInstance& instance : chunk.instances) {
		const float radius = prototype.getCollisionRadius() * instance.scale;
		const float height = prototype.getCollisionHeight() * instance.scale;
		const float halfCylinder = std::max(0.5f * height - radius, 0.001f);
		CollisionShape::Part part;
		part.shape = CollisionShape::capsule(halfCylinder, radius);
		part.rotation = instance.rotation;
		part.position = instance.position + instance.rotation * Vector3(0.0f, 0.5f * height, 0.0f);
		parts.push_back(std::move(part));
	}
	RigidBodySettings settings;
	settings.motionType = MotionType::Static;
	settings.isSensor = prototype.getCollisionKind() == FoliageCollisionKind::Sensor;
	settings.layers = m_collisionLayers;
	settings.mask = m_collisionMask;
	auto object = _own_mk<WorldObject>();
	object->setName("Foliage Collision " + std::to_string(chunk.x) + "," + std::to_string(chunk.z));
	object->setEphemeral(true);
	object->setStatic(true);
	object->addComponent(_own_mk<RigidBodyComponent>(CollisionShape::compound(parts), settings));
	chunk.collisionObject = object.get();
	owner->addChild(std::move(object));
	chunk.collisionDirty = false;
}

void FoliageSystem::updateCollision() {
	bool anySolid = false;
	for (const Layer& entry : m_layers) {
		if (entry.prototype && entry.prototype->getCollisionKind() != FoliageCollisionKind::None) {
			anySolid = true;
			break;
		}
	}
	if (!anySolid) return;
	std::vector<Vector3> activators;
	if (APPLICATION && APPLICATION->getGraphicsPipeline() &&
			APPLICATION->getGraphicsPipeline()->getCamera()) {
		activators.push_back(APPLICATION->getGraphicsPipeline()->getCamera()->getWorldPosition());
	}
	for (FoliageInteractor* interactor : FoliageInteractor::all()) {
		if (interactor->getActivatesCollision()) activators.push_back(interactor->getWorldCenter());
	}
	for (Layer& entry : m_layers) {
		if (!entry.prototype) continue;
		const bool solid = entry.prototype->getCollisionKind() != FoliageCollisionKind::None;
		for (Chunk& chunk : entry.chunks) {
			if (!solid) {
				releaseCollision(chunk);
				continue;
			}
			float nearest = std::numeric_limits<float>::max();
			for (const Vector3& point : activators) {
				nearest = std::min(nearest, foliage::nearestDistance(chunk.bounds, point));
			}
			if (nearest <= m_collisionRadius) {
				if (chunk.collisionObject == nullptr || chunk.collisionDirty)
					buildCollision(entry, chunk);
			} else if (nearest > m_collisionRadius * kCollisionReleaseFactor) {
				releaseCollision(chunk);
			}
		}
	}
}

// --------------------------------------------------------------- trample

void FoliageSystem::setTrampleEnabled(bool enabled) {
	m_trampleEnabled = enabled;
}

void FoliageSystem::setTrampleExtent(float meters) {
	if (!(meters >= 4.0f) || !std::isfinite(meters)) {
		throw std::invalid_argument("FoliageSystem: trample extent must be at least 4 m");
	}
	m_trampleExtent = meters;
}

void FoliageSystem::setTrampleRecoveryTime(float seconds) {
	if (!(seconds > 0.0f) || !std::isfinite(seconds)) {
		throw std::invalid_argument("FoliageSystem: trample recovery time must be positive");
	}
	m_trampleRecovery = seconds;
}

// ----------------------------------------------------------- persistence

void FoliageSystem::saveToFile(const std::string& path) const {
	format::FoliageFileData data;
	data.collisionRadius = m_collisionRadius;
	data.trampleEnabled = m_trampleEnabled;
	data.trampleExtent = m_trampleExtent;
	data.trampleRecovery = m_trampleRecovery;
	for (const Layer& entry : m_layers) {
		format::FoliageFilePrototype stored;
		if (entry.prototype) {
			stored = format::describePrototype(*entry.prototype);
			stored.nextId = entry.nextId;
			for (const Chunk& chunk : entry.chunks) {
				stored.instances.insert(
						stored.instances.end(), chunk.instances.begin(), chunk.instances.end());
			}
		}
		data.prototypes.push_back(std::move(stored));
	}
	format::writeFoliageFile(path, data);
	m_assetPath = path;
}

void FoliageSystem::loadFromFile(const std::string& path) {
	const format::FoliageFileData data = format::readFoliageFile(path);
	releaseAllCollision();
	m_layers.clear();
	m_collisionRadius = data.collisionRadius;
	m_trampleEnabled = data.trampleEnabled;
	m_trampleExtent = data.trampleExtent;
	m_trampleRecovery = data.trampleRecovery;
	for (const format::FoliageFilePrototype& stored : data.prototypes) {
		if (stored.lod0Path.empty()) {
			m_layers.emplace_back();  // a removed prototype keeps its slot
			continue;
		}
		const uint32_t id = addPrototype(format::buildPrototype(stored));
		Layer& target = m_layers[id];
		for (const FoliageInstance& instance : stored.instances) insert(target, instance);
		target.nextId = stored.nextId;
	}
	m_prototypeRevision++;
	m_assetPath = path;
}

}  // namespace bird
