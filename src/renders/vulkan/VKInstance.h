#ifndef BIRD_VK_INSTANCE_H
#define BIRD_VK_INSTANCE_H

#include "VKApi.h"

namespace bird::vk {

/**
 * The connection to Vulkan. Debug builds turn on the validation layer when
 * it is installed and write its messages to the log; BIRD_VK_VALIDATION=0
 * or =1 overrides.
 */
class VKInstance {
   public:
	/** @throws std::runtime_error when Vulkan 1.2 is not available. */
	VKInstance();
	~VKInstance();
	VKInstance(const VKInstance&) = delete;
	VKInstance& operator=(const VKInstance&) = delete;

	VkInstance handle() const {
		return m_instance;
	}
	/** True when debug labels can be recorded, for validation and capture tools. */
	bool hasDebugUtils() const {
		return m_debugUtils;
	}
	/** Validation errors and warnings reported so far in this process. */
	static uint32_t validationMessageCount();

   private:
	VkInstance m_instance = VK_NULL_HANDLE;
	VkDebugUtilsMessengerEXT m_messenger = VK_NULL_HANDLE;
	bool m_debugUtils = false;
};

}  // namespace bird::vk

#endif	// BIRD_VK_INSTANCE_H
