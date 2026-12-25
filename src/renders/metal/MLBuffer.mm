#include "MLBuffer.h"

#include <algorithm>
#include <cstring>
#include <stdexcept>

#include "MLContext.h"

namespace bird::metal {

MLBuffer::MLBuffer(BufferMode mode, void* data, size_t size, uint16_t dataSize)
	: RawBuffer(mode, data, size, dataSize) {
	m_bindingPoint = 0;
	if ((mode & (BUFFER_ARRAY | BUFFER_ELEMENT_ARRAY | BUFFER_UNIFORM)) == 0) {
		throw std::invalid_argument(
				"MLBuffer: the mode must name BUFFER_ARRAY, BUFFER_ELEMENT_ARRAY or BUFFER_UNIFORM");
	}
	if ((mode & BUFFER_STAGED) == 0) {
		throw std::invalid_argument("MLBuffer: only BUFFER_STAGED buffers are supported");
	}
}

MLBuffer::~MLBuffer() {
	if (isUniform()) MLContext::current().bindings().forget(this);
}

void MLBuffer::allocate(const void* data) {
	const size_t bytes = byteSize();
	if (isUniform()) {
		m_uniforms.assign(bytes, 0);
		if (data != nullptr) std::memcpy(m_uniforms.data(), data, bytes);
		m_sliceFrame = 0;
	} else {
		id<MTLDevice> device = MLContext::current().device();
		// Metal has no empty buffers.
		m_buffer = data != nullptr && bytes > 0
						   ? [device newBufferWithBytes:data
												 length:bytes
												options:MTLResourceStorageModeShared]
						   : [device newBufferWithLength:std::max<size_t>(bytes, 4)
												 options:MTLResourceStorageModeShared];
		if (m_buffer == nil) throw std::runtime_error("MLBuffer: out of memory");
		m_lastUse = 0;
	}
	m_storageAllocated = true;
}

void MLBuffer::initialize() {
	initialize(m_pData, m_size);
}

void MLBuffer::initialize(void* data, size_t size) {
	m_size = size;
	allocate(data);
	if (isUniform()) bindToBindingPoint();
}

void MLBuffer::update(void* data, size_t size, uint32_t offset) {
	const size_t required = static_cast<size_t>(offset) + size;
	if (required > m_size) {
		// Growth discards the contents, so only a write from the start may.
		if (offset != 0) {
			throw std::out_of_range("MLBuffer::update: offset write exceeds buffer capacity.");
		}
		m_size = std::max(required, m_size * 2);
		allocate(nullptr);
	} else if (!m_storageAllocated) {
		allocate(m_pData);
	}
	const size_t start = static_cast<size_t>(offset) * m_dataSize;
	const size_t bytes = size * m_dataSize;
	if (bytes == 0) return;
	if (isUniform()) {
		std::memcpy(m_uniforms.data() + start, data, bytes);
		m_sliceFrame = 0;
		return;
	}
	if (m_lastUse > MLContext::current().completedSubmission()) {
		id<MTLBuffer> old = m_buffer;
		allocate(bytes == byteSize() ? nullptr : old.contents);
	}
	std::memcpy(static_cast<uint8_t*>(m_buffer.contents) + start, data, bytes);
}

void MLBuffer::bindToBindingPoint() {
	if (!isUniform()) {
		throw std::logic_error(
				"MLBuffer::bindToBindingPoint: only uniform buffers have binding points.");
	}
	MLContext::current().bindings().setUniforms(m_bindingPoint, this);
}

MLSlice MLBuffer::slice() {
	MLContext& context = MLContext::current();
	if (!isUniform()) {
		if (!m_storageAllocated) allocate(m_pData);
		m_lastUse = context.submission();
		return {m_buffer, 0};
	}
	const uint64_t frame = context.frame();
	if (m_sliceFrame != frame) {
		m_slice = context.arena().upload(m_uniforms.data(), m_uniforms.size());
		m_sliceFrame = frame;
	}
	return m_slice;
}

}  // namespace bird::metal
