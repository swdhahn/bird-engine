#include "FoliageLodGenerator.h"

#include <cmath>
#include <cstring>
#include <stdexcept>

#include "../renders/generic/Buffer.h"
#include "../renders/generic/Mesh.h"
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

	const uint32_t* indices = indexBuffer->m_pData.get();
	const float* vertexData = positions->m_pData.get();
	size_t target =
			static_cast<size_t>(std::floor(static_cast<double>(indexCount) * ratio / 3.0)) * 3;
	if (target < 3) target = 3;

	std::vector<uint32_t> simplified(indexCount);
	float resultError = 0.0f;
	size_t written = meshopt_simplify(simplified.data(), indices, indexCount, vertexData,
			vertexCount, sizeof(float) * 3, target, 0.05f, 0, &resultError);
	// Disconnected cards (leaves) resist topology-preserving collapse.
	if (written > target + target / 4) {
		written = meshopt_simplifySloppy(simplified.data(), indices, indexCount, vertexData,
				vertexCount, sizeof(float) * 3, target, 0.2f, &resultError);
	}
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
