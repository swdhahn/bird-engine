#include "FoliageSystem.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>

#include "../Application.h"
#include "../diagnostics/Profiler.h"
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
/** Collision bodies built per frame at most, nearest first. */
constexpr size_t kCollisionBuildsPerFrame = 8;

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
	releaseAllCollision(target);
	Layer empty;
	empty.gpuRevision = target.gpuRevision + 1;
	target = std::move(empty);
	m_prototypeRevision++;
}

// ------------------------------------------------------------- instances

uint64_t FoliageSystem::nextLayerIdentity() {
	static uint64_t s_next = 0;
	return ++s_next;
}

uint64_t FoliageSystem::keyOf(const Chunk& chunk) {
	return HashedGridSpatialPartition::cellKey(0, chunk.x, chunk.z);
}

uint32_t FoliageSystem::chunkIndexFor(Layer& layer, int32_t x, int32_t z) {
	const auto [entry, added] =
			layer.chunkLookup.try_emplace(HashedGridSpatialPartition::cellKey(0, x, z),
					static_cast<uint32_t>(layer.chunks.size()));
	if (added) {
		Chunk chunk;
		chunk.x = x;
		chunk.z = z;
		layer.chunks.push_back(std::move(chunk));
		const uint64_t superKey = HashedGridSpatialPartition::cellKey(
				1, floorDiv(x, kSuperCellChunks), floorDiv(z, kSuperCellChunks));
		const auto [cell, newCell] = layer.superLookup.try_emplace(
				superKey, static_cast<uint32_t>(layer.superCells.size()));
		if (newCell) {
			SuperCell created;
			created.key = superKey;
			layer.superCells.push_back(std::move(created));
		}
		layer.superCells[cell->second].chunks.push_back(entry->second);
	}
	return entry->second;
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

void FoliageSystem::insertAll(Layer& layer, const std::vector<FoliageInstance>& instances) {
	if (instances.empty()) return;
	const float sway = layer.prototype->getSwayAmplitude();
	std::vector<uint32_t> touched;
	int32_t lastX = 0, lastZ = 0;
	uint32_t index = 0;
	bool haveLast = false;
	for (const FoliageInstance& instance : instances) {
		const int32_t x = floorToCell(instance.position.x, layer.chunkSize);
		const int32_t z = floorToCell(instance.position.z, layer.chunkSize);
		// Neighbours in the list usually share a chunk: skip the hash lookup.
		if (!haveLast || x != lastX || z != lastZ) index = chunkIndexFor(layer, x, z);
		haveLast = true;
		lastX = x;
		lastZ = z;
		Chunk& chunk = layer.chunks[index];
		if (!chunk.unsorted) {
			chunk.unsorted = true;
			touched.push_back(index);
		}
		chunk.instances.push_back(instance);
		const Vector3 center = instanceCenter(layer, instance);
		const float radius = instanceRadius(layer, instance) + sway;
		chunk.bounds.expand(center - Vector3(radius));
		chunk.bounds.expand(center + Vector3(radius));
	}
	for (uint32_t i : touched) {
		Chunk& chunk = layer.chunks[i];
		// Ties break by id, so the order never depends on insertion order.
		std::sort(chunk.instances.begin(), chunk.instances.end(),
				[](const FoliageInstance& a, const FoliageInstance& b) {
					return a.rank != b.rank ? a.rank < b.rank : a.id < b.id;
				});
		chunk.unsorted = false;
		chunk.collisionDirty = true;
		queueLayout(layer, chunk);
	}
	layer.instanceCount += static_cast<uint32_t>(instances.size());
	layer.instanceIndexValid = false;
	layer.instanceChunk.clear();
}

const FoliageSystem::Chunk* FoliageSystem::findInstanceChunk(
		const Layer& layer, uint32_t instanceId) const {
	if (!layer.instanceIndexValid) {
		layer.instanceChunk.clear();
		layer.instanceChunk.reserve(layer.instanceCount);
		for (const Chunk& chunk : layer.chunks) {
			for (const FoliageInstance& instance : chunk.instances) {
				layer.instanceChunk[instance.id] = keyOf(chunk);
			}
		}
		layer.instanceIndexValid = true;
	}
	const auto found = layer.instanceChunk.find(instanceId);
	if (found == layer.instanceChunk.end()) return nullptr;
	return &layer.chunks[layer.chunkLookup.at(found->second)];
}

void FoliageSystem::setOrigin(const WorldVector3& origin) {
	if (origin == m_origin) return;
	if (getTotalInstanceCount() > 0) {
		throw std::logic_error("FoliageSystem::setOrigin: the system already holds instances");
	}
	m_origin = origin;
}

uint32_t FoliageSystem::addInstances(uint32_t prototypeId, const std::vector<float>& packed) {
	return addInstancesOnSlopes(
			prototypeId, packed, std::vector<float>(packed.size() / FOLIAGE_INSTANCE_FLOATS * 2));
}

uint32_t FoliageSystem::addInstancesOnSlopes(uint32_t prototypeId,
		const std::vector<float>& packed, const std::vector<float>& rises) {
	Layer& target = layer(prototypeId);
	if (packed.size() % FOLIAGE_INSTANCE_FLOATS != 0) {
		throw std::invalid_argument(
				"FoliageSystem::addInstances: the list length must be a multiple of 8");
	}
	const size_t count = packed.size() / FOLIAGE_INSTANCE_FLOATS;
	if (rises.size() != count * 2 ||
			!std::all_of(rises.begin(), rises.end(), [](float v) { return std::isfinite(v); })) {
		throw std::invalid_argument(
				"FoliageSystem::addInstancesOnSlopes: needs two finite rises per instance");
	}
	// Validate everything first, so a bad entry adds nothing.
	std::vector<FoliageInstance> parsed;
	parsed.reserve(count);
	const uint32_t firstId = target.nextId;
	for (size_t i = 0; i < count; i++) {
		parsed.push_back(foliage::fromFloats(&packed[i * FOLIAGE_INSTANCE_FLOATS],
				Vector3(-rises[i * 2], 1.0f, -rises[i * 2 + 1]), firstId + static_cast<uint32_t>(i)));
	}
	insertAll(target, parsed);
	target.nextId += static_cast<uint32_t>(count);
	return firstId;
}

uint32_t FoliageSystem::addInstance(
		uint32_t prototypeId, const WorldVector3& position, float yaw, float scale) {
	const Vector3 local(position - m_origin);
	return addInstances(prototypeId, {local.x, local.y, local.z, yaw, scale, 0.5f, 0.0f, 0.0f});
}

uint32_t FoliageSystem::scatterOnTerrain(
		TerrainComponent* terrain, uint32_t prototypeId, const FoliageScatterSettings& settings) {
	if (terrain == nullptr)
		throw std::invalid_argument("FoliageSystem::scatterOnTerrain: terrain is null");
	Layer& target = layer(prototypeId);
	const std::vector<FoliageInstance> placed =
			foliage::scatter(terrain->getHeightField(), terrain->getMaterial().getSplatMap(),
					Vector3(terrain->getOrigin() - m_origin), settings, target.nextId);
	insertInstances(prototypeId, placed);
	return static_cast<uint32_t>(placed.size());
}

void FoliageSystem::queueLayout(Layer& layer, Chunk& chunk) {
	if (chunk.layoutDirty) return;
	chunk.layoutDirty = true;
	layer.dirtyChunks.push_back(keyOf(chunk));
}

void FoliageSystem::markEdited(Layer& layer, Chunk& chunk) {
	recomputeChunkBounds(layer, chunk);
	chunk.collisionDirty = true;
	queueLayout(layer, chunk);
}

void FoliageSystem::insertInstances(
		uint32_t prototypeId, const std::vector<FoliageInstance>& instances) {
	Layer& target = layer(prototypeId);
	insertAll(target, instances);
	for (const FoliageInstance& instance : instances) {
		target.nextId = std::max(target.nextId, instance.id + 1);
	}
}

void FoliageSystem::reserveIds(uint32_t prototypeId, uint32_t firstId) {
	Layer& target = layer(prototypeId);
	target.nextId = std::max(target.nextId, firstId);
}

std::vector<FoliageInstance> FoliageSystem::collectInstances(uint32_t prototypeId) const {
	std::vector<FoliageInstance> all;
	for (const Chunk& chunk : layer(prototypeId).chunks) {
		all.insert(all.end(), chunk.instances.begin(), chunk.instances.end());
	}
	return all;
}

bool FoliageSystem::removeInstance(uint32_t prototypeId, uint32_t instanceId) {
	Layer& target = layer(prototypeId);
	const Chunk* found = findInstanceChunk(target, instanceId);
	if (found == nullptr) return false;
	const uint32_t index = static_cast<uint32_t>(found - target.chunks.data());
	Chunk& chunk = target.chunks[index];
	auto it = std::find_if(chunk.instances.begin(), chunk.instances.end(),
			[instanceId](const FoliageInstance& i) { return i.id == instanceId; });
	if (it == chunk.instances.end()) return false;
	chunk.instances.erase(it);
	target.instanceChunk.erase(instanceId);
	target.instanceCount--;
	if (chunk.instances.empty()) {
		removeChunk(target, index);
	} else {
		markEdited(target, chunk);
	}
	return true;
}

uint32_t FoliageSystem::removeWhere(
		const WorldVector3& worldCenter, float radius, int32_t prototypeId, bool horizontal) {
	const Vector3 center(worldCenter - m_origin);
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
				target.instanceCount -= static_cast<uint32_t>(before - chunk.instances.size());
				markEdited(target, chunk);
				any = true;
			}
		}
		if (any) eraseEmptyChunks(target);
	}
	return removed;
}

