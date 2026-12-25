#ifndef BIRD_VK_API_H
#define BIRD_VK_API_H

/**
 * The only include of the Vulkan headers. Functions come from volk, which
 * finds them at run time, so the engine starts on systems without Vulkan.
 */
#include <volk.h>

#define VMA_STATIC_VULKAN_FUNCTIONS 0
#define VMA_DYNAMIC_VULKAN_FUNCTIONS 1
#define VMA_VULKAN_VERSION 1002000
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wnullability-completeness"
#endif
#include <vk_mem_alloc.h>
#if defined(__clang__)
#pragma clang diagnostic pop
#endif

#include <cstdint>

namespace bird::vk {

/**
 * Loads the Vulkan loader, or on macOS a bare MoltenVK when no loader is
 * installed. Later calls do nothing.
 * @throws std::runtime_error when the system has neither.
 */
void loadVulkanLibrary();

/**
 * @param result What a Vulkan call returned; success codes pass.
 * @param call Name of the call, for the message.
 * @throws std::runtime_error for an error code.
 */
void check(VkResult result, const char* call);

/** An identifier no other object of this process had, for cache keys. */
uint64_t nextUniqueId();

}  // namespace bird::vk

#endif	// BIRD_VK_API_H
