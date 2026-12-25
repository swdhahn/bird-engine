#include "VKMemory.h"

#include <cstring>

namespace bird::vk {

VKStorage::VKStorage(std::shared_ptr<VKDevice> device, VkDeviceSize size,
		VkBufferUsageFlags usage, VKMemoryKind kind)
	: m_device(std::move(device)), m_size(size), m_id(nextUniqueId()) {
	VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
	info.size = size;
	info.usage = usage;
	VmaAllocationCreateInfo allocation{};
	allocation.usage = VMA_MEMORY_USAGE_AUTO;
	switch (kind) {
		case VKMemoryKind::Device:
			info.usage |= VK_BUFFER_USAGE_TRANSFER_DST_BIT;
			allocation.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
			if (m_device->capabilities().unifiedMemory) {
				allocation.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
								   VMA_ALLOCATION_CREATE_MAPPED_BIT;
				allocation.requiredFlags = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
			}
			break;
		case VKMemoryKind::Upload:
			allocation.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
							   VMA_ALLOCATION_CREATE_MAPPED_BIT;
			allocation.requiredFlags = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
			break;
		case VKMemoryKind::Readback:
			info.usage |= VK_BUFFER_USAGE_TRANSFER_DST_BIT;
			allocation.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT |
							   VMA_ALLOCATION_CREATE_MAPPED_BIT;
			break;
	}
	VmaAllocationInfo result{};
	check(vmaCreateBuffer(m_device->allocator(), &info, &allocation, &m_buffer, &m_allocation,
				  &result),
			"vmaCreateBuffer");
	m_mapped = result.pMappedData;
}

VKStorage::~VKStorage() {
	VKDevice* device = m_device.get();
	device->retire([device, buffer = m_buffer, allocation = m_allocation] {
		vmaDestroyBuffer(device->allocator(), buffer, allocation);
	});
}

void VKStorage::invalidate() const {
	vmaInvalidateAllocation(m_device->allocator(), m_allocation, 0, VK_WHOLE_SIZE);
}

VKFrameMemory::VKFrameMemory(std::shared_ptr<VKDevice> device) : m_device(std::move(device)) {}

std::unique_ptr<VKStorage> VKFrameMemory::createStorage(VkDeviceSize size) const {
	return std::make_unique<VKStorage>(m_device, size + kReadableTail,
			VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT |
					VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
					VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
			VKMemoryKind::Upload);
}

VKSlice VKFrameMemory::allocate(VkDeviceSize size, VkDeviceSize alignment) {
	const auto slice = [](const VKStorage& storage, VkDeviceSize offset) {
		return VKSlice{storage.handle(), offset,
				static_cast<uint8_t*>(storage.mapped()) + offset, storage.id(), &storage};
	};
	std::lock_guard<std::mutex> lock(m_mutex);
	if (size > kBlockSize / 4) {
		m_large.push_back(createStorage(size));
		return slice(*m_large.back(), 0);
	}
	for (;; m_current++) {
		if (m_current == m_blocks.size()) {
			m_blocks.push_back({createStorage(kBlockSize), VKRingAllocator(kBlockSize)});
		}
		Block& block = m_blocks[m_current];
		if (const auto offset = block.ring.allocate(size, alignment)) {
			return slice(*block.storage, *offset);
		}
	}
}

VKSlice VKFrameMemory::uniform(const void* data, VkDeviceSize size) {
	const VKSlice slice = allocate(size, m_device->capabilities().uniformAlignment);
	std::memcpy(slice.data, data, size);
	return slice;
}

VKSlice VKFrameMemory::vertices(const void* data, VkDeviceSize size) {
	const VKSlice slice = allocate(size, 16);
	std::memcpy(slice.data, data, size);
	return slice;
}

void VKFrameMemory::reset() {
	for (Block& block : m_blocks) block.ring.reset();
	m_current = 0;
	m_large.clear();
}

}  // namespace bird::vk
