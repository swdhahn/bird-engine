#include "VKImage.h"

#include <algorithm>
#include <vector>

namespace bird::vk {

namespace {

struct UseInfo {
	VkPipelineStageFlags2 stages;
	VkAccessFlags2 access;
	VkImageLayout layout;
};

constexpr VkPipelineStageFlags2 kShaderStages = VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT |
												VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
												VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
constexpr VkPipelineStageFlags2 kDepthStages = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
											   VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
constexpr VkAccessFlags2 kWrites = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT |
								   VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
								   VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT |
								   VK_ACCESS_2_TRANSFER_WRITE_BIT;

UseInfo useInfo(const VKImage& image, VKUse use) {
	switch (use) {
		case VKUse::ColorTarget:
			return {VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
					VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
					VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
		case VKUse::DepthTarget:
			return {kDepthStages,
					VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
							VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
					VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
		case VKUse::Sampled:
			if (image.isDepth()) {
				return {kShaderStages | kDepthStages,
						VK_ACCESS_2_SHADER_SAMPLED_READ_BIT |
								VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT,
						image.sampledLayout()};
			}
			return {kShaderStages, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, image.sampledLayout()};
		case VKUse::Storage:
			return {VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
					VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
					VK_IMAGE_LAYOUT_GENERAL};
		case VKUse::CopySource:
			return {VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
					VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL};
		case VKUse::CopyTarget:
			return {VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
					VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL};
		case VKUse::Present:
			// The semaphores of acquire and present wait for the rest.
			return {VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, 0,
					VK_IMAGE_LAYOUT_PRESENT_SRC_KHR};
		default:
			return {VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0, VK_IMAGE_LAYOUT_UNDEFINED};
	}
}

}  // namespace

VKImage::VKImage(std::shared_ptr<VKDevice> device, const VKImageDescription& description)
	: m_device(std::move(device)), m_description(description), m_id(nextUniqueId()) {
	const bool volume = description.viewType == VK_IMAGE_VIEW_TYPE_3D;
	const bool cube = description.viewType == VK_IMAGE_VIEW_TYPE_CUBE;
	const bool target = (description.usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) != 0;
	VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
	info.flags = cube				? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT
				 : volume && target ? VK_IMAGE_CREATE_2D_ARRAY_COMPATIBLE_BIT
									: 0;
	info.imageType = volume ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
	info.format = description.format;
	info.extent = description.extent;
	info.mipLevels = description.levels;
	info.arrayLayers = description.layers;
	info.samples = VK_SAMPLE_COUNT_1_BIT;
	info.usage = description.usage;
	VmaAllocationCreateInfo allocation{};
	allocation.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
	check(vmaCreateImage(
				  m_device->allocator(), &info, &allocation, &m_image, &m_allocation, nullptr),
			"vmaCreateImage");
	m_view = createView(description.viewType, 0, description.levels, 0, description.layers);
}

VKImage::VKImage(
		std::shared_ptr<VKDevice> device, VkImage image, VkFormat format, VkExtent2D extent)
	: m_device(std::move(device)), m_image(image), m_id(nextUniqueId()) {
	m_description.format = format;
	m_description.extent = {extent.width, extent.height, 1};
	m_view = createView(VK_IMAGE_VIEW_TYPE_2D, 0, 1, 0, 1);
}

VKImage::~VKImage() {
	std::vector<VkImageView> views = {m_view};
	for (const auto& [key, view] : m_layerViews) views.push_back(view);
	VKDevice* device = m_device.get();
	device->retire([device, image = m_image, allocation = m_allocation, views] {
		for (const VkImageView view : views) vkDestroyImageView(device->handle(), view, nullptr);
		if (allocation) vmaDestroyImage(device->allocator(), image, allocation);
	});
}

VkImageView VKImage::createView(VkImageViewType type, uint32_t level, uint32_t levels,
		uint32_t layer, uint32_t layers) const {
	VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
	info.image = m_image;
	info.viewType = type;
	info.format = m_description.format;
	info.subresourceRange = {aspect(), level, levels, layer, layers};
	VkImageView view = VK_NULL_HANDLE;
	check(vkCreateImageView(m_device->handle(), &info, nullptr, &view), "vkCreateImageView");
	return view;
}

VkImageView VKImage::layerView(uint32_t level, uint32_t layer) {
	const bool only = m_description.levels == 1 && m_description.layers == 1 &&
					  m_description.viewType == VK_IMAGE_VIEW_TYPE_2D;
	if (only) return m_view;
	VkImageView& view = m_layerViews[{level, layer}];
	if (!view) view = createView(VK_IMAGE_VIEW_TYPE_2D, level, 1, layer, 1);
	return view;
}

VkImageMemoryBarrier2 imageBarrier(const VKImage& image, VKUse from, VKUse to) {
	const UseInfo before = useInfo(image, from);
	const UseInfo after = useInfo(image, to);
	VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
	barrier.srcStageMask = before.stages;
	barrier.srcAccessMask = before.access & kWrites;
	barrier.dstStageMask = after.stages;
	barrier.dstAccessMask = after.access;
	barrier.oldLayout = before.layout;
	barrier.newLayout = after.layout;
	barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.image = image.handle();
	barrier.subresourceRange = {
			image.aspect(), 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS};
	return barrier;
}

void recordBarriers(VkCommandBuffer commands, const VkImageMemoryBarrier2* barriers, size_t count) {
	VkDependencyInfo info{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
	info.imageMemoryBarrierCount = static_cast<uint32_t>(count);
	info.pImageMemoryBarriers = barriers;
	vkCmdPipelineBarrier2KHR(commands, &info);
}

void recordMipmaps(VkCommandBuffer commands, VKImage& image, VKUse from) {
	const VKImageDescription& description = image.description();
	const auto levelBarrier = [&](uint32_t level, VKUse before, VKUse after) {
		VkImageMemoryBarrier2 barrier = imageBarrier(image, before, after);
		barrier.subresourceRange.baseMipLevel = level;
		barrier.subresourceRange.levelCount = 1;
		return barrier;
	};
	const auto corner = [&](uint32_t level) {
		return VkOffset3D{static_cast<int32_t>(std::max(description.extent.width >> level, 1u)),
				static_cast<int32_t>(std::max(description.extent.height >> level, 1u)), 1};
	};
	VkImageMemoryBarrier2 source = levelBarrier(0, from, VKUse::CopySource);
	recordBarriers(commands, &source, 1);
	for (uint32_t level = 1; level < description.levels; level++) {
		const VkImageMemoryBarrier2 target =
				levelBarrier(level, VKUse::Undefined, VKUse::CopyTarget);
		recordBarriers(commands, &target, 1);
		VkImageBlit blit{};
		blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level - 1, 0, description.layers};
		blit.srcOffsets[1] = corner(level - 1);
		blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, 0, description.layers};
		blit.dstOffsets[1] = corner(level);
		vkCmdBlitImage(commands, image.handle(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
				image.handle(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
		source = levelBarrier(level, VKUse::CopyTarget, VKUse::CopySource);
		recordBarriers(commands, &source, 1);
	}
	const VkImageMemoryBarrier2 done = imageBarrier(image, VKUse::CopySource, VKUse::Sampled);
	recordBarriers(commands, &done, 1);
	image.setUse(VKUse::Sampled);
}

}  // namespace bird::vk
