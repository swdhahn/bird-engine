#ifndef BIRD_VK_SAMPLER_CACHE_H
#define BIRD_VK_SAMPLER_CACHE_H

#include <array>
#include <memory>

#include "VKDevice.h"

namespace bird::vk {

/** How a texture is filtered and addressed. */
struct VKSampling {
	bool nearest = false;
	bool clampToEdge = false;
	bool mipmaps = false;
	/** Compares against a reference depth (sampler2DShadow), less or equal. */
	bool depthCompare = false;
};

/** One sampler per VKSampling, created on first use. */
class VKSamplerCache {
   public:
	explicit VKSamplerCache(std::shared_ptr<VKDevice> device);
	~VKSamplerCache();
	VKSamplerCache(const VKSamplerCache&) = delete;
	VKSamplerCache& operator=(const VKSamplerCache&) = delete;

	VkSampler get(const VKSampling& sampling);

   private:
	std::shared_ptr<VKDevice> m_device;
	std::array<VkSampler, 16> m_samplers{};
};

}  // namespace bird::vk

#endif	// BIRD_VK_SAMPLER_CACHE_H