uint32_t FoliageSystem::removeInstancesInSphere(
		const WorldVector3& center, float radius, int32_t prototypeId) {
	return removeWhere(center, radius, prototypeId, false);
}

uint32_t FoliageSystem::removeInstancesInRadius(
		const WorldVector3& center, float radius, int32_t prototypeId) {
	return removeWhere(center, radius, prototypeId, true);
}

uint32_t FoliageSystem::countInstancesInRadius(
		const WorldVector3& worldCenter, float radius, int32_t prototypeId) const {
	const Vector3 center(worldCenter - m_origin);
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
	releaseAllCollision(target);
	target.chunks.clear();
	target.chunkLookup.clear();
	target.instanceChunk.clear();
	target.superCells.clear();
	target.superLookup.clear();
	target.dirtyChunks.clear();
	target.pendingUploads.clear();
	target.gpuRanges = RangeAllocator{};
	target.instanceCount = 0;
	target.gpuRevision++;
}

void FoliageSystem::recomputeSuperCell(Layer& layer, uint32_t superIndex) {
	SuperCell& cell = layer.superCells[superIndex];
	cell.bounds = AABB{};
	for (uint32_t index : cell.chunks) {
		const AABB& bounds = layer.chunks[index].bounds;
		if (!bounds.isEmpty()) cell.bounds.expand(bounds);
	}
}

