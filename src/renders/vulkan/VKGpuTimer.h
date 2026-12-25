#ifndef BIRD_VK_GPU_TIMER_H
#define BIRD_VK_GPU_TIMER_H

#include <memory>
#include <string>
#include <vector>

#include "VKDevice.h"

namespace bird::vk {

/**
 * Measures how long the GPU takes for named parts of one frame and reports
 * them to diag::Profiler as sections called "GPU <name>". Reports nothing on
 * a queue without timestamps.
 */
class VKGpuTimer {
   public:
	explicit VKGpuTimer(std::shared_ptr<VKDevice> device);
	~VKGpuTimer();
	VKGpuTimer(const VKGpuTimer&) = delete;
	VKGpuTimer& operator=(const VKGpuTimer&) = delete;

	/** Starts a part, outside of rendering. Parts do not nest. */
	void begin(VkCommandBuffer commands, const char* name);
	/** Ends the part begun last. */
	void end(VkCommandBuffer commands);
	/** Reports the parts measured since the last call. The GPU must be done with them. */
	void collect();

   private:
	/** Parts one frame may have; further ones go unmeasured. */
	static constexpr uint32_t kMaxParts = 32;
	void writeTimestamp(VkCommandBuffer commands, uint32_t query) const;

	std::shared_ptr<VKDevice> m_device;
	VkQueryPool m_queries = VK_NULL_HANDLE;
	/** Names of the parts; part i owns queries 2 * i and 2 * i + 1. */
	std::vector<std::string> m_parts;
	bool m_measuring = false;
};

}  // namespace bird::vk

#endif	// BIRD_VK_GPU_TIMER_H
