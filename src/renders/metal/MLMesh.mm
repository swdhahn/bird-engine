#include "MLMesh.h"

#include <stdexcept>

#include "MLRenderEncoder.h"

namespace bird::metal {

namespace {

template <typename T, uint8_t N>
MLBuffer& raw(Buffer<T, N>& buffer) {
	return static_cast<MLBuffer&>(*buffer.m_rawBuffer);
}

template <typename T, uint8_t N>
bool isEmpty(const std::unique_ptr<Buffer<T, N>>& buffer) {
	return buffer == nullptr || buffer->getBufferSize() == 0;
}

template <typename T, uint8_t N>
void upload(const std::unique_ptr<Buffer<T, N>>& buffer) {
	if (!isEmpty(buffer)) buffer->initialize();
}

template <typename T, uint8_t N>
void bindStream(MLRenderEncoder& encoder, uint32_t location,
		const std::unique_ptr<Buffer<T, N>>& buffer, MTLVertexFormat format) {
	if (isEmpty(buffer)) return;
	encoder.setStream(location, raw(*buffer).slice(),
			{static_cast<uint8_t>(format), static_cast<uint8_t>(N * sizeof(T))});
}

}  // namespace

MLMesh::MLMesh(std::unique_ptr<Buffer<uint32_t>> indices, std::unique_ptr<Buffer<float>> positions,
		std::unique_ptr<Buffer<float>> normals, std::unique_ptr<Buffer<float, 2>> textureCoords,
		std::unique_ptr<Buffer<float, 4>> tangents)
	: Mesh(std::move(indices), std::move(positions), std::move(normals), std::move(textureCoords),
			  std::move(tangents)) {
	upload(m_indexBuffer);
	upload(m_vertexBuffer);
	upload(m_normalBuffer);
	upload(m_textureCoordBuffer);
	upload(m_tangentBuffer);
}

void MLMesh::bindStreams(MLRenderEncoder& encoder) const {
	encoder.clearStreams();
	bindStream(encoder, attribute::kPosition, m_vertexBuffer, MTLVertexFormatFloat3);
	bindStream(encoder, attribute::kNormal, m_normalBuffer, MTLVertexFormatFloat3);
	bindStream(encoder, attribute::kTexCoord, m_textureCoordBuffer, MTLVertexFormatFloat2);
	bindStream(encoder, attribute::kTangent, m_tangentBuffer, MTLVertexFormatFloat4);
	bindStream(encoder, attribute::kJoints, m_jointBuffer, MTLVertexFormatUShort4);
	bindStream(encoder, attribute::kWeights, m_weightBuffer, MTLVertexFormatFloat4);
}

MLSlice MLMesh::indices() const {
	Buffer<uint32_t>* buffer = const_cast<MLMesh*>(this)->getIndexBuffer();
	if (buffer == nullptr) throw std::logic_error("MLMesh::indices: the mesh has no index buffer");
	return raw(*buffer).slice();
}

uint32_t MLMesh::indexCount() const {
	Buffer<uint32_t>* buffer = const_cast<MLMesh*>(this)->getIndexBuffer();
	return buffer == nullptr ? 0 : static_cast<uint32_t>(buffer->getBufferSize());
}

void MLMesh::onSkinAttached() {
	upload(m_jointBuffer);
	upload(m_weightBuffer);
}

void MLMesh::uploadIndices(std::unique_ptr<uint32_t[]> indices, size_t count) {
	m_indexBuffer->initialize(std::move(indices), count);
}

void MLMesh::bindSharedIndices() {
	// The first mesh to share the buffer uploads it.
	if (!raw(*m_sharedIndexBuffer).hasStorage()) m_sharedIndexBuffer->initialize();
	m_indexBuffer.reset();
}

}  // namespace bird::metal
