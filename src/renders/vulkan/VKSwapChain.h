#ifndef BIRD_VK_SWAP_CHAIN_H
#define BIRD_VK_SWAP_CHAIN_H

#include <memory>
#include <vector>

#include "../Window.h"
#include "VKDevice.h"
#include "VKImage.h"

namespace bird::vk {

/**
 * The images a window shows, recreated whenever its size changes. Presents
 * without waiting for the display where the system allows it, as the OpenGL
 * backend does.
 */
class VKSwapChain {
   public:
	/** Takes ownership of the surface. */
	VKSwapChain(std::shared_ptr<VKDevice> device, VkSurfaceKHR surface, NativeWindow window);
	~VKSwapChain();
	VKSwapChain(const VKSwapChain&) = delete;
	VKSwapChain& operator=(const VKSwapChain&) = delete;

	/** Size the next images shall have, in pixels. */
	void resize(uint32_t width, uint32_t height);
	/**
	 * Takes the next image to draw to.
	 * @param ready Signaled once the image may be drawn to.
	 * @return The image, or nullptr while the window shows none (minimized).
	 */
	VKImage* acquire(VkSemaphore ready);
	/** Semaphore the commands drawing the acquired image must signal. */
	VkSemaphore drawn() const {
		return m_images[m_index].drawn;
	}
	/** Shows the acquired image. */
	void present();
	/** True when the images can be copied from, for screenshots. */
	bool canCopy() const {
		return m_canCopy;
	}

   private:
	struct Image {
		std::unique_ptr<VKImage> image;
		VkSemaphore drawn = VK_NULL_HANDLE;
	};
	/** @return False when the window has no area. */
	bool create();
	void destroyImages();
	VkSurfaceFormatKHR chooseFormat() const;
	VkPresentModeKHR choosePresentMode() const;

	std::shared_ptr<VKDevice> m_device;
	VkSurfaceKHR m_surface;
	NativeWindow m_window;
	VkSwapchainKHR m_swapChain = VK_NULL_HANDLE;
	std::vector<Image> m_images;
	uint32_t m_index = 0;
	uint32_t m_width = 0;
	uint32_t m_height = 0;
	bool m_outdated = true;
	bool m_canCopy = false;
};

}  // namespace bird::vk

#endif	// BIRD_VK_SWAP_CHAIN_H
