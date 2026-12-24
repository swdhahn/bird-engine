//
// Created by Seth Hahn on 11/30/22.
//

#include "GLMesh.h"

#include <stdexcept>

#include "GLApi.h"

namespace bird::gl {

namespace {

/**
 * Uploads a vertex stream and binds the stream to a fixed attribute location
 * when present. Fixed locations let every shader assume the same layout.
 */
template <typename T, uint8_t N>
void bindAttribute(Buffer<T, N>* buffer, GLuint location) {
	if (buffer == nullptr || buffer->getBufferSize() == 0) return;
	buffer->initialize();
	glEnableVertexAttribArray(location);
	glVertexAttribPointer(location, N, GL_FLOAT, GL_FALSE, N * sizeof(float),
						  nullptr);
}

}  // namespace

GLMesh::GLMesh(std::unique_ptr<Buffer<uint32_t>> indexBuffer,
			   std::unique_ptr<Buffer<float>> vertexBuffer,
			   std::unique_ptr<Buffer<float>> normalBuffer,
			   std::unique_ptr<Buffer<float, 2>> textureCoordBuffer,
			   std::unique_ptr<Buffer<float, 4>> tangentBuffer)
	: Mesh(std::move(indexBuffer), std::move(vertexBuffer),
		   std::move(normalBuffer), std::move(textureCoordBuffer),
		   std::move(tangentBuffer)) {
	glGenVertexArrays(1, &m_vao);
	glBindVertexArray(m_vao);

	if (m_indexBuffer != nullptr && m_indexBuffer->getBufferSize() > 0) {
		m_indexBuffer->initialize();
	}

	bindAttribute(m_vertexBuffer.get(), ATTRIBUTE_POSITION);
	bindAttribute(m_normalBuffer.get(), ATTRIBUTE_NORMAL);
	bindAttribute(m_textureCoordBuffer.get(), ATTRIBUTE_TEXCOORD);
	bindAttribute(m_tangentBuffer.get(), ATTRIBUTE_TANGENT);

	// Absent streams read the default generic attribute (0, 0, 0, 1);
	// shaders detect a zero tangent and derive a frame from derivatives.
	glBindVertexArray(0);
}

GLMesh::~GLMesh() {
	glDeleteVertexArrays(1, &m_vao);
}

void GLMesh::uploadIndices(std::unique_ptr<uint32_t[]> indices, size_t count) {
	glBindVertexArray(m_vao);
	m_indexBuffer->initialize(std::move(indices), count);
	glBindVertexArray(0);
}

void GLMesh::bindSharedIndices() {
	// Element-array binding is VAO state, and a core profile rejects that
	// bind when no VAO is bound. Upload while this VAO is bound, once.
	auto* glBuffer = dynamic_cast<GLBuffer*>(m_sharedIndexBuffer->m_rawBuffer.get());
	if (glBuffer == nullptr || glBuffer->id() == 0) {
		throw std::logic_error("GLMesh::bindSharedIndices: index buffer has no GL name");
	}
	glBindVertexArray(m_vao);
	glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, glBuffer->id());
	if (!glBuffer->hasStorage()) glBuffer->initialize();
	glBindVertexArray(0);
	m_indexBuffer.reset();
}

void GLMesh::onSkinAttached() {
	glBindVertexArray(m_vao);
	bindAttribute(m_weightBuffer.get(), ATTRIBUTE_WEIGHTS);
	// Joint indices stay integers in the shader (uvec4): no normalization
	// and no float conversion.
	m_jointBuffer->initialize();
	glEnableVertexAttribArray(ATTRIBUTE_JOINTS);
	glVertexAttribIPointer(ATTRIBUTE_JOINTS, 4, GL_UNSIGNED_SHORT,
						   4 * sizeof(uint16_t), nullptr);
	glBindVertexArray(0);
}

void GLMesh::updateMesh() {}

namespace {

/** Binds an already-uploaded stream to a location of the bound VAO. */
template <typename T, uint8_t N>
void bindExistingAttribute(Buffer<T, N>* buffer, GLuint location) {
	if (buffer == nullptr || buffer->getBufferSize() == 0) return;
	auto* raw = dynamic_cast<GLBuffer*>(buffer->m_rawBuffer.get());
	if (raw == nullptr || raw->id() == 0) return;
	glBindBuffer(GL_ARRAY_BUFFER, raw->id());
	glEnableVertexAttribArray(location);
	glVertexAttribPointer(location, N, GL_FLOAT, GL_FALSE, N * sizeof(float), nullptr);
}

}  // namespace

uint32_t GLMesh::createVertexArrayCopy() const {
	auto* self = const_cast<GLMesh*>(this);
	auto* positions = self->getVertexBuffer();
	auto* rawPositions = positions ? dynamic_cast<GLBuffer*>(positions->m_rawBuffer.get()) : nullptr;
	if (rawPositions == nullptr || rawPositions->id() == 0) {
		throw std::logic_error("GLMesh::createVertexArrayCopy: the mesh has no uploaded positions");
	}
	GLuint vao = 0;
	glGenVertexArrays(1, &vao);
	glBindVertexArray(vao);
	bindExistingAttribute(self->getVertexBuffer(), ATTRIBUTE_POSITION);
	bindExistingAttribute(self->getNormalBuffer(), ATTRIBUTE_NORMAL);
	bindExistingAttribute(self->getTextureCoordBuffer(), ATTRIBUTE_TEXCOORD);
	bindExistingAttribute(self->getTangentBuffer(), ATTRIBUTE_TANGENT);
	if (auto* indices = self->getIndexBuffer()) {
		if (auto* rawIndices = dynamic_cast<GLBuffer*>(indices->m_rawBuffer.get())) {
			glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, rawIndices->id());
		}
	}
	glBindVertexArray(0);
	glBindBuffer(GL_ARRAY_BUFFER, 0);
	return vao;
}

const uint32_t& GLMesh::getVAO() const {
	return m_vao;
}

}  // namespace bird::gl
