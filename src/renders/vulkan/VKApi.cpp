#define VMA_IMPLEMENTATION
#include "VKApi.h"

#include <atomic>
#include <stdexcept>
#include <string>

#if defined(__APPLE__)
#include <dlfcn.h>
#endif

namespace bird::vk {

namespace {

const char* resultName(VkResult result) {
	switch (result) {
		case VK_ERROR_OUT_OF_HOST_MEMORY:
			return "out of host memory";
		case VK_ERROR_OUT_OF_DEVICE_MEMORY:
			return "out of device memory";
		case VK_ERROR_INITIALIZATION_FAILED:
			return "initialization failed";
		case VK_ERROR_DEVICE_LOST:
			return "device lost";
		case VK_ERROR_LAYER_NOT_PRESENT:
			return "layer not present";
		case VK_ERROR_EXTENSION_NOT_PRESENT:
			return "extension not present";
		case VK_ERROR_FEATURE_NOT_PRESENT:
			return "feature not present";
		case VK_ERROR_INCOMPATIBLE_DRIVER:
			return "incompatible driver";
		case VK_ERROR_FORMAT_NOT_SUPPORTED:
			return "format not supported";
		case VK_ERROR_SURFACE_LOST_KHR:
			return "surface lost";
		default:
			return "error";
	}
}

#if defined(__APPLE__)
/**
 * macOS has no standard place for Vulkan: beside the game first, then where
 * the SDK and Homebrew install it.
 */
PFN_vkGetInstanceProcAddr findLoader() {
	const char* const candidates[] = {"@executable_path/libvulkan.1.dylib",
			"@executable_path/../Frameworks/libvulkan.1.dylib", "libvulkan.1.dylib",
			"/usr/local/lib/libvulkan.1.dylib", "/opt/homebrew/lib/libvulkan.1.dylib",
			"@executable_path/libMoltenVK.dylib",
			"@executable_path/../Frameworks/libMoltenVK.dylib", "libMoltenVK.dylib",
			"/usr/local/lib/libMoltenVK.dylib", "/opt/homebrew/lib/libMoltenVK.dylib"};
	for (const char* path : candidates) {
		if (void* library = dlopen(path, RTLD_NOW | RTLD_LOCAL)) {
			if (void* symbol = dlsym(library, "vkGetInstanceProcAddr")) {
				return reinterpret_cast<PFN_vkGetInstanceProcAddr>(symbol);
			}
			dlclose(library);
		}
	}
	return nullptr;
}
#endif

}  // namespace

void loadVulkanLibrary() {
	static bool loaded = false;
	if (loaded) return;
#if defined(__APPLE__)
	if (const PFN_vkGetInstanceProcAddr loader = findLoader()) {
		volkInitializeCustom(loader);
		loaded = true;
	}
#else
	loaded = volkInitialize() == VK_SUCCESS;
#endif
	if (!loaded) {
		throw std::runtime_error("Vulkan: this system has no Vulkan loader or driver installed");
	}
}

void check(VkResult result, const char* call) {
	if (result >= 0) return;
	throw std::runtime_error(std::string("Vulkan: ") + call + " failed: " + resultName(result) +
							 " (" + std::to_string(result) + ")");
}

uint64_t nextUniqueId() {
	static std::atomic<uint64_t> next{1};
	return next.fetch_add(1, std::memory_order_relaxed);
}

}  // namespace bird::vk
