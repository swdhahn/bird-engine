#include "VKSwapChain.h"

#include <algorithm>

#include "VKSurface.h"

namespace bird::vk {

VKSwapChain::VKSwapChain(
		std::shared_ptr<VKDevice> device, VkSurfaceKHR surface, NativeWindow window)
	: m_device(std::move(device)), m_surface(surface), m_window(window) {}

VKSwapChain::~VKSwapChain() {
	m_device->waitIdle();
	destroyImages();
	vkDestroySwapchainKHR(m_device->handle(), m_swapChain, nullptr);
	vkDestroySurfaceKHR(m_device->instance().handle(), m_surface, nullptr);
}

void VKSwapChain::destroyImages() {
	for (Image& image : m_images) {
		vkDestroySemaphore(m_device->handle(), image.drawn, nullptr);
	}
	m_images.clear();
}

void VKSwapChain::resize(uint32_t width, uint32_t height) {
	if (width == m_width && height == m_height) return;
	m_width = width;
	m_height = height;
	m_outdated = true;
}

VkSurfaceFormatKHR VKSwapChain::chooseFormat() const {
	uint32_t count = 0;
	vkGetPhysicalDeviceSurfaceFormatsKHR(m_device->physicalDevice(), m_surface, &count, nullptr);
	std::vector<VkSurfaceFormatKHR> formats(count);
	vkGetPhysicalDeviceSurfaceFormatsKHR(
			m_device->physicalDevice(), m_surface, &count, formats.data());
	// Tone mapping and the UI write sRGB values themselves.
	for (const VkSurfaceFormatKHR& format : formats) {
		const bool plain = format.format == VK_FORMAT_B8G8R8A8_UNORM ||
						   format.format == VK_FORMAT_R8G8B8A8_UNORM;
		if (plain && format.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) return format;
	}
	return formats.front();
}

VkPresentModeKHR VKSwapChain::choosePresentMode() const {
	uint32_t count = 0;
	vkGetPhysicalDeviceSurfacePresentModesKHR(
			m_device->physicalDevice(), m_surface, &count, nullptr);
	std::vector<VkPresentModeKHR> modes(count);
	vkGetPhysicalDeviceSurfacePresentModesKHR(
			m_device->physicalDevice(), m_surface, &count, modes.data());
	for (const VkPresentModeKHR wanted :
			{VK_PRESENT_MODE_IMMEDIATE_KHR, VK_PRESENT_MODE_MAILBOX_KHR}) {
		if (std::find(modes.begin(), modes.end(), wanted) != modes.end()) return wanted;
	}
	return VK_PRESENT_MODE_FIFO_KHR;  // always supported
}

bool VKSwapChain::create() {
	if (m_width == 0 || m_height == 0) return false;
	updateSurfaceScale(m_window, m_width);
	VkSurfaceCapabilitiesKHR capabilities;
	check(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(
				  m_device->physicalDevice(), m_surface, &capabilities),
			"vkGetPhysicalDeviceSurfaceCapabilitiesKHR");
	VkExtent2D extent = capabilities.currentExtent;
	if (extent.width == UINT32_MAX) {
		extent.width = std::clamp(m_width, capabilities.minImageExtent.width,
				capabilities.maxImageExtent.width);
		extent.height = std::clamp(m_height, capabilities.minImageExtent.height,
				capabilities.maxImageExtent.height);
	}
	if (extent.width == 0 || extent.height == 0) return false;

	const VkSurfaceFormatKHR format = chooseFormat();
	m_canCopy = (capabilities.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0;
	VkSwapchainCreateInfoKHR info{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
	info.surface = m_surface;
	info.minImageCount = std::max(capabilities.minImageCount, 3u);
	if (capabilities.maxImageCount > 0) {
		info.minImageCount = std::min(info.minImageCount, capabilities.maxImageCount);
	}
	info.imageFormat = format.format;
	info.imageColorSpace = format.colorSpace;
	info.imageExtent = extent;
	info.imageArrayLayers = 1;
	info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
	if (m_canCopy) info.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
	info.preTransform = capabilities.currentTransform;
	info.compositeAlpha =
			(capabilities.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR)
					? VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR
					: VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
	info.presentMode = choosePresentMode();
	info.clipped = VK_TRUE;
	info.oldSwapchain = m_swapChain;

	m_device->waitIdle();
	destroyImages();
	VkSwapchainKHR created = VK_NULL_HANDLE;
	check(vkCreateSwapchainKHR(m_device->handle(), &info, nullptr, &created),
			"vkCreateSwapchainKHR");
	vkDestroySwapchainKHR(m_device->handle(), m_swapChain, nullptr);
	m_swapChain = created;

	uint32_t count = 0;
	vkGetSwapchainImagesKHR(m_device->handle(), m_swapChain, &count, nullptr);
	std::vector<VkImage> images(count);
	vkGetSwapchainImagesKHR(m_device->handle(), m_swapChain, &count, images.data());
	for (const VkImage image : images) {
		Image& entry = m_images.emplace_back();
		entry.image = std::make_unique<VKImage>(m_device, image, format.format, extent);
		VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
		check(vkCreateSemaphore(m_device->handle(), &semaphore, nullptr, &entry.drawn),
				"vkCreateSemaphore");
	}
	m_outdated = false;
	return true;
}

VKImage* VKSwapChain::acquire(VkSemaphore ready) {
	// A window may change size again between creation and acquisition.
	for (int attempt = 0; attempt < 3; attempt++) {
		if (m_outdated && !create()) return nullptr;
		const VkResult result = vkAcquireNextImageKHR(
				m_device->handle(), m_swapChain, UINT64_MAX, ready, VK_NULL_HANDLE, &m_index);
		if (result == VK_ERROR_OUT_OF_DATE_KHR) {
			m_outdated = true;
			continue;
		}
		check(result, "vkAcquireNextImageKHR");
		// Suboptimal images still show; replace them before the next frame.
		if (result == VK_SUBOPTIMAL_KHR) m_outdated = true;
		VKImage* image = m_images[m_index].image.get();
		image->setUse(VKUse::Undefined);
		return image;
	}
	return nullptr;
}

void VKSwapChain::present() {
	VkPresentInfoKHR info{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
	info.waitSemaphoreCount = 1;
	info.pWaitSemaphores = &m_images[m_index].drawn;
	info.swapchainCount = 1;
	info.pSwapchains = &m_swapChain;
	info.pImageIndices = &m_index;
	const VkResult result = vkQueuePresentKHR(m_device->queue(), &info);
	if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR) {
		m_outdated = true;
		return;
	}
	check(result, "vkQueuePresentKHR");
}

}  // namespace bird::vk
