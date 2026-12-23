#include "FoliageLodGenerator.h"

#include <cmath>
#include <cstring>
#include <stdexcept>
#include <unordered_map>

#include "../renders/generic/Buffer.h"
#include "../renders/generic/Mesh.h"
#include "../util/Math.h"
#include "third_party/meshoptimizer/meshoptimizer.h"

namespace bird::foliage {

namespace {

template <typename T, uint8_t N>
std::unique_ptr<Buffer<T, N>> copyStream(Buffer<T, N>* source, uint32_t mode) {
	if (source == nullptr || source->m_pData == nullptr || source->getBufferSize() == 0) {
		return nullptr;
	}
	const size_t count = source->getBufferSize();
	auto data = std::make_unique<T[]>(count);
	std::memcpy(data.get(), source->m_pData.get(), count * sizeof(T));
	return BufferBuilder<T, N>(mode).data(std::move(data), count).build();
}

/** Corner normals within this cosine of each other count as one normal. */
constexpr float kSameNormalCosine = 0.99999f;

/**
 * Least cosine between a flat triangle's shared normal and its face normal.
 * Loose, because the two halves of a quad that is not planar share the quad's
 * normal; it only rules out authored normals such as upward-lit leaf cards.
 */
constexpr float kFacingCosine = 0.5f;

/** Share of flat triangles from which a mesh is treated as faceted. */
constexpr double kFacetedShare = 0.9;

Vector3 positionAt(const float* positions, uint32_t vertex) {
	return Vector3(positions[vertex * 3], positions[vertex * 3 + 1], positions[vertex * 3 + 2]);
}

/**
 * Whether the mesh is flat shaded: nearly every triangle has one normal for
 * all three corners, roughly its face normal, as in low-poly models that
 * store one copy of each corner per face. Degenerate triangles count as flat.
 * O(triangles).
 */
bool isFaceted(const uint32_t* indices, size_t indexCount, const float* positions,
		const float* normals) {
	size_t flat = 0;
	for (size_t i = 0; i < indexCount; i += 3) {
		const Vector3 a = positionAt(positions, indices[i]);
		const Vector3 face = glm::cross(positionAt(positions, indices[i + 1]) - a,
				positionAt(positions, indices[i + 2]) - a);
		const float length = glm::length(face);
		if (length < 1e-12f) {
			flat++;
			continue;
		}
		Vector3 corners[3];
		bool valid = true;
		for (size_t k = 0; k < 3; k++) {
			corners[k] = positionAt(normals, indices[i + k]);
			const float cornerLength = glm::length(corners[k]);
			valid = valid && cornerLength > 1e-12f;
			if (valid) corners[k] /= cornerLength;
		}
		if (valid && glm::dot(corners[0], corners[1]) >= kSameNormalCosine &&
				glm::dot(corners[0], corners[2]) >= kSameNormalCosine &&
				glm::dot(corners[0], face / length) >= kFacingCosine) {
			flat++;
		}
	}
	return static_cast<double>(flat) >= kFacetedShare * static_cast<double>(indexCount / 3);
}

/** A mesh with corners merged by exact position, ignoring every other attribute. */
struct WeldedSurface {
	std::vector<float> positions;
	std::vector<uint32_t> indices;
	/** For each welded vertex, the first source vertex at its position. */
	std::vector<uint32_t> sourceVertex;
};

struct PositionKey {
	uint32_t x, y, z;
	bool operator==(const PositionKey& other) const {
		return x == other.x && y == other.y && z == other.z;
	}
};

struct PositionKeyHash {
	size_t operator()(const PositionKey& key) const {
		return (static_cast<size_t>(key.x) * 73856093u) ^ (static_cast<size_t>(key.y) * 19349663u) ^
			   (static_cast<size_t>(key.z) * 83492791u);
	}
};

/** Welds corners at the same position and drops triangles that collapse. O(indices). */
WeldedSurface weldByPosition(
		const uint32_t* indices, size_t indexCount, const float* positions, size_t vertexCount) {
	WeldedSurface welded;
	std::unordered_map<PositionKey, uint32_t, PositionKeyHash> byPosition;
	byPosition.reserve(vertexCount);
	std::vector<uint32_t> remap(vertexCount);
	for (uint32_t v = 0; v < vertexCount; v++) {
		PositionKey key{};
		std::memcpy(&key.x, &positions[v * 3], sizeof(float));
		std::memcpy(&key.y, &positions[v * 3 + 1], sizeof(float));
		std::memcpy(&key.z, &positions[v * 3 + 2], sizeof(float));
		const auto [entry, inserted] =
				byPosition.try_emplace(key, static_cast<uint32_t>(welded.sourceVertex.size()));
		if (inserted) {
			welded.positions.insert(welded.positions.end(),
					{positions[v * 3], positions[v * 3 + 1], positions[v * 3 + 2]});
			welded.sourceVertex.push_back(v);
		}
		remap[v] = entry->second;
	}
	welded.indices.reserve(indexCount);
	for (size_t i = 0; i < indexCount; i += 3) {
		const uint32_t a = remap[indices[i]], b = remap[indices[i + 1]], c = remap[indices[i + 2]];
		if (a == b || b == c || a == c) continue;
		welded.indices.insert(welded.indices.end(), {a, b, c});
	}
	return welded;
}

/** Target index count for `ratio` of `indexCount` indices: whole triangles, at least one. */
size_t targetIndexCount(size_t indexCount, float ratio) {
	const size_t target =
			static_cast<size_t>(std::floor(static_cast<double>(indexCount) * ratio / 3.0)) * 3;
	return target < 3 ? 3 : target;
}

/**
 * Simplifies an index list into `out` (sized like `indices`): topology-aware
 * first, then sloppy when that cannot get near the target, since disconnected
 * cards (leaves) resist topology-preserving collapse. Returns indices written.
 */
size_t simplifyIndices(std::vector<uint32_t>& out, const uint32_t* indices, size_t indexCount,
		const float* positions, size_t vertexCount, size_t target) {
	float resultError = 0.0f;
	size_t written = meshopt_simplify(out.data(), indices, indexCount, positions, vertexCount,
			sizeof(float) * 3, target, 0.05f, 0, &resultError);
	if (written > target + target / 4) {
		written = meshopt_simplifySloppy(out.data(), indices, indexCount, positions, vertexCount,
				sizeof(float) * 3, target, 0.2f, &resultError);
	}
	return written;
}

/**
 * A flat-shaded mesh of the welded triangles in `simplified`: three vertices
 * per triangle carrying its face normal, so the facets stay hard like the
 * source's. Texture coordinates come from the source vertex each welded
 * vertex started from. Returns null when every triangle is degenerate.
 */
std::shared_ptr<Mesh> facetedMesh(const WeldedSurface& welded,
		const std::vector<uint32_t>& simplified, const std::shared_ptr<Mesh>& source) {
	auto* sourceUvs = source->getTextureCoordBuffer();
	const float* uvData = sourceUvs && sourceUvs->m_pData ? sourceUvs->m_pData.get() : nullptr;
	std::vector<float> positions, normals, uvs;
	positions.reserve(simplified.size() * 3);
	normals.reserve(simplified.size() * 3);
	for (size_t i = 0; i < simplified.size(); i += 3) {
		const Vector3 a = positionAt(welded.positions.data(), simplified[i]);
		const Vector3 b = positionAt(welded.positions.data(), simplified[i + 1]);
		const Vector3 c = positionAt(welded.positions.data(), simplified[i + 2]);
		const Vector3 face = glm::cross(b - a, c - a);
		const float length = glm::length(face);
		if (length < 1e-12f) continue;
		const Vector3 normal = face / length;
		for (size_t k = 0; k < 3; k++) {
			const uint32_t v = simplified[i + k];
			positions.insert(positions.end(), {welded.positions[v * 3], welded.positions[v * 3 + 1],
													  welded.positions[v * 3 + 2]});
			normals.insert(normals.end(), {normal.x, normal.y, normal.z});
			if (uvData) {
				const uint32_t s = welded.sourceVertex[v];
				uvs.insert(uvs.end(), {uvData[s * 2], uvData[s * 2 + 1]});
			}
		}
	}
	if (positions.empty()) return nullptr;
	const size_t vertexCount = positions.size() / 3;
	auto indexData = std::make_unique<uint32_t[]>(vertexCount);
	for (size_t i = 0; i < vertexCount; i++) indexData[i] = static_cast<uint32_t>(i);
	auto copy = [](const std::vector<float>& values) {
		auto data = std::make_unique<float[]>(values.size());
		std::memcpy(data.get(), values.data(), values.size() * sizeof(float));
		return data;
	};
	MeshBuilder builder;
	builder.setIndexBuffer(BufferBuilder<uint32_t>(BUFFER_STAGED | BUFFER_ELEMENT_ARRAY)
								   .data(std::move(indexData), vertexCount)
								   .build())
			.setVertexBuffer(BufferBuilder<float>(BUFFER_STAGED | BUFFER_ARRAY)
							.data(copy(positions), positions.size())
							.build())
			.setNormalBuffer(BufferBuilder<float>(BUFFER_STAGED | BUFFER_ARRAY)
							.data(copy(normals), normals.size())
							.build())
			.setMaterial(source->getMaterial());
	if (!uvs.empty()) {
		builder.setTextureCoordBuffer(BufferBuilder<float, 2>(BUFFER_STAGED | BUFFER_ARRAY)
											  .data(copy(uvs), uvs.size())
											  .build());
	}
	return builder.build();
}

}  // namespace

uint32_t triangleCount(const Mesh& mesh) {
	auto* indices = const_cast<Mesh&>(mesh).getIndexBuffer();
	return indices ? static_cast<uint32_t>(indices->getBufferSize() / 3) : 0u;
}

std::shared_ptr<Mesh> simplifyMesh(const std::shared_ptr<Mesh>& source, float ratio) {
	if (!(ratio > 0.0f) || ratio > 1.0f) {
		throw std::invalid_argument("simplifyMesh: ratio must lie in (0, 1]");
	}
	if (!source) throw std::invalid_argument("simplifyMesh: source mesh is null");
	auto* indexBuffer = source->getIndexBuffer();
	auto* positions = source->getVertexBuffer();
	if (indexBuffer == nullptr || indexBuffer->m_pData == nullptr || positions == nullptr ||
			positions->m_pData == nullptr || positions->getAttributeSize() != 3) {
		return source;
	}
	const size_t indexCount = indexBuffer->getBufferSize();
	const size_t vertexCount = positions->getBufferSize() / 3;
	if (indexCount < 24 || vertexCount == 0) return source;
	// Line or point records imported into the triangle list leave a partial
	// triangle; meshoptimizer asserts on those, so such meshes stay as they are.
	if (indexCount % 3 != 0) return source;

	const uint32_t* indices = indexBuffer->m_pData.get();
	const float* vertexData = positions->m_pData.get();

	// Faceted (flat-shaded) meshes: simplify the welded surface, then give
	// every triangle its own face normal again. Simplifying the split corners
	// directly would reuse normals of faces that no longer exist.
	auto* normalBuffer = source->getNormalBuffer();
	if (normalBuffer != nullptr && normalBuffer->m_pData != nullptr &&
			normalBuffer->getBufferSize() == vertexCount * 3 &&
			isFaceted(indices, indexCount, vertexData, normalBuffer->m_pData.get())) {
		const WeldedSurface welded = weldByPosition(indices, indexCount, vertexData, vertexCount);
		if (welded.indices.size() < 3) return source;
		std::vector<uint32_t> simplified(welded.indices.size());
		const size_t written = simplifyIndices(simplified, welded.indices.data(),
				welded.indices.size(), welded.positions.data(), welded.positions.size() / 3,
				targetIndexCount(welded.indices.size(), ratio));
		if (written < 3) return source;
		simplified.resize(written);
		auto faceted = facetedMesh(welded, simplified, source);
		return faceted ? faceted : source;
	}

	const size_t target = targetIndexCount(indexCount, ratio);
	std::vector<uint32_t> simplified(indexCount);
	size_t written =
			simplifyIndices(simplified, indices, indexCount, vertexData, vertexCount, target);
	if (written < 3) return source;
	simplified.resize(written);
	meshopt_optimizeVertexCache(simplified.data(), simplified.data(), written, vertexCount);

	auto indexData = std::make_unique<uint32_t[]>(written);
	std::memcpy(indexData.get(), simplified.data(), written * sizeof(uint32_t));
	MeshBuilder builder;
	builder.setIndexBuffer(BufferBuilder<uint32_t>(BUFFER_STAGED | BUFFER_ELEMENT_ARRAY)
								   .data(std::move(indexData), written)
								   .build())
			.setVertexBuffer(copyStream(positions, BUFFER_STAGED | BUFFER_ARRAY))
			.setMaterial(source->getMaterial());
	if (auto normals = copyStream(source->getNormalBuffer(), BUFFER_STAGED | BUFFER_ARRAY)) {
		builder.setNormalBuffer(std::move(normals));
	}
	if (auto uvs = copyStream(source->getTextureCoordBuffer(), BUFFER_STAGED | BUFFER_ARRAY)) {
		builder.setTextureCoordBuffer(std::move(uvs));
	}
	if (auto tangents = copyStream(source->getTangentBuffer(), BUFFER_STAGED | BUFFER_ARRAY)) {
		builder.setTangentBuffer(std::move(tangents));
	}
	return builder.build();
}

}  // namespace bird::foliage
