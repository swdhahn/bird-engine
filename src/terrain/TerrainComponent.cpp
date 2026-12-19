#include "TerrainComponent.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <string>

#include "../Application.h"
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

namespace {

constexpr uint8_t kNotUploaded = 0xFF;
constexpr size_t kMasksPerLevel = 16;

template <typename T, uint8_t N = 3>
std::unique_ptr<Buffer<T, N>> makeBuffer(const std::vector<T>& values, uint32_t mode) {
	auto data = std::make_unique<T[]>(values.size());
	std::memcpy(data.get(), values.data(), values.size() * sizeof(T));
	return BufferBuilder<T, N>(mode).data(std::move(data), values.size()).build();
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
	const size_t indexSets = static_cast<size_t>(settings.lodLevels) * kMasksPerLevel;
	m_indexCache.resize(indexSets);
	m_sharedIndices.resize(indexSets);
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

const std::vector<uint32_t>& TerrainComponent::indicesFor(uint8_t lod, uint8_t stitchMask) {
	std::vector<uint32_t>& cached = m_indexCache[lod * kMasksPerLevel + stitchMask];
	if (cached.empty()) {
		cached = TerrainMesher::buildChunkIndices(m_settings.chunkQuads, lod, stitchMask);
	}
	return cached;
}

std::shared_ptr<Buffer<uint32_t>> TerrainComponent::sharedIndices(uint8_t lod,
																 uint8_t stitchMask) {
	std::shared_ptr<Buffer<uint32_t>>& slot = m_sharedIndices[lod * kMasksPerLevel + stitchMask];
	if (slot) return slot;
	const std::vector<uint32_t>& indices = indicesFor(lod, stitchMask);
	if (indices.empty() || indices.size() % 3 != 0) {
		throw std::logic_error("TerrainComponent: a level of detail produced no triangles");
	}
	const uint32_t vertexCount = (m_settings.chunkQuads + 1) * (m_settings.chunkQuads + 1);
	for (uint32_t index : indices) {
		if (index >= vertexCount) {
			throw std::logic_error("TerrainComponent: a chunk index is outside the chunk");
		}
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

void TerrainComponent::init() {
	auto* owner = dynamic_cast<Scene*>(world_object());
	if (owner == nullptr) {
		throw std::logic_error("TerrainComponent: attach it to a Scene object");
	}
	m_origin = owner->getWorldPosition();
	m_material->setCastsShadows(m_settings.castShadows);
	m_material->syncControlMap();

	const uint32_t quads = m_settings.chunkQuads;
	const float chunkSize = getChunkSize();
	RigidBodySettings ground;
	ground.motionType = MotionType::Static;

	const size_t chunkCount = static_cast<size_t>(m_chunksX) * m_chunksZ;
	m_chunkObjects.reserve(chunkCount);
	m_chunkMeshes.reserve(chunkCount);
	for (uint32_t cz = 0; cz < m_chunksZ; cz++) {
		for (uint32_t cx = 0; cx < m_chunksX; cx++) {
			const TerrainChunkGeometry geometry =
				TerrainMesher::buildChunkGeometry(*m_heights, cx, cz, quads);
			MeshBuilder builder;
			// An empty private index buffer skips the upload. updateLod binds
			// the shared element buffer for the chunk's level of detail.
			builder
				.setIndexBuffer(BufferBuilder<uint32_t>(BUFFER_STAGED | BUFFER_ELEMENT_ARRAY)
									.capacity(0)
									.build())
				.setVertexBuffer(makeBuffer<float>(geometry.positions, BUFFER_STAGED | BUFFER_ARRAY))
				.setNormalBuffer(makeBuffer<float>(geometry.normals, BUFFER_STAGED | BUFFER_ARRAY))
				.setTextureCoordBuffer(
					makeBuffer<float, 2>(geometry.uvs, BUFFER_STAGED | BUFFER_ARRAY))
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
				chunk->addComponent(_own_mk<RigidBodyComponent>(
					CollisionShape::heightField(chunkHeights(*m_heights, cx, cz, quads),
												quads + 1, m_heights->getSpacing()),
					ground));
			}
			m_chunkObjects.push_back(chunk.get());
			m_chunkMeshes.push_back(std::move(mesh));
			owner->addChild(std::move(chunk));
		}
	}
	m_chunkLods.assign(chunkCount, kNotUploaded);
	m_chunkMasks.assign(chunkCount, 0);
	// The meshes already match the field, so a pre-init edit must not rebuild.
	HeightDirtyRegion discarded;
	m_heights->takeDirtyRegion(discarded);
	m_appliedRevision = m_heights->getRevision();
	m_built = true;

	// Pick levels right away so the first frame (or a paused editor) does
	// not draw an empty index buffer.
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
	if (Camera* camera = APPLICATION ? APPLICATION->getCamera() : nullptr) {
		updateLod(camera->getWorldPosition());
	}
}

uint32_t TerrainComponent::updateLod(const Vector3& viewerWorld) {
	if (m_chunkMeshes.empty()) return 0;
	const TerrainLodSelection selection =
		TerrainLod::select(lodLayout(), viewerWorld - m_origin, m_minHeight, m_maxHeight);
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

float TerrainComponent::getHeightAt(float worldX, float worldZ) const {
	return m_origin.y + m_heights->getHeightAt(worldX - m_origin.x, worldZ - m_origin.z);
}

Vector3 TerrainComponent::getNormalAt(float worldX, float worldZ) const {
	return m_heights->getNormalAt(worldX - m_origin.x, worldZ - m_origin.z);
}

void TerrainComponent::paintLayer(const Vector3& worldPosition, float radius, uint32_t layer,
								  float strength) {
	const Vector2 uv((worldPosition.x - m_origin.x) / m_heights->getSizeX(),
					 (worldPosition.z - m_origin.z) / m_heights->getSizeZ());
	m_material->getSplatMap().paint(
		uv, Vector2(radius / m_heights->getSizeX(), radius / m_heights->getSizeZ()), layer,
		strength);
}

std::optional<HeightFieldHit> TerrainComponent::raycast(const Vector3& origin,
														const Vector3& direction,
														float maxDistance) const {
	std::optional<HeightFieldHit> hit =
		m_heights->raycast(origin - m_origin, direction, maxDistance);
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
	const Vector3 position = owner->getWorldPosition();
	if (position.x == m_origin.x && position.y == m_origin.y && position.z == m_origin.z) return;
	const Vector3 delta = position - m_origin;
	for (WorldObject* chunk : m_chunkObjects) {
		chunk->setWorldPosition(chunk->getWorldPosition() + delta);
	}
	m_origin = position;
}

void TerrainComponent::rebuildChunk(uint32_t chunkX, uint32_t chunkZ) {
	const uint32_t quads = m_settings.chunkQuads;
	const size_t index = static_cast<size_t>(chunkZ) * m_chunksX + chunkX;
	const TerrainChunkGeometry geometry =
		TerrainMesher::buildChunkGeometry(*m_heights, chunkX, chunkZ, quads);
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
	m_minHeight = m_heights->getMinHeight();
	m_maxHeight = m_heights->getMaxHeight();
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
			const Vector3 offset = m_origin + Vector3(cx * chunkSize, 0.0f, cz * chunkSize);
			for (size_t v = 0; v < geometry.positions.size(); v += 3) {
				vertices.push_back(offset + Vector3(geometry.positions[v],
													geometry.positions[v + 1],
													geometry.positions[v + 2]));
			}
			for (uint32_t index : chunkIndices) indices.push_back(base + index);
		}
	}
	return NavMesh::build(vertices, indices, settings);
}

uint8_t TerrainComponent::getChunkLod(uint32_t x, uint32_t z) const {
	const size_t i = static_cast<size_t>(z) * m_chunksX + x;
	if (x >= m_chunksX || z >= m_chunksZ || i >= m_chunkLods.size() ||
		m_chunkLods[i] == kNotUploaded) {
		return 0;
	}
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