void FoliageSystem::removeChunk(Layer& layer, uint32_t index) {
	const auto superOf = [&layer](const Chunk& chunk) {
		return layer.superLookup.at(HashedGridSpatialPartition::cellKey(
				1, floorDiv(chunk.x, kSuperCellChunks), floorDiv(chunk.z, kSuperCellChunks)));
	};
	releaseCollision(layer, layer.chunks[index]);
	Chunk& chunk = layer.chunks[index];
	layer.gpuRanges.release(chunk.gpuOffset, chunk.gpuCapacity);
	layer.chunkLookup.erase(keyOf(chunk));
	const uint32_t superIndex = superOf(chunk);
	std::vector<uint32_t>& siblings = layer.superCells[superIndex].chunks;
	siblings.erase(std::find(siblings.begin(), siblings.end(), index));

	const uint32_t last = static_cast<uint32_t>(layer.chunks.size() - 1);
	if (index != last) {
		std::vector<uint32_t>& moved = layer.superCells[superOf(layer.chunks[last])].chunks;
		*std::find(moved.begin(), moved.end(), last) = index;
		layer.chunkLookup[keyOf(layer.chunks[last])] = index;
		layer.chunks[index] = std::move(layer.chunks[last]);
	}
	layer.chunks.pop_back();

	if (!layer.superCells[superIndex].chunks.empty()) {
		recomputeSuperCell(layer, superIndex);
	} else {
		layer.superLookup.erase(layer.superCells[superIndex].key);
		if (superIndex + 1 != layer.superCells.size()) {
			layer.superCells[superIndex] = std::move(layer.superCells.back());
			layer.superLookup[layer.superCells[superIndex].key] = superIndex;
		}
		layer.superCells.pop_back();
	}
	layer.gpuRevision++;
}

