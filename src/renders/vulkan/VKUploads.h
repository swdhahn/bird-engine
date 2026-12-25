#ifndef BIRD_VK_UPLOADS_H
#define BIRD_VK_UPLOADS_H

#include "VKFrames.h"
#include "VKImage.h"
#include "VKMemory.h"

namespace bird::vk {

/**
 * Copies data from the CPU into resources, before the draws of the frame
 * that is being recorded.
 */
class VKUploads {
   public:
	explicit VKUploads(VKFrames& frames) : m_frames(frames) {}

	/** Overwrites part of a buffer that earlier frames may still be reading. */
	void updateBuffer(const VKStorage& target, const void* data, VkDeviceSize size,
			VkDeviceSize offset);
	/** Fills a buffer that nothing has used yet, directly where possible. */
	void fillBuffer(const VKStorage& target, const void* data, VkDeviceSize size);
	/**
	 * Fills level 0 of every layer of a new image, and its other levels with
	 * half-size copies. Leaves it sampled.
	 * @param size Bytes of all layers, tightly packed.
	 */
	void fillImage(VKImage& target, const void* data, VkDeviceSize size);
	/** Overwrites a rectangle of a sampled image. */
	void updateImage(VKImage& target, const void* data, VkDeviceSize size, VkOffset2D offset,
			VkExtent2D extent);

   private:
	VKSlice stage(const void* data, VkDeviceSize size);
	void copyToImage(VKImage& target, const VKSlice& source, VkOffset2D offset, VkExtent2D extent);
	/** Submits early once much staging memory is in use, as while loading. */
	void limitMemory(VkDeviceSize added);

	static constexpr VkDeviceSize kMaxPending = 128u << 20;
	VKFrames& m_frames;
	VkDeviceSize m_pending = 0;
};

}  // namespace bird::vk

#endif	// BIRD_VK_UPLOADS_H
