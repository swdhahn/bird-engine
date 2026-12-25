#include "VKSamplerCache.h"

namespace bird::vk {

VKSamplerCache::VKSamplerCache(std::shared_ptr<VKDevice> device) : m_device(std::move(device)) {}

VKSamplerCache::~VKSamplerCache() {
	VKDevice* device = m_device.get();
	device->retire([device, samplers = m_samplers] {
		for (const VkSampler sampler : samplers) {
			vkDestroySampler(device->handle(), sampler, nullptr);
		}
	});
}

VkSampler VKSamplerCache::get(const VKSampling& sampling) {
	const size_t index = (sampling.nearest ? 1 : 0) | (sampling.clampToEdge ? 2 : 0) |
						 (sampling.mipmaps ? 4 : 0) | (sampling.depthCompare ? 8 : 0);
	VkSampler& sampler = m_samplers[index];
	if (sampler) return sampler;
	const VkFilter filter = sampling.nearest ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
	const VkSamplerAddressMode address = sampling.clampToEdge
												 ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE
												 : VK_SAMPLER_ADDRESS_MODE_REPEAT;
	VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
	info.magFilter = filter;
	info.minFilter = filter;
	info.mipmapMode = sampling.nearest ? VK_SAMPLER_MIPMAP_MODE_NEAREST
									   : VK_SAMPLER_MIPMAP_MODE_LINEAR;
	info.addressModeU = address;
	info.addressModeV = address;
	info.addressModeW = address;
	info.compareEnable = sampling.depthCompare;
	info.compareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
	info.maxLod = sampling.mipmaps ? VK_LOD_CLAMP_NONE : 0.0f;
	check(vkCreateSampler(m_device->handle(), &info, nullptr, &sampler), "vkCreateSampler");
	return sampler;
}

}  // namespace bird::vk