void FoliageSystem::eraseEmptyChunks(Layer& layer) {
	for (uint32_t i = 0; i < layer.chunks.size();) {
		if (layer.chunks[i].instances.empty()) {
			removeChunk(layer, i);
		} else {
			i++;
		}
	}
}

uint32_t FoliageSystem::getInstanceCount(uint32_t prototypeId) const {
	return layer(prototypeId).instanceCount;
}

uint32_t FoliageSystem::getTotalInstanceCount() const {
	uint32_t total = 0;
	for (const Layer& entry : m_layers) total += entry.instanceCount;
	return total;
}

WorldVector3 FoliageSystem::getInstancePosition(uint32_t prototypeId, uint32_t instanceId) const {
	const Layer& target = layer(prototypeId);
	if (const Chunk* chunk = findInstanceChunk(target, instanceId)) {
		for (const FoliageInstance& instance : chunk->instances) {
			if (instance.id == instanceId) return m_origin + instance.position;
		}
	}
	throw std::out_of_range("FoliageSystem: unknown instance " + std::to_string(instanceId));
}

std::vector<float> FoliageSystem::getInstances(uint32_t prototypeId) const {
	const Layer& target = layer(prototypeId);
	std::vector<float> out;
	out.reserve(static_cast<size_t>(target.instanceCount) * FOLIAGE_INSTANCE_FLOATS);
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
		const WorldVector3& worldOrigin, const Vector3& direction, float maxDistance) const {
	const Vector3 origin(worldOrigin - m_origin);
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
		const bool capsule = prototype.hasCollisionCapsule();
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
				hit.instancePosition = m_origin + instance.position;
				hit.point = worldOrigin + dir * t;
				hit.distance = t;
				best = hit;
			}
		}
	}
	return best;
}

// --------------------------------------------------------------- layout

void FoliageSystem::syncLayout(Layer& layer) {
	if (layer.dirtyChunks.empty()) return;
	std::vector<uint32_t> superCells;
	for (uint64_t key : layer.dirtyChunks) {
		const auto found = layer.chunkLookup.find(key);
		if (found == layer.chunkLookup.end()) continue;	 // removed since
		Chunk& chunk = layer.chunks[found->second];
		if (!chunk.layoutDirty) continue;  // removed, then created and queued again
		chunk.layoutDirty = false;
		const uint32_t count = static_cast<uint32_t>(chunk.instances.size());
		if (count > chunk.gpuCapacity || count < chunk.gpuCapacity / 4) {
			// A chunk that grows once tends to grow again (a brush stroke).
			const uint32_t slack = chunk.gpuCapacity > 0 ? count / 4 : 0;
			layer.gpuRanges.release(chunk.gpuOffset, chunk.gpuCapacity);
			chunk.gpuCapacity = count + slack;
			chunk.gpuOffset = layer.gpuRanges.allocate(chunk.gpuCapacity);
		}
		layer.pendingUploads.push_back(key);
		superCells.push_back(layer.superLookup.at(HashedGridSpatialPartition::cellKey(
				1, floorDiv(chunk.x, kSuperCellChunks), floorDiv(chunk.z, kSuperCellChunks))));
	}
	std::sort(superCells.begin(), superCells.end());
	superCells.erase(std::unique(superCells.begin(), superCells.end()), superCells.end());
	for (uint32_t index : superCells) recomputeSuperCell(layer, index);
	layer.dirtyChunks.clear();
	layer.gpuRevision++;
}

std::vector<FoliageInstanceGpu> FoliageSystem::gpuInstances(uint32_t prototypeId) {
	std::vector<FoliageInstanceGpu> image(gpuCapacity(prototypeId), FoliageInstanceGpu{});
	if (image.empty()) return image;
	for (const Chunk& chunk : m_layers[prototypeId].chunks) {
		for (size_t i = 0; i < chunk.instances.size(); i++) {
			image[chunk.gpuOffset + i] = foliage::pack(chunk.instances[i]);
		}
	}
	return image;
}

