#include "VKFrames.h"

#include "../../diagnostics/Profiler.h"
#include "VKContext.h"

namespace bird::vk {

VKFrames::VKFrames(VKContext& context)
	: m_context(context), m_device(context.device()), m_commands(context) {
	for (Slot& slot : m_slots) {
		VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
		pool.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
		pool.queueFamilyIndex = m_device->queueFamily();
		check(vkCreateCommandPool(m_device->handle(), &pool, nullptr, &slot.pool),
				"vkCreateCommandPool");
		VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
		check(vkCreateSemaphore(m_device->handle(), &semaphore, nullptr, &slot.imageReady),
				"vkCreateSemaphore");
		slot.memory = std::make_unique<VKFrameMemory>(m_device);
		slot.timer = std::make_unique<VKGpuTimer>(m_device);
	}
}

VKFrames::~VKFrames() {
	VKDevice* device = m_device.get();
	for (Slot& slot : m_slots) {
		device->retire([device, pool = slot.pool, semaphore = slot.imageReady] {
			vkDestroyCommandPool(device->handle(), pool, nullptr);
			vkDestroySemaphore(device->handle(), semaphore, nullptr);
		});
	}
}

VKFrames::Slot& VKFrames::slot() {
	Slot& next = m_slots[m_index];
	if (m_active) return next;
	m_active = true;
	{
		PROFILE_SCOPE("WaitForGPU");
		m_device->waitFor(next.lastSubmission);
	}
	m_device->collect();
	next.timer->collect();
	next.memory->reset();
	next.usedBuffers = 0;
	check(vkResetCommandPool(m_device->handle(), next.pool, 0), "vkResetCommandPool");
	m_context.descriptors().beginFrame();
	m_commands.resetBindings();
	return next;
}

VkCommandBuffer VKFrames::beginCommandBuffer() {
	Slot& current = slot();
	if (current.usedBuffers == current.buffers.size()) {
		VkCommandBufferAllocateInfo info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
		info.commandPool = current.pool;
		info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
		info.commandBufferCount = 1;
		VkCommandBuffer buffer = VK_NULL_HANDLE;
		check(vkAllocateCommandBuffers(m_device->handle(), &info, &buffer),
				"vkAllocateCommandBuffers");
		current.buffers.push_back(buffer);
	}
	const VkCommandBuffer buffer = current.buffers[current.usedBuffers++];
	VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
	begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	check(vkBeginCommandBuffer(buffer, &begin), "vkBeginCommandBuffer");
	return buffer;
}

VKCommands& VKFrames::commands() {
	if (!m_recording) {
		m_commands.begin(beginCommandBuffer());
		m_recording = true;
	}
	return m_commands;
}

VkCommandBuffer VKFrames::uploadCommands() {
	if (!m_uploads) m_uploads = beginCommandBuffer();
	return m_uploads;
}

VKFrameMemory& VKFrames::memory() {
	return *slot().memory;
}

VKGpuTimer& VKFrames::timer() {
	return *slot().timer;
}

VkSemaphore VKFrames::imageReady() {
	return slot().imageReady;
}

uint64_t VKFrames::flush(const VKSubmitSync& sync) {
	Slot& current = slot();
	std::vector<VkCommandBuffer> buffers;
	if (m_uploads) {
		// Vertices, indices and indirect arguments written by copies.
		VkMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
		barrier.srcStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
		barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
		barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
		barrier.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT;
		VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
		dependency.memoryBarrierCount = 1;
		dependency.pMemoryBarriers = &barrier;
		vkCmdPipelineBarrier2KHR(m_uploads, &dependency);
		buffers.push_back(m_uploads);
	}
	if (m_recording) buffers.push_back(m_commands.handle());
	for (const VkCommandBuffer buffer : buffers) {
		check(vkEndCommandBuffer(buffer), "vkEndCommandBuffer");
	}
	m_uploads = VK_NULL_HANDLE;
	m_recording = false;
	current.lastSubmission = m_device->submit(buffers, sync);
	return current.lastSubmission;
}

void VKFrames::end(const VKSubmitSync& sync) {
	flush(sync);
	m_active = false;
	m_number++;
	m_index = (m_index + 1) % kFramesInFlight;
}

void VKFrames::finish() {
	m_device->waitFor(flush());
	m_device->collect();
}

}  // namespace bird::vk
