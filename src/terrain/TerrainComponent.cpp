#include "TerrainComponent.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <string>
#include <unordered_map>

#include "../Application.h"
#include "../diagnostics/Profiler.h"
#include "../navigation/NavMesh.h"
#include "../physics/CollisionShape.h"
#include "../physics/RigidBodyComponent.h"
#include "../renders/generic/Buffer.h"
#include "../renders/generic/Mesh.h"
#include "../scene/Camera.h"
#include "../scene/Scene.h"
#include "../scene/components/MeshComponent.h"
#include "TerrainMesher.h"

namespace bird {

/** Element buffers keyed lod * 16 + stitch mask, created on first use. */
struct TerrainIndexSet {
	std::vector<std::shared_ptr<Buffer<uint32_t>>> buffers;
};

namespace {

constexpr size_t kMasksPerLevel = 16;

template <typename T, uint8_t N = 3>
std::unique_ptr<Buffer<T, N>> makeBuffer(const std::vector<T>& values, uint32_t mode) {
	auto data = std::make_unique<T[]>(values.size());
	std::memcpy(data.get(), values.data(), values.size() * sizeof(T));
	return BufferBuilder<T, N>(mode).data(std::move(data), values.size()).build();
}

/** The index buffers for a chunk layout, shared while any terrain uses them. Main thread. */
std::shared_ptr<TerrainIndexSet> acquireIndexSet(uint32_t quads, bool skirts) {
	static std::unordered_map<uint32_t, std::weak_ptr<TerrainIndexSet>> sets;
	std::weak_ptr<TerrainIndexSet>& slot = sets[quads * 2 + (skirts ? 1 : 0)];
	std::shared_ptr<TerrainIndexSet> set = slot.lock();
	if (!set) {
		constexpr size_t kMaxLevels = 16;  // isValidChunkLayout's limit
		set = std::make_shared<TerrainIndexSet>();
		set->buffers.resize(kMaxLevels * kMasksPerLevel);
		slot = set;
	}
	return set;
}

/** The chunk's square block of heights, for its heightfield collider. */
std::vector<float> chunkHeights(const HeightField& field, uint32_t chunkX, uint32_t chunkZ,
								uint32_t quads) {
	const uint32_t side = quads + 1;
	std::vector<float> heights(static_cast<size_t>(side) * side);
	for (uint32_t z = 0; z < side; z++) {
		for (uint32_t x = 0; x < side; x++) {
			heights[z * side + x] = field.getSample(static_cast<int32_t>(chunkX * quads + x),
													static_cast<int32_t>(chunkZ * quads + z));
		}
	}
	return heights;
}

}  // namespace

TerrainComponent::TerrainComponent(std::shared_ptr<HeightField> heights,
								   std::shared_ptr<TerrainMaterial> material,
								   const TerrainSettings& settings)
	: m_heights(std::move(heights)), m_material(std::move(material)), m_settings(settings) {
	if (!m_heights || !m_material) {
		throw std::invalid_argument("TerrainComponent: height field and material are required");
	}
	if (!TerrainMesher::isValidChunkLayout(settings.chunkQuads, settings.lodLevels)) {
		throw std::invalid_argument(
			"TerrainComponent: chunkQuads must be a power of two with "
			"2^lodLevels <= chunkQuads");
	}
	if (settings.collision && settings.chunkQuads < 4) {
		throw std::invalid_argument(
			"TerrainComponent: collision requires chunkQuads >= 4, because a "
			"heightfield collider needs at least 4 samples along a side");
	}
	if (!(settings.skirtDepth >= 0.0f) || !std::isfinite(settings.skirtDepth)) {
		throw std::invalid_argument("TerrainComponent: skirtDepth must not be negative");
	}
	const uint32_t quads = settings.chunkQuads;
	const uint32_t cellsX = m_heights->getWidth() - 1;
	const uint32_t cellsZ = m_heights->getDepth() - 1;
	if (cellsX % quads != 0 || cellsZ % quads != 0) {
		throw std::invalid_argument("TerrainComponent: a " + std::to_string(m_heights->getWidth()) +
									"x" + std::to_string(m_heights->getDepth()) +
									" height field is not (chunks * " + std::to_string(quads) +
									" + 1) samples per axis");
	}
	m_chunksX = cellsX / quads;
	m_chunksZ = cellsZ / quads;
	m_minHeight = m_heights->getMinHeight();
	m_maxHeight = m_heights->getMaxHeight();
	m_indices = acquireIndexSet(quads, settings.skirtDepth > 0.0f);
}

TerrainComponent::~TerrainComponent() = default;

TerrainLodLayout TerrainComponent::lodLayout() const {
	TerrainLodLayout layout;
	layout.chunksX = m_chunksX;
	layout.chunksZ = m_chunksZ;
	layout.chunkSize = getChunkSize();
	layout.lodLevels = m_settings.lodLevels;
	layout.lodDistance = m_settings.lodDistance;
	return layout;
}

std::shared_ptr<Buffer<uint32_t>> TerrainComponent::sharedIndices(uint8_t lod,
																 uint8_t stitchMask) {
	std::shared_ptr<Buffer<uint32_t>>& slot = m_indices->buffers[lod * kMasksPerLevel + stitchMask];
	if (slot) return slot;
	std::vector<uint32_t> indices =
			TerrainMesher::buildChunkIndices(m_settings.chunkQuads, lod, stitchMask);
	if (m_settings.skirtDepth > 0.0f) {
		const std::vector<uint32_t> skirt = TerrainMesher::buildSkirtIndices(m_settings.chunkQuads);
		indices.insert(indices.end(), skirt.begin(), skirt.end());
	}
	if (indices.empty()) {
		throw std::logic_error("TerrainComponent: a level of detail produced no triangles");
	}
	auto data = std::make_unique<uint32_t[]>(indices.size());
	std::memcpy(data.get(), indices.data(), indices.size() * sizeof(uint32_t));
	// Storage is allocated by the first mesh that binds the buffer. A core
	// profile rejects an element-array bind while no vertex array is bound,
	// so this builder only creates the name.
	slot = std::shared_ptr<Buffer<uint32_t>>(
		BufferBuilder<uint32_t>(BUFFER_STAGED | BUFFER_ELEMENT_ARRAY | BUFFER_DYNAMIC)
			.data(std::move(data), indices.size())
			.build());
	return slot;
}

TerrainChunkGeometry TerrainComponent::chunkGeometry(const HeightField& heights,
		const TerrainSettings& settings, uint32_t chunkX, uint32_t chunkZ) {
	TerrainChunkGeometry geometry =
			TerrainMesher::buildChunkGeometry(heights, chunkX, chunkZ, settings.chunkQuads);
	if (settings.skirtDepth > 0.0f) {
		TerrainMesher::addChunkSkirt(geometry, settings.chunkQuads, settings.skirtDepth);
	}
	return geometry;
}

TerrainBuild TerrainComponent::prepareBuild(
		const HeightField& heights, const TerrainSettings& settings) {
	const uint32_t quads = settings.chunkQuads;
	if (!TerrainMesher::isValidChunkLayout(quads, settings.lodLevels)) {
		throw std::invalid_argument("TerrainComponent::prepareBuild: invalid chunk layout");
	}
	TerrainBuild build;
	for (uint32_t cz = 0; cz < (heights.getDepth() - 1) / quads; cz++) {
		for (uint32_t cx = 0; cx < (heights.getWidth() - 1) / quads; cx++) {
			build.chunks.push_back(chunkGeometry(heights, settings, cx, cz));
			if (settings.collision) {
				build.shapes.push_back(CollisionShape::heightField(
						chunkHeights(heights, cx, cz, quads), quads + 1, heights.getSpacing()));
			}
		}
	}
	return build;
}

void TerrainComponent::setPreparedBuild(TerrainBuild build) {
	const size_t chunkCount = static_cast<size_t>(m_chunksX) * m_chunksZ;
	if (build.chunks.size() != chunkCount ||
			build.shapes.size() != (m_settings.collision ? chunkCount : 0)) {
		throw std::invalid_argument("TerrainComponent::setPreparedBuild: chunk count differs");
	}
	m_prepared = std::move(build);
}

void TerrainComponent::init() {
	auto* owner = dynamic_cast<Scene*>(world_object());
	if (owner == nullptr) {
		throw std::logic_error("TerrainComponent: attach it to a Scene object");
	}
	m_origin = owner->getWorldPosition();
	m_material->setCastsShadows(m_settings.castShadows);
	m_material->syncControlMap();
	m_chunkObjects.reserve(static_cast<size_t>(m_chunksX) * m_chunksZ);
	m_chunkMeshes.reserve(m_chunkObjects.capacity());
	if (!m_prepared.chunks.empty()) return;
	m_prepared = prepareBuild(*m_heights, m_settings);
	while (!buildNextChunk()) {
	}
}

bool TerrainComponent::buildNextChunk() {
	if (m_built) return true;
	const size_t index = m_chunkObjects.size();
	createChunk(static_cast<uint32_t>(index), m_prepared.chunks[index],
			m_settings.collision ? m_prepared.shapes[index] : CollisionShape());
	if (m_chunkObjects.size() < m_prepared.chunks.size()) return false;
	finishBuild();
	return true;
}

void TerrainComponent::createChunk(
		uint32_t index, const TerrainChunkGeometry& geometry, CollisionShape shape) {
	const uint32_t cx = index % m_chunksX;
	const uint32_t cz = index / m_chunksX;
	const float chunkSize = getChunkSize();
	MeshBuilder builder;
	// An empty private index buffer skips the upload. updateLod binds
	// the shared element buffer for the chunk's level of detail.
	builder.setIndexBuffer(BufferBuilder<uint32_t>(BUFFER_STAGED | BUFFER_ELEMENT_ARRAY)
								   .capacity(0)
								   .build())
			.setVertexBuffer(makeBuffer<float>(geometry.positions, BUFFER_STAGED | BUFFER_ARRAY))
			.setNormalBuffer(makeBuffer<float>(geometry.normals, BUFFER_STAGED | BUFFER_ARRAY))
			.setTextureCoordBuffer(makeBuffer<float, 2>(geometry.uvs, BUFFER_STAGED | BUFFER_ARRAY))
			.setMaterial(m_material);
	std::shared_ptr<Mesh> mesh = builder.build();

	auto chunk = _own_mk<WorldObject>();
	chunk->setName("Terrain Chunk " + std::to_string(cx) + "," + std::to_string(cz));
	chunk->setEphemeral(true);
	// Chunks move only with their owner: the renderer then skips
	// their per-frame bounds checks in the spatial partition.
	chunk->setStatic(true);
	chunk->setWorldPosition(m_origin + Vector3(cx * chunkSize, 0.0f, cz * chunkSize));
	chunk->addComponent(_own_mk<MeshComponent>(mesh));
	if (m_settings.collision) {
		RigidBodySettings ground;
		ground.motionType = MotionType::Static;
		chunk->addComponent(_own_mk<RigidBodyComponent>(std::move(shape), ground));
	}
	// Drawable at once; the final level follows when every chunk exists.
	const uint8_t coarsest = static_cast<uint8_t>(m_settings.lodLevels - 1);
	mesh->useSharedIndexBuffer(sharedIndices(coarsest, 0));
	m_chunkLods.push_back(coarsest);
	m_chunkMasks.push_back(0);
	m_chunkObjects.push_back(chunk.get());
	m_chunkMeshes.push_back(std::move(mesh));
	dynamic_cast<Scene*>(world_object())->addChild(std::move(chunk));
}

void TerrainComponent::finishBuild() {
	m_prepared = {};
	// The meshes already match the field, so a pre-init edit must not rebuild.
	HeightDirtyRegion discarded;
	m_heights->takeDirtyRegion(discarded);
	m_appliedRevision = m_heights->getRevision();
	m_built = true;
	if (m_lodManaged) return;

	// Pick levels right away so the first frame (or a paused editor) does
	// not draw the coarsest level.
	if (Camera* camera = APPLICATION ? APPLICATION->getCamera() : nullptr) {
		updateLod(camera->getWorldPosition());
	} else {
		updateLod(m_origin);
	}
}

void TerrainComponent::deinit() {
	if (auto* owner = dynamic_cast<Scene*>(world_object())) {
		for (WorldObject* chunk : m_chunkObjects) owner->removeChild(chunk);
	}
	m_chunkObjects.clear();
	m_chunkMeshes.clear();
	m_chunkLods.clear();
	m_chunkMasks.clear();
	m_built = false;
}

void TerrainComponent::process(float /*delta*/) {
	followOwner();
	rebuildDirty();
	m_material->syncControlMap();
	if (m_lodManaged) return;
	if (Camera* camera = APPLICATION ? APPLICATION->getCamera() : nullptr) {
		updateLod(camera->getWorldPosition());
	}
}

uint32_t TerrainComponent::updateLod(const WorldVector3& viewerWorld) {
	if (m_chunkMeshes.empty()) return 0;
	PROFILE_SCOPE("TerrainLod");
	return applyLods(TerrainLod::select(
			lodLayout(), Vector3(viewerWorld - m_origin), m_minHeight, m_maxHeight));
}

void TerrainComponent::setChunkVisible(uint32_t x, uint32_t z, bool visible) {
	WorldObject& chunk = *m_chunkObjects.at(static_cast<size_t>(z) * m_chunksX + x);
	if (chunk.isVisible() != visible) chunk.setVisible(visible);
}

uint32_t TerrainComponent::applyLods(const TerrainLodSelection& selection) {
	uint32_t changed = 0;
	for (size_t i = 0; i < m_chunkMeshes.size(); i++) {
		const uint8_t lod = selection.lods[i];
		const uint8_t mask = selection.stitchMasks[i];
		if (lod == m_chunkLods[i] && mask == m_chunkMasks[i]) continue;
		m_chunkMeshes[i]->useSharedIndexBuffer(sharedIndices(lod, mask));
		m_chunkLods[i] = lod;
		m_chunkMasks[i] = mask;
		changed++;
	}
	return changed;
}

float TerrainComponent::getHeightAt(double worldX, double worldZ) const {
	return static_cast<float>(m_origin.y) +
		   m_heights->getHeightAt(static_cast<float>(worldX - m_origin.x),
				   static_cast<float>(worldZ - m_origin.z));
}

Vector3 TerrainComponent::getNormalAt(double worldX, double worldZ) const {
	return m_heights->getNormalAt(
			static_cast<float>(worldX - m_origin.x), static_cast<float>(worldZ - m_origin.z));
}

void TerrainComponent::paintLayer(
		const WorldVector3& worldPosition, float radius, uint32_t layer, float strength) {
	const Vector3 local(worldPosition - m_origin);
	const Vector2 uv(local.x / m_heights->getSizeX(), local.z / m_heights->getSizeZ());
	m_material->getSplatMap().paint(
		uv, Vector2(radius / m_heights->getSizeX(), radius / m_heights->getSizeZ()), layer,
		strength);
}

std::optional<HeightFieldHit> TerrainComponent::raycast(
		const WorldVector3& origin, const Vector3& direction, float maxDistance) const {
	std::optional<HeightFieldHit> hit =
			m_heights->raycast(Vector3(origin - m_origin), direction, maxDistance);
	if (hit) hit->position += m_origin;
	return hit;
}

void TerrainComponent::setLodDistance(float distance) {
	if (!(distance > 0.0f) || !std::isfinite(distance)) {
		throw std::invalid_argument("TerrainComponent::setLodDistance: distance must be positive");
	}
	m_settings.lodDistance = distance;
}

void TerrainComponent::setCollision(bool enabled) {
	if (m_built && enabled != m_settings.collision) {
		throw std::logic_error(
			"TerrainComponent::setCollision: collision is fixed once the chunks exist");
	}
	m_settings.collision = enabled;
}

void TerrainComponent::setCastShadows(bool enabled) {
	m_settings.castShadows = enabled;
	m_material->setCastsShadows(enabled);
}

std::vector<uint32_t> TerrainComponent::chunksAffectedBy(uint32_t x0, uint32_t z0, uint32_t x1,
														 uint32_t z1) const {
	const uint32_t lastX = m_heights->getWidth() - 1;
	const uint32_t lastZ = m_heights->getDepth() - 1;
	const uint32_t quads = m_settings.chunkQuads;
	const uint32_t hx0 = x0 > 0 ? x0 - 1 : 0;
	const uint32_t hz0 = z0 > 0 ? z0 - 1 : 0;
	const uint32_t hx1 = std::min(x1 + 1, lastX);
	const uint32_t hz1 = std::min(z1 + 1, lastZ);
	const uint32_t cx0 = std::min(hx0 / quads, m_chunksX - 1);
	const uint32_t cz0 = std::min(hz0 / quads, m_chunksZ - 1);
	const uint32_t cx1 = std::min(hx1 / quads, m_chunksX - 1);
	const uint32_t cz1 = std::min(hz1 / quads, m_chunksZ - 1);
	std::vector<uint32_t> chunks;
	chunks.reserve(static_cast<size_t>(cx1 - cx0 + 1) * (cz1 - cz0 + 1));
	for (uint32_t z = cz0; z <= cz1; z++) {
		for (uint32_t x = cx0; x <= cx1; x++) chunks.push_back(z * m_chunksX + x);
	}
	return chunks;
}

void TerrainComponent::followOwner() {
	WorldObject* owner = world_object();
	if (owner == nullptr || !m_built) return;
	const WorldVector3 position = owner->getWorldPosition();
	if (position == m_origin) return;
	const WorldVector3 delta = position - m_origin;
	for (WorldObject* chunk : m_chunkObjects) {
		chunk->setWorldPosition(chunk->getWorldPosition() + delta);
	}
	m_origin = position;
}

void TerrainComponent::rebuildChunk(uint32_t chunkX, uint32_t chunkZ) {
	const uint32_t quads = m_settings.chunkQuads;
	const size_t index = static_cast<size_t>(chunkZ) * m_chunksX + chunkX;
	const TerrainChunkGeometry geometry = chunkGeometry(*m_heights, m_settings, chunkX, chunkZ);
	m_chunkMeshes[index]->replacePositions(geometry.positions.data(), geometry.positions.size());
	m_chunkMeshes[index]->replaceNormals(geometry.normals.data(), geometry.normals.size());
	if (!m_settings.collision) return;
	RigidBodyComponent* body = nullptr;
	for (auto& component : m_chunkObjects[index]->getComponents()) {
		body = dynamic_cast<RigidBodyComponent*>(component.get());
		if (body != nullptr) break;
	}
	if (body == nullptr) {
		throw std::logic_error("TerrainComponent: a colliding chunk is missing its body");
	}
	body->setShape(CollisionShape::heightField(chunkHeights(*m_heights, chunkX, chunkZ, quads),
											   quads + 1, m_heights->getSpacing()));
}

void TerrainComponent::rebuildDirty() {
	if (!m_built) return;
	const uint64_t revision = m_heights->getRevision();
	if (revision == m_appliedRevision) return;
	HeightDirtyRegion region;
	if (!m_heights->takeDirtyRegion(region)) {
		m_appliedRevision = revision;
		return;
	}
	const std::vector<uint32_t> chunks =
		chunksAffectedBy(region.x0, region.z0, region.x1, region.z1);
	for (uint32_t id : chunks) rebuildChunk(id % m_chunksX, id / m_chunksX);
	// Only grows the range, by the edited samples alone: a scan of the whole
	// field per brush step would dwarf the edit, and a range that is too wide
	// merely picks a finer level.
	for (uint32_t z = region.z0; z <= region.z1; z++) {
		for (uint32_t x = region.x0; x <= region.x1; x++) {
			const float height = m_heights->getSample(x, z);
			m_minHeight = std::min(m_minHeight, height);
			m_maxHeight = std::max(m_maxHeight, height);
		}
	}
	m_appliedRevision = revision;
}

_ref<NavMesh> TerrainComponent::buildNavMesh(const NavMeshBuildSettings& settings,
											 uint32_t lod) const {
	if (lod >= m_settings.lodLevels) {
		throw std::invalid_argument("TerrainComponent::buildNavMesh: level " +
									std::to_string(lod) + " does not exist");
	}
	// Every chunk at the same level shares edges exactly, so no stitching.
	const std::vector<uint32_t> chunkIndices =
		TerrainMesher::buildChunkIndices(m_settings.chunkQuads, lod, 0);
	const float chunkSize = getChunkSize();
	std::vector<Vector3> vertices;
	std::vector<uint32_t> indices;
	for (uint32_t cz = 0; cz < m_chunksZ; cz++) {
		for (uint32_t cx = 0; cx < m_chunksX; cx++) {
			const TerrainChunkGeometry geometry =
				TerrainMesher::buildChunkGeometry(*m_heights, cx, cz, m_settings.chunkQuads);
			const uint32_t base = static_cast<uint32_t>(vertices.size());
			const Vector3 offset(cx * chunkSize, 0.0f, cz * chunkSize);
			for (size_t v = 0; v < geometry.positions.size(); v += 3) {
				vertices.push_back(offset + Vector3(geometry.positions[v],
													geometry.positions[v + 1],
													geometry.positions[v + 2]));
			}
			for (uint32_t index : chunkIndices) indices.push_back(base + index);
		}
	}
	return NavMesh::build(vertices, indices, settings, m_origin);
}

uint8_t TerrainComponent::getChunkLod(uint32_t x, uint32_t z) const {
	const size_t i = static_cast<size_t>(z) * m_chunksX + x;
	if (x >= m_chunksX || z >= m_chunksZ || i >= m_chunkLods.size()) return 0;
	return m_chunkLods[i];
}

size_t TerrainComponent::getTriangleCount() const {
	size_t triangles = 0;
	for (const auto& mesh : m_chunkMeshes) {
		triangles += mesh->getIndexBuffer()->getBufferSize() / 3;
	}
	return triangles;
}

}  // namespace bird
