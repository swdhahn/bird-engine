#ifndef BIRD_VK_IMAGE_H
#define BIRD_VK_IMAGE_H

#include <map>
#include <memory>

#include "VKDevice.h"

namespace bird::vk {

/** What commands do with an image; each use has one layout. */
enum class VKUse : uint8_t {
	/** Contents not needed. */
	Undefined,
	ColorTarget,
	DepthTarget,
	/** Read by any shader. Depth images may be a read-only depth target too. */
	Sampled,
	/** Written by compute shaders. */
	Storage,
	CopySource,
	CopyTarget,
	Present
};

/** An image with its sampler, as a shader binding needs it. */
struct VKSampledImage {
	VkImageView view = VK_NULL_HANDLE;
	VkSampler sampler = VK_NULL_HANDLE;
	VkImageLayout layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	/** Identifies the combination; never reused by a later image. */
	uint64_t id = 0;
};

struct VKImageDescription {
	VkFormat format = VK_FORMAT_R8G8B8A8_UNORM;
	VkExtent3D extent{1, 1, 1};
	uint32_t levels = 1;
	/** 6 for a cubemap. */
	uint32_t layers = 1;
	VkImageUsageFlags usage = VK_IMAGE_USAGE_SAMPLED_BIT;
	VkImageViewType viewType = VK_IMAGE_VIEW_TYPE_2D;
	/** How shaders sample it; null when none does. */
	VkSampler sampler = VK_NULL_HANDLE;
};

/**
 * A VkImage with its memory and views. Remembers the use that the commands
 * recorded last put it in; see VKCommands::transition().
 */
class VKImage {
   public:
	VKImage(std::shared_ptr<VKDevice> device, const VKImageDescription& description);
	/** Wraps an image that belongs to a swapchain. */
	VKImage(std::shared_ptr<VKDevice> device, VkImage image, VkFormat format, VkExtent2D extent);
	~VKImage();
	VKImage(const VKImage&) = delete;
	VKImage& operator=(const VKImage&) = delete;

	VkImage handle() const {
		return m_image;
	}
	/** View of every level and layer, for sampling. */
	VkImageView view() const {
		return m_view;
	}
	/** 2D view of one level of one layer (cube face, or slice of a 3D image). */
	VkImageView layerView(uint32_t level, uint32_t layer);
	/** The binding shaders sample it through. */
	VKSampledImage sampled() const {
		return {m_view, m_description.sampler, sampledLayout(), m_id};
	}
	bool isDepth() const {
		return m_description.format == VK_FORMAT_D32_SFLOAT;
	}
	VkImageAspectFlags aspect() const {
		return isDepth() ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
	}
	VkImageLayout sampledLayout() const {
		return isDepth() ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
						 : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	}
	const VKImageDescription& description() const {
		return m_description;
	}
	VkFormat format() const {
		return m_description.format;
	}
	VkExtent2D extent() const {
		return {m_description.extent.width, m_description.extent.height};
	}
	VKUse use() const {
		return m_use;
	}
	void setUse(VKUse use) {
		m_use = use;
	}

   private:
	VkImageView createView(VkImageViewType type, uint32_t level, uint32_t levels, uint32_t layer,
			uint32_t layers) const;

	std::shared_ptr<VKDevice> m_device;
	VKImageDescription m_description;
	VkImage m_image = VK_NULL_HANDLE;
	VmaAllocation m_allocation = VK_NULL_HANDLE;  // null when wrapped
	VkImageView m_view = VK_NULL_HANDLE;
	/** Single-layer views by level and layer, made on demand. */
	std::map<std::pair<uint32_t, uint32_t>, VkImageView> m_layerViews;
	VKUse m_use = VKUse::Undefined;
	uint64_t m_id;
};

/**
 * Barrier taking an image from its present use to another, for all of its
 * levels and layers. Does not change image.use().
 */
VkImageMemoryBarrier2 imageBarrier(const VKImage& image, VKUse from, VKUse to);

/** Records barriers. */
void recordBarriers(VkCommandBuffer commands, const VkImageMemoryBarrier2* barriers, size_t count);

/**
 * Records a chain of half-size copies from level 0 down. Leaves the image,
 * whose levels must all be in use `from`, sampled.
 */
void recordMipmaps(VkCommandBuffer commands, VKImage& image, VKUse from);

}  // namespace bird::vk

#endif	// BIRD_VK_IMAGE_H
