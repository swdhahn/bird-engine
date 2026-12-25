#ifndef BIRD_VK_SURFACE_H
#define BIRD_VK_SURFACE_H

#include "../Window.h"
#include "VKApi.h"

namespace bird::vk {

/**
 * Creates the surface a window shows images through.
 * @throws std::runtime_error when the window has no handles for this system.
 */
VkSurfaceKHR createSurface(VkInstance instance, const NativeWindow& window);

#if defined(__APPLE__)
/** Gives the window's view a Metal layer, once. @return The CAMetalLayer. */
const void* attachMetalLayer(const NativeWindow& window);
#endif
/** Matches the drawable size to the window's pixels; needed on macOS only. */
void updateSurfaceScale(const NativeWindow& window, uint32_t framebufferWidth);

}  // namespace bird::vk

#endif	// BIRD_VK_SURFACE_H
