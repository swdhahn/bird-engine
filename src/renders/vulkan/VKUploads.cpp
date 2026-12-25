#include "VKUploads.h"

#include <cstring>

namespace bird::vk {

VKSlice VKUploads::stage(const void* data, VkDeviceSize size) {
	limitMemory(size);
	const VKSlice slice = m_frames.memory().allocate(size, 16);
	std::memcpy(slice.data, data, size);
	return slice;
}

void VKUploads::limitMemory(VkDeviceSize added) {
	if (m_pending + added > kMaxPending && !m_frames.isDrawing()) {
		// Ending the frame lets the next ones reuse its staging memory.
		m_frames.end();
		m_pending = 0;
	}
	m_pending += added;
}

void VKUploads::updateBuffer(
		const VKStorage& target, const void* data, VkDeviceSize size, VkDeviceSize offset) {
	if (size == 0) return;
	const VKSlice source = stage(data, size);
	const VkCommandBuffer commands = m_frames.uploadCommands();
	// Earlier frames read the old contents; earlier copies wrote them.
	VkMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
	barrier.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
	barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
	barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
	barrier.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
	VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
	dependency.memoryBarrierCount = 1;
	dependency.pMemoryBarriers = &barrier;
	vkCmdPipelineBarrier2KHR(commands, &dependency);
	const VkBufferCopy region{source.offset, offset, size};
	vkCmdCopyBuffer(commands, source.buffer, target.handle(), 1, &region);
}

void VKUploads::fillBuffer(const VKStorage& target, const void* data, VkDeviceSize size) {
	if (size == 0) return;
	if (target.mapped()) {
		std::memcpy(target.mapped(), data, size);
		return;
	}
	const VKSlice source = stage(data, size);
	const VkBufferCopy region{source.offset, 0, size};
	vkCmdCopyBuffer(m_frames.uploadCommands(), source.buffer, target.handle(), 1, &region);
}

void VKUploads::copyToImage(
		VKImage& target, const VKSlice& source, VkOffset2D offset, VkExtent2D extent) {
	VkBufferImageCopy region{};
	region.bufferOffset = source.offset;
	region.imageSubresource = {target.aspect(), 0, 0, target.description().layers};
	region.imageOffset = {offset.x, offset.y, 0};
	region.imageExtent = {extent.width, extent.height, target.description().extent.depth};
	vkCmdCopyBufferToImage(m_frames.uploadCommands(), source.buffer, target.handle(),
			VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
}

void VKUploads::fillImage(VKImage& target, const void* data, VkDeviceSize size) {
	const VKSlice source = stage(data, size);
	const VkCommandBuffer commands = m_frames.uploadCommands();
	const VkImageMemoryBarrier2 before =
			imageBarrier(target, VKUse::Undefined, VKUse::CopyTarget);
	recordBarriers(commands, &before, 1);
	copyToImage(target, source, {0, 0}, target.extent());
	if (target.description().levels > 1) {
		recordMipmaps(commands, target, VKUse::CopyTarget);
		return;
	}
	const VkImageMemoryBarrier2 after = imageBarrier(target, VKUse::CopyTarget, VKUse::Sampled);
	recordBarriers(commands, &after, 1);
	target.setUse(VKUse::Sampled);
}

void VKUploads::updateImage(VKImage& target, const void* data, VkDeviceSize size,
		VkOffset2D offset, VkExtent2D extent) {
	const VKSlice source = stage(data, size);
	const VkCommandBuffer commands = m_frames.uploadCommands();
	const VkImageMemoryBarrier2 before = imageBarrier(target, VKUse::Sampled, VKUse::CopyTarget);
	recordBarriers(commands, &before, 1);
	copyToImage(target, source, offset, extent);
	const VkImageMemoryBarrier2 after = imageBarrier(target, VKUse::CopyTarget, VKUse::Sampled);
	recordBarriers(commands, &after, 1);
}

}  // namespace bird::vk
