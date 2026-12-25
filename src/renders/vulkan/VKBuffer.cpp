#include "VKBuffer.h"

#include <algorithm>
#include <cstring>
#include <stdexcept>

#include "VKContext.h"

namespace bird::vk {

VKBuffer::VKBuffer(BufferMode mode, void* data, size_t count, uint16_t elementSize)
	: RawBuffer(mode, data, count, elementSize) {
	if (!(mode & (BUFFER_ARRAY | BUFFER_ELEMENT_ARRAY | BUFFER_UNIFORM))) {
		throw std::invalid_argument(
				"VKBuffer: the mode needs BUFFER_ARRAY, BUFFER_ELEMENT_ARRAY or BUFFER_UNIFORM");
	}
}

void VKBuffer::initialize() {
	allocate(m_pData, m_size);
}

void VKBuffer::initialize(void* data, size_t count) {
	allocate(data, count);
}

void VKBuffer::allocate(const void* data, size_t count) {
	m_size = count;
	const size_t bytes = count * m_dataSize;
	if (isUniform()) {
		m_contents.assign(bytes, 0);
		if (data) std::memcpy(m_contents.data(), data, bytes);
		m_sliceFrame = 0;
		return;
	}
	if (bytes == 0) {
		m_storage.reset();
		return;
	}
	VKContext& context = VKContext::current();
	const VkBufferUsageFlags usage = (m_bufferMode & BUFFER_ELEMENT_ARRAY)
											 ? VK_BUFFER_USAGE_INDEX_BUFFER_BIT
											 : VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
	m_storage = std::make_unique<VKStorage>(context.device(), bytes, usage, VKMemoryKind::Device);
	if (data) context.uploads().fillBuffer(*m_storage, data, bytes);
}

void VKBuffer::update(void* data, size_t count, uint32_t offset) {
	const size_t required = static_cast<size_t>(offset) + count;
	if (required > m_size) {
		if (offset != 0) {
			throw std::out_of_range("VKBuffer::update: offset write exceeds buffer capacity.");
		}
		// Doubling amortizes reallocation to O(1) per element.
		allocate(nullptr, std::max(required, m_size * 2));
	}
	const size_t start = static_cast<size_t>(offset) * m_dataSize;
	const size_t bytes = count * m_dataSize;
	if (isUniform()) {
		std::memcpy(m_contents.data() + start, data, bytes);
		m_sliceFrame = 0;
		return;
	}
	if (!m_storage) allocate(nullptr, m_size);
	VKContext::current().uploads().updateBuffer(*m_storage, data, bytes, start);
}

void VKBuffer::bindToBindingPoint() {
	if (!isUniform()) {
		throw std::logic_error(
				"VKBuffer::bindToBindingPoint: only uniform buffers have binding points.");
	}
	VKFrames& frames = VKContext::current().frames();
	VKCommands& commands = frames.commands();
	if (m_sliceFrame != frames.number()) {
		m_slice = frames.memory().uniform(m_contents.data(), m_contents.size());
		m_sliceFrame = frames.number();
	}
	commands.bindBlock(m_bindingPoint, m_slice);
}

}  // namespace bird::vk