uint32_t FoliageSystem::gpuCapacity(uint32_t prototypeId) {
	if (prototypeId >= m_layers.size() || !m_layers[prototypeId].prototype) return 0;
	syncLayout(m_layers[prototypeId]);
	return m_layers[prototypeId].gpuRanges.capacity();
}

bool FoliageSystem::flushGpuChanges(
		uint32_t prototypeId, const GpuUpload& upload, uint32_t& budget) {
	if (gpuCapacity(prototypeId) == 0) return true;
	Layer& target = m_layers[prototypeId];
	std::vector<FoliageInstanceGpu> records;
	while (!target.pendingUploads.empty() && budget > 0) {
		const uint64_t key = target.pendingUploads.back();
		target.pendingUploads.pop_back();
		const auto found = target.chunkLookup.find(key);
		if (found == target.chunkLookup.end()) continue;
		const Chunk& chunk = target.chunks[found->second];
		records.clear();
		for (const FoliageInstance& instance : chunk.instances) {
			records.push_back(foliage::pack(instance));
		}
		const uint32_t count = static_cast<uint32_t>(records.size());
		upload(chunk.gpuOffset, records.data(), count);
		budget -= std::min(budget, count);
	}
	return target.pendingUploads.empty();
}

void FoliageSystem::queueAllUploads(uint32_t prototypeId) {
	if (gpuCapacity(prototypeId) == 0) return;
	Layer& target = m_layers[prototypeId];
	target.pendingUploads.clear();
	for (const Chunk& chunk : target.chunks) target.pendingUploads.push_back(keyOf(chunk));
}

uint64_t FoliageSystem::gpuRevision(uint32_t prototypeId) const {
	if (prototypeId >= m_layers.size()) return 0;
	const Layer& target = m_layers[prototypeId];
	return target.gpuRevision + (target.dirtyChunks.empty() ? 0u : 1u);
}

