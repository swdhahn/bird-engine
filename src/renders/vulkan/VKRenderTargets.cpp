#include "VKRenderTargets.h"

#include "../generic/GpuLayouts.h"

namespace bird::vk {

namespace {

VKImageDescription target(
		VKSamplerCache& samplers, uint32_t width, uint32_t height, VkFormat format) {
	const bool depth = format == VK_FORMAT_D32_SFLOAT;
	VKSampling sampling;
	sampling.clampToEdge = true;
	// Not every GPU filters this format, and passes read exact texels of it.
	sampling.nearest = depth;
	VKImageDescription description;
	description.format = format;
	description.extent = {width, height, 1};
	description.usage =
			VK_IMAGE_USAGE_SAMPLED_BIT | (depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
												: VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
	description.sampler = samplers.get(sampling);
	return description;
}

}  // namespace

VKRenderTargets::VKRenderTargets(const std::shared_ptr<VKDevice>& device,
		VKSamplerCache& samplers, uint32_t width, uint32_t height)
	: m_albedoOcclusion(device, target(samplers, width, height, VK_FORMAT_R8G8B8A8_SRGB)),
	  m_normalRoughnessMetallic(
			  device, target(samplers, width, height, VK_FORMAT_R16G16B16A16_SFLOAT)),
	  m_hdr(device, target(samplers, width, height, VK_FORMAT_R16G16B16A16_SFLOAT)),
	  m_depth(device, target(samplers, width, height, VK_FORMAT_D32_SFLOAT)),
	  m_ldr(device, target(samplers, width, height, VK_FORMAT_R8G8B8A8_UNORM)) {}

void VKRenderTargets::bindGBuffer(VKCommands& commands) const {
	commands.bindTexture(SAMPLER_BINDING_GBUFFER_ALBEDO, m_albedoOcclusion.sampled());
	commands.bindTexture(SAMPLER_BINDING_GBUFFER_NORMAL, m_normalRoughnessMetallic.sampled());
	commands.bindTexture(SAMPLER_BINDING_GBUFFER_DEPTH, m_depth.sampled());
}

VKRenderPass VKRenderTargets::hdrPass(bool writesDepth) {
	VKRenderPass pass;
	pass.colors.resize(1);
	pass.colors[0].image = &m_hdr;
	pass.depth.image = &m_depth;
	pass.depthReadOnly = !writesDepth;
	return pass;
}

}  // namespace bird::vk
