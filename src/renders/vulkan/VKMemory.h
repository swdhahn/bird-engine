#ifndef BIRD_VK_MEMORY_H
#define BIRD_VK_MEMORY_H

#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

#include "VKDevice.h"

namespace bird::vk {

/** Who writes and reads a buffer's memory. */
enum class VKMemoryKind : uint8_t {
	/** Read by the GPU; mapped as well where all memory is CPU-visible. */
	Device,
	/** Written by the CPU each frame, read by the GPU. */
	Upload,
	/** Written by the GPU, read by the CPU. */
	Readback
};

/** A VkBuffer with memory of its own, destroyed once the GPU is done with it. */
class VKStorage {
   public:
	VKStorage(std::shared_ptr<VKDevice> device, VkDeviceSize size, VkBufferUsageFlags usage,
			VKMemoryKind kind);
	~VKStorage();
	VKStorage(const VKStorage&) = delete;
	VKStorage& operator=(const VKStorage&) = delete;

	VkBuffer handle() const {
		return m_buffer;
	}
	VkDeviceSize size() const {
		return m_size;
	}
	/** CPU address of the memory, or nullptr when it has none. */
	void* mapped() const {
		return m_mapped;
	}
	/** Unlike the handle, never reused by a later buffer. */
	uint64_t id() const {
		return m_id;
	}
	/** Makes GPU writes visible at mapped(), after the GPU finished them. */
	void invalidate() const;

   private:
	std::shared_ptr<VKDevice> m_device;
	VkBuffer m_buffer = VK_NULL_HANDLE;
	VmaAllocation m_allocation = VK_NULL_HANDLE;
	VkDeviceSize m_size;
	void* m_mapped = nullptr;
	uint64_t m_id;
};

/** Part of a buffer. */
struct VKSlice {
	VkBuffer buffer = VK_NULL_HANDLE;
	VkDeviceSize offset = 0;
	/** Where the CPU writes it, or nullptr. */
	void* data = nullptr;
	/** VKStorage::id() of the buffer. */
	uint64_t bufferId = 0;
	/** The buffer, which outlives the slice. */
	const VKStorage* storage = nullptr;
};

/** Hands out ascending, aligned ranges of a fixed capacity. */
class VKRingAllocator {
   public:
	explicit VKRingAllocator(uint64_t capacity) : m_capacity(capacity) {}
	/**
	 * O(1).
	 * @param alignment A power of two.
	 * @return The range's offset, or nothing when it does not fit.
	 */
	std::optional<uint64_t> allocate(uint64_t size, uint64_t alignment) {
		const uint64_t offset = (m_used + alignment - 1) & ~(alignment - 1);
		if (offset > m_capacity || size > m_capacity - offset) return std::nullopt;
		m_used = offset + size;
		return offset;
	}
	void reset() {
		m_used = 0;
	}

   private:
	uint64_t m_capacity;
	uint64_t m_used = 0;
};

/**
 * CPU-written memory that lives for one frame: uniform blocks, vertices and
 * indices built each frame, and staging copies. Thread-safe.
 */
class VKFrameMemory {
   public:
	/** Bytes a descriptor may read past any slice (the largest block). */
	static constexpr VkDeviceSize kReadableTail = 12288;

	explicit VKFrameMemory(std::shared_ptr<VKDevice> device);
	/** Reserves memory until the next reset(). O(1) amortized. */
	VKSlice allocate(VkDeviceSize size, VkDeviceSize alignment);
	/** Copies `size` bytes into new uniform memory. */
	VKSlice uniform(const void* data, VkDeviceSize size);
	/** Copies `size` bytes into new vertex or index memory. */
	VKSlice vertices(const void* data, VkDeviceSize size);
	/**
	 * Copies elements to an offset that is a multiple of their size, so that a
	 * shader can index them from the start of the buffer.
	 */
	template <typename T>
	VKSlice elements(const std::vector<T>& elements) {
		VKSlice slice = allocate((elements.size() + 1) * sizeof(T), 16);
		const VkDeviceSize skipped = (sizeof(T) - slice.offset % sizeof(T)) % sizeof(T);
		slice.offset += skipped;
		slice.data = static_cast<uint8_t*>(slice.data) + skipped;
		std::memcpy(slice.data, elements.data(), elements.size() * sizeof(T));
		return slice;
	}
	/** Frees every slice. Only once the GPU has finished the frame. */
	void reset();

   private:
	static constexpr VkDeviceSize kBlockSize = 4u << 20;
	struct Block {
		std::unique_ptr<VKStorage> storage;
		VKRingAllocator ring;
	};
	std::unique_ptr<VKStorage> createStorage(VkDeviceSize size) const;

	std::shared_ptr<VKDevice> m_device;
	std::mutex m_mutex;
	/** Blocks of kBlockSize, reused from frame to frame. */
	std::vector<Block> m_blocks;
	size_t m_current = 0;
	/** Slices too large for a block, freed at reset(). */
	std::vector<std::unique_ptr<VKStorage>> m_large;
};

}  // namespace bird::vk

#endif	// BIRD_VK_MEMORY_H
