#ifndef BIRD_VK_RENDER_TARGETS_H
#define BIRD_VK_RENDER_TARGETS_H

#include "VKCommands.h"
#include "VKSamplerCache.h"

namespace bird::vk {

/**
 * Render targets for one frame: the window's size times the render scale.
 *
 *   albedoOcclusion           albedo+AO (sRGB8A8)
 *   normalRoughnessMetallic   RGBA16F
 *   hdr                       light accumulation (RGBA16F)
 *   depth                     32-bit float; tested against and sampled at once
 *                             by the passes that do not write it
 *   ldr                       tone-mapped RGBA8 input to FXAA
 */
class VKRenderTargets {
   public:
	VKRenderTargets(const std::shared_ptr<VKDevice>& device, VKSamplerCache& samplers,
			uint32_t width, uint32_t height);

	VKImage& albedoOcclusion() {
		return m_albedoOcclusion;
	}
	VKImage& normalRoughnessMetallic() {
		return m_normalRoughnessMetallic;
	}
	VKImage& hdr() {
		return m_hdr;
	}
	VKImage& depth() {
		return m_depth;
	}
	VKImage& ldr() {
		return m_ldr;
	}
	uint32_t width() const {
		return m_depth.extent().width;
	}
	uint32_t height() const {
		return m_depth.extent().height;
	}
	/** Attaches the G-buffer to the sampler bindings lighting reads. */
	void bindGBuffer(VKCommands& commands) const;
	/** Drawing on top of the HDR image. */
	VKRenderPass hdrPass(bool writesDepth);

   private:
	VKImage m_albedoOcclusion;
	VKImage m_normalRoughnessMetallic;
	VKImage m_hdr;
	VKImage m_depth;
	VKImage m_ldr;
};

}  // namespace bird::vk

#endif	// BIRD_VK_RENDER_TARGETS_H
