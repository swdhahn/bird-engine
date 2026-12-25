#ifndef BIRD_VK_DEVICE_H
#define BIRD_VK_DEVICE_H

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "VKApi.h"
#include "VKDeletionQueue.h"
#include "VKInstance.h"

namespace bird::vk {

/** Limits of the device in use, and the optional features it was created with. */
struct VKCapabilities {
	std::string deviceName;
	uint32_t maxTextureSize = 0;
	uint32_t uniformAlignment = 256;
	/** Nanoseconds per timestamp tick; 0 when the queue has no timestamps. */
	float timestampPeriod = 0.0f;
	/** All device memory is visible to the CPU, so uploads need no copy. */
	bool unifiedMemory = false;
	bool drawIndirectFirstInstance = false;
	bool multiDrawIndirect = false;
};

/** Semaphores of one submission to the queue; either may be null. */
struct VKSubmitSync {
	/** Signaled when a swapchain image is ready; delays color output. */
	VkSemaphore wait = VK_NULL_HANDLE;
	/** Signaled when the commands are done. */
	VkSemaphore signal = VK_NULL_HANDLE;
};

/**
 * The GPU: logical device, memory allocator and the one queue the renderer
 * submits to. Submissions are numbered from 1, and a timeline semaphore
 * tells which have finished.
 *
 * Every GPU object shares ownership of the device, so an object a game keeps
 * past the renderer's shutdown is still destroyed correctly.
 */
class VKDevice {
   public:
	/**
	 * Picks the best GPU that can present to the surface, discrete first.
	 * @param surface May be null, for rendering without a window.
	 * @throws std::runtime_error when no GPU has the features required.
	 */
	VKDevice(std::shared_ptr<VKInstance> instance, VkSurfaceKHR surface);
	/** Waits for the GPU and destroys what was retired. */
	~VKDevice();
	VKDevice(const VKDevice&) = delete;
	VKDevice& operator=(const VKDevice&) = delete;

	VkDevice handle() const {
		return m_device;
	}
	VkPhysicalDevice physicalDevice() const {
		return m_physicalDevice;
	}
	VKInstance& instance() const {
		return *m_instance;
	}
	VmaAllocator allocator() const {
		return m_allocator;
	}
	VkQueue queue() const {
		return m_queue;
	}
	uint32_t queueFamily() const {
		return m_queueFamily;
	}
	const VKCapabilities& capabilities() const {
		return m_capabilities;
	}

	/** Submits command buffers in order. @return The submission's number. */
	uint64_t submit(const std::vector<VkCommandBuffer>& commands, const VKSubmitSync& sync = {});
	/** Number the next submit() will return. */
	uint64_t nextSubmission() const {
		return m_lastSubmission + 1;
	}
	/** Number of the newest submission the GPU has finished. */
	uint64_t completedSubmission() const;
	/** Blocks until a submission has finished. */
	void waitFor(uint64_t submission) const;
	void waitIdle() const;

	/**
	 * Runs `destroy` once the GPU is done with every submission so far and
	 * with the commands being recorded now.
	 */
	void retire(std::function<void()> destroy);
	/** Runs the retired destructions that are due. */
	void collect();

   private:
	void choosePhysicalDevice(VkSurfaceKHR surface);
	void createDevice(bool withSwapChain);
	void createAllocator();
	bool hasExtension(const char* name) const;

	std::shared_ptr<VKInstance> m_instance;
	VkPhysicalDevice m_physicalDevice = VK_NULL_HANDLE;
	VkDevice m_device = VK_NULL_HANDLE;
	VmaAllocator m_allocator = VK_NULL_HANDLE;
	VkQueue m_queue = VK_NULL_HANDLE;
	uint32_t m_queueFamily = 0;
	VkSemaphore m_timeline = VK_NULL_HANDLE;
	uint64_t m_lastSubmission = 0;
	VKDeletionQueue m_retired;
	VKCapabilities m_capabilities;
	std::vector<VkExtensionProperties> m_extensions;
};

}  // namespace bird::vk

#endif	// BIRD_VK_DEVICE_H
