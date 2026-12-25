#ifndef BIRD_VK_BUFFER_H
#define BIRD_VK_BUFFER_H

#include <memory>
#include <vector>

#include "../generic/RawBuffer.h"
#include "VKMemory.h"

namespace bird::vk {

/**
 * A buffer of the public API. Uniform buffers keep their contents on the CPU
 * and copy them into frame memory when bound, so an update never disturbs
 * draws recorded before it. Vertex and index buffers own GPU memory, and an
 * update applies before the draws of the present frame.
 */
class VKBuffer : public RawBuffer {
   public:
	/** @throws std::invalid_argument when the mode names no use. */
	VKBuffer(BufferMode mode, void* data, size_t count, uint16_t elementSize);

	void initialize() override;
	void initialize(void* data, size_t count) override;
	void update(void* data, size_t count, uint32_t offset) override;
	void bindToBindingPoint() override;

	/** GPU buffer of vertices or indices; null before initialize(). */
	VkBuffer handle() const {
		return m_storage ? m_storage->handle() : VK_NULL_HANDLE;
	}
	bool hasStorage() const {
		return m_storage != nullptr;
	}

   private:
	bool isUniform() const {
		return (m_bufferMode & BUFFER_UNIFORM) != 0;
	}
	/** Replaces the storage; draws recorded earlier keep the old one. */
	void allocate(const void* data, size_t count);

	std::unique_ptr<VKStorage> m_storage;
	std::vector<uint8_t> m_contents;
	VKSlice m_slice;
	/** VKFrames::number() that m_slice belongs to; 0 when outdated. */
	uint64_t m_sliceFrame = 0;
};

}  // namespace bird::vk

#endif	// BIRD_VK_BUFFER_H