void FoliageSystem::buildDrawList(const FoliageView& worldView,
		const std::vector<bool>& impostorReady, std::vector<FoliageDraw>& out,
		CullingStats* stats) {
	PROFILE_SCOPE("FoliageCull");
	const FoliageView view = foliage::relativeView(worldView, m_origin);
	for (uint32_t id = 0; id < m_layers.size(); id++) {
		Layer& target = m_layers[id];
		if (!target.prototype || target.chunks.empty()) continue;
		const FoliagePrototype& prototype = *target.prototype;
		if (view.shadow && !prototype.getCastShadows()) continue;
		syncLayout(target);
		const bool impostor = id < impostorReady.size() && impostorReady[id];
		const std::vector<FoliageLodBand> bands =
				foliage::lodBands(prototype, view.projectionScale, view.shadow, impostor);
		if (bands.empty()) continue;
		const float crossfade = prototype.getCrossfadeWidth();
		const float limit = bands.back().farDistance;
		for (const SuperCell& cell : target.superCells) {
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
					draw.distance = dMin;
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
	// Draws sharing all state are adjacent; near to far lets depth reject more.
	std::sort(out.begin(), out.end(), [](const FoliageDraw& a, const FoliageDraw& b) {
		if (a.prototype != b.prototype) return a.prototype < b.prototype;
		if (a.lod != b.lod) return a.lod < b.lod;
		if (a.band != b.band) return a.band < b.band;
		if (a.distance != b.distance) return a.distance < b.distance;
		return a.firstInstance < b.firstInstance;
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
	size_t count = 0;
	for (const Layer& entry : m_layers) count += entry.collisionChunks.size();
	return static_cast<uint32_t>(count);
}

void FoliageSystem::setCollisionLayers(PhysicsLayerMask layers, PhysicsLayerMask mask) {
	m_collisionLayers = layers;
	m_collisionMask = mask;
	for (Layer& entry : m_layers) {
		for (uint64_t key : entry.collisionChunks) {
			entry.chunks[entry.chunkLookup.at(key)].collisionDirty = true;
		}
	}
}

void FoliageSystem::releaseCollision(Layer& layer, Chunk& chunk) {
	if (chunk.collisionObject == nullptr) return;
	if (auto* owner = dynamic_cast<Scene*>(world_object())) {
		owner->removeChild(chunk.collisionObject);
	}
	chunk.collisionObject = nullptr;
	std::vector<uint64_t>& keys = layer.collisionChunks;
	keys.erase(std::find(keys.begin(), keys.end(), keyOf(chunk)));
}

void FoliageSystem::releaseAllCollision(Layer& layer) {
	while (!layer.collisionChunks.empty()) {
		releaseCollision(layer, layer.chunks[layer.chunkLookup.at(layer.collisionChunks.back())]);
	}
}

void FoliageSystem::releaseAllCollision() {
	for (Layer& entry : m_layers) releaseAllCollision(entry);
}

void FoliageSystem::buildCollision(Layer& layer, Chunk& chunk) {
	releaseCollision(layer, chunk);
	auto* owner = dynamic_cast<Scene*>(world_object());
	if (owner == nullptr || chunk.instances.empty()) return;
	const FoliagePrototype& prototype = *layer.prototype;
	std::vector<CollisionShape::Part> parts;
	parts.reserve(chunk.instances.size());
	const std::shared_ptr<const CollisionShape>& mesh = prototype.getCollisionMesh();
	for (const FoliageInstance& instance : chunk.instances) {
		if (mesh) {
			parts.push_back({CollisionShape::scaled(*mesh, instance.scale), instance.position,
					instance.rotation});
			continue;
		}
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
	object->setWorldPosition(m_origin);
	object->addComponent(_own_mk<RigidBodyComponent>(CollisionShape::compound(parts), settings));
	chunk.collisionObject = object.get();
	layer.collisionChunks.push_back(keyOf(chunk));
	owner->addChild(std::move(object));
	chunk.collisionDirty = false;
}

void FoliageSystem::updateCollision() {
	PROFILE_SCOPE("FoliageCollision");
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
		activators.push_back(Vector3(
				APPLICATION->getGraphicsPipeline()->getCamera()->getWorldPosition() - m_origin));
	}
	for (FoliageInteractor* interactor : FoliageInteractor::all()) {
		if (interactor->getActivatesCollision()) {
			activators.push_back(Vector3(interactor->getWorldCenter() - m_origin));
		}
	}
	const auto distanceTo = [&activators](const AABB& bounds) {
		float nearest = std::numeric_limits<float>::max();
		for (const Vector3& point : activators) {
			nearest = std::min(nearest, foliage::nearestDistance(bounds, point));
		}
		return nearest;
	};
	struct Candidate {
		float distance;
		Layer* layer;
		uint32_t chunk;
	};
	std::vector<Candidate> wanted;
	for (Layer& entry : m_layers) {
		if (!entry.prototype) continue;
		if (entry.prototype->getCollisionKind() == FoliageCollisionKind::None) {
			releaseAllCollision(entry);
			continue;
		}
		syncLayout(entry);
		// Backwards: releasing erases the key being looked at.
		for (size_t i = entry.collisionChunks.size(); i-- > 0;) {
			Chunk& chunk = entry.chunks[entry.chunkLookup.at(entry.collisionChunks[i])];
			if (distanceTo(chunk.bounds) > m_collisionRadius * kCollisionReleaseFactor) {
				releaseCollision(entry, chunk);
			}
		}
		for (const SuperCell& cell : entry.superCells) {
			if (distanceTo(cell.bounds) > m_collisionRadius) continue;
			for (uint32_t index : cell.chunks) {
				const Chunk& chunk = entry.chunks[index];
				if (chunk.collisionObject != nullptr && !chunk.collisionDirty) continue;
				const float distance = distanceTo(chunk.bounds);
				if (distance <= m_collisionRadius) wanted.push_back({distance, &entry, index});
			}
		}
	}
	// Building is the costly part, so a frame does a few, nearest first.
	const size_t builds = std::min(wanted.size(), kCollisionBuildsPerFrame);
	std::partial_sort(wanted.begin(), wanted.begin() + static_cast<std::ptrdiff_t>(builds),
			wanted.end(),
			[](const Candidate& a, const Candidate& b) { return a.distance < b.distance; });
	for (size_t i = 0; i < builds; i++) {
		buildCollision(*wanted[i].layer, wanted[i].layer->chunks[wanted[i].chunk]);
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
		insertAll(target, stored.instances);
		target.nextId = stored.nextId;
	}
	m_prototypeRevision++;
	m_assetPath = path;
}

}  // namespace bird
