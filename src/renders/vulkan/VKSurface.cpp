#if defined(_WIN32)
#define VK_USE_PLATFORM_WIN32_KHR
#define NOMINMAX
#elif defined(__APPLE__)
#define VK_USE_PLATFORM_METAL_EXT
#else
#define VK_USE_PLATFORM_XLIB_KHR
#endif
#include "VKSurface.h"

#include <stdexcept>

namespace bird::vk {

namespace {

// volk is built without any window system, so these are looked up here.
template <typename Function>
Function instanceFunction(VkInstance instance, const char* name) {
	const auto function = reinterpret_cast<Function>(vkGetInstanceProcAddr(instance, name));
	if (!function) {
		throw std::runtime_error(std::string("Vulkan: this driver cannot show windows: no ") + name);
	}
	return function;
}

}  // namespace

VkSurfaceKHR createSurface(VkInstance instance, const NativeWindow& window) {
	VkSurfaceKHR surface = VK_NULL_HANDLE;
#if defined(_WIN32)
	if (window.system == WindowSystem::Win32) {
		VkWin32SurfaceCreateInfoKHR info{VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};
		info.hinstance = static_cast<HINSTANCE>(window.display);
		info.hwnd = reinterpret_cast<HWND>(window.window);
		const auto create = instanceFunction<PFN_vkCreateWin32SurfaceKHR>(
				instance, "vkCreateWin32SurfaceKHR");
		check(create(instance, &info, nullptr, &surface), "vkCreateWin32SurfaceKHR");
		return surface;
	}
#elif defined(__APPLE__)
	if (window.system == WindowSystem::Cocoa) {
		VkMetalSurfaceCreateInfoEXT info{VK_STRUCTURE_TYPE_METAL_SURFACE_CREATE_INFO_EXT};
		info.pLayer = static_cast<const CAMetalLayer*>(attachMetalLayer(window));
		const auto create = instanceFunction<PFN_vkCreateMetalSurfaceEXT>(
				instance, "vkCreateMetalSurfaceEXT");
		check(create(instance, &info, nullptr, &surface), "vkCreateMetalSurfaceEXT");
		return surface;
	}
#else
	if (window.system == WindowSystem::Xlib) {
		VkXlibSurfaceCreateInfoKHR info{VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR};
		info.dpy = static_cast<Display*>(window.display);
		info.window = static_cast<::Window>(window.window);
		const auto create = instanceFunction<PFN_vkCreateXlibSurfaceKHR>(
				instance, "vkCreateXlibSurfaceKHR");
		check(create(instance, &info, nullptr, &surface), "vkCreateXlibSurfaceKHR");
		return surface;
	}
#endif
	throw std::runtime_error("Vulkan: the window exposes no native handles to draw to");
}

#if !defined(__APPLE__)
void updateSurfaceScale(const NativeWindow& /*window*/, uint32_t /*framebufferWidth*/) {}
#endif

}  // namespace bird::vk
